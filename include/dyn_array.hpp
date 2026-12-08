#pragma once

#include <cassert>
#include <cstddef>
#include <initializer_list>
#include <memory>
#include <stdexcept>
#include <utility>

namespace sf {

/// Growable contiguous array. This is the project's own replacement for
/// std::vector and the backing store for the heap, stack, hash-table bucket
/// array and adjacency lists.
///
/// Elements live in raw storage, so T only needs to be move-constructible.
/// Growth doubles the capacity, giving amortised O(1) push_back.
template <typename T>
class DynArray {
 public:
  using value_type = T;
  using iterator = T*;
  using const_iterator = const T*;

  DynArray() noexcept = default;

  explicit DynArray(std::size_t count, const T& value = T()) : DynArray() {
    reserve(count);
    for (std::size_t i = 0; i < count; ++i) emplace_back(value);
  }

  DynArray(std::initializer_list<T> init) : DynArray() {
    reserve(init.size());
    for (const T& value : init) emplace_back(value);
  }

  // The copy constructor delegates to the default constructor so that the
  // destructor still runs (and frees partial work) if an element copy throws.
  DynArray(const DynArray& other) : DynArray() {
    reserve(other.size_);
    for (const T& value : other) emplace_back(value);
  }

  DynArray(DynArray&& other) noexcept
      : data_(std::exchange(other.data_, nullptr)),
        size_(std::exchange(other.size_, 0)),
        capacity_(std::exchange(other.capacity_, 0)) {}

  DynArray& operator=(DynArray other) noexcept {
    swap(other);
    return *this;
  }

  ~DynArray() {
    clear();
    release(data_, capacity_);
  }

  void swap(DynArray& other) noexcept {
    std::swap(data_, other.data_);
    std::swap(size_, other.size_);
    std::swap(capacity_, other.capacity_);
  }

  [[nodiscard]] std::size_t size() const noexcept { return size_; }
  [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }
  [[nodiscard]] bool empty() const noexcept { return size_ == 0; }

  T& operator[](std::size_t i) noexcept {
    assert(i < size_);
    return data_[i];
  }
  const T& operator[](std::size_t i) const noexcept {
    assert(i < size_);
    return data_[i];
  }

  T& at(std::size_t i) {
    if (i >= size_) throw std::out_of_range("DynArray::at: index out of range");
    return data_[i];
  }
  const T& at(std::size_t i) const {
    if (i >= size_) throw std::out_of_range("DynArray::at: index out of range");
    return data_[i];
  }

  T& front() noexcept { return (*this)[0]; }
  const T& front() const noexcept { return (*this)[0]; }
  T& back() noexcept { return (*this)[size_ - 1]; }
  const T& back() const noexcept { return (*this)[size_ - 1]; }

  iterator begin() noexcept { return data_; }
  iterator end() noexcept { return data_ + size_; }
  const_iterator begin() const noexcept { return data_; }
  const_iterator end() const noexcept { return data_ + size_; }

  void push_back(const T& value) { emplace_back(value); }
  void push_back(T&& value) { emplace_back(std::move(value)); }

  template <typename... Args>
  T& emplace_back(Args&&... args) {
    if (size_ < capacity_) {
      std::construct_at(data_ + size_, std::forward<Args>(args)...);
      return data_[size_++];
    }
    // Growing: build the new element first, because `args` may refer to an
    // element of this array that is about to be relocated.
    const std::size_t new_capacity = capacity_ == 0 ? kMinCapacity : capacity_ * 2;
    T* fresh = allocate(new_capacity);
    try {
      std::construct_at(fresh + size_, std::forward<Args>(args)...);
    } catch (...) {
      release(fresh, new_capacity);
      throw;
    }
    try {
      relocate_into(fresh);
    } catch (...) {
      std::destroy_at(fresh + size_);
      release(fresh, new_capacity);
      throw;
    }
    release(data_, capacity_);
    data_ = fresh;
    capacity_ = new_capacity;
    return data_[size_++];
  }

  void pop_back() noexcept {
    assert(size_ > 0);
    std::destroy_at(data_ + --size_);
  }

  void reserve(std::size_t wanted) {
    if (wanted <= capacity_) return;
    T* fresh = allocate(wanted);
    try {
      relocate_into(fresh);
    } catch (...) {
      release(fresh, wanted);
      throw;
    }
    release(data_, capacity_);
    data_ = fresh;
    capacity_ = wanted;
  }

  void clear() noexcept {
    std::destroy_n(data_, size_);
    size_ = 0;
  }

 private:
  static constexpr std::size_t kMinCapacity = 4;

  static T* allocate(std::size_t n) { return std::allocator<T>().allocate(n); }

  static void release(T* p, std::size_t n) noexcept {
    if (p != nullptr) std::allocator<T>().deallocate(p, n);
  }

  /// Moves every element into `fresh` and destroys the originals. If a move
  /// throws, `fresh` is left empty and this array is untouched (strong
  /// guarantee whenever T's move constructor is noexcept or T is copyable).
  void relocate_into(T* fresh) {
    std::size_t built = 0;
    try {
      for (; built < size_; ++built) {
        std::construct_at(fresh + built, std::move_if_noexcept(data_[built]));
      }
    } catch (...) {
      std::destroy_n(fresh, built);
      throw;
    }
    std::destroy_n(data_, size_);
  }

  T* data_ = nullptr;
  std::size_t size_ = 0;
  std::size_t capacity_ = 0;
};

}  // namespace sf
