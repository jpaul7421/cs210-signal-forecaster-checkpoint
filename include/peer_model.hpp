#pragma once

#include <cstddef>

#include "config.hpp"
#include "dyn_array.hpp"
#include "lead_lag_graph.hpp"
#include "universe.hpp"

namespace sf {

/// One leader's share of a ticker's peer boost.
struct PeerContribution {
  std::size_t leader = 0;
  DynArray<std::size_t> path;  ///< Node ids: the leader, then the target.
  double strength = 0.0;       ///< The edge's lagged correlation.
  int lag_days = 0;            ///< Lead of the leader over the target.
  double beta = 0.0;           ///< Target return per unit of leader return.
  double leader_move = 0.0;    ///< Leader's recent return that has yet to reach the target.
  double contribution = 0.0;   ///< Weighted share of the boost (these sum to the total).
};

struct PeerBoost {
  double total = 0.0;
  DynArray<PeerContribution> parts;
};

/// Estimates the lead-lag graph from the return panel and turns it into a
/// momentum adjustment for each ticker.
///
/// Fitting: for every ordered pair (u, v) the lag in 1..max_lag with the
/// largest |corr(r_u[t - lag], r_v[t])| becomes the edge u -> v, provided it
/// clears both `min_abs_corr` and `significance_z` standard errors. Only rows
/// before `fit_rows` are used.
///
/// Boost: every leader with a direct edge into the target contributes. The
/// part of the leader's recent move that has not yet had time to arrive is
/// scaled by the edge beta, and the leaders' predictions are averaged with
/// weights |correlation|.
class PeerModel {
 public:
  PeerModel(const Universe& universe, const ReturnPanel& panel, std::size_t fit_rows,
            const PeerConfig& config);

  [[nodiscard]] const LeadLagGraph& graph() const noexcept { return graph_; }
  [[nodiscard]] std::size_t fit_rows() const noexcept { return fit_rows_; }

  /// Expected extra return of `target` over the next `horizon` sessions,
  /// given every leader's returns up to and including panel row `row`.
  [[nodiscard]] PeerBoost boost(std::size_t target, std::size_t row, int horizon) const;

 private:
  struct Influence {
    std::size_t leader;
    DynArray<std::size_t> path;
    double strength;
    int lag_days;
    double beta;
  };

  const ReturnPanel* panel_;
  LeadLagGraph graph_;
  DynArray<DynArray<Influence>> influences_;  // [target] -> leaders that reach it
  std::size_t fit_rows_;
};

}  // namespace sf
