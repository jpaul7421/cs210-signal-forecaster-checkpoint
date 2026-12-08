#pragma once

#include <cstddef>
#include <memory>
#include <string>

#include "config.hpp"
#include "dyn_array.hpp"
#include "peer_model.hpp"
#include "regime_bst.hpp"
#include "signal_max_heap.hpp"
#include "ticker_model.hpp"
#include "universe.hpp"

namespace sf {

/// Everything the forecast table needs for one ticker.
struct ForecastReport {
  ForecastParams params;
  std::string first_date;
  std::string as_of;        ///< Date of the bar being forecast from.
  double last_close = 0.0;
  std::size_t bars = 0;

  BarFeatures features;             ///< Context of the latest bar.
  double volatility_percentile = 0.0;  ///< Where today's realised vol sits in history, [0, 1].
  double volume_percentile = 0.0;
  double band_low = 0.0;            ///< "Similar volatility" range used below.
  double band_high = 0.0;
  RegimeSummary similar_volatility; ///< Outcomes of past setups in that range.

  std::size_t baseline_count = 0;   ///< All matured setups for this ticker.
  double baseline_win_rate = 0.0;
  double baseline_mean = 0.0;

  PeerBoost peer_boost;
  DynArray<Signal> signals;         ///< Top-k active signals, highest conviction first.
  std::size_t active_signatures = 0;  ///< Signatures present on the latest bar.
  std::size_t thin_signatures = 0;    ///< ...of which too few matches to rank.

};

/// Facade over the whole engine: owns the loaded universe, the date-aligned
/// return panel, the lead-lag peer model and a cache of trained per-ticker
/// pattern models.
class Forecaster {
 public:
  /// Throws std::invalid_argument if the universe is empty.
  explicit Forecaster(Universe universe, const EngineConfig& config = {});
  Forecaster(const Forecaster&) = delete;
  Forecaster& operator=(const Forecaster&) = delete;

  [[nodiscard]] const Universe& universe() const noexcept { return universe_; }
  [[nodiscard]] const ReturnPanel& panel() const noexcept { return panel_; }
  [[nodiscard]] const EngineConfig& config() const noexcept { return config_; }
  /// Lead-lag model fitted on all history.
  [[nodiscard]] const PeerModel& peers() const noexcept { return live_peers_; }

  /// NVDA when loaded, otherwise the first ticker alphabetically.
  [[nodiscard]] std::string default_ticker() const;
  /// Throws std::invalid_argument describing the first invalid parameter.
  void validate(const ForecastParams& params) const;

  /// Trained model for params.ticker at params.horizon (cached).
  const TickerModel& model(const ForecastParams& params);
  /// Peer boost for a ticker as of its latest bar.
  [[nodiscard]] PeerBoost live_boost(const TickerModel& model) const;

  ForecastReport forecast(const ForecastParams& params);
  /// Top-k active signals across every ticker in the universe.
  DynArray<Signal> scan_universe(const ForecastParams& params);

 private:
  std::size_t require_ticker(const std::string& ticker) const;
  const TickerModel& model_for(std::size_t ticker_index, const ForecastParams& params);
  /// Pushes every sufficiently-backed active signature of `model` onto `heap`.
  void collect_active(const TickerModel& model, double peer_boost, const ForecastParams& params,
                      SignalMaxHeap& heap, std::size_t* active, std::size_t* thin) const;

  Universe universe_;
  EngineConfig config_;
  ReturnPanel panel_;
  PeerModel live_peers_;

  DynArray<std::unique_ptr<TickerModel>> models_;  // [ticker]; null until first used
  int cached_horizon_ = 0;
};

}  // namespace sf
