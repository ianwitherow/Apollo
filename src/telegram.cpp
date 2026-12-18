/**
 * @file src/telegram.cpp
 * @brief Pairing requests on Telegram. See telegram.h.
 */

// standard includes
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <format>
#include <mutex>
#include <set>
#include <stdexcept>
#include <thread>
#include <vector>

// lib includes
#include <boost/algorithm/string/case_conv.hpp>
#include <boost/algorithm/string/trim.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/udp.hpp>
#include <curl/curl.h>

// local includes
#include "config.h"
#include "confighttp.h"
#include "crypto.h"
#include "events.h"
#include "file_handler.h"
#include "httpcommon.h"
#include "logging.h"
#include "network.h"
#include "nvhttp.h"
#include "telegram.h"
#include "utility.h"

using namespace std::literals;

namespace telegram {
  namespace fs = std::filesystem;
  using json = nlohmann::json;
  using steady = std::chrono::steady_clock;

  constexpr auto LINK_TIMEOUT = 10min;
  constexpr auto IDLE_WAIT = 2s;
  constexpr auto ERROR_WAIT = 10s;
  constexpr int POLL_SECONDS = 3;  // short, so a new request or an expired one is noticed meanwhile
  // Anything on the network can ask to pair. Don't let it flood the chat.
  constexpr std::size_t MAX_ANNOUNCEMENTS = 10;
  constexpr auto ANNOUNCEMENT_WINDOW = 10min;

  struct settings_t {
    std::string token;
    std::string bot;  ///< the bot's username
    std::int64_t chat_id = 0;
    std::string chat_name;
    bool enabled = false;
  };

  struct announced_t {
    std::string id;  ///< pairing id
    std::string label;
    std::string address;
    std::int64_t message_id;
  };

  struct api_error_t: std::runtime_error {
    int code;

    api_error_t(int code, const std::string &what):
        std::runtime_error(what),
        code {code} {
    }
  };

  static std::mutex mutex;  // guards everything down to last_error
  static std::condition_variable wake;
  static settings_t settings;
  static unsigned generation = 0;  ///< goes up when the bot or chat changes
  static std::string link_code;
  static steady::time_point link_expires;
  static std::string last_error;

  static std::atomic<bool> stopping {false};

  static std::string settings_path() {
    return (fs::path(config::sunshine.config_file).parent_path() / "telegram.json").string();
  }

  /** Call with the mutex held. */
  static bool save_locked() {
    const json out {
      {"token", settings.token},
      {"bot", settings.bot},
      {"chat_id", settings.chat_id},
      {"chat_name", settings.chat_name},
      {"enabled", settings.enabled},
    };
    const auto path = settings_path();
    if (file_handler::write_file(path.c_str(), out.dump(2, ' ', false, json::error_handler_t::replace))) {
      BOOST_LOG(error) << "Couldn't save the Telegram settings to "sv << path;
      return false;
    }
    http::restrict_secret_file(path);
    return true;
  }

  static void load() {
    const auto path = settings_path();
    std::error_code ec;
    if (!fs::exists(path, ec)) {
      return;
    }
    http::restrict_secret_file(path);
    try {
      const auto in = json::parse(file_handler::read_file(path.c_str()));
      std::lock_guard lock(mutex);
      settings.token = in.value("token", "");
      settings.bot = in.value("bot", "");
      settings.chat_id = in.value("chat_id", std::int64_t {0});
      settings.chat_name = in.value("chat_name", "");
      settings.enabled = in.value("enabled", false);
    } catch (const std::exception &) {
      // The exception text can quote the file, token included.
      BOOST_LOG(error) << "Couldn't read the Telegram settings in "sv << path << ": set Telegram up again on the Devices page"sv;
    }
  }

  static bool valid_token(const std::string_view token) {
    const auto colon = token.find(':');
    if (colon == std::string_view::npos || colon < 5 || colon > 20 || token.size() - colon - 1 < 30 || token.size() > 120) {
      return false;
    }
    return std::ranges::all_of(token.substr(0, colon), [](const char c) {
             return c >= '0' && c <= '9';
           }) &&
           std::ranges::all_of(token.substr(colon + 1), [](const char c) {
             return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '-';
           });
  }

  static std::string api_base() {
    // Only for scripts/telegram-test, which stands in for Telegram on this PC.
    if (const char *base = std::getenv("APOLLO_TELEGRAM_API"); base && std::string_view(base).starts_with("http://127.0.0.1:")) {
      return base;
    }
    return "https://api.telegram.org";
  }

  /**
   * @brief Call a Bot API method and return its result.
   * The URL holds the token, so it must never reach the log or an error message.
   */
  static json call(const std::string &token, const std::string &method, const json &body, const long timeout_s = 10) {
    CURL *curl = curl_easy_init();
    if (!curl) {
      throw api_error_t(0, "Couldn't start a connection to Telegram");
    }
    curl_slist *headers = curl_slist_append(nullptr, "Content-Type: application/json");
    auto cleanup = util::fail_guard([&]() {
      curl_slist_free_all(headers);
      curl_easy_cleanup(curl);
    });

    const auto url = api_base() + "/bot" + token + '/' + method;
    const auto payload = body.dump(-1, ' ', false, json::error_handler_t::replace);
    std::string answer;

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, payload.c_str());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, (long) payload.size());
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 5L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeout_s);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_SSLVERSION, CURL_SSLVERSION_TLSv1_2);
#ifdef _WIN32
    curl_easy_setopt(curl, CURLOPT_SSL_OPTIONS, CURLSSLOPT_NATIVE_CA);
#endif
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &answer);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, +[](char *data, std::size_t size, std::size_t count, void *out) -> std::size_t {
      auto &text = *static_cast<std::string *>(out);
      if (text.size() + size * count > 4 * 1024 * 1024) {
        return 0;
      }
      text.append(data, size * count);
      return size * count;
    });
    // Don't hold up Apollo's shutdown.
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, +[](void *, curl_off_t, curl_off_t, curl_off_t, curl_off_t) -> int {
      return stopping ? 1 : 0;
    });

    if (const auto result = curl_easy_perform(curl); result != CURLE_OK) {
      throw api_error_t(0, "Couldn't reach Telegram: "s + curl_easy_strerror(result));
    }

    const auto parsed = json::parse(answer, nullptr, false);
    if (!parsed.is_object()) {
      throw api_error_t(0, "Telegram sent something unexpected");
    }
    if (!parsed.value("ok", false)) {
      throw api_error_t(parsed.value("error_code", 0), parsed.value("description", "Telegram refused the request"));
    }
    return parsed.value("result", json {});
  }

  static std::int64_t send(const settings_t &to, const std::string &text, const bool expects_reply = false) {
    json body {{"chat_id", to.chat_id}, {"text", text}, {"link_preview_options", {{"is_disabled", true}}}};
    if (expects_reply) {
      body["reply_markup"] = {{"force_reply", true}, {"input_field_placeholder", "PIN, then a name if you like"}};
    }
    return call(to.token, "sendMessage", body).value("message_id", std::int64_t {0});
  }

  static void set_error(const std::string &text) {
    std::lock_guard lock(mutex);
    if (text != last_error && !text.empty()) {
      BOOST_LOG(warning) << "Telegram: "sv << text;
    }
    last_error = text;
  }

  static std::string describe(const api_error_t &e) {
    switch (e.code) {
      case 401:
      case 404:
        return "Telegram doesn't accept this bot's token any more. Remove the bot and add it again.";
      case 403:
        return "The bot can't write to the linked chat. Link it again.";
      case 409:
        return "Another program is reading this bot's messages. Give this PC a bot of its own.";
      default:
        return e.what();
    }
  }

  /** A device picks its own name, so drop control characters and keep it short. */
  static std::string printable(std::string text, const std::size_t max = 60) {
    std::erase_if(text, [](const char c) {
      return (unsigned char) c < 0x20 || c == 0x7F;
    });
    if (text.size() > max) {
      text.resize(max);
      // Don't end in the middle of a UTF-8 character
      while (!text.empty() && ((unsigned char) text.back() & 0xC0) == 0x80) {
        text.pop_back();
      }
      if (!text.empty() && (unsigned char) text.back() >= 0xC0) {
        text.pop_back();
      }
      text += "...";
    }
    return text;
  }

  /** This PC's Devices page, at the address the device asking to pair can reach. */
  static std::string devices_url(const std::string &device_address) {
    try {
      boost::asio::io_context io;
      const boost::asio::ip::udp::endpoint device {boost::asio::ip::make_address(device_address), 9};
      boost::asio::ip::udp::socket socket {io, device.protocol()};
      socket.connect(device);  // sends nothing: only picks the local address for this route
      const auto address = socket.local_endpoint().address();
      const auto host = address.is_v6() ? "[" + address.to_string() + "]" : address.to_string();
      return std::format("https://{}:{}/pin", host, net::map_port(confighttp::PORT_HTTPS));
    } catch (const std::exception &) {
      return {};
    }
  }

  reply_t parse_reply(const std::string_view text) {
    auto trimmed = boost::algorithm::trim_copy(std::string {text});
    const auto lower = boost::algorithm::to_lower_copy(trimmed);
    if (lower == "no" || lower == "deny" || lower == "/no") {
      return {reply_t::kind_e::DENY, {}, {}};
    }
    if (trimmed.size() < 4 || !nvhttp::is_valid_pairing_pin(std::string_view {trimmed}.substr(0, 4))) {
      return {reply_t::kind_e::UNCLEAR, {}, {}};
    }
    auto rest = trimmed.substr(4);
    if (!rest.empty() && !std::isspace((unsigned char) rest.front())) {
      return {reply_t::kind_e::UNCLEAR, {}, {}};
    }
    boost::algorithm::trim(rest);
    if (!rest.empty() && !nvhttp::is_valid_pairing_name(rest)) {
      return {reply_t::kind_e::UNCLEAR, {}, {}};
    }
    return {reply_t::kind_e::PIN, trimmed.substr(0, 4), rest};
  }

  static const char *access_name(const std::uint32_t perm) {
    switch (static_cast<crypto::PERM>(perm)) {
      case crypto::PERM::_all:
        return "Full";
      case crypto::PERM::_play:
        return "Play";
      case crypto::PERM::_default:
        return "View only";
      default:
        return "Custom";
    }
  }

  /** The worker's own state: only its thread touches it. */
  class worker_t {
  public:
    void run() {
      while (!stopping) {
        settings_t now;
        std::string code;
        {
          std::unique_lock lock(mutex);
          if (!link_code.empty() && steady::now() >= link_expires) {
            link_code.clear();
          }
          const bool active = !settings.token.empty() && ((settings.enabled && settings.chat_id) || !link_code.empty());
          if (!active) {
            wake.wait_for(lock, IDLE_WAIT);
            continue;
          }
          now = settings;
          code = link_code;
          if (seen_generation != generation) {
            seen_generation = generation;
            announced.clear();
            offset = 0;
          }
        }

        try {
          if (now.enabled && now.chat_id) {
            sync_pending(now);
          } else {
            announced.clear();
          }
          if (!announced.empty() || !code.empty()) {
            poll(now, code);
            set_error({});
          } else {
            pause(IDLE_WAIT);
          }
        } catch (const api_error_t &e) {
          if (stopping || changed_since()) {
            continue;  // Apollo is closing, or the bot was removed or replaced during the call
          }
          set_error(describe(e));
          pause(ERROR_WAIT);
        } catch (const std::exception &e) {
          set_error("unexpected answer: "s + e.what());
          pause(ERROR_WAIT);
        }
      }
    }

  private:
    bool changed_since() const {
      std::lock_guard lock(mutex);
      return seen_generation != generation;
    }

    static void pause(const steady::duration time) {
      std::unique_lock lock(mutex);
      wake.wait_for(lock, time, []() {
        return stopping.load();
      });
    }

    /** Announce new requests, and say so when one ended without an answer here. */
    void sync_pending(const settings_t &now) {
      const auto pending = nvhttp::get_pending_pairings();

      for (auto it = announced.begin(); it != announced.end();) {
        if (std::ranges::any_of(pending, [&](const auto &p) {
              return p.id == it->id;
            })) {
          ++it;
          continue;
        }
        const auto gone = *it;
        it = announced.erase(it);
        // A retry from the same device gets its own message.
        if (std::ranges::none_of(pending, [&](const auto &p) {
              return p.address == gone.address;
            })) {
          send(now, gone.label + " is no longer waiting to pair: it was handled in Apollo, gave up or ran out of time.");
        }
      }

      for (const auto &p : pending) {
        if (std::ranges::any_of(announced, [&](const auto &a) {
              return a.id == p.id;
            })) {
          continue;
        }
        const auto time = steady::now();
        while (!announcements.empty() && time - announcements.front() > ANNOUNCEMENT_WINDOW) {
          announcements.pop_front();
        }
        if (announcements.size() >= MAX_ANNOUNCEMENTS) {
          if (time >= quiet_until) {
            quiet_until = time + ANNOUNCEMENT_WINDOW;
            BOOST_LOG(warning) << "Telegram: too many pairing requests in a short time; not sending more for now. The last one is from "sv << p.address;
          }
          continue;
        }

        const auto name = printable(p.name);
        const auto label = (name.empty() || name == "Legacy Moonlight Client" ? "A Moonlight device"s : name) + " (" + p.address + ")";
        auto text = label + " wants to pair with " + config::nvhttp.sunshine_name + ".\n\n"
                                                                                    "Reply with the 4-digit PIN on its screen. Add a name if you like: 1234 Living room TV\n"
                                                                                    "Not yours? Reply: no";
        if (const auto url = devices_url(p.address); !url.empty()) {
          text += "\n\nOr open it in Apollo: " + url;
        }
        const auto message_id = send(now, text, true);
        announcements.push_back(time);
        announced.push_back({p.id, label, p.address, message_id});
        BOOST_LOG(info) << "Telegram: sent the pairing request from "sv << p.address;
      }
    }

    void poll(const settings_t &now, const std::string &code) {
      const auto updates = call(now.token, "getUpdates", {{"offset", offset}, {"timeout", POLL_SECONDS}, {"allowed_updates", {"message"}}}, POLL_SECONDS + 10);
      for (const auto &update : updates) {
        offset = std::max(offset, update.value("update_id", std::int64_t {0}) + 1);
        const auto message = update.value("message", json::object());
        const auto chat = message.value("chat", json::object());
        const auto text = message.value("text", "");
        if (chat.value("type", "") != "private" || text.empty()) {
          continue;
        }

        const auto chat_id = chat.value("id", std::int64_t {0});
        if (!code.empty() && chat_id && (text == "/start " + code || text == code)) {
          link(now, chat_id, chat);
          return;  // the settings changed: start over with them
        }
        if (now.enabled && now.chat_id && chat_id == now.chat_id) {
          answer(now, message, text);
        }
      }
    }

    void link(settings_t now, const std::int64_t chat_id, const json &chat) {
      now.chat_id = chat_id;
      now.chat_name = printable(chat.value("first_name", chat.value("username", "Telegram chat")));
      {
        std::lock_guard lock(mutex);
        if (settings.token != now.token) {
          return;  // the bot was changed meanwhile
        }
        settings.chat_id = now.chat_id;
        settings.chat_name = now.chat_name;
        settings.enabled = true;
        link_code.clear();
        announced.clear();  // ask about waiting devices in the new chat
        // Keep `generation`: the offset still counts, so the link message isn't read twice.
        save_locked();
      }
      BOOST_LOG(info) << "Telegram: linked a chat; pairing requests go there now"sv;
      events::note("pair", "Pairing requests now go to " + now.chat_name + " on Telegram");
      send(now, "Linked to " + config::nvhttp.sunshine_name + ". When a device wants to pair, I'll ask you for its PIN here.");
    }

    void answer(const settings_t &now, const json &message, const std::string &text) {
      const auto message_id = message.value("message_id", std::int64_t {0});
      const auto replied_to = message.value("reply_to_message", json::object()).value("message_id", std::int64_t {0});

      auto target = std::ranges::find_if(announced, [&](const auto &a) {
        return a.message_id == replied_to;
      });
      if (target == announced.end()) {
        // Not a reply to a waiting request. Ignore what was written before any of them was sent.
        if (announced.empty() || message_id < std::ranges::min(announced, {}, &announced_t::message_id).message_id) {
          return;
        }
        if (replied_to) {
          send(now, "That request is no longer waiting.");
          return;
        }
        if (announced.size() > 1) {
          send(now, "More than one device is waiting. Reply to the message about the one you mean.");
          return;
        }
        target = announced.begin();
      }

      const auto request = *target;
      const auto reply = parse_reply(text);
      switch (reply.kind) {
        case reply_t::kind_e::UNCLEAR:
          send(now, "I need the 4 digits on the device's screen, like 1234 or 1234 Living room TV. Or reply: no");
          return;

        case reply_t::kind_e::DENY:
          announced.erase(target);
          nvhttp::cancel_pairing(request.id);
          BOOST_LOG(info) << "Telegram: the pairing request from "sv << request.address << " was turned down"sv;
          send(now, "Turned down " + request.label + ".");
          return;

        case reply_t::kind_e::PIN:
          break;
      }

      announced.erase(target);
      std::set<std::string> before;
      for (const auto &client : nvhttp::get_all_clients()) {
        before.insert(client.value("uuid", ""));
      }
      BOOST_LOG(info) << "Telegram: got a PIN for the pairing request from "sv << request.address;
      if (!nvhttp::pin(request.id, reply.pin, reply.name)) {
        send(now, "Pairing didn't work: the PIN didn't match, or " + request.label + " stopped waiting. Start pairing on the device again and I'll ask for the new PIN.");
        return;
      }

      std::string access;
      for (const auto &client : nvhttp::get_all_clients()) {
        if (!before.contains(client.value("uuid", ""))) {
          access = std::format(" Access: {}.", access_name(client.value("perm", 0u)));
        }
      }
      // No new record: a device that was already paired keeps what it had.
      send(now, std::format("Paired {} with {}.{}", reply.name.empty() ? request.label : reply.name, config::nvhttp.sunshine_name, access.empty() ? " It keeps the access it had." : access));
    }

    unsigned seen_generation = 0;
    std::int64_t offset = 0;
    std::vector<announced_t> announced;
    std::deque<steady::time_point> announcements;
    steady::time_point quiet_until;
  };

  class guard_t: public platf::deinit_t {
  public:
    guard_t():
        thread {[]() {
          worker_t {}.run();
        }} {
    }

    ~guard_t() override {
      {
        std::lock_guard lock(mutex);
        stopping = true;
      }
      wake.notify_all();
      thread.join();
    }

  private:
    std::thread thread;
  };

  std::unique_ptr<platf::deinit_t> start() {
    load();
    return std::make_unique<guard_t>();
  }

  json status() {
    std::lock_guard lock(mutex);
    json out {
      {"status", true},
      {"configured", !settings.token.empty()},
      {"bot", settings.bot},
      {"linked", settings.chat_id != 0},
      {"chat", settings.chat_name},
      {"enabled", settings.enabled},
      {"error", settings.token.empty() ? "" : last_error},
      {"link", nullptr},
    };
    if (!link_code.empty() && steady::now() < link_expires) {
      out["link"] = {
        {"url", "https://t.me/" + settings.bot + "?start=" + link_code},
        {"message", "/start " + link_code},
        {"expires_in", std::chrono::duration_cast<std::chrono::seconds>(link_expires - steady::now()).count()},
      };
    }
    return out;
  }

  /** Call with the mutex held. */
  static void begin_link_locked() {
    link_code = util::hex_vec(crypto::rand(12), true);
    link_expires = steady::now() + LINK_TIMEOUT;
  }

  void set_token(std::string token) {
    boost::algorithm::trim(token);
    if (!valid_token(token)) {
      throw std::runtime_error("That doesn't look like a bot token. BotFather's look like 123456789:AAE...");
    }

    std::string bot;
    try {
      bot = call(token, "getMe", json::object()).value("username", "");
      if (!call(token, "getWebhookInfo", json::object()).value("url", "").empty()) {
        throw std::runtime_error("Something else already uses this bot. Make a new one for this PC with BotFather.");
      }
    } catch (const api_error_t &e) {
      if (e.code == 401 || e.code == 404) {
        throw std::runtime_error("Telegram doesn't know this token. Copy it from BotFather again.");
      }
      throw std::runtime_error(e.what());
    }
    if (bot.empty()) {
      throw std::runtime_error("Telegram didn't say which bot this is. Try again.");
    }

    std::lock_guard lock(mutex);
    settings = {std::move(token), bot, 0, {}, false};
    last_error.clear();
    ++generation;
    begin_link_locked();
    if (!save_locked()) {
      throw std::runtime_error("Couldn't save the bot. The log says why.");
    }
    BOOST_LOG(info) << "Telegram: added the bot @"sv << bot;
    wake.notify_all();
  }

  void begin_link() {
    std::lock_guard lock(mutex);
    if (settings.token.empty()) {
      throw std::runtime_error("Add a bot first");
    }
    begin_link_locked();
    wake.notify_all();
  }

  void set_enabled(const bool enabled) {
    std::lock_guard lock(mutex);
    if (!settings.chat_id) {
      throw std::runtime_error("Link a chat first");
    }
    settings.enabled = enabled;
    if (!save_locked()) {
      throw std::runtime_error("Couldn't save the setting. The log says why.");
    }
    wake.notify_all();
  }

  void send_test() {
    settings_t now;
    {
      std::lock_guard lock(mutex);
      now = settings;
    }
    if (now.token.empty() || !now.chat_id) {
      throw std::runtime_error("Link a chat first");
    }
    try {
      send(now, "Test from " + config::nvhttp.sunshine_name + ". Pairing requests will show up here.");
    } catch (const api_error_t &e) {
      throw std::runtime_error(describe(e));
    }
  }

  void forget() {
    std::lock_guard lock(mutex);
    settings = {};
    link_code.clear();
    last_error.clear();
    ++generation;
    std::error_code ec;
    fs::remove(settings_path(), ec);
    if (ec) {
      throw std::runtime_error("Couldn't delete telegram.json: " + ec.message());
    }
    BOOST_LOG(info) << "Telegram: removed the bot"sv;
  }
}  // namespace telegram
