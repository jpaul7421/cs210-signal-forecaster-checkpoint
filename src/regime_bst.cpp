#include "regime_bst.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace sf {

namespace detail {

struct RegimeNode {
  explicit RegimeNode(const RegimeEntry& e) noexcept : entry(e) {}

  RegimeEntry entry;
  RegimeNode* left = nullptr;
  RegimeNode* right = nullptr;
  int height = 1;        // nodes on the longest path down from here
  std::size_t size = 1;  // nodes in this subtree
};

}  // namespace detail

namespace {

using Node = detail::RegimeNode;

int height_of(const Node* node) noexcept { return node != nullptr ? node->height : 0; }
std::size_t size_of(const Node* node) noexcept { return node != nullptr ? node->size : 0; }

void refresh(Node* node) noexcept {
  node->height = 1 + std::max(height_of(node->left), height_of(node->right));
  node->size = 1 + size_of(node->left) + size_of(node->right);
}

Node* rotate_right(Node* parent) noexcept {
  Node* pivot = parent->left;
  parent->left = pivot->right;
  pivot->right = parent;
  refresh(parent);
  refresh(pivot);
  return pivot;
}

Node* rotate_left(Node* parent) noexcept {
  Node* pivot = parent->right;
  parent->right = pivot->left;
  pivot->left = parent;
  refresh(parent);
  refresh(pivot);
  return pivot;
}

/// Restores the AVL invariant at `node`, assuming both subtrees satisfy it and
/// differ in height by at most two. Returns the new subtree root.
Node* rebalance(Node* node) noexcept {
  refresh(node);
  const int balance = height_of(node->left) - height_of(node->right);
  if (balance > 1) {
    if (height_of(node->left->left) < height_of(node->left->right)) {
      node->left = rotate_left(node->left);  // left-right case
    }
    return rotate_right(node);
  }
  if (balance < -1) {
    if (height_of(node->right->right) < height_of(node->right->left)) {
      node->right = rotate_right(node->right);  // right-left case
    }
    return rotate_left(node);
  }
  return node;
}

Node* insert_node(Node* node, const RegimeEntry& entry) {
  if (node == nullptr) return new Node(entry);
  if (entry.key < node->entry.key) {
    node->left = insert_node(node->left, entry);
  } else {
    node->right = insert_node(node->right, entry);
  }
  return rebalance(node);
}

/// Detaches the minimum node of a non-empty subtree into `minimum` and
/// returns the rebalanced remainder.
Node* detach_min(Node* node, Node*& minimum) noexcept {
  if (node->left == nullptr) {
    minimum = node;
    return node->right;
  }
  node->left = detach_min(node->left, minimum);
  return rebalance(node);
}

Node* erase_node(Node* node, double key, bool& erased) noexcept {
  if (node == nullptr) return nullptr;
  if (key < node->entry.key) {
    node->left = erase_node(node->left, key, erased);
  } else if (key > node->entry.key) {
    node->right = erase_node(node->right, key, erased);
  } else {
    erased = true;
    Node* left = node->left;
    Node* right = node->right;
    delete node;
    if (right == nullptr) return left;
    // Two children (or right only): the in-order successor takes this place.
    Node* successor = nullptr;
    Node* remainder = detach_min(right, successor);
    successor->left = left;
    successor->right = remainder;
    return rebalance(successor);
  }
  return rebalance(node);
}

void destroy(Node* node) noexcept {
  if (node == nullptr) return;
  destroy(node->left);
  destroy(node->right);
  delete node;
}

/// Visits only subtrees that can intersect [lo, hi]: O(log n + matches).
void collect_range(const Node* node, double lo, double hi, DynArray<RegimeEntry>& out) {
  if (node == nullptr) return;
  const double key = node->entry.key;
  if (lo <= key) collect_range(node->left, lo, hi, out);
  if (lo <= key && key <= hi) out.push_back(node->entry);
  if (key <= hi) collect_range(node->right, lo, hi, out);
}

void collect_all(const Node* node, DynArray<RegimeEntry>& out) {
  if (node == nullptr) return;
  collect_all(node->left, out);
  out.push_back(node->entry);
  collect_all(node->right, out);
}

/// Checks the subtree's cached metadata and balance, and that an in-order
/// walk never decreases (`previous` carries the last key visited).
bool check(const Node* node, const double*& previous) noexcept {
  if (node == nullptr) return true;
  if (!check(node->left, previous)) return false;
  if (previous != nullptr && node->entry.key < *previous) return false;
  previous = &node->entry.key;
  if (!check(node->right, previous)) return false;

  const int left = height_of(node->left);
  const int right = height_of(node->right);
  return node->height == 1 + std::max(left, right) &&
         node->size == 1 + size_of(node->left) + size_of(node->right) &&
         std::abs(left - right) <= 1;
}

}  // namespace

RegimeBST::RegimeBST(RegimeBST&& other) noexcept : root_(std::exchange(other.root_, nullptr)) {}

RegimeBST& RegimeBST::operator=(RegimeBST&& other) noexcept {
  if (this != &other) {
    clear();
    root_ = std::exchange(other.root_, nullptr);
  }
  return *this;
}

RegimeBST::~RegimeBST() { clear(); }

void RegimeBST::insert(const RegimeEntry& entry) {
  if (std::isnan(entry.key)) throw std::invalid_argument("RegimeBST::insert: key is NaN");
  root_ = insert_node(root_, entry);
}

bool RegimeBST::erase(double key) {
  bool erased = false;
  root_ = erase_node(root_, key, erased);
  return erased;
}

void RegimeBST::clear() noexcept {
  destroy(root_);
  root_ = nullptr;
}

std::size_t RegimeBST::size() const noexcept { return size_of(root_); }

int RegimeBST::height() const noexcept { return height_of(root_); }

DynArray<RegimeEntry> RegimeBST::range_query(double lo, double hi) const {
  DynArray<RegimeEntry> out;
  collect_range(root_, lo, hi, out);
  return out;
}

RegimeSummary RegimeBST::summarize(double lo, double hi) const {
  return summarize_entries(range_query(lo, hi));
}

DynArray<RegimeEntry> RegimeBST::in_order() const {
  DynArray<RegimeEntry> out;
  out.reserve(size());
  collect_all(root_, out);
  return out;
}

std::size_t RegimeBST::count_less(double key) const noexcept {
  std::size_t count = 0;
  for (const Node* node = root_; node != nullptr;) {
    if (node->entry.key < key) {
      count += 1 + size_of(node->left);
      node = node->right;
    } else {
      node = node->left;
    }
  }
  return count;
}

std::size_t RegimeBST::count_less_equal(double key) const noexcept {
  std::size_t count = 0;
  for (const Node* node = root_; node != nullptr;) {
    if (node->entry.key <= key) {
      count += 1 + size_of(node->left);
      node = node->right;
    } else {
      node = node->left;
    }
  }
  return count;
}

std::size_t RegimeBST::count_in_range(double lo, double hi) const noexcept {
  if (!(lo <= hi)) return 0;
  return count_less_equal(hi) - count_less(lo);
}

double RegimeBST::percentile(double key) const noexcept {
  const std::size_t n = size();
  if (n == 0) return 0.0;
  const std::size_t below = count_less(key);
  const std::size_t equal = count_less_equal(key) - below;
  return (static_cast<double>(below) + 0.5 * static_cast<double>(equal)) / static_cast<double>(n);
}

const RegimeEntry* RegimeBST::select(std::size_t rank) const noexcept {
  for (const Node* node = root_; node != nullptr;) {
    const std::size_t left = size_of(node->left);
    if (rank < left) {
      node = node->left;
    } else if (rank == left) {
      return &node->entry;
    } else {
      rank -= left + 1;
      node = node->right;
    }
  }
  return nullptr;
}

std::optional<double> RegimeBST::min_key() const noexcept {
  if (root_ == nullptr) return std::nullopt;
  const Node* node = root_;
  while (node->left != nullptr) node = node->left;
  return node->entry.key;
}

std::optional<double> RegimeBST::max_key() const noexcept {
  if (root_ == nullptr) return std::nullopt;
  const Node* node = root_;
  while (node->right != nullptr) node = node->right;
  return node->entry.key;
}

bool RegimeBST::is_valid() const noexcept {
  const double* previous = nullptr;
  return check(root_, previous);
}

RegimeSummary summarize_entries(const DynArray<RegimeEntry>& entries) noexcept {
  RegimeSummary summary;
  double total = 0.0;
  for (const RegimeEntry& entry : entries) {
    const double r = entry.forward_return;
    if (summary.count == 0) {
      summary.best = summary.worst = r;
    } else {
      summary.best = std::max(summary.best, r);
      summary.worst = std::min(summary.worst, r);
    }
    if (r > 0.0) ++summary.wins;
    total += r;
    ++summary.count;
  }
  if (summary.count > 0) summary.mean_return = total / static_cast<double>(summary.count);
  return summary;
}

}  // namespace sf
