#include "ticker_model.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <stdexcept>

#include "sliding_window_deque.hpp"

namespace sf {

Score score_pattern(const PatternStats& pattern, const PatternStats& baseline, double peer_boost,
                    double prior_strength) noexcept {
  Score score;
  const double n = static_cast<double>(pattern.count());
  if (pattern.count() == 0) return score;

  const double shrunk_mean = (pattern.sum() + prior_strength * baseline.mean()) / (n + prior_strength);
  score.forecast = shrunk_mean + peer_boost;

  // A handful of matches can have a deceptively tight spread, so the
  // pattern's own deviation is floored at half the baseline's.
  const double base_sd = baseline.stddev();
  const double own_sd = pattern.count() >= 2 ? pattern.stddev() : base_sd;
  const double sd = std::max(own_sd, 0.5 * base_sd);
  if (sd > 0.0) score.conviction = std::fabs(score.forecast) * std::sqrt(n) / sd;
  return score;
}

Signal make_signal(std::string_view ticker, std::string_view signature,
                   const PatternStats& pattern, const PatternStats& baseline, double peer_boost,
                   double prior_strength) {
  const Score score = score_pattern(pattern, baseline, peer_boost, prior_strength);
  Signal signal;
  signal.ticker = std::string(ticker);
  signal.signature = std::string(signature);
  signal.candles = pattern.candles();
  signal.matches = pattern.count();
  signal.win_rate = pattern.win_rate();
  signal.expected_return = pattern.mean();
  signal.peer_boost = peer_boost;
  signal.forecast = score.forecast;
  signal.conviction = score.conviction;
  return signal;
}

TickerModel::TickerModel(const TickerSeries& series, int horizon, const EngineConfig& config)
    : series_(&series), horizon_(horizon), config_(config) {
  if (horizon < 1 || horizon > kMaxHorizon) {
    throw std::invalid_argument(std::format("horizon must be between 1 and {}", kMaxHorizon));
  }
  train();
}

void TickerModel::train() {
  const CandleList& bars = series_->bars;
  const std::size_t horizon = static_cast<std::size_t>(horizon_);

  FeatureEngine engine(config_.features);
  const PatternEncoder encoder(config_.encoder);
  SlidingWindowDeque<PendingSetup> pending(horizon);

  std::size_t index = 0;
  for (CandleList::ConstIterator bar = bars.begin(); bar != bars.end(); ++bar, ++index) {
    const BarFeatures features = engine.update(*bar);

    // (1) The setup made `horizon` bars ago matures on this bar.
    if (pending.full()) settle(pending.pop_front());

    // (2) Encode this bar; warm-up bars have no context yet.
    if (!features.ready) continue;
    PendingSetup setup;
    setup.bar = bar;
    setup.index = index;
    setup.features = features;
    setup.signatures = encoder.encode(bars, bar, features);

    // (3) Queue it until its outcome is known.
    pending.push_back(std::move(setup));
  }

  if (pending.empty()) {
    throw std::runtime_error(std::format(
        "{}: {} bars is not enough history (need more than {} for the feature windows)",
        series_->ticker, bars.size(), std::max(config_.features.window, config_.features.atr_window)));
  }
  const PendingSetup& live = pending.back();
  latest_.index = live.index;
  latest_.candle = *live.bar;
  latest_.features = live.features;
  latest_.signatures = live.signatures;
}

void TickerModel::settle(const PendingSetup& setup) {
  const std::optional<double> outcome =
      series_->bars.forward_return(setup.bar, static_cast<std::size_t>(horizon_));
  if (!outcome) return;  // cannot happen for a setup that waited `horizon` bars
  const double realized = *outcome;

  for (const Signature& signature : setup.signatures) {
    patterns_.record(signature.text, signature.candles,
                     Occurrence{setup.index, setup.bar->date, realized});
  }
  baseline_.add(Occurrence{setup.index, setup.bar->date, realized});
  volatility_index_.insert(RegimeEntry{setup.features.realized_vol, setup.index, realized});
  volume_index_.insert(RegimeEntry{setup.features.volume_ratio, setup.index, realized});
}

}  // namespace sf
