#pragma once

#include <algorithm>
#include <cstdint>
#include <string>

namespace sf {

/// One daily OHLCV bar.
struct Candle {
  std::string date;  ///< ISO-8601 trading date (YYYY-MM-DD); sorts lexicographically.
  double open = 0.0;
  double high = 0.0;
  double low = 0.0;
  double close = 0.0;
  std::int64_t volume = 0;

  [[nodiscard]] double body() const noexcept { return close - open; }
  [[nodiscard]] double range() const noexcept { return high - low; }
  [[nodiscard]] double upper_wick() const noexcept { return high - std::max(open, close); }
  [[nodiscard]] double lower_wick() const noexcept { return std::min(open, close) - low; }
  [[nodiscard]] bool is_bullish() const noexcept { return close > open; }
  [[nodiscard]] bool is_bearish() const noexcept { return close < open; }
};

}  // namespace sf
