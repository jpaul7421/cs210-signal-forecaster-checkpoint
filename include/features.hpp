#pragma once

#include <cstddef>
#include <optional>

#include "candle.hpp"
#include "config.hpp"
#include "pattern_stack.hpp"
#include "sliding_window_deque.hpp"

namespace sf {

/// Context for one bar, computed only from that bar and earlier ones.
struct BarFeatures {
  bool ready = false;         ///< False until a full look-back window precedes the bar.
  double atr = 0.0;           ///< Mean true range of the preceding bars.
  double volume_ratio = 1.0;  ///< Volume relative to the preceding bars' mean volume.
  double realized_vol = 0.0;  ///< Annualised stdev of recent daily log returns (incl. this bar).
  double support = 0.0;       ///< Lowest low of the preceding window.
  double resistance = 0.0;    ///< Highest high of the preceding window.
  std::size_t high_span = 0;  ///< 1 + preceding bars with a strictly lower high.
  std::size_t low_span = 0;   ///< 1 + preceding bars with a strictly higher low.
  std::optional<double> next_resistance;  ///< Nearest unbroken prior swing high, if any.
  std::optional<double> next_support;     ///< Nearest unbroken prior swing low, if any.
};

/// Streaming feature extractor: feed bars in chronological order, get each
/// bar's context back in amortised O(1).
///
///  * fixed-length deques  -> rolling mean volume, ATR and realised volatility
///  * monotonic deques     -> rolling support / resistance (window min / max)
///  * monotonic stacks     -> swing-high / swing-low spans and next barriers
class FeatureEngine {
 public:
  explicit FeatureEngine(const FeatureConfig& config = {});

  BarFeatures update(const Candle& candle);

  [[nodiscard]] std::size_t bars_seen() const noexcept { return bars_seen_; }

 private:
  FeatureConfig config_;
  RollingStat true_range_;
  RollingStat volume_;
  RollingStat log_returns_;
  RollingMax highs_;
  RollingMin lows_;
  SwingTracker swing_highs_{SwingTracker::Kind::High};
  SwingTracker swing_lows_{SwingTracker::Kind::Low};
  double previous_close_ = 0.0;
  std::size_t bars_seen_ = 0;
};

}  // namespace sf
