/**
 * @file src/telegram.h
 * @brief Pairing requests on Telegram: a message when a device asks to pair, answered with its PIN.
 *
 * Off until someone sets it up on the web UI's Devices page. The bot token and the linked chat are
 * kept in `telegram.json` next to the config file, never in the config itself: the config can be
 * read through the web API, the token can't.
 */
#pragma once

// standard includes
#include <memory>
#include <string>

// lib includes
#include <nlohmann/json.hpp>

// local includes
#include "platform/common.h"

namespace telegram {
  /**
   * @brief Load the settings and start the worker. It stops when the returned guard is destroyed.
   */
  [[nodiscard]] std::unique_ptr<platf::deinit_t> start();

  /**
   * @brief What the web UI shows. Never includes the token.
   */
  nlohmann::json status();

  /**
   * @brief Check a bot token with Telegram, save it and start linking a chat.
   * @throws std::runtime_error with a message for the person setting it up.
   */
  void set_token(std::string token);

  /**
   * @brief Make a new link code: the next chat that sends it to the bot gets the requests.
   * @throws std::runtime_error if there is no bot yet.
   */
  void begin_link();

  void set_enabled(bool enabled);

  /**
   * @brief Send a test message to the linked chat.
   * @throws std::runtime_error if it couldn't be sent.
   */
  void send_test();

  /**
   * @brief Forget the bot, its token and the linked chat.
   */
  void forget();

  /**
   * @brief A reply to a pairing request.
   */
  struct reply_t {
    enum class kind_e {
      PIN,  ///< 4 digits, maybe followed by a name
      DENY,  ///< "no"
      UNCLEAR,
    } kind;

    std::string pin;
    std::string name;
  };

  reply_t parse_reply(std::string_view text);
}  // namespace telegram
