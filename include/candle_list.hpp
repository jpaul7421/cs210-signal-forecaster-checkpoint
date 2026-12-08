#pragma once

#include <cstddef>
#include <iterator>
#include <optional>

#include "candle.hpp"

namespace sf {

/// Data structure 1: doubly linked list holding the chronological bar stream.
///
///  * push_back            O(1)  append the newest bar
///  * pop_front / eviction O(1)  drop the oldest bar (sliding training window)
///  * erase(iterator)      O(1)  unlink any bar
///  * forward_return       O(h)  look h bars ahead to label a setup's outcome
///
/// Node addresses are stable, so iterators stay valid until their own bar is
/// removed. A non-zero `max_size` turns the list into a sliding window: every
/// append beyond the limit evicts the oldest bar.
class CandleList {
  struct Node {
    Candle candle;
    Node* prev = nullptr;
    Node* next = nullptr;
  };

 public:
  class ConstIterator {
   public:
    using iterator_category = std::bidirectional_iterator_tag;
    using value_type = Candle;
    using difference_type = std::ptrdiff_t;
    using pointer = const Candle*;
    using reference = const Candle&;

    ConstIterator() noexcept = default;

    reference operator*() const noexcept { return node_->candle; }
    pointer operator->() const noexcept { return &node_->candle; }

    ConstIterator& operator++() noexcept {
      node_ = node_->next;
      return *this;
    }
    ConstIterator operator++(int) noexcept {
      ConstIterator copy = *this;
      ++*this;
      return copy;
    }
    /// Decrementing end() yields the newest bar.
    ConstIterator& operator--() noexcept {
      node_ = node_ != nullptr ? node_->prev : owner_->tail_;
      return *this;
    }
    ConstIterator operator--(int) noexcept {
      ConstIterator copy = *this;
      --*this;
      return copy;
    }

    friend bool operator==(const ConstIterator& a, const ConstIterator& b) noexcept {
      return a.node_ == b.node_;
    }

   private:
    friend class CandleList;
    ConstIterator(const CandleList* owner, const Node* node) noexcept
        : owner_(owner), node_(node) {}

    const CandleList* owner_ = nullptr;
    const Node* node_ = nullptr;
  };

  CandleList() noexcept = default;
  /// `max_size` == 0 means unbounded.
  explicit CandleList(std::size_t max_size) noexcept : max_size_(max_size) {}
  CandleList(const CandleList& other);
  CandleList(CandleList&& other) noexcept;
  CandleList& operator=(CandleList other) noexcept;
  ~CandleList();

  void swap(CandleList& other) noexcept;

  /// Appends the newest bar. Returns true if the sliding window evicted the
  /// oldest bar to make room.
  bool push_back(Candle candle);
  /// Removes the oldest / newest bar. Throws std::out_of_range when empty.
  void pop_front();
  void pop_back();
  /// Unlinks the bar at `position` and returns the iterator following it.
  ConstIterator erase(ConstIterator position);
  void clear() noexcept;

  /// Changes the sliding-window limit (0 = unbounded) and evicts the oldest
  /// bars until the list fits. Returns the number of bars evicted.
  std::size_t set_max_size(std::size_t max_size);

  [[nodiscard]] std::size_t size() const noexcept { return size_; }
  [[nodiscard]] std::size_t max_size() const noexcept { return max_size_; }
  [[nodiscard]] bool empty() const noexcept { return size_ == 0; }

  [[nodiscard]] const Candle& front() const;
  [[nodiscard]] const Candle& back() const;

  [[nodiscard]] ConstIterator begin() const noexcept { return {this, head_}; }
  [[nodiscard]] ConstIterator end() const noexcept { return {this, nullptr}; }
  /// Iterator to the newest bar (end() when empty).
  [[nodiscard]] ConstIterator newest() const noexcept { return {this, tail_}; }

  /// Iterator `steps` bars after / before `from`; end() if that walks off
  /// either end of the list.
  [[nodiscard]] ConstIterator ahead(ConstIterator from, std::size_t steps) const noexcept;
  [[nodiscard]] ConstIterator behind(ConstIterator from, std::size_t steps) const noexcept;

  /// Close-to-close return from `from` to the bar `horizon` sessions later,
  /// e.g. horizon 1 -> +1d, horizon 5 -> +5d. Empty when the outcome is not
  /// yet known (fewer than `horizon` bars follow `from`).
  [[nodiscard]] std::optional<double> forward_return(ConstIterator from,
                                                     std::size_t horizon) const noexcept;

 private:
  void unlink(Node* node) noexcept;

  Node* head_ = nullptr;
  Node* tail_ = nullptr;
  std::size_t size_ = 0;
  std::size_t max_size_ = 0;
};

}  // namespace sf
