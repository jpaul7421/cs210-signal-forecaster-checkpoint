#include "lead_lag_graph.hpp"

#include <cmath>
#include <stdexcept>

#include "sliding_window_deque.hpp"

namespace sf {

std::size_t LeadLagGraph::add_node(std::string_view ticker) {
  if (const std::size_t* existing = index_.find(ticker)) return *existing;
  const std::size_t id = nodes_.size();
  nodes_.push_back(Node{std::string(ticker), {}});
  index_.insert_or_assign(ticker, id);
  return id;
}

void LeadLagGraph::add_edge(std::size_t from, std::size_t to, double correlation, int lag_days,
                            double beta) {
  require_node(from, "LeadLagGraph::add_edge");
  require_node(to, "LeadLagGraph::add_edge");
  if (from == to) throw std::invalid_argument("LeadLagGraph::add_edge: self-loops are not allowed");
  const double magnitude = std::fabs(correlation);
  if (!(magnitude > 0.0 && magnitude <= 1.0)) {
    throw std::invalid_argument("LeadLagGraph::add_edge: |correlation| must be in (0, 1]");
  }
  if (lag_days < 1) throw std::invalid_argument("LeadLagGraph::add_edge: lag must be >= 1 day");

  const LeadLagEdge edge{to, correlation, lag_days, beta};
  for (LeadLagEdge& existing : nodes_[from].out) {
    if (existing.to == to) {
      existing = edge;
      return;
    }
  }
  nodes_[from].out.push_back(edge);
  ++edge_count_;
}

std::optional<std::size_t> LeadLagGraph::find(std::string_view ticker) const noexcept {
  const std::size_t* id = index_.find(ticker);
  return id != nullptr ? std::optional<std::size_t>(*id) : std::nullopt;
}

const std::string& LeadLagGraph::name(std::size_t node) const {
  require_node(node, "LeadLagGraph::name");
  return nodes_[node].ticker;
}

const DynArray<LeadLagEdge>& LeadLagGraph::edges_from(std::size_t node) const {
  require_node(node, "LeadLagGraph::edges_from");
  return nodes_[node].out;
}

DynArray<int> LeadLagGraph::bfs_hops(std::size_t source) const {
  require_node(source, "LeadLagGraph::bfs_hops");
  DynArray<int> hops(nodes_.size(), -1);
  SlidingWindowDeque<std::size_t> queue;  // FIFO frontier
  hops[source] = 0;
  queue.push_back(source);
  while (!queue.empty()) {
    const std::size_t at = queue.pop_front();
    for (const LeadLagEdge& edge : nodes_[at].out) {
      if (hops[edge.to] != -1) continue;
      hops[edge.to] = hops[at] + 1;
      queue.push_back(edge.to);
    }
  }
  return hops;
}

void LeadLagGraph::require_node(std::size_t node, const char* where) const {
  if (node >= nodes_.size()) {
    throw std::invalid_argument(std::string(where) + ": unknown node id");
  }
}

}  // namespace sf
