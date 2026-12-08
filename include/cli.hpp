#pragma once

#include <cstddef>
#include <optional>
#include <string>

namespace sf {

/// Parsed command line. Optional fields were not given and take their
/// defaults from ForecastParams / the loaded universe.
struct CliOptions {
  std::optional<std::string> ticker;
  std::optional<int> horizon;
  std::optional<std::size_t> top_k;
  std::optional<std::size_t> min_matches;
  std::string data_dir = "data";
  std::size_t lookback = 0;  ///< Keep only the most recent N bars per ticker (0 = all).
  bool scan_all = false;     ///< Rank the whole universe instead of one ticker.
  bool show_help = false;
  bool show_version = false;
};

inline constexpr const char* kVersion = "0.5.0-checkpoint";

/// Parses argv. Both `--flag value` and `--flag=value` are accepted.
/// Throws std::invalid_argument with a user-facing message on bad input.
CliOptions parse_cli(int argc, const char* const argv[]);

[[nodiscard]] std::string usage_text();

}  // namespace sf
