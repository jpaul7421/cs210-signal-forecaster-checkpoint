#include "peer_model.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace sf {

namespace {

struct LaggedFit {
  double correlation = 0.0;
  double beta = 0.0;
  std::size_t samples = 0;
  bool valid = false;
};

/// Correlation and regression slope of follower[t] on leader[t - lag], over
/// panel rows t in [lag + 1, fit_rows). Row 0 carries no return, so the
/// leader index starts at 1.
LaggedFit fit_lagged(const ReturnPanel& panel, std::size_t leader, std::size_t follower,
                     std::size_t lag, std::size_t fit_rows, std::size_t min_samples) {
  LaggedFit fit;
  if (fit_rows <= lag + 1) return fit;
  const std::size_t samples = fit_rows - lag - 1;
  if (samples < min_samples) return fit;

  double sum_x = 0.0, sum_y = 0.0, sum_xx = 0.0, sum_yy = 0.0, sum_xy = 0.0;
  for (std::size_t t = lag + 1; t < fit_rows; ++t) {
    const double x = panel.ret(leader, t - lag);
    const double y = panel.ret(follower, t);
    sum_x += x;
    sum_y += y;
    sum_xx += x * x;
    sum_yy += y * y;
    sum_xy += x * y;
  }
  const double n = static_cast<double>(samples);
  const double var_x = sum_xx - sum_x * sum_x / n;
  const double var_y = sum_yy - sum_y * sum_y / n;
  const double cov = sum_xy - sum_x * sum_y / n;
  if (var_x <= 0.0 || var_y <= 0.0) return fit;

  fit.correlation = std::clamp(cov / std::sqrt(var_x * var_y), -1.0, 1.0);
  fit.beta = cov / var_x;
  fit.samples = samples;
  fit.valid = true;
  return fit;
}

}  // namespace

PeerModel::PeerModel(const Universe& universe, const ReturnPanel& panel, std::size_t fit_rows,
                     const PeerConfig& config)
    : panel_(&panel), fit_rows_(std::min(fit_rows, panel.rows())) {
  if (config.max_lag < 1) throw std::invalid_argument("PeerConfig: max_lag must be >= 1");
  const std::size_t n = universe.size();
  for (std::size_t i = 0; i < n; ++i) graph_.add_node(universe.at(i).ticker);

  for (std::size_t leader = 0; leader < n; ++leader) {
    for (std::size_t follower = 0; follower < n; ++follower) {
      if (leader == follower) continue;
      LaggedFit best;
      int best_lag = 0;
      for (int lag = 1; lag <= config.max_lag; ++lag) {
        const LaggedFit fit = fit_lagged(panel, leader, follower, static_cast<std::size_t>(lag),
                                         fit_rows_, config.min_samples);
        if (fit.valid && std::fabs(fit.correlation) > std::fabs(best.correlation)) {
          best = fit;
          best_lag = lag;
        }
      }
      if (!best.valid) continue;
      // Under "no relationship" a sample correlation has standard error of
      // about 1/sqrt(n), so the bar rises when there is less data.
      const double noise = config.significance_z / std::sqrt(static_cast<double>(best.samples));
      if (std::fabs(best.correlation) >= std::max(config.min_abs_corr, noise)) {
        graph_.add_edge(leader, follower, best.correlation, best_lag, best.beta);
      }
    }
  }

  // Pre-compute, for every target, which leaders have a direct edge into it.
  for (std::size_t i = 0; i < n; ++i) influences_.emplace_back();
  for (std::size_t leader = 0; leader < n; ++leader) {
    for (const LeadLagEdge& edge : graph_.edges_from(leader)) {
      DynArray<std::size_t> path;
      path.push_back(leader);
      path.push_back(edge.to);
      influences_[edge.to].push_back(
          Influence{leader, std::move(path), edge.correlation, edge.lag_days, edge.beta});
    }
  }
}

PeerBoost PeerModel::boost(std::size_t target, std::size_t row, int horizon) const {
  PeerBoost out;
  if (target >= influences_.size() || row >= panel_->rows() || horizon < 1) return out;

  double total_weight = 0.0;
  for (const Influence& influence : influences_[target]) {
    // With a lead of L sessions, the leader's return on row j shows up in the
    // target on row j + L. The target rows we are forecasting are
    // row + 1 .. row + horizon, so the leader rows that matter and are
    // already known are row + 1 - L .. min(row, row + horizon - L).
    // Row 0 has no return, so the window is clamped to start at row 1.
    const auto now = static_cast<std::ptrdiff_t>(row);
    const std::ptrdiff_t lag = influence.lag_days;
    const std::ptrdiff_t first = std::max<std::ptrdiff_t>(1, now + 1 - lag);
    const std::ptrdiff_t last = std::min<std::ptrdiff_t>(now, now + horizon - lag);

    double growth = 1.0;
    for (std::ptrdiff_t j = first; j <= last; ++j) {
      growth *= 1.0 + panel_->ret(influence.leader, static_cast<std::size_t>(j));
    }

    PeerContribution part;
    part.leader = influence.leader;
    part.path = influence.path;
    part.strength = influence.strength;
    part.lag_days = influence.lag_days;
    part.beta = influence.beta;
    part.leader_move = growth - 1.0;
    part.contribution = influence.beta * part.leader_move;  // weighted below
    total_weight += std::fabs(influence.strength);
    out.parts.push_back(std::move(part));
  }

  if (total_weight <= 0.0) return out;
  for (PeerContribution& part : out.parts) {
    part.contribution *= std::fabs(part.strength) / total_weight;
    out.total += part.contribution;
  }
  return out;
}

}  // namespace sf
