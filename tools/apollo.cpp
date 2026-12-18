/**
 * @file tools/apollo.cpp
 * @brief apollo: command-line control for the Apollo server on this PC.
 *
 * Talks to the local web API with the token Apollo writes next to its config file
 * (`api_token`), so it works whatever the web UI's login setting is.
 */
// standard includes
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

// lib includes
#include <curl/curl.h>
#include <nlohmann/json.hpp>

#ifdef _WIN32
  #include <windows.h>
  #include <tlhelp32.h>
  #include <wtsapi32.h>
#else
  #include <termios.h>
  #include <unistd.h>
#endif

namespace fs = std::filesystem;
using json = nlohmann::json;
using namespace std::literals;

namespace {

  constexpr const char *USAGE = R"(apollo: control the Apollo server on this PC

Usage: apollo [--config FILE] [--json] <command> [args]

  status                          What's running, who's connected, login mode
  pair                            List devices waiting to pair
  pair <PIN> [name] [--from ADDR] Accept the 4-digit PIN Moonlight is showing
  pair --deny <ADDR>              Turn down a device waiting to pair
  otp <passphrase> [name]         Make a one-time PIN for Artemis/Apollo-aware clients
  clients                         Paired devices and what each may do
  clients set <device> <perm...>  Replace a device's permissions
  clients allow <device> <perm...>   Add permissions
  clients deny <device> <perm...>    Remove permissions
  clients rename <device> <name>
  clients disconnect <device>     End the device's stream
  clients unpair <device>
  apps                            Apps, with the running one marked *
  apps launch <app>               Start an app on the host (no stream needed)
  apps close                      Quit the running app
  config                          Settings in the config file
  config get <key>
  config set <key> <value>        Then `apollo restart` to apply
  config unset <key>
  auth [password|lan]             Show or set the web UI login: lan = no password
                                  from this PC or your network (the internet still
                                  needs one)
  telegram                        Pairing requests on Telegram: which bot, which chat
  telegram token                  Set the bot's token: asks for it, or reads it from a pipe
  telegram link                   Link your Telegram chat, or change to another one
  telegram on|off                 Switch pairing requests on Telegram on or off
  telegram test                   Send a test message
  telegram remove                 Forget the bot and its token
  logs [-n LINES] [-f]            Show the log; -f keeps following it
  restart                         Restart Apollo (applies config changes)
  doctor                          Check for the usual problems
)"
#ifdef _WIN32
                              R"(  service <start|stop|restart>    Control the Windows service (run as administrator);
                                  use this when the web API stops answering
)"
#endif
                              R"(
<device> and <app> match a name (any case, or a unique start of it) or a UUID.
<perm> is a preset or a permission:
  presets      play (list, view, launch, all input), full (everything), view (list, view), none
  actions      list, view, launch
  input        controller, touch, pen, mouse, keyboard, input (all five)
  operations   clipboard-set, clipboard-read, file-upload, file-download, server-cmd
)";

  [[noreturn]] void die(const std::string &message, int code = 1) {
    std::cerr << "apollo: " << message << '\n';
    std::exit(code);
  }

  std::string trim(std::string s) {
    auto not_space = [](unsigned char c) {
      return !std::isspace(c);
    };
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), not_space));
    s.erase(std::find_if(s.rbegin(), s.rend(), not_space).base(), s.end());
    return s;
  }

  std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
      return (char) std::tolower(c);
    });
    return s;
  }

  bool starts_with_icase(const std::string &s, const std::string &prefix) {
    return lower(s).rfind(lower(prefix), 0) == 0;
  }

  // ---------------------------------------------------------------- config file

  fs::path exe_dir() {
#ifdef _WIN32
    wchar_t buf[MAX_PATH];
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return fs::path(buf).parent_path();
#else
    std::error_code ec;
    auto p = fs::read_symlink("/proc/self/exe", ec);
    return ec ? fs::current_path() : p.parent_path();
#endif
  }

  fs::path find_config(const std::optional<fs::path> &given) {
    if (given) {
      if (!fs::exists(*given)) {
        die("no config file at " + given->string());
      }
      return *given;
    }
    if (const char *env = std::getenv("APOLLO_CONFIG"); env && *env) {
      return env;
    }
    std::vector<fs::path> candidates {
      exe_dir() / "config" / "sunshine.conf",
      exe_dir().parent_path() / "config" / "sunshine.conf",
    };
#ifdef _WIN32
    if (const char *pf = std::getenv("ProgramFiles")) {
      candidates.emplace_back(fs::path(pf) / "Apollo" / "config" / "sunshine.conf");
    }
#else
    if (const char *home = std::getenv("HOME")) {
      candidates.emplace_back(fs::path(home) / ".config" / "sunshine" / "sunshine.conf");
    }
#endif
    for (auto &c : candidates) {
      if (fs::exists(c)) {
        return c;
      }
    }
    die("can't find Apollo's sunshine.conf; pass --config FILE or set APOLLO_CONFIG");
  }

  /// Simple `key = value` reader: enough for the few keys the CLI needs locally.
  std::map<std::string, std::string> read_conf(const fs::path &file) {
    std::map<std::string, std::string> vars;
    std::ifstream in(file);
    std::string line;
    while (std::getline(in, line)) {
      auto hash = line.find('#');
      if (hash != std::string::npos) {
        line.erase(hash);
      }
      auto eq = line.find('=');
      if (eq == std::string::npos) {
        continue;
      }
      auto key = trim(line.substr(0, eq));
      if (!key.empty()) {
        vars[key] = trim(line.substr(eq + 1));
      }
    }
    return vars;
  }

  // ---------------------------------------------------------------- HTTP

  struct response_t {
    long status = 0;
    std::string body;
    std::string error;  // transport error, empty if an HTTP response came back
  };

  size_t collect(char *data, size_t size, size_t n, void *out) {
    static_cast<std::string *>(out)->append(data, size * n);
    return size * n;
  }

  class api_t {
  public:
    api_t(int web_port, std::string token):
        base_("https://127.0.0.1:" + std::to_string(web_port)),
        token_(std::move(token)) {}

    const std::string &base() const {
      return base_;
    }

    response_t request(const std::string &method, const std::string &path, const std::optional<json> &body = std::nullopt, long timeout_s = 15) const {
      response_t r;
      CURL *curl = curl_easy_init();
      if (!curl) {
        r.error = "couldn't start curl";
        return r;
      }
      std::string url = base_ + path;
      std::string payload = body ? body->dump() : "";
      struct curl_slist *headers = nullptr;
      std::string auth = "Authorization: Bearer " + token_;
      headers = curl_slist_append(headers, auth.c_str());
      if (method == "POST" || method == "DELETE") {
        headers = curl_slist_append(headers, "Content-Type: application/json");
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        if (method == "DELETE") {
          curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "DELETE");
        }
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, payload.c_str());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, (long) payload.size());
      }
      curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
      curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
      // Apollo's certificate is self-signed, and this only ever talks to this PC.
      curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
      curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
      curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 3L);
      curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeout_s);
      curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, collect);
      curl_easy_setopt(curl, CURLOPT_WRITEDATA, &r.body);
      curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
      CURLcode rc = curl_easy_perform(curl);
      if (rc != CURLE_OK) {
        r.error = curl_easy_strerror(rc);
      } else {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &r.status);
      }
      curl_slist_free_all(headers);
      curl_easy_cleanup(curl);
      return r;
    }

    json call(const std::string &method, const std::string &path, const std::optional<json> &body = std::nullopt, long timeout_s = 15) const {
      auto r = request(method, path, body, timeout_s);
      if (!r.error.empty()) {
        die("can't reach Apollo at " + base_ + " (" + r.error + "). Is it running? Try `apollo doctor`.");
      }
      if (r.status == 307 || r.status == 401) {
        die("Apollo refused the API token. Is the running Apollo older than this CLI? (it needs the fork's build)");
      }
      json j = json::parse(r.body, nullptr, false);
      if (r.status != 200) {
        std::string msg = j.is_object() ? j.value("error", "") : "";
        die(msg.empty() ? "request failed (HTTP " + std::to_string(r.status) + ")" : msg);
      }
      if (j.is_discarded()) {
        die("Apollo sent something that isn't JSON");
      }
      return j;
    }

    json get(const std::string &path) const {
      return call("GET", path);
    }

    json post(const std::string &path, const json &body = json::object(), long timeout_s = 15) const {
      return call("POST", path, body, timeout_s);
    }

    json del(const std::string &path, const json &body = json::object()) const {
      return call("DELETE", path, body);
    }

  private:
    std::string base_;
    std::string token_;
  };

  // ---------------------------------------------------------------- permissions

  constexpr uint32_t P_CONTROLLER = 0x100, P_TOUCH = 0x200, P_PEN = 0x400, P_MOUSE = 0x800, P_KEYBOARD = 0x1000;
  constexpr uint32_t P_INPUT = 0x1f00;
  constexpr uint32_t P_CLIP_SET = 0x10000, P_CLIP_READ = 0x20000, P_UPLOAD = 0x40000, P_DOWNLOAD = 0x80000, P_SERVER_CMD = 0x100000;
  constexpr uint32_t P_LIST = 0x1000000, P_VIEW = 0x2000000, P_LAUNCH = 0x4000000;
  constexpr uint32_t P_ACTIONS = P_LIST | P_VIEW | P_LAUNCH;
  constexpr uint32_t P_VIEW_PRESET = P_LIST | P_VIEW;
  constexpr uint32_t P_PLAY = P_ACTIONS | P_INPUT;
  constexpr uint32_t P_FULL = 0x71f1f00;

  const std::vector<std::pair<const char *, uint32_t>> &perm_names() {
    static const std::vector<std::pair<const char *, uint32_t>> names {
      {"list", P_LIST},
      {"view", P_VIEW},
      {"launch", P_LAUNCH},
      {"controller", P_CONTROLLER},
      {"touch", P_TOUCH},
      {"pen", P_PEN},
      {"mouse", P_MOUSE},
      {"keyboard", P_KEYBOARD},
      {"clipboard-set", P_CLIP_SET},
      {"clipboard-read", P_CLIP_READ},
      {"file-upload", P_UPLOAD},
      {"file-download", P_DOWNLOAD},
      {"server-cmd", P_SERVER_CMD},
    };
    return names;
  }

  uint32_t parse_perm(const std::string &word) {
    auto w = lower(word);
    if (w == "play") {
      return P_PLAY;
    }
    if (w == "full" || w == "all") {
      return P_FULL;
    }
    if (w == "none") {
      return 0;
    }
    if (w == "input" || w == "inputs") {
      return P_INPUT;
    }
    if (w == "kbd") {
      return P_KEYBOARD;
    }
    if (w == "view-preset") {
      return P_VIEW_PRESET;
    }
    for (auto &[name, bit] : perm_names()) {
      if (w == name) {
        return bit;
      }
    }
    die("unknown permission '" + word + "' (see `apollo help`)");
  }

  std::string describe_perm(uint32_t perm) {
    if (perm == P_FULL) {
      return "full";
    }
    if (perm == P_PLAY) {
      return "play";
    }
    if (perm == P_VIEW_PRESET) {
      return "view only";
    }
    if (perm == 0) {
      return "none";
    }
    std::string out;
    uint32_t rest = perm;
    auto add = [&](const std::string &s) {
      out += (out.empty() ? "" : ", ") + s;
    };
    if ((perm & P_INPUT) == P_INPUT) {
      rest &= ~P_INPUT;
    }
    for (auto &[name, bit] : perm_names()) {
      if (rest & bit) {
        add(name);
      }
    }
    if ((perm & P_INPUT) == P_INPUT) {
      add("all input");
    }
    return out;
  }

  // ---------------------------------------------------------------- lookups

  /// Find one entry by UUID, exact name, or unique name prefix (any case).
  const json &find_one(const json &items, const std::string &query, const char *what) {
    for (auto &it : items) {
      if (it.value("uuid", "") == query) {
        return it;
      }
    }
    for (auto &it : items) {
      if (lower(it.value("name", "")) == lower(query)) {
        return it;
      }
    }
    std::vector<const json *> hits;
    for (auto &it : items) {
      if (starts_with_icase(it.value("name", ""), query) || starts_with_icase(it.value("uuid", ""), query)) {
        hits.push_back(&it);
      }
    }
    if (hits.size() == 1) {
      return *hits.front();
    }
    if (hits.empty()) {
      die(std::string("no ") + what + " matches '" + query + "'");
    }
    std::string names;
    for (auto *h : hits) {
      names += "\n  " + h->value("name", "?");
    }
    die(std::string("'") + query + "' matches more than one " + what + ":" + names);
  }

  json clients_list(const api_t &api) {
    return api.get("/api/clients/list").value("named_certs", json::array());
  }

  /// clients/update replaces every field, so start from the device as Apollo has it.
  void update_client(const api_t &api, json device) {
    json body {
      {"uuid", device.value("uuid", "")},
      {"name", device.value("name", "")},
      {"display_mode", device.value("display_mode", "")},
      {"perm", device.value("perm", 0u)},
      {"enable_legacy_ordering", device.value("enable_legacy_ordering", true)},
      {"allow_client_commands", device.value("allow_client_commands", true)},
      {"always_use_virtual_display", device.value("always_use_virtual_display", false)},
      {"do", device.value("do", json::array())},
      {"undo", device.value("undo", json::array())},
    };
    auto r = api.post("/api/clients/update", body);
    if (!r.value("status", false)) {
      die("Apollo didn't accept the change");
    }
  }

  // ---------------------------------------------------------------- output helpers

  bool g_json = false;

  void print_json(const json &j) {
    std::cout << j.dump(2) << '\n';
  }

  std::string short_uuid(const std::string &uuid) {
    return uuid.substr(0, 8);
  }

  std::string pad(const std::string &s, size_t width) {
    return s.size() >= width ? s : s + std::string(width - s.size(), ' ');
  }

  std::string vdisplay_text(int status) {
    switch (status) {
      case 0:
        return "ready";
      case -1:
        return "driver not working (is SudoVDA installed?)";
      case -2:
        return "driver version doesn't match this Apollo";
      case -3:
        return "driver watchdog failed";
      default:
        return "not checked yet";
    }
  }

  const std::vector<std::string> &meta_keys() {
    static const std::vector<std::string> keys {"status", "platform", "version", "vdisplayStatus"};
    return keys;
  }

  // ---------------------------------------------------------------- commands

  int cmd_status(const api_t &api) {
    auto cfg = api.get("/api/config");
    auto apps = api.get("/api/apps");
    auto devices = clients_list(api);

    std::string running;
    auto current = apps.value("current_app", "");
    for (auto &a : apps.value("apps", json::array())) {
      if (!current.empty() && a.value("uuid", "") == current) {
        running = a.value("name", "");
      }
    }
    std::vector<std::string> connected;
    for (auto &d : devices) {
      if (d.value("connected", false)) {
        connected.push_back(d.value("name", "?"));
      }
    }
    std::string auth = cfg.value("web_ui_auth", "lan");

    if (g_json) {
      print_json({
        {"version", cfg.value("version", "")},
        {"host_name", apps.value("host_name", "")},
        {"web_ui", api.base()},
        {"web_ui_auth", auth},
        {"virtual_display", cfg.value("vdisplayStatus", 1)},
        {"running_app", running},
        {"paired_devices", devices.size()},
        {"connected", connected},
      });
      return 0;
    }

    std::cout << "Apollo " << cfg.value("version", "?") << " on " << apps.value("host_name", "?") << '\n'
              << "  Web UI:          " << api.base() << '\n'
              << "  Login:           " << (auth == "lan" ? "none from this PC or your network" : "password") << '\n';
    if (cfg.contains("vdisplayStatus")) {
      std::cout << "  Virtual display: " << vdisplay_text(cfg.value("vdisplayStatus", 1)) << '\n';
    }
    std::cout << "  Running:         " << (running.empty() ? (current.empty() ? "nothing" : current) : running) << '\n'
              << "  Devices:         " << devices.size() << " paired";
    if (!connected.empty()) {
      std::cout << ", streaming to ";
      for (size_t i = 0; i < connected.size(); ++i) {
        std::cout << (i ? ", " : "") << connected[i];
      }
    }
    std::cout << '\n';
    return 0;
  }

  int cmd_pair(const api_t &api, const std::vector<std::string> &raw_args) {
    // apollo pair                         list the devices waiting to pair
    // apollo pair <PIN> [name] [--from <address>]
    // apollo pair --deny <address>
    std::vector<std::string> args;
    std::string from, deny;
    for (size_t i = 0; i < raw_args.size(); ++i) {
      if ((raw_args[i] == "--from" || raw_args[i] == "--deny") && i + 1 < raw_args.size()) {
        (raw_args[i] == "--from" ? from : deny) = raw_args[++i];
      } else {
        args.push_back(raw_args[i]);
      }
    }

    auto waiting = api.get("/api/pin").value("pairings", json::array());
    auto describe = [](const json &p) {
      return p.value("name", "?") + " at " + p.value("address", "?");
    };
    auto matching = [&](const std::string &who) {
      json out = json::array();
      for (auto &p : waiting) {
        if (p.value("address", "") == who || p.value("name", "") == who) {
          out.push_back(p);
        }
      }
      return out;
    };

    if (!deny.empty()) {
      auto m = matching(deny);
      if (m.size() != 1) {
        die(m.empty() ? "no device at " + deny + " is waiting to pair" : "more than one waiting device matches " + deny + "; use its address");
      }
      api.del("/api/pin", {{"pairing_id", m[0]["id"]}});
      std::cout << "Turned down " << describe(m[0]) << ".\n";
      return 0;
    }

    if (args.empty()) {
      if (g_json) {
        print_json(waiting);
        return 0;
      }
      if (waiting.empty()) {
        std::cout << "No device is waiting to pair. Add this PC in Moonlight; it then shows a PIN.\n";
        return 0;
      }
      std::cout << "Waiting to pair:\n";
      for (auto &p : waiting) {
        std::cout << "  " << describe(p) << '\n';
      }
      std::cout << "Accept with `apollo pair <PIN>` (add `--from <address>` if more than one is waiting).\n";
      return 0;
    }

    const auto &pin = args[0];
    if (pin.size() != 4 || !std::all_of(pin.begin(), pin.end(), ::isdigit)) {
      die("the PIN is the 4 digits Moonlight shows");
    }
    std::string name;
    for (size_t i = 1; i < args.size(); ++i) {
      name += (i > 1 ? " " : "") + args[i];
    }

    // The PIN goes to one request the operator can see (GHSA-36ff-frg7-492f), never to whichever
    // happens to be waiting: with several, ask which.
    json target;
    if (!from.empty()) {
      auto m = matching(from);
      if (m.size() != 1) {
        die(m.empty() ? "no device at " + from + " is waiting to pair" : "more than one waiting device matches " + from + "; use its address");
      }
      target = m[0];
    } else if (waiting.size() == 1) {
      target = waiting[0];
    } else if (waiting.empty()) {
      die("no device is waiting to pair. Add this PC in Moonlight, then run this while the PIN is on screen.");
    } else {
      std::string list;
      for (auto &p : waiting) {
        list += "\n  " + describe(p);
      }
      die("more than one device is waiting to pair:" + list + "\nPick one with --from <address>.");
    }

    std::cout << "Pairing " << describe(target) << "...\n";
    auto r = api.post("/api/pin", {{"pairing_id", target["id"]}, {"pin", pin}, {"name", name}}, 60);
    if (!r.value("status", false)) {
      die("pairing didn't finish. Check the PIN on the device's screen and try again.");
    }
    std::cout << "Paired " << (name.empty() ? target.value("name", "") : name) << ". Check what it may do with `apollo clients`.\n";
    return 0;
  }

  int cmd_otp(const api_t &api, const std::vector<std::string> &args) {
    if (args.empty()) {
      die("usage: apollo otp <passphrase> [device name]");
    }
    std::string name;
    for (size_t i = 1; i < args.size(); ++i) {
      name += (i > 1 ? " " : "") + args[i];
    }
    auto r = api.post("/api/otp", {{"passphrase", args[0]}, {"deviceName", name}});
    if (g_json) {
      print_json(r);
      return 0;
    }
    std::cout << "One-time PIN: " << r.value("otp", "?") << "  (passphrase: " << args[0] << ")\n"
              << "Host: " << r.value("name", "") << " at " << r.value("ip", "") << '\n'
              << "Good for 3 minutes.\n";
    return 0;
  }

  int cmd_clients(const api_t &api, const std::vector<std::string> &args) {
    auto devices = clients_list(api);
    if (args.empty()) {
      if (g_json) {
        print_json(devices);
        return 0;
      }
      if (devices.empty()) {
        std::cout << "No paired devices. Pair one with `apollo pair <PIN>`.\n";
        return 0;
      }
      size_t w = 4;
      for (auto &d : devices) {
        w = std::max(w, d.value("name", "").size());
      }
      std::cout << pad("NAME", w) << "  " << pad("UUID", 8) << "  " << pad("STREAMING", 9) << "  PERMISSIONS\n";
      for (auto &d : devices) {
        uint32_t perm = d.value("perm", 0u);
        std::string note;
        if (!(perm & P_LAUNCH)) {
          note = "  <- can't start apps";
        } else if (!(perm & P_CONTROLLER)) {
          note = "  <- no controller";
        }
        std::cout << pad(d.value("name", "?"), w) << "  " << short_uuid(d.value("uuid", "")) << "  "
                  << pad(d.value("connected", false) ? "yes" : "", 9) << "  " << describe_perm(perm) << note << '\n';
      }
      return 0;
    }

    const auto &sub = args[0];
    auto need = [&](size_t n, const char *usage) {
      if (args.size() < n) {
        die(std::string("usage: apollo clients ") + usage);
      }
    };

    if (sub == "set" || sub == "allow" || sub == "deny") {
      need(3, (sub + " <device> <perm...>").c_str());
      json device = find_one(devices, args[1], "device");
      uint32_t bits = 0;
      for (size_t i = 2; i < args.size(); ++i) {
        bits |= parse_perm(args[i]);
      }
      uint32_t perm = device.value("perm", 0u);
      perm = sub == "set" ? bits : sub == "allow" ? (perm | bits) : (perm & ~bits);
      device["perm"] = perm;
      update_client(api, device);
      std::cout << device.value("name", "?") << ": " << describe_perm(perm) << '\n';
      return 0;
    }
    if (sub == "rename") {
      need(3, "rename <device> <new name>");
      json device = find_one(devices, args[1], "device");
      std::string name;
      for (size_t i = 2; i < args.size(); ++i) {
        name += (i > 2 ? " " : "") + args[i];
      }
      std::string old = device.value("name", "");
      device["name"] = name;
      update_client(api, device);
      std::cout << "Renamed " << old << " to " << name << '\n';
      return 0;
    }
    if (sub == "unpair" || sub == "disconnect") {
      need(2, (sub + " <device>").c_str());
      const json &device = find_one(devices, args[1], "device");
      auto r = api.post("/api/clients/" + sub, {{"uuid", device.value("uuid", "")}});
      if (!r.value("status", false)) {
        die(sub == "disconnect" ? device.value("name", "?") + " isn't streaming" : "Apollo couldn't unpair " + device.value("name", "?"));
      }
      std::cout << (sub == "unpair" ? "Unpaired " : "Disconnected ") << device.value("name", "?") << '\n';
      return 0;
    }
    die("unknown clients command '" + sub + "' (see `apollo help`)");
  }

  int cmd_apps(const api_t &api, const std::vector<std::string> &args) {
    auto data = api.get("/api/apps");
    auto apps = data.value("apps", json::array());
    auto current = data.value("current_app", "");
    if (args.empty()) {
      if (g_json) {
        print_json(data);
        return 0;
      }
      for (auto &a : apps) {
        bool running = !current.empty() && a.value("uuid", "") == current;
        std::cout << (running ? "* " : "  ") << short_uuid(a.value("uuid", "")) << "  " << a.value("name", "?") << '\n';
      }
      return 0;
    }
    if (args[0] == "launch" || args[0] == "start") {
      if (args.size() < 2) {
        die("usage: apollo apps launch <app>");
      }
      std::string query;
      for (size_t i = 1; i < args.size(); ++i) {
        query += (i > 1 ? " " : "") + args[i];
      }
      const json &app = find_one(apps, query, "app");
      api.post("/api/apps/launch", {{"uuid", app.value("uuid", "")}});
      std::cout << "Started " << app.value("name", "?") << '\n';
      return 0;
    }
    if (args[0] == "close" || args[0] == "quit" || args[0] == "stop") {
      api.post("/api/apps/close");
      std::cout << "Closed the running app\n";
      return 0;
    }
    die("unknown apps command '" + args[0] + "' (see `apollo help`)");
  }

  int cmd_config(const api_t &api, const std::vector<std::string> &args) {
    auto cfg = api.get("/api/config");
    json file = json::object();
    for (auto &[k, v] : cfg.items()) {
      if (std::find(meta_keys().begin(), meta_keys().end(), k) == meta_keys().end()) {
        file[k] = v;
      }
    }
    if (args.empty()) {
      if (g_json) {
        print_json(file);
        return 0;
      }
      if (file.empty()) {
        std::cout << "Everything is at its default.\n";
      }
      for (auto &[k, v] : file.items()) {
        std::cout << k << " = " << (v.is_string() ? v.get<std::string>() : v.dump()) << '\n';
      }
      return 0;
    }
    const auto &sub = args[0];
    if (sub == "get") {
      if (args.size() != 2) {
        die("usage: apollo config get <key>");
      }
      if (!file.contains(args[1])) {
        std::cout << "(not set: the default applies)\n";
        return 0;
      }
      auto &v = file[args[1]];
      std::cout << (v.is_string() ? v.get<std::string>() : v.dump()) << '\n';
      return 0;
    }
    if (sub == "set" || sub == "unset") {
      if ((sub == "set" && args.size() < 3) || (sub == "unset" && args.size() != 2)) {
        die(sub == "set" ? "usage: apollo config set <key> <value>" : "usage: apollo config unset <key>");
      }
      if (sub == "set") {
        std::string value;
        for (size_t i = 2; i < args.size(); ++i) {
          value += (i > 2 ? " " : "") + args[i];
        }
        file[args[1]] = value;
      } else {
        file.erase(args[1]);
      }
      api.post("/api/config", file);
      std::cout << (sub == "set" ? "Set " : "Removed ") << args[1] << ". Run `apollo restart` to apply it.\n";
      return 0;
    }
    die("unknown config command '" + sub + "' (see `apollo help`)");
  }

  int cmd_auth(const api_t &api, const std::vector<std::string> &args) {
    if (args.empty()) {
      auto r = api.get("/api/auth-mode");
      if (g_json) {
        print_json(r);
        return 0;
      }
      bool lan = r.value("mode", "") == "lan";
      std::cout << (lan ? "lan: no password from this PC or your network; the internet still needs one" : "password: the web UI asks for a login") << '\n';
      if (!r.value("has_password", false)) {
        std::cout << "No password has been set yet" << (lan ? "." : ": the web UI will ask you to create one.") << '\n';
      }
      return 0;
    }
    const auto &mode = args[0];
    if (mode != "password" && mode != "lan") {
      die("usage: apollo auth [password|lan]");
    }
    api.post("/api/auth-mode", {{"mode", mode}});
    std::cout << (mode == "lan" ? "The web UI no longer asks for a password from this PC or your network." : "The web UI asks for a password again.") << '\n';
    return 0;
  }

  // ---------------------------------------------------------------- telegram

  bool is_terminal(bool input) {
#ifdef _WIN32
    DWORD mode = 0;
    return GetConsoleMode(GetStdHandle(input ? STD_INPUT_HANDLE : STD_OUTPUT_HANDLE), &mode) != 0;
#else
    return isatty(input ? STDIN_FILENO : STDOUT_FILENO) != 0;
#endif
  }

  /// Read one line. At a terminal, ask for it and don't show what's typed.
  std::string read_secret(const std::string &prompt) {
    std::string line;
    if (!is_terminal(true)) {
      std::getline(std::cin, line);
      if (line.rfind("\xEF\xBB\xBF", 0) == 0) {  // some shells start a pipe with a byte order mark
        line.erase(0, 3);
      }
      return trim(line);
    }
    std::cerr << prompt << std::flush;
#ifdef _WIN32
    static HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    static DWORD mode = 0;
    GetConsoleMode(in, &mode);
    // Ctrl+C at the prompt would otherwise leave the terminal not showing what's typed.
    PHANDLER_ROUTINE restore = [](DWORD) -> BOOL {
      SetConsoleMode(in, mode);
      return FALSE;
    };
    SetConsoleCtrlHandler(restore, TRUE);
    SetConsoleMode(in, mode & ~ENABLE_ECHO_INPUT);
    std::getline(std::cin, line);
    SetConsoleMode(in, mode);
    SetConsoleCtrlHandler(restore, FALSE);
#else
    termios before {};
    tcgetattr(STDIN_FILENO, &before);
    termios hidden = before;
    hidden.c_lflag &= ~ECHO;
    hidden.c_lflag |= ECHONL;
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &hidden);
    std::getline(std::cin, line);
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &before);
#endif
#ifdef _WIN32
    std::cerr << '\n';
#endif
    return trim(line);
  }

  void print_telegram(const json &t) {
    if (!t.value("configured", false)) {
      std::cout << "Off: no bot yet. Add one: apollo telegram token\n";
      return;
    }
    std::cout << "Bot:   @" << t.value("bot", "") << '\n';
    if (t.value("linked", false)) {
      std::cout << "Chat:  " << t.value("chat", "") << '\n'
                << "State: " << (t.value("enabled", false) ? "on, pairing requests are sent there" : "off (apollo telegram on)") << '\n';
    } else {
      std::cout << "Chat:  none linked yet" << (t["link"].is_object() ? "" : " (apollo telegram link)") << '\n';
    }
    if (auto error = t.value("error", ""); !error.empty()) {
      std::cout << "Problem: " << error << '\n';
    }
    if (t["link"].is_object()) {
      std::cout << "\nOpen this on your phone or PC and press Start:\n  " << t["link"].value("url", "")
                << "\nor send the bot this message:\n  " << t["link"].value("message", "") << '\n';
    }
  }

  /// Show how to link a chat. At a terminal, also wait until it's done or the code runs out.
  int finish_link(const api_t &api, json t) {
    if (g_json) {
      print_json(t);
      return 0;
    }
    print_telegram(t);
    if (!t["link"].is_object() || !is_terminal(false)) {
      return 0;
    }
    std::cout << "\nWaiting for you in Telegram (Ctrl+C to stop waiting)..." << std::endl;
    int left = 0;
    while (t["link"].is_object()) {
      left = t["link"].value("expires_in", 0);
      std::this_thread::sleep_for(2s);
      t = api.get("/api/telegram");
    }
    // An earlier chat stays linked when the code runs out, so `linked` alone doesn't say this worked.
    if (!t.value("linked", false) || left <= 3) {
      die("nobody pressed Start in time. Try again: apollo telegram link");
    }
    std::cout << "Linked to " << t.value("chat", "") << ". Pairing requests are " << (t.value("enabled", false) ? "on" : "off") << ".\n";
    return 0;
  }

  int cmd_telegram(const api_t &api, const std::vector<std::string> &args) {
    const std::string usage = "usage: apollo telegram [token|link|on|off|test|remove]";
    const auto action = args.empty() ? ""s : args[0];
    if (action == "token" && args.size() > 1) {
      die("leave the token off the command line, where it would stay in your history. Run `apollo telegram token` and paste it when asked.");
    }
    if (args.size() > 1) {
      die(usage);
    }
    // Apollo checks with Telegram before it answers, which can take a while.
    auto post = [&](json body) {
      return api.post("/api/telegram", body, 60);
    };

    if (action.empty() || action == "status") {
      auto t = api.get("/api/telegram");
      if (g_json) {
        print_json(t);
      } else {
        print_telegram(t);
      }
      return 0;
    }
    if (action == "token") {
      auto token = read_secret("Paste the bot's token (it won't show), then press Enter: ");
      if (token.empty()) {
        die("no token given");
      }
      return finish_link(api, post({{"action", "token"}, {"token", token}}));
    }
    if (action == "link") {
      return finish_link(api, post({{"action", "link"}}));
    }

    const std::map<std::string, std::pair<const char *, const char *>> simple {
      {"on", {"enable", "Pairing requests on Telegram are on."}},
      {"off", {"disable", "Pairing requests on Telegram are off."}},
      {"test", {"test", "Sent. Check Telegram."}},
      {"remove", {"forget", "Removed the bot and its token."}},
    };
    auto it = simple.find(action);
    if (it == simple.end()) {
      die(usage);
    }
    auto t = post({{"action", it->second.first}});
    if (g_json) {
      print_json(t);
    } else {
      std::cout << it->second.second << '\n';
    }
    return 0;
  }

  std::string fetch_logs(const api_t &api) {
    auto r = api.request("GET", "/api/logs");
    if (!r.error.empty()) {
      die("can't reach Apollo (" + r.error + ")");
    }
    if (r.status != 200) {
      die("couldn't read the log (HTTP " + std::to_string(r.status) + ")");
    }
    return r.body;
  }

  int cmd_logs(const api_t &api, const std::vector<std::string> &args) {
    size_t lines = 50;
    bool follow = false;
    for (size_t i = 0; i < args.size(); ++i) {
      if (args[i] == "-f" || args[i] == "--follow") {
        follow = true;
      } else if ((args[i] == "-n" || args[i] == "--lines") && i + 1 < args.size()) {
        lines = std::strtoul(args[++i].c_str(), nullptr, 10);
      } else {
        die("usage: apollo logs [-n LINES] [-f]");
      }
    }
    auto text = fetch_logs(api);
    size_t start = text.size();
    for (size_t n = 0; start > 0 && n <= lines; --start) {
      if (text[start - 1] == '\n' && ++n > lines) {
        break;
      }
    }
    std::cout << text.substr(start) << std::flush;
    if (!follow) {
      return 0;
    }
    size_t seen = text.size();
    for (;;) {
      std::this_thread::sleep_for(1s);
      auto r = api.request("GET", "/api/logs");
      if (!r.error.empty() || r.status != 200) {
        continue;  // restarting; keep waiting
      }
      if (r.body.size() < seen) {
        seen = 0;  // the log was started over
      }
      std::cout << r.body.substr(seen) << std::flush;
      seen = r.body.size();
    }
  }

  bool wait_until_up(const api_t &api, std::chrono::seconds limit) {
    auto until = std::chrono::steady_clock::now() + limit;
    while (std::chrono::steady_clock::now() < until) {
      auto r = api.request("GET", "/api/auth-mode", std::nullopt, 3);
      if (r.error.empty() && r.status == 200) {
        return true;
      }
      std::this_thread::sleep_for(1s);
    }
    return false;
  }

  int cmd_restart(const api_t &api) {
    // Apollo may drop the connection as it goes down; that's expected.
    api.request("POST", "/api/restart", json::object(), 5);
    std::this_thread::sleep_for(2s);
    if (!wait_until_up(api, 45s)) {
      die("Apollo didn't come back within 45 seconds. Check `apollo doctor`.");
    }
    std::cout << "Apollo restarted.\n";
    return 0;
  }

#ifdef _WIN32
  // ---------------------------------------------------------------- Windows: service and sessions

  constexpr const wchar_t *SERVICE_NAME_W = L"ApolloService";

  std::string service_state_text(DWORD state) {
    switch (state) {
      case SERVICE_RUNNING:
        return "running";
      case SERVICE_STOPPED:
        return "stopped";
      case SERVICE_START_PENDING:
        return "starting";
      case SERVICE_STOP_PENDING:
        return "stopping";
      default:
        return "state " + std::to_string(state);
    }
  }

  std::optional<DWORD> service_state() {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) {
      return std::nullopt;
    }
    std::optional<DWORD> state;
    if (SC_HANDLE svc = OpenServiceW(scm, SERVICE_NAME_W, SERVICE_QUERY_STATUS)) {
      SERVICE_STATUS st {};
      if (QueryServiceStatus(svc, &st)) {
        state = st.dwCurrentState;
      }
      CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
    return state;
  }

  bool wait_service(SC_HANDLE svc, DWORD want, int seconds) {
    for (int i = 0; i < seconds * 4; ++i) {
      SERVICE_STATUS st {};
      if (QueryServiceStatus(svc, &st) && st.dwCurrentState == want) {
        return true;
      }
      Sleep(250);
    }
    return false;
  }

  int cmd_service(const std::vector<std::string> &args) {
    if (args.size() != 1 || (args[0] != "start" && args[0] != "stop" && args[0] != "restart")) {
      die("usage: apollo service <start|stop|restart>");
    }
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) {
      die("can't open the service manager");
    }
    SC_HANDLE svc = OpenServiceW(scm, SERVICE_NAME_W, SERVICE_START | SERVICE_STOP | SERVICE_QUERY_STATUS);
    if (!svc) {
      auto err = GetLastError();
      CloseServiceHandle(scm);
      die(err == ERROR_ACCESS_DENIED ? "run this from an administrator terminal" : "ApolloService isn't installed");
    }
    const auto &action = args[0];
    if (action == "stop" || action == "restart") {
      SERVICE_STATUS st {};
      ControlService(svc, SERVICE_CONTROL_STOP, &st);
      if (!wait_service(svc, SERVICE_STOPPED, 30)) {
        die("ApolloService didn't stop within 30 seconds");
      }
    }
    if (action == "start" || action == "restart") {
      if (!StartServiceW(svc, 0, nullptr) && GetLastError() != ERROR_SERVICE_ALREADY_RUNNING) {
        die("couldn't start ApolloService (error " + std::to_string(GetLastError()) + ")");
      }
      wait_service(svc, SERVICE_RUNNING, 30);
    }
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    std::cout << "ApolloService: " << action << (action == "stop" ? "ped" : "ed") << '\n';
    return 0;
  }

  /// Session of the first running process named `exe` (case-insensitive), if any.
  std::optional<DWORD> process_session(const std::wstring &exe) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) {
      return std::nullopt;
    }
    PROCESSENTRY32W pe {sizeof(pe)};
    std::optional<DWORD> session;
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
      if (_wcsicmp(pe.szExeFile, exe.c_str()) == 0) {
        DWORD s = 0;
        if (ProcessIdToSessionId(pe.th32ProcessID, &s)) {
          session = s;
          break;
        }
      }
    }
    CloseHandle(snap);
    return session;
  }

  std::string session_user(DWORD session) {
    LPWSTR buf = nullptr;
    DWORD bytes = 0;
    std::string user;
    if (WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, session, WTSUserName, &buf, &bytes) && buf) {
      int n = WideCharToMultiByte(CP_UTF8, 0, buf, -1, nullptr, 0, nullptr, nullptr);
      if (n > 1) {
        user.resize(n - 1);
        WideCharToMultiByte(CP_UTF8, 0, buf, -1, user.data(), n, nullptr, nullptr);
      }
      WTSFreeMemory(buf);
    }
    return user;
  }

  /// A disconnected session (usually an RDP session that was closed) belonging to someone.
  std::optional<std::pair<DWORD, std::string>> disconnected_user_session() {
    PWTS_SESSION_INFOW sessions = nullptr;
    DWORD count = 0;
    std::optional<std::pair<DWORD, std::string>> found;
    if (WTSEnumerateSessionsW(WTS_CURRENT_SERVER_HANDLE, 0, 1, &sessions, &count)) {
      for (DWORD i = 0; i < count; ++i) {
        if (sessions[i].State == WTSDisconnected) {
          auto user = session_user(sessions[i].SessionId);
          if (!user.empty()) {
            found = {sessions[i].SessionId, user};
            break;
          }
        }
      }
      WTSFreeMemory(sessions);
    }
    return found;
  }
#endif

  // ---------------------------------------------------------------- doctor

  int cmd_doctor(const fs::path &conf_file, const std::map<std::string, std::string> &conf, int web_port, const std::optional<api_t> &api) {
    int problems = 0;
    auto ok = [](const std::string &s) {
      std::cout << "  ok    " << s << '\n';
    };
    auto bad = [&](const std::string &s, const std::string &fix) {
      ++problems;
      std::cout << "  FIX   " << s << '\n';
      if (!fix.empty()) {
        std::cout << "        " << fix << '\n';
      }
    };
    auto note = [](const std::string &s) {
      std::cout << "  note  " << s << '\n';
    };

    ok("config: " + conf_file.string());

#ifdef _WIN32
    if (auto st = service_state()) {
      if (*st == SERVICE_RUNNING) {
        ok("ApolloService is running");
      } else {
        bad("ApolloService is " + service_state_text(*st), "Start it: apollo service start (as administrator)");
      }
    } else {
      note("ApolloService isn't installed (fine for a portable copy)");
    }
#endif

    bool api_up = false;
    if (!api) {
      bad("can't read the API token next to the config file", "Start Apollo once so it creates it, or run this as administrator");
    } else {
      auto r = api->request("GET", "/api/auth-mode", std::nullopt, 5);
      if (!r.error.empty()) {
        bad("the web API on port " + std::to_string(web_port) + " isn't answering (" + r.error + ")",
#ifdef _WIN32
            "Restart Apollo: apollo service restart (as administrator)"
#else
            "Restart Apollo"
#endif
        );
      } else if (r.status == 307 || r.status == 401) {
        bad("the running Apollo refused the API token", "It's probably an older build: restart it after updating");
      } else {
        api_up = true;
        ok("web API answers at " + api->base());
      }
    }

    // The plain-HTTP pairing port answers /serverinfo to anyone: a real check that the server runs.
    {
      int port = web_port - 1;
      CURL *curl = curl_easy_init();
      std::string url = "http://127.0.0.1:" + std::to_string(port) + "/serverinfo";
      std::string sink;
      long status = 0;
      curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
      curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 3L);
      curl_easy_setopt(curl, CURLOPT_TIMEOUT, 5L);
      curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, collect);
      curl_easy_setopt(curl, CURLOPT_WRITEDATA, &sink);
      curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
      auto rc = curl_easy_perform(curl);
      if (rc == CURLE_OK) {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
      }
      curl_easy_cleanup(curl);
      if (rc == CURLE_OK && status == 200) {
        ok("Moonlight's discovery port " + std::to_string(port) + " answers");
      } else {
        bad("Moonlight's discovery port " + std::to_string(port) + " doesn't answer (" + (rc == CURLE_OK ? "HTTP " + std::to_string(status) : std::string(curl_easy_strerror(rc))) + ")",
#ifdef _WIN32
            "Restart Apollo: apollo service restart (as administrator)"
#else
            "Restart Apollo"
#endif
        );
      }
    }

    // The pairing/launch port is where the old "stuck after pairing" hang showed up.
    {
      int port = web_port - 1;  // the base port; Moonlight's HTTPS port is base - 5
      CURL *curl = curl_easy_init();
      std::string url = "https://127.0.0.1:" + std::to_string(port - 5) + "/serverinfo";
      std::string sink;
      curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
      curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
      curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
      curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 3L);
      curl_easy_setopt(curl, CURLOPT_TIMEOUT, 5L);
      curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, collect);
      curl_easy_setopt(curl, CURLOPT_WRITEDATA, &sink);
      curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
      auto rc = curl_easy_perform(curl);
      curl_easy_cleanup(curl);
      // This port wants a paired client's certificate, so without one Apollo answers by closing the
      // connection. That's healthy; the known hang shows up as a timeout instead.
      if (rc != CURLE_OPERATION_TIMEDOUT && rc != CURLE_COULDNT_CONNECT) {
        ok("pairing/launch port " + std::to_string(port - 5) + " answers");
      } else {
        bad("pairing/launch port " + std::to_string(port - 5) + " doesn't answer (" + curl_easy_strerror(rc) + "): Moonlight will time out",
#ifdef _WIN32
            "Restart Apollo: apollo service restart (as administrator)"
#else
            "Restart Apollo"
#endif
        );
      }
    }

#ifdef _WIN32
    {
      DWORD console = WTSGetActiveConsoleSessionId();
      auto console_user = session_user(console);
      auto host_session = process_session(L"sunshine.exe");
      auto stranded = disconnected_user_session();
      if (console_user.empty() && stranded) {
        bad("nobody is signed in at the console; " + stranded->second + " is in disconnected session " + std::to_string(stranded->first) + " (closed Remote Desktop?). Apps can't start from here.",
            "Reattach it, as administrator: tscon " + std::to_string(stranded->first) + " /dest:console");
      } else if (console_user.empty()) {
        bad("nobody is signed in at the console, so Apollo has no desktop to start apps on", "Sign in on this PC");
      } else {
        ok(console_user + " is signed in at the console (session " + std::to_string(console) + ")");
      }
      if (host_session && *host_session != console && !console_user.empty()) {
        bad("Apollo is running in session " + std::to_string(*host_session) + " but the console is session " + std::to_string(console),
            "Restart it so it follows the console: apollo service restart (as administrator)");
      }
    }
#endif

    if (api_up) {
      auto cfg = api->get("/api/config");
      if (cfg.contains("vdisplayStatus")) {
        int vd = cfg.value("vdisplayStatus", 1);
        if (vd == 0) {
          ok("virtual display driver is ready");
        } else if (vd != 1) {
          bad("virtual display: " + vdisplay_text(vd), "Reinstall SudoVDA from the Apollo installer");
        }
      }
      for (auto &d : clients_list(*api)) {
        uint32_t perm = d.value("perm", 0u);
        auto name = d.value("name", "?");
        if (!(perm & P_LAUNCH)) {
          bad(name + " can't start apps (Moonlight shows \"permission denied\")", "apollo clients allow \"" + name + "\" play");
        } else if (!(perm & P_CONTROLLER)) {
          bad(name + " can't use a controller", "apollo clients allow \"" + name + "\" input");
        }
      }
    }

    std::cout << (problems ? "\n" + std::to_string(problems) + " thing(s) to fix.\n" : "\nAll good.\n");
    return problems ? 1 : 0;
  }

}  // namespace

int main(int argc, char **argv) {
#ifdef _WIN32
  SetConsoleOutputCP(CP_UTF8);
#endif
  std::vector<std::string> args(argv + 1, argv + argc);
  std::optional<fs::path> config_arg;
  for (size_t i = 0; i < args.size();) {
    if (args[i] == "--config" && i + 1 < args.size()) {
      config_arg = args[i + 1];
      args.erase(args.begin() + i, args.begin() + i + 2);
    } else if (args[i] == "--json") {
      g_json = true;
      args.erase(args.begin() + i);
    } else {
      ++i;
    }
  }
  if (args.empty() || args[0] == "help" || args[0] == "--help" || args[0] == "-h") {
    std::cout << USAGE;
    return args.empty() ? 1 : 0;
  }
  auto command = args[0];
  std::vector<std::string> rest(args.begin() + 1, args.end());

#ifdef _WIN32
  if (command == "service") {
    return cmd_service(rest);
  }
#endif

  auto conf_file = find_config(config_arg);
  auto conf = read_conf(conf_file);
  int base_port = 47989;
  if (auto it = conf.find("port"); it != conf.end()) {
    base_port = std::atoi(it->second.c_str());
  }
  int web_port = base_port + 1;

  curl_global_init(CURL_GLOBAL_DEFAULT);

  std::optional<api_t> api;
  {
    auto token_file = conf_file.parent_path() / "api_token";
    std::ifstream in(token_file);
    std::string token;
    if (in && std::getline(in, token) && !trim(token).empty()) {
      api.emplace(web_port, trim(token));
    }
  }

  if (command == "doctor") {
    return cmd_doctor(conf_file, conf, web_port, api);
  }
  if (!api) {
    die("can't read " + (conf_file.parent_path() / "api_token").string() + ". Start Apollo once so it creates it, or run this as administrator.");
  }

  if (command == "status") {
    return cmd_status(*api);
  }
  if (command == "pair") {
    return cmd_pair(*api, rest);
  }
  if (command == "otp") {
    return cmd_otp(*api, rest);
  }
  if (command == "clients" || command == "devices") {
    return cmd_clients(*api, rest);
  }
  if (command == "apps") {
    return cmd_apps(*api, rest);
  }
  if (command == "config") {
    return cmd_config(*api, rest);
  }
  if (command == "auth") {
    return cmd_auth(*api, rest);
  }
  if (command == "telegram") {
    return cmd_telegram(*api, rest);
  }
  if (command == "logs" || command == "log") {
    return cmd_logs(*api, rest);
  }
  if (command == "restart") {
    return cmd_restart(*api);
  }
  die("unknown command '" + command + "' (see `apollo help`)");
}
