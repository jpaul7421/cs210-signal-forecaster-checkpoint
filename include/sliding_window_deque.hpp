#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>

namespace sf {

/// Data structure 2a: double-ended queue on a circular buffer.
///
/// All four end operations are O(1) (amortised while the buffer is still
/// growing) and indexing is O(1). With a non-zero `window` the deque is a
/// fixed-length streaming window: pushing onto a full window evicts the
/// element at the opposite end and hands it back to the caller.
template <typename T>
class SlidingWindowDeque {
 public:
  /// `window` == 0 means unbounded.
  explicit SlidingWindowDeque(std::size_t window = 0) noexcept : window_(window) {}

  SlidingWindowDeque(const SlidingWindowDeque& other) : SlidingWindowDeque(other.window_) {
    for (std::size_t i = 0; i < other.size_; ++i) push_back(other[i]);
  }

  SlidingWindowDeque(SlidingWindowDeque&& other) noexcept
      : buffer_(std::exchange(other.buffer_, nullptr)),
        capacity_(std::exchange(other.capacity_, 0)),
        head_(std::exchange(other.head_, 0)),
        size_(std::exchange(other.size_, 0)),
        window_(other.window_) {}

  SlidingWindowDeque& operator=(SlidingWindowDeque other) noexcept {
    swap(other);
    return *this;
  }

  ~SlidingWindowDeque() {
    clear();
    if (buffer_ != nullptr) std::allocator<T>().deallocate(buffer_, capacity_);
  }

  void swap(SlidingWindowDeque& other) noexcept {
    std::swap(buffer_, other.buffer_);
    std::swap(capacity_, other.capacity_);
    std::swap(head_, other.head_);
    std::swap(size_, other.size_);
    std::swap(window_, other.window_);
  }

  /// Appends at the back. Returns the evicted front element if the window
  /// was full.
  std::optional<T> push_back(T value) {
    std::optional<T> evicted;
    if (full()) evicted = pop_front();
    ensure_room();
    std::construct_at(buffer_ + slot(size_), std::move(value));
    ++size_;
    return evicted;
  }

  /// Prepends at the front. Returns the evicted back element if the window
  /// was full.
  std::optional<T> push_front(T value) {
    std::optional<T> evicted;
    if (full()) evicted = pop_back();
    ensure_room();
    const std::size_t new_head = (head_ + capacity_ - 1) % capacity_;
    std::construct_at(buffer_ + new_head, std::move(value));
    head_ = new_head;
    ++size_;
    return evicted;
  }

  T pop_front() {
    if (empty()) throw std::out_of_range("SlidingWindowDeque::pop_front: deque is empty");
    T* element = buffer_ + head_;
    T value = std::move(*element);
    std::destroy_at(element);
    head_ = (head_ + 1) % capacity_;
    --size_;
    return value;
  }

  T pop_back() {
    if (empty()) throw std::out_of_range("SlidingWindowDeque::pop_back: deque is empty");
    T* element = buffer_ + slot(size_ - 1);
    T value = std::move(*element);
    std::destroy_at(element);
    --size_;
    return value;
  }

  T& front() { return at(0); }
  const T& front() const { return at(0); }
  T& back() { return at(size_ == 0 ? 0 : size_ - 1); }
  const T& back() const { return at(size_ == 0 ? 0 : size_ - 1); }

  /// Element `i` positions behind the front (0 = oldest). Unchecked.
  T& operator[](std::size_t i) noexcept { return buffer_[slot(i)]; }
  const T& operator[](std::size_t i) const noexcept { return buffer_[slot(i)]; }

  T& at(std::size_t i) {
    if (i >= size_) throw std::out_of_range("SlidingWindowDeque::at: index out of range");
    return buffer_[slot(i)];
  }
  const T& at(std::size_t i) const {
    if (i >= size_) throw std::out_of_range("SlidingWindowDeque::at: index out of range");
    return buffer_[slot(i)];
  }

  [[nodiscard]] std::size_t size() const noexcept { return size_; }
  [[nodiscard]] bool empty() const noexcept { return size_ == 0; }
  [[nodiscard]] std::size_t window() const noexcept { return window_; }
  /// True only for a bounded deque holding exactly `window` elements.
  [[nodiscard]] bool full() const noexcept { return window_ != 0 && size_ == window_; }

  void clear() noexcept {
    for (std::size_t i = 0; i < size_; ++i) std::destroy_at(buffer_ + slot(i));
    size_ = 0;
    head_ = 0;
  }

 private:
  static constexpr std::size_t kMinCapacity = 8;

  [[nodiscard]] std::size_t slot(std::size_t i) const noexcept { return (head_ + i) % capacity_; }

  /// Guarantees one free slot, re-linearising into a larger buffer if needed.
  void ensure_room() {
    if (size_ < capacity_) return;
    std::size_t new_capacity = std::max(kMinCapacity, capacity_ * 2);
    if (window_ != 0) new_capacity = std::min(new_capacity, window_);

    T* fresh = std::allocator<T>().allocate(new_capacity);
    std::size_t built = 0;
    try {
      for (; built < size_; ++built) {
        std::construct_at(fresh + built, std::move_if_noexcept((*this)[built]));
      }
    } catch (...) {
      std::destroy_n(fresh, built);
      std::allocator<T>().deallocate(fresh, new_capacity);
      throw;
    }
    for (std::size_t i = 0; i < size_; ++i) std::destroy_at(buffer_ + slot(i));
    if (buffer_ != nullptr) std::allocator<T>().deallocate(buffer_, capacity_);
    buffer_ = fresh;
    capacity_ = new_capacity;
    head_ = 0;
  }

  T* buffer_ = nullptr;
  std::size_t capacity_ = 0;
  std::size_t head_ = 0;
  std::size_t size_ = 0;
  std::size_t window_ = 0;
};

/// Rolling extremum of the last `window` values in amortised O(1) per push,
/// using a monotonic deque of candidates: a value is dropped from the back as
/// soon as a newer value dominates it, and from the front once it leaves the
/// window. `Dominates(a, b)` is std::greater for a rolling maximum
/// (resistance) and std::less for a rolling minimum (support).
template <typename Dominates>
class RollingExtremum {
 public:
  explicit RollingExtremum(std::size_t window) : window_(window) {
    if (window == 0) throw std::invalid_argument("RollingExtremum: window must be positive");
  }

  void push(double value) {
    while (!candidates_.empty() && !dominates_(candidates_.back().value, value)) {
      candidates_.pop_back();
    }
    candidates_.push_back(Candidate{pushed_, value});
    ++pushed_;
    while (candidates_.front().index + window_ < pushed_) candidates_.pop_front();
  }

  /// Extremum of the current window. Throws std::out_of_range before the
  /// first push.
  [[nodiscard]] double value() const { return candidates_.front().value; }
  [[nodiscard]] bool empty() const noexcept { return candidates_.empty(); }
  [[nodiscard]] std::size_t window() const noexcept { return window_; }
  /// Number of live candidates; never exceeds the window length.
  [[nodiscard]] std::size_t candidates() const noexcept { return candidates_.size(); }

 private:
  struct Candidate {
    std::size_t index;
    double value;
  };

  SlidingWindowDeque<Candidate> candidates_;
  std::size_t window_;
  std::size_t pushed_ = 0;
  [[no_unique_address]] Dominates dominates_{};
};

using RollingMax = RollingExtremum<std::greater<double>>;
using RollingMin = RollingExtremum<std::less<double>>;

/// Mean and standard deviation of the last `window` values, built on the
/// fixed-length deque.
class RollingStat {
 public:
  explicit RollingStat(std::size_t window) : values_(window) {
    if (window == 0) throw std::invalid_argument("RollingStat: window must be positive");
  }

  void push(double value) {
    if (const std::optional<double> evicted = values_.push_back(value)) sum_ -= *evicted;
    sum_ += value;
  }

  [[nodiscard]] std::size_t size() const noexcept { return values_.size(); }
  [[nodiscard]] bool empty() const noexcept { return values_.empty(); }
  [[nodiscard]] bool full() const noexcept { return values_.full(); }

  [[nodiscard]] double mean() const noexcept {
    return values_.empty() ? 0.0 : sum_ / static_cast<double>(values_.size());
  }

  /// Sample standard deviation (n - 1 denominator); 0 with fewer than two values.
  [[nodiscard]] double stddev() const noexcept {
    const std::size_t n = values_.size();
    if (n < 2) return 0.0;
    const double mu = mean();
    double squares = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
      const double deviation = values_[i] - mu;
      squares += deviation * deviation;
    }
    return std::sqrt(squares / static_cast<double>(n - 1));
  }

 private:
  SlidingWindowDeque<double> values_;
  double sum_ = 0.0;
};

}  // namespace sf
