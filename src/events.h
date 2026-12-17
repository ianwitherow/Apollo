/**
 * @file src/events.h
 * @brief A short in-memory list of things worth showing on the web UI's Overview:
 *        pairings, launches, connects, refusals. Lost on restart, on purpose.
 */
#pragma once

// standard includes
#include <chrono>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>

// lib includes
#include <nlohmann/json.hpp>

namespace events {
  struct event_t {
    std::int64_t at;  ///< seconds since the Unix epoch
    std::string kind;  ///< pair, start, stop, connect, disconnect, refused, restart
    std::string text;
  };

  inline std::mutex &list_mutex() {
    static std::mutex m;
    return m;
  }

  inline std::deque<event_t> &list() {
    static std::deque<event_t> l;
    return l;
  }

  inline void note(std::string kind, std::string text) {
    auto now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    std::lock_guard lock(list_mutex());
    auto &l = list();
    // The same refusal can repeat every few seconds while Moonlight retries; keep one.
    if (!l.empty() && l.front().kind == kind && l.front().text == text && now - l.front().at < 60) {
      l.front().at = now;
      return;
    }
    l.push_front({now, std::move(kind), std::move(text)});
    if (l.size() > 50) {
      l.pop_back();
    }
  }

  /** Newest first. */
  inline nlohmann::json recent() {
    std::lock_guard lock(list_mutex());
    nlohmann::json out = nlohmann::json::array();
    for (const auto &e : list()) {
      out.push_back({{"at", e.at}, {"kind", e.kind}, {"text", e.text}});
    }
    return out;
  }
}  // namespace events
