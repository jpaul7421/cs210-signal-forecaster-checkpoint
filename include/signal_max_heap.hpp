#pragma once

#include <cstddef>
#include <string>

#include "binary_heap.hpp"
#include "dyn_array.hpp"

namespace sf {

/// One candidate forecast: a signature that is active on a ticker's latest
/// bar, its historical record, and the resulting call.
struct Signal {
  std::string ticker;
  std::string signature;
  int candles = 1;               ///< k: candles in the signature.
  std::size_t matches = 0;       ///< Historical occurrences with a known outcome.
  double win_rate = 0.0;         ///< Fraction of matches followed by a gain.
  double expected_return = 0.0;  ///< Mean forward return of the matches.
  double peer_boost = 0.0;       ///< Lead-lag adjustment from the peer graph.
  double forecast = 0.0;         ///< Shrunk expected return + peer boost.
  double conviction = 0.0;       ///< |forecast| in standard errors (t-statistic).

  /// +1 long, -1 short, 0 flat.
  [[nodiscard]] int direction() const noexcept {
    return forecast > 0.0 ? 1 : (forecast < 0.0 ? -1 : 0);
  }
};

/// Strict ordering by conviction, with deterministic tie-breaks (more
/// matches first, then ticker and signature alphabetically).
struct HigherConviction {
  [[nodiscard]] bool operator()(const Signal& a, const Signal& b) const noexcept;
};

/// Data structure 4b: max-heap that ranks signals by conviction, so the
/// top-k of n candidates costs O(n + k log n) instead of a full sort.
class SignalMaxHeap {
 public:
  SignalMaxHeap() = default;
  /// Heapifies `signals` in O(n).
  explicit SignalMaxHeap(DynArray<Signal> signals) : heap_(std::move(signals)) {}

  void push(Signal signal) { heap_.push(std::move(signal)); }
  /// Highest-conviction signal. Throws std::out_of_range when empty.
  [[nodiscard]] const Signal& top() const { return heap_.top(); }
  Signal pop() { return heap_.pop(); }

  /// Removes and returns up to `k` signals, highest conviction first.
  DynArray<Signal> take_top(std::size_t k);

  [[nodiscard]] std::size_t size() const noexcept { return heap_.size(); }
  [[nodiscard]] bool empty() const noexcept { return heap_.empty(); }

 private:
  BinaryHeap<Signal, HigherConviction> heap_;
};

}  // namespace sf
