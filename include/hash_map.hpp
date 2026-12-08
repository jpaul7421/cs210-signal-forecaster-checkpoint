#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

#include "dyn_array.hpp"

namespace sf {

/// Data structure 3 (generic core): string-keyed hash table with separate
/// chaining and dynamic resizing.
///
///  * find / insert / erase are O(1) amortised: the table doubles (and every
///    node is re-linked, not re-allocated) whenever an insert would push the
///    load factor above 0.75, so chains stay O(1) long on average.
///  * Nodes never move, so references to stored values survive rehashing and
///    stay valid until that key is erased.
///
/// The hash is 64-bit FNV-1a followed by an avalanche step, written out here
/// rather than borrowed from std::hash. The bucket count is always a power of
/// two so the bucket index is a mask of the hash.
template <typename V>
class ChainedHashMap {
  struct Node {
    std::string key;
    V value;
    std::uint64_t hash;
    Node* next;
  };

 public:
  static constexpr std::size_t kDefaultBuckets = 16;
  static constexpr double kMaxLoadFactor = 0.75;

  explicit ChainedHashMap(std::size_t initial_buckets = kDefaultBuckets)
      : buckets_(round_up_to_power_of_two(initial_buckets), nullptr) {}

  ChainedHashMap(const ChainedHashMap& other) : ChainedHashMap(other.bucket_count()) {
    other.for_each([this](const std::string& key, const V& value) { insert_or_assign(key, value); });
  }

  ChainedHashMap(ChainedHashMap&& other) noexcept
      : buckets_(std::move(other.buckets_)), size_(std::exchange(other.size_, 0)) {}

  ChainedHashMap& operator=(ChainedHashMap other) noexcept {
    swap(other);
    return *this;
  }

  ~ChainedHashMap() { clear(); }

  void swap(ChainedHashMap& other) noexcept {
    buckets_.swap(other.buckets_);
    std::swap(size_, other.size_);
  }

  /// Returns the value for `key`, default-constructing it on first use.
  V& operator[](std::string_view key) {
    const std::uint64_t h = hash(key);
    if (Node* node = find_node(key, h)) return node->value;
    return link_new_node(key, h, V())->value;
  }

  /// Inserts or overwrites. Returns true if the key was new.
  bool insert_or_assign(std::string_view key, V value) {
    const std::uint64_t h = hash(key);
    if (Node* node = find_node(key, h)) {
      node->value = std::move(value);
      return false;
    }
    link_new_node(key, h, std::move(value));
    return true;
  }

  [[nodiscard]] V* find(std::string_view key) noexcept {
    Node* node = find_node(key, hash(key));
    return node != nullptr ? &node->value : nullptr;
  }
  [[nodiscard]] const V* find(std::string_view key) const noexcept {
    const Node* node = find_node(key, hash(key));
    return node != nullptr ? &node->value : nullptr;
  }
  [[nodiscard]] bool contains(std::string_view key) const noexcept { return find(key) != nullptr; }

  /// Removes `key`. Returns false if it was not present.
  bool erase(std::string_view key) noexcept {
    if (buckets_.empty()) return false;
    const std::uint64_t h = hash(key);
    Node** link = &buckets_[bucket_of(h)];
    while (*link != nullptr) {
      Node* node = *link;
      if (node->hash == h && node->key == key) {
        *link = node->next;
        delete node;
        --size_;
        return true;
      }
      link = &node->next;
    }
    return false;
  }

  void clear() noexcept {
    for (Node*& head : buckets_) {
      while (head != nullptr) {
        Node* next = head->next;
        delete head;
        head = next;
      }
    }
    size_ = 0;
  }

  [[nodiscard]] std::size_t size() const noexcept { return size_; }
  [[nodiscard]] bool empty() const noexcept { return size_ == 0; }
  [[nodiscard]] std::size_t bucket_count() const noexcept { return buckets_.size(); }
  [[nodiscard]] double load_factor() const noexcept {
    return buckets_.empty() ? 0.0
                            : static_cast<double>(size_) / static_cast<double>(buckets_.size());
  }

  /// Length of the longest collision chain (diagnostic).
  [[nodiscard]] std::size_t max_chain_length() const noexcept {
    std::size_t longest = 0;
    for (const Node* head : buckets_) {
      std::size_t length = 0;
      for (const Node* node = head; node != nullptr; node = node->next) ++length;
      if (length > longest) longest = length;
    }
    return longest;
  }

  /// Calls fn(key, value) for every entry, in unspecified order.
  template <typename Fn>
  void for_each(Fn&& fn) const {
    for (const Node* head : buckets_) {
      for (const Node* node = head; node != nullptr; node = node->next) fn(node->key, node->value);
    }
  }

  /// 64-bit FNV-1a with a final avalanche so the low bits used for bucket
  /// selection depend on every input byte.
  [[nodiscard]] static std::uint64_t hash(std::string_view key) noexcept {
    std::uint64_t h = 14695981039346656037ULL;
    for (const char c : key) {
      h ^= static_cast<unsigned char>(c);
      h *= 1099511628211ULL;
    }
    h ^= h >> 33;
    h *= 0xff51afd7ed558ccdULL;
    h ^= h >> 33;
    return h;
  }

 private:
  static std::size_t round_up_to_power_of_two(std::size_t n) noexcept {
    std::size_t power = 1;
    while (power < n) power *= 2;
    return power;
  }

  [[nodiscard]] std::size_t bucket_of(std::uint64_t h) const noexcept {
    return static_cast<std::size_t>(h) & (buckets_.size() - 1);
  }

  [[nodiscard]] Node* find_node(std::string_view key, std::uint64_t h) const noexcept {
    if (buckets_.empty()) return nullptr;  // moved-from table
    for (Node* node = buckets_[bucket_of(h)]; node != nullptr; node = node->next) {
      if (node->hash == h && node->key == key) return node;
    }
    return nullptr;
  }

  Node* link_new_node(std::string_view key, std::uint64_t h, V value) {
    if (buckets_.empty()) {
      buckets_ = DynArray<Node*>(kDefaultBuckets, nullptr);
    } else if (static_cast<double>(size_ + 1) >
               kMaxLoadFactor * static_cast<double>(buckets_.size())) {
      rehash(buckets_.size() * 2);
    }
    Node*& head = buckets_[bucket_of(h)];
    head = new Node{std::string(key), std::move(value), h, head};
    ++size_;
    return head;
  }

  /// Re-links every node into a table of `new_bucket_count` buckets.
  void rehash(std::size_t new_bucket_count) {
    DynArray<Node*> fresh(new_bucket_count, nullptr);
    for (Node*& head : buckets_) {
      while (head != nullptr) {
        Node* node = head;
        head = node->next;
        Node*& target = fresh[static_cast<std::size_t>(node->hash) & (new_bucket_count - 1)];
        node->next = target;
        target = node;
      }
    }
    buckets_.swap(fresh);
  }

  DynArray<Node*> buckets_;
  std::size_t size_ = 0;
};

}  // namespace sf
