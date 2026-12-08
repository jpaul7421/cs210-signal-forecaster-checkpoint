#pragma once

#include <cstddef>
#include <string>
#include <string_view>

#include "config.hpp"
#include "dyn_array.hpp"
#include "features.hpp"
#include "pattern_encoder.hpp"
#include "pattern_hash_map.hpp"
#include "regime_bst.hpp"
#include "signal_max_heap.hpp"
#include "universe.hpp"

namespace sf {

/// Everything known about one bar at its close.
struct BarSnapshot {
  std::size_t index = 0;
  Candle candle;
  BarFeatures features;
  DynArray<Signature> signatures;
};

/// The numeric core of a signal: the pattern's mean is shrunk toward the
/// ticker's baseline with `prior_strength` pseudo-observations, the peer
/// boost is added, and conviction is |forecast| measured in standard errors.
struct Score {
  double forecast = 0.0;
  double conviction = 0.0;
};

[[nodiscard]] Score score_pattern(const PatternStats& pattern, const PatternStats& baseline,
                                  double peer_boost, double prior_strength) noexcept;

[[nodiscard]] Signal make_signal(std::string_view ticker, std::string_view signature,
                                 const PatternStats& pattern, const PatternStats& baseline,
                                 double peer_boost, double prior_strength);

/// Per-ticker pattern model for one forecast horizon, trained in a single
/// chronological pass with no look-ahead:
///
///   for each bar t (walking the CandleList):
///     1. the setup from bar t - h matures - its outcome close[t]/close[t-h]-1
///        is now known - and is recorded in the PatternHashMap (per
///        signature) and both RegimeBSTs (by volatility and by volume);
///     2. bar t is encoded into signatures;
///     3. the new setup joins a length-h deque of pending setups.
///
/// The last bar's setup never matures; it is the "live" one being forecast.
class TickerModel {
 public:
  /// Throws std::runtime_error if the series is too short to train on.
  TickerModel(const TickerSeries& series, int horizon, const EngineConfig& config);

  [[nodiscard]] const std::string& ticker() const noexcept { return series_->ticker; }
  [[nodiscard]] const CandleList& bars() const noexcept { return series_->bars; }
  [[nodiscard]] int horizon() const noexcept { return horizon_; }

  [[nodiscard]] const PatternHashMap& patterns() const noexcept { return patterns_; }
  [[nodiscard]] const PatternStats& baseline() const noexcept { return baseline_; }
  [[nodiscard]] const RegimeBST& volatility_index() const noexcept { return volatility_index_; }
  [[nodiscard]] const RegimeBST& volume_index() const noexcept { return volume_index_; }
  [[nodiscard]] const BarSnapshot& latest() const noexcept { return latest_; }

 private:
  struct PendingSetup {
    CandleList::ConstIterator bar;
    std::size_t index = 0;
    BarFeatures features;
    DynArray<Signature> signatures;
  };

  void train();
  void settle(const PendingSetup& setup);

  const TickerSeries* series_;
  int horizon_;
  EngineConfig config_;

  PatternHashMap patterns_;
  PatternStats baseline_;
  RegimeBST volatility_index_;
  RegimeBST volume_index_;
  BarSnapshot latest_;
};

}  // namespace sf
