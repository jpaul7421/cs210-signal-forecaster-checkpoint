#include "candle_list.hpp"

#include <stdexcept>
#include <utility>

namespace sf {

CandleList::CandleList(const CandleList& other) : CandleList(other.max_size_) {
  // Delegating first means the destructor cleans up if a node allocation throws.
  for (const Candle& candle : other) push_back(candle);
}

CandleList::CandleList(CandleList&& other) noexcept
    : head_(std::exchange(other.head_, nullptr)),
      tail_(std::exchange(other.tail_, nullptr)),
      size_(std::exchange(other.size_, 0)),
      max_size_(other.max_size_) {}

CandleList& CandleList::operator=(CandleList other) noexcept {
  swap(other);
  return *this;
}

CandleList::~CandleList() { clear(); }

void CandleList::swap(CandleList& other) noexcept {
  std::swap(head_, other.head_);
  std::swap(tail_, other.tail_);
  std::swap(size_, other.size_);
  std::swap(max_size_, other.max_size_);
}

bool CandleList::push_back(Candle candle) {
  Node* node = new Node{std::move(candle), tail_, nullptr};
  if (tail_ != nullptr) {
    tail_->next = node;
  } else {
    head_ = node;
  }
  tail_ = node;
  ++size_;

  if (max_size_ != 0 && size_ > max_size_) {
    unlink(head_);
    return true;
  }
  return false;
}

void CandleList::pop_front() {
  if (empty()) throw std::out_of_range("CandleList::pop_front: list is empty");
  unlink(head_);
}

void CandleList::pop_back() {
  if (empty()) throw std::out_of_range("CandleList::pop_back: list is empty");
  unlink(tail_);
}

CandleList::ConstIterator CandleList::erase(ConstIterator position) {
  if (position.owner_ != this || position.node_ == nullptr) {
    throw std::invalid_argument("CandleList::erase: iterator does not refer to a bar of this list");
  }
  // The list owns its nodes as mutable objects; the iterator only exposes
  // them as const, so shedding that const here is well defined.
  Node* node = const_cast<Node*>(position.node_);
  Node* following = node->next;
  unlink(node);
  return {this, following};
}

void CandleList::clear() noexcept {
  Node* node = head_;
  while (node != nullptr) {
    Node* next = node->next;
    delete node;
    node = next;
  }
  head_ = tail_ = nullptr;
  size_ = 0;
}

std::size_t CandleList::set_max_size(std::size_t max_size) {
  max_size_ = max_size;
  std::size_t evicted = 0;
  while (max_size_ != 0 && size_ > max_size_) {
    unlink(head_);
    ++evicted;
  }
  return evicted;
}

const Candle& CandleList::front() const {
  if (empty()) throw std::out_of_range("CandleList::front: list is empty");
  return head_->candle;
}

const Candle& CandleList::back() const {
  if (empty()) throw std::out_of_range("CandleList::back: list is empty");
  return tail_->candle;
}

CandleList::ConstIterator CandleList::ahead(ConstIterator from, std::size_t steps) const noexcept {
  const Node* node = from.node_;
  for (; node != nullptr && steps > 0; --steps) node = node->next;
  return {this, node};
}

CandleList::ConstIterator CandleList::behind(ConstIterator from, std::size_t steps) const noexcept {
  const Node* node = from.node_;
  for (; node != nullptr && steps > 0; --steps) node = node->prev;
  return {this, node};
}

std::optional<double> CandleList::forward_return(ConstIterator from,
                                                 std::size_t horizon) const noexcept {
  if (from.node_ == nullptr) return std::nullopt;
  const ConstIterator target = ahead(from, horizon);
  if (target.node_ == nullptr || from->close <= 0.0) return std::nullopt;
  return target->close / from->close - 1.0;
}

void CandleList::unlink(Node* node) noexcept {
  if (node->prev != nullptr) {
    node->prev->next = node->next;
  } else {
    head_ = node->next;
  }
  if (node->next != nullptr) {
    node->next->prev = node->prev;
  } else {
    tail_ = node->prev;
  }
  delete node;
  --size_;
}

}  // namespace sf
