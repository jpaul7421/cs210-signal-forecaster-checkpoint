#pragma once

#include <cstddef>
#include <stdexcept>
#include <utility>

#include "dyn_array.hpp"

namespace sf {

/// Array-backed binary heap. `Outranks(a, b)` returns true when `a` must come
/// out before `b`, so the same template serves as the max-heap that ranks
/// signals.
///
///  * push / pop       O(log n)
///  * top              O(1)
///  * heapify (ctor)   O(n) bottom-up construction
template <typename T, typename Outranks>
class BinaryHeap {
 public:
  BinaryHeap() = default;

  /// Builds a heap from arbitrary items in O(n) (Floyd's method).
  explicit BinaryHeap(DynArray<T> items) : items_(std::move(items)) {
    for (std::size_t i = items_.size() / 2; i > 0; --i) sift_down(i - 1);
  }

  void push(T value) {
    items_.push_back(std::move(value));
    sift_up(items_.size() - 1);
  }

  [[nodiscard]] const T& top() const {
    if (items_.empty()) throw std::out_of_range("BinaryHeap::top: heap is empty");
    return items_.front();
  }

  T pop() {
    if (items_.empty()) throw std::out_of_range("BinaryHeap::pop: heap is empty");
    if (items_.size() > 1) std::swap(items_.front(), items_.back());
    T value = std::move(items_.back());
    items_.pop_back();
    if (!items_.empty()) sift_down(0);
    return value;
  }

  [[nodiscard]] std::size_t size() const noexcept { return items_.size(); }
  [[nodiscard]] bool empty() const noexcept { return items_.empty(); }
  void clear() noexcept { items_.clear(); }

 private:
  void sift_up(std::size_t child) {
    while (child > 0) {
      const std::size_t parent = (child - 1) / 2;
      if (!outranks_(items_[child], items_[parent])) break;
      std::swap(items_[child], items_[parent]);
      child = parent;
    }
  }

  void sift_down(std::size_t parent) {
    const std::size_t n = items_.size();
    for (;;) {
      std::size_t best = parent;
      const std::size_t left = 2 * parent + 1;
      const std::size_t right = left + 1;
      if (left < n && outranks_(items_[left], items_[best])) best = left;
      if (right < n && outranks_(items_[right], items_[best])) best = right;
      if (best == parent) return;
      std::swap(items_[parent], items_[best]);
      parent = best;
    }
  }

  DynArray<T> items_;
  [[no_unique_address]] Outranks outranks_{};
};

}  // namespace sf
