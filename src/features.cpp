#include "features.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace sf {

namespace {

constexpr double kTradingDaysPerYear = 252.0;

const FeatureConfig& validated(const FeatureConfig& config) {
  if (config.window < 2 || config.atr_window == 0) {
    throw std::invalid_argument("FeatureConfig: window must be >= 2 and atr_window >= 1");
  }
  return config;
}

}  // namespace

FeatureEngine::FeatureEngine(const FeatureConfig& config)
    : config_(validated(config)),
      true_range_(config.atr_window),
      volume_(config.window),
      log_returns_(config.window),
      highs_(config.window),
      lows_(config.window) {}

BarFeatures FeatureEngine::update(const Candle& candle) {
  BarFeatures features;
  const bool has_previous = bars_seen_ > 0;

  double true_range = candle.high - candle.low;
  if (has_previous) {
    true_range = std::max({true_range, std::fabs(candle.high - previous_close_),
                           std::fabs(candle.low - previous_close_)});
  }

  // Everything measured "relative to recent history" uses the windows as they
  // stood before this bar, so a bar is never compared against itself.
  features.ready = bars_seen_ >= std::max(config_.window, config_.atr_window);
  features.atr = true_range_.empty() ? true_range : true_range_.mean();
  const double mean_volume = volume_.mean();
  features.volume_ratio =
      mean_volume > 0.0 ? static_cast<double>(candle.volume) / mean_volume : 1.0;
  features.support = lows_.empty() ? candle.low : lows_.value();
  features.resistance = highs_.empty() ? candle.high : highs_.value();

  // Now absorb the bar.
  if (has_previous && previous_close_ > 0.0 && candle.close > 0.0) {
    log_returns_.push(std::log(candle.close / previous_close_));
  }
  features.realized_vol = log_returns_.stddev() * std::sqrt(kTradingDaysPerYear);

  features.high_span = swing_highs_.push(candle.high);
  if (const auto& barrier = swing_highs_.barrier()) features.next_resistance = barrier->price;
  features.low_span = swing_lows_.push(candle.low);
  if (const auto& barrier = swing_lows_.barrier()) features.next_support = barrier->price;

  true_range_.push(true_range);
  volume_.push(static_cast<double>(candle.volume));
  highs_.push(candle.high);
  lows_.push(candle.low);
  previous_close_ = candle.close;
  ++bars_seen_;
  return features;
}

}  // namespace sf
