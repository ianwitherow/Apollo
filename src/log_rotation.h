/**
 * @file src/log_rotation.h
 * @brief Keeps the last few log files. No other dependencies, so the Windows service can use it too.
 */
#pragma once

// standard includes
#include <cstddef>
#include <filesystem>
#include <string>
#include <system_error>

namespace logging {
  /**
   * @brief How many previous log files are kept.
   */
  inline constexpr std::size_t retained_log_file_count {5};

  /**
   * @brief Make room for a new log: the current one becomes `.1`, `.1` becomes `.2` and so on, and
   * the oldest is removed.
   * @param log_file Path to the current log file.
   * @return An error code when rotation fails, or a clear error code on success.
   */
  inline std::error_code rotate_log_file(const std::filesystem::path &log_file) {
    const auto rotated = [&log_file](std::size_t generation) {
      auto path = log_file;
      path += "." + std::to_string(generation);
      return path;
    };

    std::error_code ec;
    // Nothing to keep: leave the older ones where they are.
    if (!std::filesystem::exists(log_file, ec)) {
      return ec;
    }

    std::filesystem::remove(rotated(retained_log_file_count), ec);
    if (ec) {
      return ec;
    }
    for (auto generation = retained_log_file_count; generation > 1; --generation) {
      if (std::filesystem::exists(rotated(generation - 1), ec)) {
        std::filesystem::rename(rotated(generation - 1), rotated(generation), ec);
        if (ec) {
          return ec;
        }
      }
    }
    std::filesystem::rename(log_file, rotated(1), ec);
    return ec;
  }
}  // namespace logging
