#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

#include "dyn_array.hpp"
#include "hash_map.hpp"

namespace sf {

/// One historical match of a signature and what happened afterwards.
struct Occurrence {
  std::size_t bar_index = 0;    ///< Index of the bar that completed the pattern.
  std::string date;             ///< That bar's trading date.
  double forward_return = 0.0;  ///< Close-to-close return over the forecast horizon.
};

/// Empirical outcome statistics for one signature (or for the baseline of
/// "every setup"), updated incrementally in O(1) per occurrence.
class PatternStats {
 public:
  void add(Occurrence occurrence);

  /// Number of candles in the signature this entry describes (0 = baseline).
  [[nodiscard]] int candles() const noexcept { return candles_; }
  void set_candles(int k) noexcept { candles_ = k; }

  [[nodiscard]] std::size_t count() const noexcept { return occurrences_.size(); }
  [[nodiscard]] std::size_t wins() const noexcept { return wins_; }
  [[nodiscard]] double sum() const noexcept { return sum_; }
  /// Fraction of occurrences followed by a positive return (0 if none).
  [[nodiscard]] double win_rate() const noexcept;
  /// Mean forward return, i.e. the empirical expected return (0 if none).
  [[nodiscard]] double mean() const noexcept;
  /// Sample standard deviation of forward returns (0 with fewer than two).
  [[nodiscard]] double stddev() const noexcept;
  [[nodiscard]] double best() const noexcept { return best_; }
  [[nodiscard]] double worst() const noexcept { return worst_; }
  /// Every match, oldest first.
  [[nodiscard]] const DynArray<Occurrence>& occurrences() const noexcept { return occurrences_; }

 private:
  DynArray<Occurrence> occurrences_;
  std::size_t wins_ = 0;
  double sum_ = 0.0;
  double sum_squares_ = 0.0;
  double best_ = 0.0;
  double worst_ = 0.0;
  int candles_ = 0;
};

/// Data structure 3: maps a discretised k-candle signature such as
/// "BULL_ENGULF_VOL_SPIKE" to its historical matches and outcome statistics.
/// Lookup and update are O(1) amortised via ChainedHashMap.
class PatternHashMap {
 public:
  /// Appends one matured occurrence to `signature`'s statistics, creating the
  /// entry on first sight.
  void record(std::string_view signature, int candles, Occurrence occurrence);

  /// Statistics for `signature`, or nullptr if it has never matured.
  [[nodiscard]] const PatternStats* find(std::string_view signature) const noexcept {
    return table_.find(signature);
  }

  [[nodiscard]] std::size_t size() const noexcept { return table_.size(); }
  [[nodiscard]] bool empty() const noexcept { return table_.empty(); }
  [[nodiscard]] std::size_t bucket_count() const noexcept { return table_.bucket_count(); }
  [[nodiscard]] double load_factor() const noexcept { return table_.load_factor(); }
  [[nodiscard]] std::size_t max_chain_length() const noexcept { return table_.max_chain_length(); }

  /// Calls fn(signature, stats) for every stored signature.
  template <typename Fn>
  void for_each(Fn&& fn) const {
    table_.for_each(std::forward<Fn>(fn));
  }

 private:
  ChainedHashMap<PatternStats> table_;
};

}  // namespace sf
