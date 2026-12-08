#pragma once

#include <cstddef>
#include <optional>

#include "dyn_array.hpp"

namespace sf {

namespace detail {
struct RegimeNode;
}

/// One historical setup, indexed by the regime it occurred in.
struct RegimeEntry {
  double key = 0.0;             ///< Regime metric: realised volatility or volume ratio.
  std::size_t bar_index = 0;    ///< Bar that produced the setup.
  double forward_return = 0.0;  ///< What the setup returned over the horizon.
};

/// Aggregate outcome of a set of setups (typically one range query).
struct RegimeSummary {
  std::size_t count = 0;
  std::size_t wins = 0;
  double mean_return = 0.0;
  double best = 0.0;
  double worst = 0.0;

  [[nodiscard]] double win_rate() const noexcept {
    return count == 0 ? 0.0 : static_cast<double>(wins) / static_cast<double>(count);
  }
};

/// Data structure 4a: binary search tree over historical setups keyed by a
/// regime metric. It is kept height-balanced with AVL rotations, so the
/// logarithmic bounds hold even though regime values arrive in long
/// autocorrelated (nearly sorted) runs. Every node also stores its subtree
/// size, which makes rank queries logarithmic as well.
///
///  * insert / erase                O(log n)
///  * range_query(lo, hi)           O(log n + k) for k matches
///  * count_less / count_in_range   O(log n)
///  * select(rank)                  O(log n)
///
/// Duplicate keys are allowed.
class RegimeBST {
 public:
  RegimeBST() noexcept = default;
  RegimeBST(const RegimeBST&) = delete;
  RegimeBST& operator=(const RegimeBST&) = delete;
  RegimeBST(RegimeBST&& other) noexcept;
  RegimeBST& operator=(RegimeBST&& other) noexcept;
  ~RegimeBST();

  /// Throws std::invalid_argument for a NaN key (it has no place in the order).
  void insert(const RegimeEntry& entry);
  /// Removes one entry whose key equals `key`. Returns false if none exists.
  bool erase(double key);
  void clear() noexcept;

  [[nodiscard]] std::size_t size() const noexcept;
  [[nodiscard]] bool empty() const noexcept { return root_ == nullptr; }
  /// Number of nodes on the longest root-to-leaf path (0 when empty).
  [[nodiscard]] int height() const noexcept;

  /// Entries with lo <= key <= hi, in ascending key order.
  [[nodiscard]] DynArray<RegimeEntry> range_query(double lo, double hi) const;
  /// Outcome statistics of range_query(lo, hi).
  [[nodiscard]] RegimeSummary summarize(double lo, double hi) const;
  [[nodiscard]] DynArray<RegimeEntry> in_order() const;

  /// Number of entries with key < `key` / key <= `key`.
  [[nodiscard]] std::size_t count_less(double key) const noexcept;
  [[nodiscard]] std::size_t count_less_equal(double key) const noexcept;
  /// Number of entries with lo <= key <= hi, without visiting them.
  [[nodiscard]] std::size_t count_in_range(double lo, double hi) const noexcept;
  /// Mid-rank percentile of `key` among stored keys, in [0, 1].
  [[nodiscard]] double percentile(double key) const noexcept;
  /// The entry with the given 0-based rank in key order, or nullptr.
  [[nodiscard]] const RegimeEntry* select(std::size_t rank) const noexcept;

  [[nodiscard]] std::optional<double> min_key() const noexcept;
  [[nodiscard]] std::optional<double> max_key() const noexcept;

  /// Verifies ordering, AVL balance and cached heights / subtree sizes.
  [[nodiscard]] bool is_valid() const noexcept;

 private:
  detail::RegimeNode* root_ = nullptr;
};

/// Summarises an arbitrary set of entries.
[[nodiscard]] RegimeSummary summarize_entries(const DynArray<RegimeEntry>& entries) noexcept;

}  // namespace sf
