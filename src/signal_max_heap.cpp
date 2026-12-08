#include "signal_max_heap.hpp"

#include <algorithm>

namespace sf {

bool HigherConviction::operator()(const Signal& a, const Signal& b) const noexcept {
  if (a.conviction != b.conviction) return a.conviction > b.conviction;
  if (a.matches != b.matches) return a.matches > b.matches;
  if (a.ticker != b.ticker) return a.ticker < b.ticker;
  return a.signature < b.signature;
}

DynArray<Signal> SignalMaxHeap::take_top(std::size_t k) {
  DynArray<Signal> out;
  out.reserve(std::min(k, heap_.size()));
  while (out.size() < k && !heap_.empty()) out.push_back(heap_.pop());
  return out;
}

}  // namespace sf
