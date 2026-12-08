#pragma once

#include <cstddef>
#include <optional>
#include <stdexcept>
#include <utility>

#include "dyn_array.hpp"

namespace sf {

/// Data structure 2b: LIFO stack on the project's dynamic array.
/// push / pop / top are O(1) (push amortised).
///
/// SwingTracker (below) keeps it monotonic to detect swing breakouts.
template <typename T>
class PatternStack {
 public:
  void push(T value) { items_.push_back(std::move(value)); }

  T pop() {
    if (items_.empty()) throw std::out_of_range("PatternStack::pop: stack is empty");
    T value = std::move(items_.back());
    items_.pop_back();
    return value;
  }

  T& top() {
    if (items_.empty()) throw std::out_of_range("PatternStack::top: stack is empty");
    return items_.back();
  }
  const T& top() const {
    if (items_.empty()) throw std::out_of_range("PatternStack::top: stack is empty");
    return items_.back();
  }

  [[nodiscard]] bool empty() const noexcept { return items_.empty(); }
  [[nodiscard]] std::size_t size() const noexcept { return items_.size(); }
  void clear() noexcept { items_.clear(); }

 private:
  DynArray<T> items_;
};

/// Streaming swing-high / swing-low breakout detector on a monotonic stack.
///
/// The stack holds the still-unbroken prior swing levels, nearest on top.
/// Each new bar pops every level it breaks, so every bar is pushed and popped
/// at most once: O(n) for the whole series, amortised O(1) per bar.
///
/// For Kind::High, push(high) returns the bar's "high span": 1 + the number
/// of immediately preceding bars with a strictly lower high. A span greater
/// than N therefore means "new N-bar high" (a breakout above every swing high
/// of the last N bars). Kind::Low mirrors this for lows / breakdowns.
class SwingTracker {
 public:
  enum class Kind { High, Low };

  struct Level {
    std::size_t index;  ///< Bar index (0-based, in push order) that set the level.
    double price;
  };

  explicit SwingTracker(Kind kind) noexcept : kind_(kind) {}

  std::size_t push(double price) {
    while (!levels_.empty() && breaks(price, levels_.top().price)) levels_.pop();
    barrier_ = levels_.empty() ? std::nullopt : std::optional<Level>(levels_.top());
    const std::size_t span = barrier_ ? pushed_ - barrier_->index : pushed_ + 1;
    levels_.push(Level{pushed_, price});
    ++pushed_;
    return span;
  }

  /// Nearest earlier level the most recent bar failed to break: the next
  /// resistance (High) or support (Low). Empty at an all-time extreme.
  [[nodiscard]] const std::optional<Level>& barrier() const noexcept { return barrier_; }

  /// Number of unbroken levels currently on the stack (including the latest bar).
  [[nodiscard]] std::size_t open_levels() const noexcept { return levels_.size(); }
  [[nodiscard]] std::size_t bars() const noexcept { return pushed_; }

 private:
  [[nodiscard]] bool breaks(double price, double level) const noexcept {
    return kind_ == Kind::High ? price > level : price < level;
  }

  Kind kind_;
  PatternStack<Level> levels_;
  std::optional<Level> barrier_;
  std::size_t pushed_ = 0;
};

}  // namespace sf
