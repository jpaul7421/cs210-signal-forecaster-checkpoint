#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

#include "dyn_array.hpp"
#include "hash_map.hpp"

namespace sf {

/// Directed edge "leader -> follower": the leader's return `lag_days`
/// sessions ago is correlated with the follower's return today.
struct LeadLagEdge {
  std::size_t to = 0;
  double correlation = 0.0;  ///< Lagged return correlation, in [-1, 1] and non-zero.
  int lag_days = 1;          ///< Sessions by which the leader moves first (>= 1).
  double beta = 0.0;         ///< Follower return per unit of leader return.
};

/// Data structure 5: weighted directed graph of cross-ticker lead-lag
/// relationships, stored as adjacency lists.
///
///  * add_node / find            O(1) amortised (hash-indexed by ticker)
///  * bfs_hops                   O(V + E)   unweighted influence tiers
class LeadLagGraph {
 public:
  static constexpr std::size_t npos = static_cast<std::size_t>(-1);

  /// Adds a ticker (idempotent) and returns its node id.
  std::size_t add_node(std::string_view ticker);
  /// Adds or replaces the edge from -> to. Throws std::invalid_argument for
  /// unknown ids, self-loops, |correlation| outside (0, 1] or lag < 1.
  void add_edge(std::size_t from, std::size_t to, double correlation, int lag_days,
                double beta = 0.0);

  [[nodiscard]] std::optional<std::size_t> find(std::string_view ticker) const noexcept;
  [[nodiscard]] const std::string& name(std::size_t node) const;
  [[nodiscard]] const DynArray<LeadLagEdge>& edges_from(std::size_t node) const;
  [[nodiscard]] std::size_t node_count() const noexcept { return nodes_.size(); }
  [[nodiscard]] std::size_t edge_count() const noexcept { return edge_count_; }

  /// Breadth-first search: fewest edges from `source` to every node
  /// (0 for the source itself, -1 if unreachable).
  [[nodiscard]] DynArray<int> bfs_hops(std::size_t source) const;

 private:
  struct Node {
    std::string ticker;
    DynArray<LeadLagEdge> out;  // adjacency list
  };

  void require_node(std::size_t node, const char* where) const;

  DynArray<Node> nodes_;
  ChainedHashMap<std::size_t> index_;  // ticker -> node id
  std::size_t edge_count_ = 0;
};

}  // namespace sf
