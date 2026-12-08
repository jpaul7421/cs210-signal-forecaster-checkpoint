#include "pattern_hash_map.hpp"

#include <algorithm>
#include <cmath>

namespace sf {

void PatternStats::add(Occurrence occurrence) {
  const double r = occurrence.forward_return;
  if (occurrences_.empty()) {
    best_ = worst_ = r;
  } else {
    best_ = std::max(best_, r);
    worst_ = std::min(worst_, r);
  }
  if (r > 0.0) ++wins_;
  sum_ += r;
  sum_squares_ += r * r;
  occurrences_.push_back(std::move(occurrence));
}

double PatternStats::win_rate() const noexcept {
  return occurrences_.empty() ? 0.0
                              : static_cast<double>(wins_) / static_cast<double>(count());
}

double PatternStats::mean() const noexcept {
  return occurrences_.empty() ? 0.0 : sum_ / static_cast<double>(count());
}

double PatternStats::stddev() const noexcept {
  const std::size_t n = count();
  if (n < 2) return 0.0;
  const double mu = mean();
  // Guard against a tiny negative value from floating-point cancellation.
  const double variance =
      std::max(0.0, (sum_squares_ - static_cast<double>(n) * mu * mu) / static_cast<double>(n - 1));
  return std::sqrt(variance);
}

void PatternHashMap::record(std::string_view signature, int candles, Occurrence occurrence) {
  PatternStats& stats = table_[signature];
  stats.set_candles(candles);
  stats.add(std::move(occurrence));
}

}  // namespace sf
