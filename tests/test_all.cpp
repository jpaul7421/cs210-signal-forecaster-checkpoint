// Unit and integration tests for signal-forecaster.
//
// Build and run with `make test`: everything is compiled with
// -fsanitize=address,undefined, so besides the explicit checks below, any
// leak, out-of-bounds access or undefined behaviour fails the run.
//
// The STL containers used here (std::vector, std::deque, std::sort) are
// reference models to test the hand-written structures against; none of the
// structures under test use them.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <format>
#include <functional>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "binary_heap.hpp"
#include "candle_list.hpp"
#include "cli.hpp"
#include "csv_loader.hpp"
#include "dyn_array.hpp"
#include "features.hpp"
#include "forecaster.hpp"
#include "hash_map.hpp"
#include "lead_lag_graph.hpp"
#include "pattern_encoder.hpp"
#include "pattern_hash_map.hpp"
#include "pattern_stack.hpp"
#include "peer_model.hpp"
#include "regime_bst.hpp"
#include "report.hpp"
#include "signal_max_heap.hpp"
#include "sliding_window_deque.hpp"
#include "ticker_model.hpp"
#include "universe.hpp"

// ------------------------------------------------------------ mini framework

namespace test {

struct Case {
  const char* name;
  void (*run)();
};

std::vector<Case>& registry() {
  static std::vector<Case> cases;
  return cases;
}

struct Registrar {
  Registrar(const char* name, void (*run)()) { registry().push_back({name, run}); }
};

int checks = 0;
int failures = 0;

void report_failure(const char* file, int line, const std::string& what) {
  ++failures;
  std::cerr << "    FAILED " << file << ':' << line << ": " << what << '\n';
}

void check(bool ok, const char* expression, const char* file, int line) {
  ++checks;
  if (!ok) report_failure(file, line, expression);
}

template <typename A, typename B>
void check_eq(const A& actual, const B& expected, const char* expression, const char* file,
              int line) {
  ++checks;
  if (!(actual == expected)) {
    std::ostringstream message;
    message << expression << "  (actual: " << actual << ", expected: " << expected << ')';
    report_failure(file, line, message.str());
  }
}

void check_near(double actual, double expected, double tolerance, const char* expression,
                const char* file, int line) {
  ++checks;
  if (!(std::fabs(actual - expected) <= tolerance)) {
    report_failure(file, line,
                   std::format("{}  (actual: {}, expected: {} +/- {})", expression, actual,
                               expected, tolerance));
  }
}

}  // namespace test

#define TEST(name)                                              \
  static void test_##name();                                    \
  static const test::Registrar registrar_##name(#name, test_##name); \
  static void test_##name()

#define CHECK(condition) test::check((condition), #condition, __FILE__, __LINE__)
#define CHECK_EQ(actual, expected) \
  test::check_eq((actual), (expected), #actual " == " #expected, __FILE__, __LINE__)
#define CHECK_NEAR(actual, expected, tolerance) \
  test::check_near((actual), (expected), (tolerance), #actual " ~= " #expected, __FILE__, __LINE__)
#define CHECK_THROWS(statement, exception_type)                                    \
  do {                                                                             \
    bool caught = false;                                                           \
    try {                                                                          \
      static_cast<void>(statement);                                                \
    } catch (const exception_type&) {                                              \
      caught = true;                                                               \
    }                                                                              \
    test::check(caught, #statement " throws " #exception_type, __FILE__, __LINE__); \
  } while (false)

// ------------------------------------------------------------------- helpers

namespace {

using namespace sf;

/// Counts live instances so tests can prove containers construct and destroy
/// their elements in matched pairs.
struct Tracked {
  static int live;
  int value;

  explicit Tracked(int v = 0) : value(v) { ++live; }
  Tracked(const Tracked& other) : value(other.value) { ++live; }
  Tracked(Tracked&& other) noexcept : value(other.value) {
    other.value = -1;
    ++live;
  }
  Tracked& operator=(const Tracked&) = default;
  Tracked& operator=(Tracked&&) noexcept = default;
  ~Tracked() { --live; }
};
int Tracked::live = 0;

/// Small deterministic generator, so randomised tests are reproducible.
class Lcg {
 public:
  explicit Lcg(std::uint64_t seed) : state_(seed) {}
  std::uint32_t next() {
    state_ = state_ * 6364136223846793005ULL + 1442695040888963407ULL;
    return static_cast<std::uint32_t>(state_ >> 33);
  }
  /// Uniform in [0, 1).
  double unit() { return next() / 2147483648.0; }
  /// Roughly normal (sum of uniforms), mean 0 and unit variance.
  double normal() {
    double sum = 0.0;
    for (int i = 0; i < 12; ++i) sum += unit();
    return sum - 6.0;
  }

 private:
  std::uint64_t state_;
};

/// The i-th day of an artificial calendar of 28-day months; sorts correctly.
std::string date_at(std::size_t i) {
  return std::format("{:04}-{:02}-{:02}", 2000 + i / 336, 1 + (i % 336) / 28, 1 + i % 28);
}

Candle bar(const std::string& date, double open, double high, double low, double close,
           std::int64_t volume = 1000) {
  Candle candle;
  candle.date = date;
  candle.open = open;
  candle.high = high;
  candle.low = low;
  candle.close = close;
  candle.volume = volume;
  return candle;
}

/// A list whose closes are the given values (flat candles, dates date_at(i)).
CandleList closes(const std::vector<double>& values) {
  CandleList list;
  for (std::size_t i = 0; i < values.size(); ++i) {
    list.push_back(bar(date_at(i), values[i], values[i], values[i], values[i]));
  }
  return list;
}

/// Turns daily returns into plausible candles starting at 100.
CandleList series_from_returns(const std::vector<double>& returns, Lcg& rng) {
  CandleList list;
  double previous = 100.0;
  for (std::size_t i = 0; i < returns.size(); ++i) {
    const double close = previous * (1.0 + returns[i]);
    const double open = previous * (1.0 + 0.3 * returns[i]);
    const double high = std::max(open, close) * (1.0 + 0.004 * rng.unit());
    const double low = std::min(open, close) * (1.0 - 0.004 * rng.unit());
    const auto volume = static_cast<std::int64_t>(1'000'000 * (0.6 + 0.8 * rng.unit()));
    list.push_back(bar(date_at(i), open, high, low, close, volume));
    previous = close;
  }
  return list;
}

std::string data_dir() {
  const char* override_dir = std::getenv("SF_DATA_DIR");
  return override_dir != nullptr ? override_dir : "data";
}

bool contains(const std::string& text, const std::string& needle) {
  return text.find(needle) != std::string::npos;
}

bool has_signature(const DynArray<Signature>& signatures, const std::string& text, int candles) {
  for (const Signature& signature : signatures) {
    if (signature.text == text && signature.candles == candles) return true;
  }
  return false;
}

}  // namespace

// ================================================================== DynArray

TEST(dyn_array_grows_and_keeps_order) {
  DynArray<int> values;
  CHECK(values.empty());
  for (int i = 0; i < 1000; ++i) values.push_back(i * 3);
  CHECK_EQ(values.size(), 1000U);
  CHECK(values.capacity() >= values.size());
  bool ordered = true;
  for (std::size_t i = 0; i < values.size(); ++i) ordered = ordered && values[i] == static_cast<int>(i) * 3;
  CHECK(ordered);
  CHECK_EQ(values.front(), 0);
  CHECK_EQ(values.back(), 2997);
  values.pop_back();
  CHECK_EQ(values.back(), 2994);
  CHECK_THROWS(values.at(999), std::out_of_range);
}

TEST(dyn_array_copy_is_deep_and_move_steals) {
  DynArray<std::string> original{"alpha", "beta", "gamma"};
  DynArray<std::string> copy = original;
  copy[0] = "changed";
  CHECK_EQ(original[0], std::string("alpha"));
  CHECK_EQ(copy.size(), 3U);

  DynArray<std::string> moved = std::move(original);
  CHECK_EQ(moved.size(), 3U);
  CHECK(original.empty());  // NOLINT: moved-from state is specified as empty
  moved = copy;
  CHECK_EQ(moved[0], std::string("changed"));

  const DynArray<int> filled(5, 7);
  CHECK_EQ(filled.size(), 5U);
  CHECK_EQ(filled[4], 7);
}

TEST(dyn_array_push_back_of_own_element_survives_growth) {
  DynArray<std::string> values;
  values.push_back("a long enough string to defeat the small-string optimisation");
  for (int i = 0; i < 64; ++i) values.push_back(values[0]);  // repeatedly forces reallocation
  CHECK_EQ(values.size(), 65U);
  CHECK_EQ(values.back(), values.front());
}

TEST(dyn_array_destroys_every_element) {
  {
    DynArray<Tracked> values;
    for (int i = 0; i < 50; ++i) values.emplace_back(i);
    CHECK_EQ(Tracked::live, 50);
    values.pop_back();
    CHECK_EQ(Tracked::live, 49);
    DynArray<Tracked> copy = values;
    CHECK_EQ(Tracked::live, 98);
    values.clear();
    CHECK_EQ(Tracked::live, 49);
  }
  CHECK_EQ(Tracked::live, 0);
}

// ================================================================ CandleList

TEST(candle_list_appends_in_order_and_walks_both_ways) {
  const CandleList list = closes({10, 11, 12, 13});
  CHECK_EQ(list.size(), 4U);
  CHECK_NEAR(list.front().close, 10.0, 0);
  CHECK_NEAR(list.back().close, 13.0, 0);

  std::vector<double> forward;
  for (const Candle& candle : list) forward.push_back(candle.close);
  CHECK(forward == std::vector<double>({10, 11, 12, 13}));

  std::vector<double> backward;
  for (auto it = list.end(); it != list.begin();) backward.push_back((--it)->close);
  CHECK(backward == std::vector<double>({13, 12, 11, 10}));

  CHECK_NEAR(list.newest()->close, 13.0, 0);
  CHECK_NEAR(list.ahead(list.begin(), 2)->close, 12.0, 0);
  CHECK(list.ahead(list.begin(), 4) == list.end());
  CHECK_NEAR(list.behind(list.newest(), 3)->close, 10.0, 0);
  CHECK(list.behind(list.newest(), 4) == list.end());
}

TEST(candle_list_forward_return_lookup) {
  const CandleList list = closes({100, 110, 99, 120, 130, 150, 90});
  const auto first = list.begin();
  CHECK_NEAR(*list.forward_return(first, 1), 0.10, 1e-12);   // +1d
  CHECK_NEAR(*list.forward_return(first, 5), 0.50, 1e-12);   // +5d
  CHECK_NEAR(*list.forward_return(first, 6), -0.10, 1e-12);
  CHECK(!list.forward_return(first, 7).has_value());          // outcome not known yet
  CHECK(!list.forward_return(list.newest(), 1).has_value());
  CHECK(!list.forward_return(list.end(), 1).has_value());
  CHECK_NEAR(*list.forward_return(list.newest(), 0), 0.0, 0);
}

TEST(candle_list_sliding_window_evicts_oldest) {
  CandleList window(3);
  CHECK(!window.push_back(bar(date_at(0), 1, 1, 1, 1)));
  CHECK(!window.push_back(bar(date_at(1), 2, 2, 2, 2)));
  CHECK(!window.push_back(bar(date_at(2), 3, 3, 3, 3)));
  CHECK(window.push_back(bar(date_at(3), 4, 4, 4, 4)));  // evicts close 1
  CHECK(window.push_back(bar(date_at(4), 5, 5, 5, 5)));  // evicts close 2
  CHECK_EQ(window.size(), 3U);
  CHECK_NEAR(window.front().close, 3.0, 0);
  CHECK_NEAR(window.back().close, 5.0, 0);

  CandleList list = closes({1, 2, 3, 4, 5, 6});
  CHECK_EQ(list.set_max_size(2), 4U);
  CHECK_EQ(list.size(), 2U);
  CHECK_NEAR(list.front().close, 5.0, 0);
  CHECK_EQ(list.set_max_size(0), 0U);  // unbounded again
  list.push_back(bar(date_at(6), 7, 7, 7, 7));
  CHECK_EQ(list.size(), 3U);
}

TEST(candle_list_removal_and_errors) {
  CandleList list = closes({1, 2, 3, 4, 5});
  list.pop_front();
  list.pop_back();
  CHECK_NEAR(list.front().close, 2.0, 0);
  CHECK_NEAR(list.back().close, 4.0, 0);

  auto middle = list.ahead(list.begin(), 1);  // close 3
  const auto after = list.erase(middle);
  CHECK_NEAR(after->close, 4.0, 0);
  CHECK_EQ(list.size(), 2U);
  CHECK(list.erase(list.newest()) == list.end());  // erase tail
  list.erase(list.begin());                        // erase head (now the only bar)
  CHECK(list.empty());
  CHECK(list.begin() == list.end());

  CHECK_THROWS(list.pop_front(), std::out_of_range);
  CHECK_THROWS(list.pop_back(), std::out_of_range);
  CHECK_THROWS(list.front(), std::out_of_range);
  CHECK_THROWS(list.erase(list.end()), std::invalid_argument);
  const CandleList other = closes({1});
  CHECK_THROWS(list.erase(other.begin()), std::invalid_argument);
}

TEST(candle_list_copy_and_move) {
  CandleList original = closes({1, 2, 3});
  CandleList copy = original;
  copy.pop_front();
  CHECK_EQ(original.size(), 3U);
  CHECK_EQ(copy.size(), 2U);

  CandleList moved = std::move(original);
  CHECK_EQ(moved.size(), 3U);
  CHECK(original.empty());  // NOLINT: moved-from state is specified as empty
  moved = copy;
  CHECK_NEAR(moved.front().close, 2.0, 0);
  moved.clear();
  CHECK(moved.empty());
}

// ======================================================== SlidingWindowDeque

TEST(deque_matches_reference_model_under_random_operations) {
  SlidingWindowDeque<int> deque;
  std::deque<int> model;
  Lcg rng(7);
  bool agrees = true;
  for (int step = 0; step < 5000; ++step) {
    const std::uint32_t op = rng.next() % 6;
    const int value = static_cast<int>(rng.next() % 1000);
    if (op <= 1) {
      deque.push_back(value);
      model.push_back(value);
    } else if (op == 2) {
      deque.push_front(value);
      model.push_front(value);
    } else if (op == 3 && !model.empty()) {
      agrees = agrees && deque.pop_front() == model.front();
      model.pop_front();
    } else if (op == 4 && !model.empty()) {
      agrees = agrees && deque.pop_back() == model.back();
      model.pop_back();
    }
    agrees = agrees && deque.size() == model.size();
    if (!model.empty()) {
      const std::size_t probe = rng.next() % model.size();
      agrees = agrees && deque[probe] == model[probe] && deque.front() == model.front() &&
               deque.back() == model.back();
    }
  }
  CHECK(agrees);
  CHECK(!deque.full());  // an unbounded deque is never "full"
}

TEST(deque_fixed_window_evicts_and_returns_oldest) {
  SlidingWindowDeque<int> window(3);
  CHECK(!window.push_back(1).has_value());
  CHECK(!window.push_back(2).has_value());
  CHECK(!window.full());
  CHECK(!window.push_back(3).has_value());
  CHECK(window.full());
  CHECK_EQ(*window.push_back(4), 1);
  CHECK_EQ(*window.push_back(5), 2);
  CHECK_EQ(window.size(), 3U);
  CHECK_EQ(window.front(), 3);
  CHECK_EQ(window.back(), 5);
  CHECK_EQ(*window.push_front(9), 5);  // a full window evicts from the far end
  CHECK_EQ(window.front(), 9);
  CHECK_EQ(window.back(), 4);
  CHECK_EQ(window.window(), 3U);
}

TEST(deque_errors_and_element_lifetimes) {
  SlidingWindowDeque<int> empty;
  CHECK_THROWS(empty.pop_front(), std::out_of_range);
  CHECK_THROWS(empty.pop_back(), std::out_of_range);
  CHECK_THROWS(empty.front(), std::out_of_range);
  CHECK_THROWS(empty.at(0), std::out_of_range);

  {
    SlidingWindowDeque<Tracked> deque(4);
    for (int i = 0; i < 10; ++i) deque.push_back(Tracked(i));
    CHECK_EQ(Tracked::live, 4);
    SlidingWindowDeque<Tracked> copy = deque;
    CHECK_EQ(Tracked::live, 8);
    CHECK_EQ(copy.front().value, 6);
    SlidingWindowDeque<Tracked> moved = std::move(copy);
    CHECK_EQ(Tracked::live, 8);
    moved.clear();
    CHECK_EQ(Tracked::live, 4);

    SlidingWindowDeque<Tracked> growing;  // exercises reallocation with wrap-around
    for (int i = 0; i < 40; ++i) {
      growing.push_back(Tracked(i));
      if (i % 3 == 0) growing.pop_front();
    }
    CHECK_EQ(growing.back().value, 39);
  }
  CHECK_EQ(Tracked::live, 0);
}

TEST(rolling_extrema_match_brute_force) {
  Lcg rng(11);
  std::vector<double> values;
  for (int i = 0; i < 2000; ++i) values.push_back(std::floor(rng.unit() * 50.0));  // many ties

  for (const std::size_t window : {1U, 2U, 5U, 20U, 64U}) {
    RollingMax rolling_max(window);
    RollingMin rolling_min(window);
    bool agrees = true;
    for (std::size_t i = 0; i < values.size(); ++i) {
      rolling_max.push(values[i]);
      rolling_min.push(values[i]);
      const std::size_t start = i + 1 >= window ? i + 1 - window : 0;
      const double expected_max = *std::max_element(values.begin() + static_cast<long>(start),
                                                    values.begin() + static_cast<long>(i) + 1);
      const double expected_min = *std::min_element(values.begin() + static_cast<long>(start),
                                                    values.begin() + static_cast<long>(i) + 1);
      agrees = agrees && rolling_max.value() == expected_max && rolling_min.value() == expected_min &&
               rolling_max.candidates() <= window;
    }
    CHECK(agrees);
  }
  CHECK_THROWS(RollingMax(0), std::invalid_argument);
  const RollingMax unused(3);
  CHECK(unused.empty());
  CHECK_THROWS(unused.value(), std::out_of_range);
}

TEST(rolling_stat_mean_and_stddev) {
  RollingStat stat(4);
  CHECK(stat.empty());
  CHECK_NEAR(stat.mean(), 0.0, 0);
  CHECK_NEAR(stat.stddev(), 0.0, 0);
  for (const double value : {2.0, 4.0, 4.0, 4.0, 5.0, 5.0, 7.0, 9.0}) stat.push(value);
  CHECK(stat.full());
  CHECK_NEAR(stat.mean(), 6.5, 1e-12);                       // last four: 5 5 7 9
  CHECK_NEAR(stat.stddev(), std::sqrt(11.0 / 3.0), 1e-12);   // sample stdev
}

// ============================================================== PatternStack

TEST(pattern_stack_is_lifo) {
  PatternStack<std::string> stack;
  CHECK(stack.empty());
  CHECK_THROWS(stack.pop(), std::out_of_range);
  CHECK_THROWS(stack.top(), std::out_of_range);
  stack.push("first");
  stack.push("second");
  stack.push("third");
  CHECK_EQ(stack.size(), 3U);
  CHECK_EQ(stack.top(), std::string("third"));
  CHECK_EQ(stack.pop(), std::string("third"));
  CHECK_EQ(stack.pop(), std::string("second"));
  stack.push("fourth");
  CHECK_EQ(stack.pop(), std::string("fourth"));
  CHECK_EQ(stack.pop(), std::string("first"));
  CHECK(stack.empty());

  {
    PatternStack<Tracked> tracked;
    for (int i = 0; i < 20; ++i) tracked.push(Tracked(i));
    tracked.pop();
    CHECK_EQ(Tracked::live, 19);
  }
  CHECK_EQ(Tracked::live, 0);
}

TEST(swing_tracker_spans_and_barriers) {
  SwingTracker highs(SwingTracker::Kind::High);
  //                      value: 10  8  9  9  12  7
  CHECK_EQ(highs.push(10), 1U);
  CHECK(!highs.barrier().has_value());  // nothing earlier is higher
  CHECK_EQ(highs.push(8), 1U);
  CHECK_NEAR(highs.barrier()->price, 10.0, 0);
  CHECK_EQ(highs.push(9), 2U);          // clears the 8
  CHECK_EQ(highs.push(9), 1U);          // an equal high is not a breakout
  CHECK_NEAR(highs.barrier()->price, 9.0, 0);
  CHECK_EQ(highs.push(12), 5U);         // new all-time high: clears everything
  CHECK(!highs.barrier().has_value());
  CHECK_EQ(highs.open_levels(), 1U);
  CHECK_EQ(highs.push(7), 1U);
  CHECK_EQ(highs.barrier()->index, 4U);
  CHECK_EQ(highs.bars(), 6U);

  SwingTracker lows(SwingTracker::Kind::Low);
  CHECK_EQ(lows.push(5), 1U);
  CHECK_EQ(lows.push(6), 1U);
  CHECK_EQ(lows.push(4), 3U);  // breakdown below both
}

TEST(swing_tracker_agrees_with_brute_force_and_rolling_max) {
  Lcg rng(23);
  std::vector<double> values;
  for (int i = 0; i < 3000; ++i) values.push_back(std::floor(rng.unit() * 200.0));

  const std::size_t window = 20;
  SwingTracker tracker(SwingTracker::Kind::High);
  RollingMax prior_max(window);
  bool spans_agree = true;
  bool breakouts_agree = true;
  for (std::size_t i = 0; i < values.size(); ++i) {
    const std::size_t span = tracker.push(values[i]);
    std::size_t expected = 1;
    for (std::size_t j = i; j > 0 && values[j - 1] < values[i]; --j) ++expected;
    spans_agree = spans_agree && span == expected;

    // "span > N" must mean exactly "above the highest of the previous N bars".
    if (i >= window) breakouts_agree = breakouts_agree && ((span > window) == (values[i] > prior_max.value()));
    prior_max.push(values[i]);
  }
  CHECK(spans_agree);
  CHECK(breakouts_agree);
}

// ============================================================ ChainedHashMap

TEST(hash_map_basic_operations) {
  ChainedHashMap<int> map;
  CHECK(map.empty());
  CHECK(map.find("missing") == nullptr);
  CHECK(map.insert_or_assign("one", 1));
  CHECK(map.insert_or_assign("two", 2));
  CHECK(!map.insert_or_assign("one", 11));  // overwrite, not insert
  CHECK_EQ(map.size(), 2U);
  CHECK_EQ(*map.find("one"), 11);
  CHECK(map.contains("two"));

  map["three"] += 5;  // default-constructs then updates
  CHECK_EQ(map["three"], 5);
  CHECK_EQ(map.size(), 3U);

  CHECK(map.erase("two"));
  CHECK(!map.erase("two"));
  CHECK(!map.contains("two"));
  CHECK_EQ(map.size(), 2U);
  map.clear();
  CHECK(map.empty());
  CHECK(map.find("one") == nullptr);
}

TEST(hash_map_resizes_and_keeps_every_entry) {
  ChainedHashMap<std::size_t> map(1);  // start as small as possible
  const std::size_t n = 5000;
  const std::size_t* first_value = nullptr;
  for (std::size_t i = 0; i < n; ++i) {
    map.insert_or_assign(std::format("PATTERN_{}", i), i);
    if (i == 0) first_value = map.find("PATTERN_0");
  }
  CHECK_EQ(map.size(), n);
  CHECK(map.bucket_count() >= 8192U);  // doubled repeatedly from 1
  CHECK(map.load_factor() <= ChainedHashMap<std::size_t>::kMaxLoadFactor);
  CHECK(map.max_chain_length() <= 8U);  // chains stay short
  CHECK(map.find("PATTERN_0") == first_value);  // nodes never move on rehash

  bool all_found = true;
  for (std::size_t i = 0; i < n; ++i) {
    const std::size_t* value = map.find(std::format("PATTERN_{}", i));
    all_found = all_found && value != nullptr && *value == i;
  }
  CHECK(all_found);

  std::size_t visited = 0;
  std::size_t total = 0;
  map.for_each([&](const std::string&, const std::size_t& value) {
    ++visited;
    total += value;
  });
  CHECK_EQ(visited, n);
  CHECK_EQ(total, n * (n - 1) / 2);

  // Erase in a scattered order: exercises head, middle and tail of chains.
  bool all_erased = true;
  for (std::size_t i = 0; i < n; ++i) all_erased = all_erased && map.erase(std::format("PATTERN_{}", (i * 7919) % n));
  CHECK(all_erased);
  CHECK(map.empty());
}

TEST(hash_map_copy_move_and_hash_function) {
  ChainedHashMap<std::string> original;
  original.insert_or_assign("a", "apple");
  original.insert_or_assign("b", "banana");
  ChainedHashMap<std::string> copy = original;
  copy.insert_or_assign("a", "avocado");
  CHECK_EQ(*original.find("a"), std::string("apple"));
  CHECK_EQ(*copy.find("a"), std::string("avocado"));

  ChainedHashMap<std::string> moved = std::move(original);
  CHECK_EQ(moved.size(), 2U);
  CHECK(original.empty());                    // NOLINT: moved-from is empty...
  CHECK(original.find("a") == nullptr);       // ...and still safe to query
  original.insert_or_assign("c", "cherry");   // ...and to reuse
  CHECK_EQ(original.size(), 1U);

  using Map = ChainedHashMap<int>;
  CHECK_EQ(Map::hash("BULL_ENGULF_VOL_SPIKE"), Map::hash("BULL_ENGULF_VOL_SPIKE"));
  CHECK(Map::hash("BULL_ENGULF_VOL_SPIKE") != Map::hash("BEAR_ENGULF_VOL_SPIKE"));
  CHECK(Map::hash("") != Map::hash("a"));
}

TEST(pattern_hash_map_accumulates_statistics) {
  PatternHashMap patterns;
  CHECK(patterns.find("BULL_ENGULF_VOL_SPIKE") == nullptr);
  patterns.record("BULL_ENGULF_VOL_SPIKE", 2, {10, "2025-01-02", 0.04});
  patterns.record("BULL_ENGULF_VOL_SPIKE", 2, {25, "2025-02-03", -0.02});
  patterns.record("BULL_ENGULF_VOL_SPIKE", 2, {40, "2025-03-04", 0.01});
  patterns.record("DOJI", 1, {41, "2025-03-05", 0.0});

  CHECK_EQ(patterns.size(), 2U);
  const PatternStats* stats = patterns.find("BULL_ENGULF_VOL_SPIKE");
  CHECK(stats != nullptr);
  CHECK_EQ(stats->count(), 3U);
  CHECK_EQ(stats->wins(), 2U);
  CHECK_EQ(stats->candles(), 2);
  CHECK_NEAR(stats->win_rate(), 2.0 / 3.0, 1e-12);
  CHECK_NEAR(stats->mean(), 0.01, 1e-12);
  CHECK_NEAR(stats->stddev(), 0.03, 1e-12);
  CHECK_NEAR(stats->best(), 0.04, 0);
  CHECK_NEAR(stats->worst(), -0.02, 0);
  CHECK_EQ(stats->occurrences()[1].date, std::string("2025-02-03"));
  CHECK_EQ(stats->occurrences()[2].bar_index, 40U);

  const PatternStats* flat = patterns.find("DOJI");
  CHECK_EQ(flat->wins(), 0U);  // a zero return is not a win
  CHECK_NEAR(flat->stddev(), 0.0, 0);

  const PatternStats none;
  CHECK_NEAR(none.win_rate(), 0.0, 0);
  CHECK_NEAR(none.mean(), 0.0, 0);
}

// ================================================================= RegimeBST

TEST(regime_bst_empty_tree) {
  RegimeBST tree;
  CHECK(tree.empty());
  CHECK_EQ(tree.size(), 0U);
  CHECK_EQ(tree.height(), 0);
  CHECK(tree.is_valid());
  CHECK(tree.range_query(0, 1).empty());
  CHECK_EQ(tree.count_less(1.0), 0U);
  CHECK_NEAR(tree.percentile(1.0), 0.0, 0);
  CHECK(tree.select(0) == nullptr);
  CHECK(!tree.min_key().has_value());
  CHECK(!tree.erase(1.0));
  CHECK_THROWS(tree.insert({std::numeric_limits<double>::quiet_NaN(), 0, 0}), std::invalid_argument);
}

TEST(regime_bst_stays_balanced_on_sorted_input) {
  // Sorted keys are the worst case for a plain BST (it degenerates to a list).
  RegimeBST tree;
  const std::size_t n = 4096;
  for (std::size_t i = 0; i < n; ++i) tree.insert({static_cast<double>(i), i, 0.0});
  CHECK_EQ(tree.size(), n);
  CHECK(tree.is_valid());
  // AVL bound: height <= 1.4405 * log2(n + 2).
  CHECK(tree.height() <= static_cast<int>(1.4405 * std::log2(static_cast<double>(n + 2))));
  CHECK_NEAR(*tree.min_key(), 0.0, 0);
  CHECK_NEAR(*tree.max_key(), static_cast<double>(n - 1), 0);
}

TEST(regime_bst_queries_match_brute_force) {
  Lcg rng(41);
  RegimeBST tree;
  std::vector<double> keys;
  for (std::size_t i = 0; i < 3000; ++i) {
    const double key = std::floor(rng.unit() * 400.0) / 10.0;  // 0.0 .. 39.9 with duplicates
    keys.push_back(key);
    tree.insert({key, i, key > 20.0 ? 0.01 : -0.01});
  }
  CHECK(tree.is_valid());
  std::sort(keys.begin(), keys.end());

  const DynArray<RegimeEntry> ordered = tree.in_order();
  bool sorted = ordered.size() == keys.size();
  for (std::size_t i = 0; sorted && i < keys.size(); ++i) sorted = ordered[i].key == keys[i];
  CHECK(sorted);

  bool ranges_agree = true;
  bool ranks_agree = true;
  for (int trial = 0; trial < 200; ++trial) {
    double lo = rng.unit() * 44.0 - 2.0;
    double hi = rng.unit() * 44.0 - 2.0;
    if (lo > hi) std::swap(lo, hi);
    const auto first = std::lower_bound(keys.begin(), keys.end(), lo);
    const auto last = std::upper_bound(keys.begin(), keys.end(), hi);
    const auto expected = static_cast<std::size_t>(last - first);

    const DynArray<RegimeEntry> found = tree.range_query(lo, hi);
    ranges_agree = ranges_agree && found.size() == expected && tree.count_in_range(lo, hi) == expected;
    for (std::size_t i = 0; ranges_agree && i < found.size(); ++i) {
      ranges_agree = found[i].key == *(first + static_cast<long>(i));  // ascending, in range
    }
    ranks_agree = ranks_agree &&
                  tree.count_less(lo) == static_cast<std::size_t>(first - keys.begin()) &&
                  tree.count_less_equal(hi) == static_cast<std::size_t>(last - keys.begin());
  }
  CHECK(ranges_agree);
  CHECK(ranks_agree);

  bool select_agrees = true;
  for (std::size_t rank = 0; rank < keys.size(); rank += 37) {
    select_agrees = select_agrees && tree.select(rank)->key == keys[rank];
  }
  CHECK(select_agrees);
  CHECK(tree.select(keys.size()) == nullptr);
  CHECK_EQ(tree.count_in_range(5.0, 1.0), 0U);  // inverted range

  const RegimeSummary high = tree.summarize(20.05, 100.0);
  CHECK_EQ(high.wins, high.count);
  CHECK_NEAR(high.mean_return, 0.01, 1e-12);
  CHECK_NEAR(tree.summarize(-5.0, 20.0).win_rate(), 0.0, 0);
}

TEST(regime_bst_percentile_and_duplicates) {
  RegimeBST tree;
  for (const double key : {1.0, 2.0, 2.0, 2.0, 3.0}) tree.insert({key, 0, 0.0});
  CHECK_NEAR(tree.percentile(0.5), 0.0, 0);
  CHECK_NEAR(tree.percentile(2.0), 0.5, 1e-12);  // mid-rank: (1 + 3/2) / 5
  CHECK_NEAR(tree.percentile(9.0), 1.0, 0);
  CHECK_EQ(tree.range_query(2.0, 2.0).size(), 3U);

  CHECK(tree.erase(2.0));
  CHECK_EQ(tree.range_query(2.0, 2.0).size(), 2U);
  CHECK(!tree.erase(2.5));
  CHECK(tree.is_valid());
}

TEST(regime_bst_erase_keeps_invariants) {
  Lcg rng(59);
  RegimeBST tree;
  std::vector<double> keys;
  for (std::size_t i = 0; i < 1500; ++i) {
    keys.push_back(std::floor(rng.unit() * 5000.0));
    tree.insert({keys.back(), i, 0.0});
  }
  bool valid = true;
  for (std::size_t i = 0; i < keys.size(); i += 2) {
    valid = valid && tree.erase(keys[i]);
    if (i % 100 == 0) valid = valid && tree.is_valid();
  }
  CHECK(valid);
  CHECK_EQ(tree.size(), 750U);
  CHECK(tree.is_valid());

  RegimeBST moved = std::move(tree);
  CHECK_EQ(moved.size(), 750U);
  CHECK(tree.empty());  // NOLINT: moved-from state is specified as empty
  moved.clear();
  CHECK(moved.empty());
}

// ==================================================== BinaryHeap / SignalHeap

TEST(binary_heap_orders_by_priority) {
  BinaryHeap<int, std::less<int>> min_heap;
  CHECK_THROWS(min_heap.pop(), std::out_of_range);
  CHECK_THROWS(min_heap.top(), std::out_of_range);
  Lcg rng(3);
  std::vector<int> values;
  for (int i = 0; i < 1000; ++i) {
    values.push_back(static_cast<int>(rng.next() % 500));
    min_heap.push(values.back());
  }
  std::sort(values.begin(), values.end());
  bool ascending = true;
  for (const int expected : values) ascending = ascending && min_heap.pop() == expected;
  CHECK(ascending);
  CHECK(min_heap.empty());

  DynArray<int> unordered{5, 1, 9, 3, 7, 2, 8};
  BinaryHeap<int, std::greater<int>> max_heap(std::move(unordered));  // O(n) heapify
  CHECK_EQ(max_heap.top(), 9);
  CHECK_EQ(max_heap.pop(), 9);
  CHECK_EQ(max_heap.pop(), 8);
  CHECK_EQ(max_heap.size(), 5U);
}

TEST(signal_max_heap_ranks_top_k_by_conviction) {
  const auto make = [](const char* ticker, const char* signature, double conviction,
                       std::size_t matches) {
    Signal signal;
    signal.ticker = ticker;
    signal.signature = signature;
    signal.conviction = conviction;
    signal.matches = matches;
    signal.forecast = conviction > 2.0 ? 0.01 : -0.01;
    return signal;
  };

  SignalMaxHeap heap;
  heap.push(make("AAPL", "DOJI", 1.5, 10));
  heap.push(make("NVDA", "BIG_UP_VOL_SPIKE", 3.2, 20));
  heap.push(make("AMD", "HAMMER", 0.4, 9));
  heap.push(make("MSFT", "GAP_UP", 2.7, 30));
  heap.push(make("SPY", "STAR", 2.7, 45));  // ties with GAP_UP; more matches wins
  CHECK_EQ(heap.top().signature, std::string("BIG_UP_VOL_SPIKE"));

  const DynArray<Signal> top = heap.take_top(3);
  CHECK_EQ(top.size(), 3U);
  CHECK_EQ(top[0].signature, std::string("BIG_UP_VOL_SPIKE"));
  CHECK_EQ(top[1].signature, std::string("STAR"));
  CHECK_EQ(top[2].signature, std::string("GAP_UP"));
  CHECK_EQ(top[0].direction(), 1);
  CHECK_EQ(heap.size(), 2U);
  CHECK_EQ(heap.take_top(10).size(), 2U);  // asking for more than remain
  CHECK(heap.empty());
  CHECK_EQ(make("X", "Y", 1.0, 1).direction(), -1);
  CHECK_EQ(Signal().direction(), 0);
}

// ============================================================== LeadLagGraph

TEST(lead_lag_graph_structure_and_validation) {
  LeadLagGraph graph;
  const std::size_t spy = graph.add_node("SPY");
  const std::size_t nvda = graph.add_node("NVDA");
  CHECK_EQ(graph.add_node("SPY"), spy);  // idempotent
  CHECK_EQ(graph.node_count(), 2U);
  CHECK_EQ(*graph.find("NVDA"), nvda);
  CHECK(!graph.find("TSLA").has_value());
  CHECK_EQ(graph.name(nvda), std::string("NVDA"));

  graph.add_edge(spy, nvda, 0.3, 2, 0.8);
  graph.add_edge(spy, nvda, 0.4, 1, 0.9);  // replaces, does not duplicate
  CHECK_EQ(graph.edge_count(), 1U);
  CHECK_EQ(graph.edges_from(spy).size(), 1U);
  CHECK_NEAR(graph.edges_from(spy)[0].correlation, 0.4, 0);
  CHECK(graph.edges_from(nvda).empty());

  CHECK_THROWS(graph.add_edge(spy, spy, 0.5, 1), std::invalid_argument);
  CHECK_THROWS(graph.add_edge(spy, 7, 0.5, 1), std::invalid_argument);
  CHECK_THROWS(graph.add_edge(spy, nvda, 0.0, 1), std::invalid_argument);
  CHECK_THROWS(graph.add_edge(spy, nvda, 1.5, 1), std::invalid_argument);
  CHECK_THROWS(graph.add_edge(spy, nvda, 0.5, 0), std::invalid_argument);
  CHECK_THROWS(graph.name(9), std::invalid_argument);
  CHECK_THROWS(graph.bfs_hops(9), std::invalid_argument);
}

TEST(lead_lag_graph_bfs) {
  // A -> B -> C -> D is a chain of links; A -> D is a shortcut; E is isolated.
  LeadLagGraph graph;
  const std::size_t a = graph.add_node("A");
  const std::size_t b = graph.add_node("B");
  const std::size_t c = graph.add_node("C");
  const std::size_t d = graph.add_node("D");
  const std::size_t e = graph.add_node("E");
  graph.add_edge(a, b, 0.9, 1, 0.5);
  graph.add_edge(b, c, -0.8, 2, -2.0);
  graph.add_edge(c, d, 0.9, 1, 1.5);
  graph.add_edge(a, d, 0.2, 1, 0.1);
  graph.add_edge(d, a, 0.5, 1, 0.3);  // a cycle must not trap either search

  const DynArray<int> hops = graph.bfs_hops(a);
  CHECK_EQ(hops[a], 0);
  CHECK_EQ(hops[b], 1);
  CHECK_EQ(hops[c], 2);
  CHECK_EQ(hops[d], 1);  // BFS counts edges, so it takes the shortcut
  CHECK_EQ(hops[e], -1);
  CHECK_EQ(graph.bfs_hops(e)[a], -1);  // E leads nobody
}

// ================================================================ CSV loader

TEST(csv_loader_parses_valid_input) {
  std::istringstream input(
      "Date,Open,High,Low,Close,Volume\r\n"
      "2025-01-02, 100.00, 101.50, 99.25, 101.00, 1200000\r\n"
      "\n"
      "2025-01-03,101.00,103.00,100.50,102.75,950000.0\n");
  const CandleList bars = read_candles(input, "inline");
  CHECK_EQ(bars.size(), 2U);
  CHECK_EQ(bars.front().date, std::string("2025-01-02"));
  CHECK_NEAR(bars.front().high, 101.5, 0);
  CHECK_EQ(bars.front().volume, 1200000);
  CHECK_NEAR(bars.back().close, 102.75, 0);
  CHECK_EQ(bars.back().volume, 950000);
  CHECK_NEAR(bars.back().body(), 1.75, 1e-12);
  CHECK_NEAR(bars.back().upper_wick(), 0.25, 1e-12);
  CHECK_NEAR(bars.back().lower_wick(), 0.5, 1e-12);
}

TEST(csv_loader_keeps_only_the_most_recent_bars) {
  std::string text = "Date,Open,High,Low,Close,Volume\n";
  for (std::size_t i = 0; i < 10; ++i) text += std::format("{},1,2,1,{},10\n", date_at(i), 1.0 + 0.1 * static_cast<double>(i));
  std::istringstream input(text);
  const CandleList bars = read_candles(input, "inline", 4);
  CHECK_EQ(bars.size(), 4U);
  CHECK_EQ(bars.front().date, date_at(6));
  CHECK_EQ(bars.back().date, date_at(9));
}

TEST(csv_loader_rejects_malformed_input) {
  const auto parse = [](const std::string& text) {
    std::istringstream input(text);
    return read_candles(input, "bad.csv");
  };
  const std::string header = "Date,Open,High,Low,Close,Volume\n";
  CHECK_THROWS(parse(""), CsvError);
  CHECK_THROWS(parse(header), CsvError);                                         // no rows
  CHECK_THROWS(parse("Date,Open,High,Low,Close\n"), CsvError);                   // 5 columns
  CHECK_THROWS(parse("Day,Open,High,Low,Close,Volume\n"), CsvError);             // wrong header
  CHECK_THROWS(parse(header + "2025-01-02,1,2,1,abc,10\n"), CsvError);           // not a number
  CHECK_THROWS(parse(header + "2025-01-02,1,2,1,1.5\n"), CsvError);              // short row
  CHECK_THROWS(parse(header + "2025-01-02,1,2,1,1.5,10,extra\n"), CsvError);     // long row
  CHECK_THROWS(parse(header + "01/02/2025,1,2,1,1.5,10\n"), CsvError);           // date format
  CHECK_THROWS(parse(header + "2025-13-02,1,2,1,1.5,10\n"), CsvError);           // month 13
  CHECK_THROWS(parse(header + "2025-01-02,1,0.9,0.5,1.5,10\n"), CsvError);       // high < close
  CHECK_THROWS(parse(header + "2025-01-02,1,2,1.2,1.5,10\n"), CsvError);         // low > open
  CHECK_THROWS(parse(header + "2025-01-02,-1,2,1,1.5,10\n"), CsvError);          // negative price
  CHECK_THROWS(parse(header + "2025-01-02,1,2,1,1.5,-5\n"), CsvError);           // negative volume
  CHECK_THROWS(parse(header + "2025-01-03,1,2,1,1.5,10\n2025-01-02,1,2,1,1.5,10\n"), CsvError);
  CHECK_THROWS(parse(header + "2025-01-02,1,2,1,1.5,10\n2025-01-02,1,2,1,1.5,10\n"), CsvError);
  CHECK_THROWS(load_candles("no/such/file.csv"), CsvError);

  try {
    parse(header + "2025-01-02,1,2,1,1.5,10\n2025-01-03,1,2,1,oops,10\n");
    CHECK(false);
  } catch (const CsvError& error) {
    CHECK(contains(error.what(), "bad.csv:3"));  // names the source and line
  }
}

// ================================================================== features

TEST(feature_engine_windows_and_readiness) {
  FeatureConfig config;
  config.window = 5;
  config.atr_window = 3;
  FeatureEngine engine(config);

  // Six quiet bars, then a wide, high-volume breakout bar.
  BarFeatures features;
  for (std::size_t i = 0; i < 6; ++i) {
    const double base = 100.0 + static_cast<double>(i);
    features = engine.update(bar(date_at(i), base, base + 1.0, base - 1.0, base + 0.5, 1000));
    CHECK_EQ(features.ready, i >= 5);
  }
  CHECK_NEAR(features.volume_ratio, 1.0, 1e-12);
  CHECK_NEAR(features.support, 99.0, 1e-12);       // lowest low of bars 0..4
  CHECK_NEAR(features.resistance, 105.0, 1e-12);   // highest high of bars 0..4
  CHECK_NEAR(features.atr, 2.0, 1e-12);            // each bar spans 2.0
  CHECK_EQ(features.high_span, 6U);                // steadily rising highs
  CHECK_EQ(features.low_span, 1U);
  CHECK(!features.next_resistance.has_value());    // at an all-time high
  CHECK_NEAR(*features.next_support, 103.0, 1e-12);

  features = engine.update(bar(date_at(6), 106.0, 112.0, 105.5, 111.0, 3000));
  CHECK(features.ready);
  CHECK_NEAR(features.volume_ratio, 3.0, 1e-12);   // against the prior 5-bar average
  CHECK_NEAR(features.resistance, 106.0, 1e-12);   // prior window only, not this bar
  CHECK_NEAR(features.support, 100.0, 1e-12);
  CHECK_NEAR(features.atr, 2.0, 1e-12);            // prior ATR, not inflated by this bar
  CHECK_EQ(features.high_span, 7U);
  CHECK(features.realized_vol > 0.0);
  CHECK_EQ(engine.bars_seen(), 7U);

  FeatureConfig bad;
  bad.window = 1;
  CHECK_THROWS(FeatureEngine{bad}, std::invalid_argument);
}

TEST(feature_engine_realized_volatility) {
  FeatureConfig config;
  config.window = 4;
  config.atr_window = 2;
  FeatureEngine engine(config);
  BarFeatures features;
  double price = 100.0;
  for (std::size_t i = 0; i < 10; ++i) {  // constant growth -> zero volatility
    features = engine.update(bar(date_at(i), price, price, price, price));
    price *= 1.01;
  }
  CHECK_NEAR(features.realized_vol, 0.0, 1e-9);

  // Alternating +1% / -1% log returns: sample stdev of {+r, -r, +r, -r}.
  FeatureEngine choppy(config);
  price = 100.0;
  for (std::size_t i = 0; i < 9; ++i) {
    features = choppy.update(bar(date_at(i), price, price, price, price));
    price *= i % 2 == 0 ? std::exp(0.01) : std::exp(-0.01);
  }
  CHECK_NEAR(features.realized_vol, 0.01 * std::sqrt(4.0 / 3.0) * std::sqrt(252.0), 1e-9);
}

// =================================================================== encoder

TEST(encoder_classifies_single_candles) {
  const PatternEncoder encoder;
  const double atr = 2.0;
  CHECK(encoder.classify(bar("d", 100.0, 101.0, 99.0, 100.1), atr) == CandleToken::Doji);
  CHECK(encoder.classify(bar("d", 100.0, 100.0, 100.0, 100.0), atr) == CandleToken::Doji);  // no range
  CHECK(encoder.classify(bar("d", 100.0, 100.6, 97.0, 100.5), atr) == CandleToken::Hammer);
  CHECK(encoder.classify(bar("d", 100.5, 104.0, 99.9, 100.0), atr) == CandleToken::Star);
  CHECK(encoder.classify(bar("d", 100.0, 103.2, 99.8, 103.0), atr) == CandleToken::BigUp);
  CHECK(encoder.classify(bar("d", 103.0, 103.2, 99.8, 100.0), atr) == CandleToken::BigDown);
  CHECK(encoder.classify(bar("d", 100.0, 101.2, 99.8, 101.0), atr) == CandleToken::Up);
  CHECK(encoder.classify(bar("d", 101.0, 101.2, 99.8, 100.0), atr) == CandleToken::Down);
  CHECK(encoder.classify(bar("d", 100.0, 103.2, 99.8, 103.0), 0.0) == CandleToken::Up);  // no ATR yet

  CHECK_EQ(token_name(CandleToken::BigDown), std::string_view("BIG_DN"));
  CHECK_EQ(encoder.volume_tag(1.5), std::string_view("VOL_SPIKE"));
  CHECK_EQ(encoder.volume_tag(1.0), std::string_view("VOL_NORM"));
  CHECK_EQ(encoder.volume_tag(0.7), std::string_view("VOL_DRY"));
}

TEST(encoder_emits_named_and_tagged_signatures) {
  const PatternEncoder encoder;
  BarFeatures features;
  features.atr = 2.0;
  features.volume_ratio = 2.2;

  // Bullish engulfing on a volume spike: the example from the project brief.
  const Candle down = bar("d1", 101.0, 101.3, 99.7, 100.0);
  const Candle engulf = bar("d2", 99.8, 101.9, 99.6, 101.6);
  DynArray<Signature> signatures = encoder.encode(engulf, &down, nullptr, features);
  CHECK_EQ(signatures.size(), 4U);  // k = 1 and k = 2, each plain + volume-tagged
  CHECK(has_signature(signatures, "UP", 1));
  CHECK(has_signature(signatures, "UP_VOL_SPIKE", 1));
  CHECK(has_signature(signatures, "BULL_ENGULF", 2));
  CHECK(has_signature(signatures, "BULL_ENGULF_VOL_SPIKE", 2));

  // Mirror image.
  const Candle up = bar("d1", 100.0, 101.3, 99.7, 101.0);
  const Candle bear = bar("d2", 101.2, 101.4, 99.1, 99.4);
  CHECK(has_signature(encoder.encode(bear, &up, nullptr, features), "BEAR_ENGULF_VOL_SPIKE", 2));

  // With no earlier candle only the single-candle keys exist.
  CHECK_EQ(encoder.encode(engulf, nullptr, nullptr, features).size(), 2U);

  // Gap, on a new 20-bar high: gains the BREAKOUT level.
  features.volume_ratio = 1.0;
  features.high_span = 21;
  const Candle gap = bar("d3", 103.0, 104.5, 102.5, 104.0);
  signatures = encoder.encode(gap, &engulf, &down, features);
  CHECK_EQ(signatures.size(), 9U);  // 3 shapes x (plain, volume, breakout)
  CHECK(has_signature(signatures, "GAP_UP", 2));
  CHECK(has_signature(signatures, "GAP_UP_VOL_NORM", 2));
  CHECK(has_signature(signatures, "GAP_UP_BREAKOUT", 2));
  CHECK(has_signature(signatures, "DN>UP>UP", 3));  // direction-only sequence
  CHECK(has_signature(signatures, "UP_BREAKOUT", 1));

  features.high_span = 1;
  features.low_span = 30;
  CHECK_EQ(encoder.breakout_tag(features), std::string_view("BREAKDOWN"));
  features.low_span = 20;  // exactly the threshold is not yet a breakdown
  CHECK_EQ(encoder.breakout_tag(features), std::string_view(""));
}

TEST(encoder_three_candle_patterns_and_list_overload) {
  const PatternEncoder encoder;
  BarFeatures features;
  features.atr = 2.0;

  CandleList soldiers;
  soldiers.push_back(bar(date_at(0), 100.0, 101.2, 99.9, 101.0));
  soldiers.push_back(bar(date_at(1), 100.8, 102.2, 100.7, 102.0));
  soldiers.push_back(bar(date_at(2), 101.8, 103.2, 101.7, 103.0));
  DynArray<Signature> signatures = encoder.encode(soldiers, soldiers.newest(), features);
  CHECK(has_signature(signatures, "THREE_SOLDIERS", 3));
  CHECK(has_signature(signatures, "UP>UP", 2));
  // The first bar of a list has no history to look back on.
  CHECK_EQ(encoder.encode(soldiers, soldiers.begin(), features).size(), 2U);

  CandleList crows;
  crows.push_back(bar(date_at(0), 103.0, 103.1, 101.8, 102.0));
  crows.push_back(bar(date_at(1), 102.2, 102.3, 100.8, 101.0));
  crows.push_back(bar(date_at(2), 101.2, 101.3, 99.8, 100.0));
  CHECK(has_signature(encoder.encode(crows, crows.newest(), features), "THREE_CROWS", 3));

  CandleList morning;
  morning.push_back(bar(date_at(0), 104.0, 104.2, 99.8, 100.0));  // decisive down
  morning.push_back(bar(date_at(1), 99.6, 100.0, 99.0, 99.8));    // small pause
  morning.push_back(bar(date_at(2), 100.2, 103.2, 100.0, 103.0)); // recovers past the midpoint
  CHECK(has_signature(encoder.encode(morning, morning.newest(), features), "MORNING_STAR", 3));

  CandleList evening;
  evening.push_back(bar(date_at(0), 100.0, 104.2, 99.8, 104.0));
  evening.push_back(bar(date_at(1), 104.4, 105.0, 104.0, 104.2));
  evening.push_back(bar(date_at(2), 103.8, 104.0, 100.8, 101.0));
  CHECK(has_signature(encoder.encode(evening, evening.newest(), features), "EVENING_STAR", 3));
}

// ============================================================ universe / panel

TEST(return_panel_aligns_tickers_on_shared_dates) {
  Universe universe;
  universe.add("AAA", closes({100, 110, 121, 133.1, 146.41}));
  CandleList partial;  // misses date_at(1) and date_at(3), has an extra later day
  for (const std::size_t day : {0U, 2U, 4U, 5U}) {
    const double close = 50.0 * static_cast<double>(day + 1);
    partial.push_back(bar(date_at(day), close, close, close, close));
  }
  universe.add("BBB", std::move(partial));

  CHECK_EQ(universe.size(), 2U);
  CHECK_EQ(*universe.index_of("BBB"), 1U);
  CHECK(!universe.index_of("CCC").has_value());
  CHECK_THROWS(universe.add("AAA", closes({1})), std::invalid_argument);
  CHECK_THROWS(universe.add("EMPTY", CandleList()), std::invalid_argument);

  const ReturnPanel panel(universe);
  CHECK_EQ(panel.tickers(), 2U);
  CHECK_EQ(panel.rows(), 3U);  // days 0, 2, 4
  CHECK_EQ(panel.date(1), date_at(2));
  CHECK_EQ(*panel.row_of(date_at(4)), 2U);
  CHECK(!panel.row_of(date_at(1)).has_value());
  CHECK_NEAR(panel.ret(0, 0), 0.0, 0);
  CHECK_NEAR(panel.ret(0, 1), 0.21, 1e-12);   // 100 -> 121 across the skipped day
  CHECK_NEAR(panel.ret(1, 1), 2.0, 1e-12);    // 50 -> 150
  CHECK_NEAR(panel.ret(1, 2), 250.0 / 150.0 - 1.0, 1e-12);

  CHECK_THROWS(Universe::load_directory("no/such/dir"), std::runtime_error);
}

// ================================================================ peer model

namespace {

/// LEAD moves at random; FOLLOW copies 60% of LEAD's move one day later;
/// CHAIN copies 70% of FOLLOW's move two days after that; LONER is noise.
Universe lead_lag_universe(std::size_t days) {
  Lcg rng(77);
  std::vector<double> lead(days), follow(days), chain(days), loner(days);
  for (std::size_t t = 0; t < days; ++t) {
    lead[t] = 0.012 * rng.normal();
    follow[t] = 0.006 * rng.normal() + (t >= 1 ? 0.6 * lead[t - 1] : 0.0);
    chain[t] = 0.004 * rng.normal() + (t >= 2 ? 0.7 * follow[t - 2] : 0.0);
    loner[t] = 0.010 * rng.normal();
  }
  Universe universe;
  universe.add("LEAD", series_from_returns(lead, rng));
  universe.add("FOLLOW", series_from_returns(follow, rng));
  universe.add("CHAIN", series_from_returns(chain, rng));
  universe.add("LONER", series_from_returns(loner, rng));
  return universe;
}

const LeadLagEdge* find_edge(const LeadLagGraph& graph, const char* from, const char* to) {
  const auto source = graph.find(from);
  const auto target = graph.find(to);
  if (!source || !target) return nullptr;
  for (const LeadLagEdge& edge : graph.edges_from(*source)) {
    if (edge.to == *target) return &edge;
  }
  return nullptr;
}

}  // namespace

TEST(peer_model_recovers_planted_lead_lag_structure) {
  const Universe universe = lead_lag_universe(600);
  const ReturnPanel panel(universe);
  const PeerModel peers(universe, panel, panel.rows(), PeerConfig{});
  const LeadLagGraph& graph = peers.graph();
  CHECK_EQ(graph.node_count(), 4U);

  const LeadLagEdge* first = find_edge(graph, "LEAD", "FOLLOW");
  CHECK(first != nullptr);
  if (first != nullptr) {
    CHECK_EQ(first->lag_days, 1);
    CHECK(first->correlation > 0.5);
    CHECK_NEAR(first->beta, 0.6, 0.08);
  }
  const LeadLagEdge* second = find_edge(graph, "FOLLOW", "CHAIN");
  CHECK(second != nullptr);
  if (second != nullptr) {
    CHECK_EQ(second->lag_days, 2);
    CHECK_NEAR(second->beta, 0.7, 0.08);
  }
  // Causality runs one way only, and noise attaches to nothing.
  CHECK(find_edge(graph, "FOLLOW", "LEAD") == nullptr);
  CHECK(find_edge(graph, "CHAIN", "FOLLOW") == nullptr);
  CHECK(graph.edges_from(*graph.find("LONER")).empty());

  const std::size_t lead = *universe.index_of("LEAD");
  const std::size_t follow = *universe.index_of("FOLLOW");
  const std::size_t loner = *universe.index_of("LONER");
  const std::size_t row = panel.rows() - 1;

  // FOLLOW's boost is LEAD's latest move scaled by the fitted beta.
  const PeerBoost boost = peers.boost(follow, row, 5);
  CHECK_EQ(boost.parts.size(), 1U);
  CHECK_EQ(boost.parts[0].leader, lead);
  CHECK_NEAR(boost.parts[0].leader_move, panel.ret(lead, row), 1e-12);
  CHECK_NEAR(boost.total, first->beta * panel.ret(lead, row), 1e-12);

  // CHAIN is led by FOLLOW over a direct edge (lag 2). Every contribution is
  // a direct edge: multi-hop propagation is not modelled yet.
  const PeerBoost chained = peers.boost(*universe.index_of("CHAIN"), row, 5);
  bool saw_follow = false;
  double share_total = 0.0;
  for (const PeerContribution& part : chained.parts) {
    share_total += part.contribution;
    CHECK_EQ(part.path.size(), 2U);
    if (part.leader == follow) saw_follow = part.lag_days == 2;
  }
  CHECK(saw_follow);
  CHECK_NEAR(share_total, chained.total, 1e-12);  // shares add up to the boost

  CHECK(peers.boost(lead, row, 5).parts.empty());   // nobody leads the leader
  CHECK_NEAR(peers.boost(loner, row, 5).total, 0.0, 0);
  CHECK_NEAR(peers.boost(follow, panel.rows() + 5, 5).total, 0.0, 0);  // out-of-range row
  CHECK_NEAR(peers.boost(follow, 0, 5).total, 0.0, 0);                 // no history yet
}

TEST(peer_model_respects_fit_window_and_horizon) {
  const Universe universe = lead_lag_universe(600);
  const ReturnPanel panel(universe);

  // Too little data: nothing is significant, so no edges at all.
  const PeerModel starved(universe, panel, 30, PeerConfig{});
  CHECK_EQ(starved.graph().edge_count(), 0U);
  CHECK_EQ(starved.fit_rows(), 30U);

  // A lag-2 influence cannot have arrived within a 1-day horizon beyond the
  // one leader day already in the pipe.
  const PeerModel peers(universe, panel, panel.rows(), PeerConfig{});
  const std::size_t chain = *universe.index_of("CHAIN");
  const std::size_t follow = *universe.index_of("FOLLOW");
  const std::size_t row = panel.rows() - 1;
  for (const PeerContribution& part : peers.boost(chain, row, 1).parts) {
    if (part.leader == follow) CHECK_NEAR(part.leader_move, panel.ret(follow, row - 1), 1e-12);
  }
  for (const PeerContribution& part : peers.boost(chain, row, 5).parts) {
    if (part.leader == follow) {
      const double two_days = (1.0 + panel.ret(follow, row - 1)) * (1.0 + panel.ret(follow, row)) - 1.0;
      CHECK_NEAR(part.leader_move, two_days, 1e-12);
    }
  }
}

// ======================================================= model and forecaster

TEST(score_pattern_shrinks_and_scales) {
  PatternStats baseline;
  for (int i = 0; i < 100; ++i) baseline.add({0, "", i % 2 == 0 ? 0.03 : -0.01});  // mean +1%
  PatternStats pattern;
  for (int i = 0; i < 8; ++i) pattern.add({0, "", i % 2 == 0 ? 0.07 : 0.03});      // mean +5%

  const Score score = score_pattern(pattern, baseline, 0.0, 8.0);
  CHECK_NEAR(score.forecast, 0.03, 1e-12);  // halfway between 5% and the 1% baseline
  CHECK(score.conviction > 0.0);

  const Score boosted = score_pattern(pattern, baseline, 0.01, 8.0);
  CHECK_NEAR(boosted.forecast, 0.04, 1e-12);
  CHECK(boosted.conviction > score.conviction);

  const Score unshrunk = score_pattern(pattern, baseline, 0.0, 0.0);
  CHECK_NEAR(unshrunk.forecast, 0.05, 1e-12);

  CHECK_NEAR(score_pattern(PatternStats(), baseline, 0.02, 8.0).conviction, 0.0, 0);

  const Signal signal = make_signal("NVDA", "HAMMER", pattern, baseline, -0.05, 8.0);
  CHECK_EQ(signal.matches, 8U);
  CHECK_NEAR(signal.win_rate, 1.0, 0);
  CHECK_NEAR(signal.expected_return, 0.05, 1e-12);
  CHECK_EQ(signal.direction(), -1);  // the peer boost outweighs the pattern
}

TEST(ticker_model_trains_without_look_ahead) {
  Lcg rng(101);
  std::vector<double> returns(260);
  for (double& r : returns) r = 0.012 * rng.normal() + 0.0005;
  Universe universe;
  universe.add("TEST", series_from_returns(returns, rng));

  const EngineConfig config;
  const int horizon = 5;
  const TickerModel model(universe.at(0), horizon, config);

  const std::size_t bars = 260;
  const std::size_t warmup = config.features.window;
  // Every bar after the warm-up is a setup; all but the last `horizon` have matured.
  const std::size_t matured = bars - warmup - static_cast<std::size_t>(horizon);
  CHECK_EQ(model.baseline().count(), matured);
  CHECK_EQ(model.volatility_index().size(), matured);
  CHECK_EQ(model.volume_index().size(), matured);
  CHECK(model.volatility_index().is_valid());
  CHECK(model.volume_index().is_valid());
  CHECK_EQ(model.latest().index, bars - 1);
  CHECK_EQ(model.latest().candle.date, date_at(bars - 1));
  CHECK(!model.latest().signatures.empty());

  // No statistic may rest on an outcome that lies beyond the last bar.
  bool no_look_ahead = true;
  std::size_t plain_single_candle = 0;
  model.patterns().for_each([&](const std::string& signature, const PatternStats& stats) {
    for (const Occurrence& occurrence : stats.occurrences()) {
      no_look_ahead = no_look_ahead && occurrence.bar_index + static_cast<std::size_t>(horizon) < bars &&
                      occurrence.bar_index >= warmup;
    }
    // The seven plain single-candle keys partition the setups exactly.
    for (const char* token : {"DOJI", "HAMMER", "STAR", "BIG_UP", "BIG_DN", "UP", "DN"}) {
      if (signature == token) plain_single_candle += stats.count();
    }
  });
  CHECK(no_look_ahead);
  CHECK_EQ(plain_single_candle, matured);

  // Recorded outcomes are the list's forward returns.
  const Occurrence& first = model.baseline().occurrences()[0];
  CHECK_EQ(first.bar_index, warmup);
  const auto first_bar = model.bars().ahead(model.bars().begin(), warmup);
  CHECK_NEAR(first.forward_return, *model.bars().forward_return(first_bar, 5), 1e-15);

  CHECK_THROWS(TickerModel(universe.at(0), 0, config), std::invalid_argument);
  Universe tiny;
  tiny.add("TINY", closes({1, 2, 3, 4, 5}));
  CHECK_THROWS(TickerModel(tiny.at(0), 1, config), std::runtime_error);
}

TEST(ticker_model_longer_history_only_adds_outcomes) {
  // Statistics built from the first 200 bars must be a prefix of those built
  // from all 260: later bars may add occurrences but never change earlier ones.
  Lcg rng(5);
  std::vector<double> returns(260);
  for (double& r : returns) r = 0.015 * rng.normal();
  Lcg wick_rng_a(9);
  Lcg wick_rng_b(9);
  Universe full;
  full.add("X", series_from_returns(returns, wick_rng_a));
  Universe truncated;
  truncated.add("X", series_from_returns(std::vector<double>(returns.begin(), returns.begin() + 200), wick_rng_b));

  const EngineConfig config;
  const TickerModel long_model(full.at(0), 3, config);
  const TickerModel short_model(truncated.at(0), 3, config);

  bool is_prefix = true;
  short_model.patterns().for_each([&](const std::string& signature, const PatternStats& early) {
    const PatternStats* late = long_model.patterns().find(signature);
    is_prefix = is_prefix && late != nullptr && late->count() >= early.count();
    for (std::size_t i = 0; is_prefix && i < early.count(); ++i) {
      is_prefix = late->occurrences()[i].bar_index == early.occurrences()[i].bar_index &&
                  late->occurrences()[i].forward_return == early.occurrences()[i].forward_return;
    }
  });
  CHECK(is_prefix);
}

TEST(forecaster_end_to_end_on_bundled_data) {
  Forecaster forecaster(Universe::load_directory(data_dir()));
  CHECK_EQ(forecaster.universe().size(), 5U);
  CHECK_EQ(forecaster.default_ticker(), std::string("NVDA"));
  for (const char* ticker : {"AAPL", "AMD", "MSFT", "NVDA", "SPY"}) {
    const auto index = forecaster.universe().index_of(ticker);
    CHECK(index.has_value());
    if (index) CHECK_EQ(forecaster.universe().at(*index).bars.size(), 500U);
  }
  CHECK_EQ(forecaster.panel().rows(), 500U);

  ForecastParams params;
  params.ticker = "NVDA";
  params.horizon = 5;
  params.top_k = 5;
  const ForecastReport report = forecaster.forecast(params);

  CHECK_EQ(report.as_of, std::string("2026-11-13"));
  CHECK_EQ(report.bars, 500U);
  CHECK_EQ(report.baseline_count, 475U);  // 500 - 20 warm-up - 5 unmatured
  CHECK(report.features.ready);
  CHECK(report.features.realized_vol > 0.05 && report.features.realized_vol < 2.0);
  CHECK(report.features.support <= report.features.resistance);
  CHECK(report.volatility_percentile >= 0.0 && report.volatility_percentile <= 1.0);
  CHECK(report.volume_percentile >= 0.0 && report.volume_percentile <= 1.0);
  CHECK(report.similar_volatility.count > 0);
  CHECK(report.similar_volatility.count <= report.baseline_count);

  CHECK(!report.signals.empty());
  CHECK(report.signals.size() <= params.top_k);
  CHECK(report.thin_signatures <= report.active_signatures);
  for (std::size_t i = 0; i < report.signals.size(); ++i) {
    const Signal& signal = report.signals[i];
    CHECK_EQ(signal.ticker, std::string("NVDA"));
    CHECK(signal.matches >= params.min_matches);
    CHECK(signal.win_rate >= 0.0 && signal.win_rate <= 1.0);
    CHECK(signal.candles >= 1 && signal.candles <= 3);
    CHECK_NEAR(signal.peer_boost, report.peer_boost.total, 1e-15);
    CHECK(signal.conviction >= 0.0);
    if (i > 0) CHECK(report.signals[i - 1].conviction >= signal.conviction);  // ranked
  }

  // The model is cached per (ticker, horizon) and rebuilt when the horizon changes.
  const TickerModel* first = &forecaster.model(params);
  CHECK(first == &forecaster.model(params));
  CHECK_EQ(first->horizon(), 5);
  params.horizon = 1;
  CHECK_EQ(forecaster.model(params).horizon(), 1);
  CHECK_EQ(forecaster.model(params).baseline().count(), 479U);
}

TEST(forecaster_finds_the_lead_lag_structure_in_bundled_data) {
  Forecaster forecaster(Universe::load_directory(data_dir()));
  const LeadLagGraph& graph = forecaster.peers().graph();
  CHECK_EQ(graph.node_count(), 5U);

  // The four relationships the generator plants (see tools/generate_data.cpp).
  const struct {
    const char* leader;
    const char* follower;
    int lag;
  } planted[] = {{"NVDA", "AMD", 1}, {"MSFT", "AAPL", 1}, {"SPY", "MSFT", 1}, {"SPY", "NVDA", 2}};
  for (const auto& expected : planted) {
    const LeadLagEdge* edge = find_edge(graph, expected.leader, expected.follower);
    CHECK(edge != nullptr);
    if (edge != nullptr) {
      CHECK_EQ(edge->lag_days, expected.lag);
      CHECK(edge->correlation > 0.0);
    }
  }
  CHECK(find_edge(graph, "AMD", "NVDA") == nullptr);  // not the other way round

  ForecastParams params;
  params.ticker = "AMD";
  const ForecastReport report = forecaster.forecast(params);
  bool nvda_leads_amd = false;
  for (const PeerContribution& part : report.peer_boost.parts) {
    nvda_leads_amd = nvda_leads_amd || graph.name(part.leader) == "NVDA";
  }
  CHECK(nvda_leads_amd);
}

TEST(forecaster_scan_patterns_and_validation) {
  Forecaster forecaster(Universe::load_directory(data_dir()));
  ForecastParams params;
  params.ticker = "MSFT";
  params.top_k = 7;

  const DynArray<Signal> scan = forecaster.scan_universe(params);
  CHECK(!scan.empty());
  CHECK(scan.size() <= 7U);
  for (std::size_t i = 1; i < scan.size(); ++i) CHECK(scan[i - 1].conviction >= scan[i].conviction);

  const auto with = [&](const std::function<void(ForecastParams&)>& change) {
    ForecastParams changed = params;
    change(changed);
    return changed;
  };
  CHECK_THROWS(forecaster.validate(with([](ForecastParams& p) { p.ticker = "TSLA"; })), std::invalid_argument);
  CHECK_THROWS(forecaster.validate(with([](ForecastParams& p) { p.horizon = 0; })), std::invalid_argument);
  CHECK_THROWS(forecaster.validate(with([](ForecastParams& p) { p.horizon = 61; })), std::invalid_argument);
  CHECK_THROWS(forecaster.validate(with([](ForecastParams& p) { p.top_k = 0; })), std::invalid_argument);
  CHECK_THROWS(forecaster.validate(with([](ForecastParams& p) { p.min_matches = 0; })), std::invalid_argument);
  CHECK_THROWS(forecaster.forecast(with([](ForecastParams& p) { p.ticker = ""; })), std::invalid_argument);
  CHECK_THROWS(Forecaster{Universe()}, std::invalid_argument);

  // A min-matches bar nothing can clear yields an empty, not a broken, table.
  const ForecastReport strict = forecaster.forecast(with([](ForecastParams& p) { p.min_matches = 100000; }));
  CHECK(strict.signals.empty());
  CHECK_EQ(strict.thin_signatures, strict.active_signatures);
}

TEST(forecaster_lookback_uses_a_sliding_window_of_history) {
  Forecaster forecaster(Universe::load_directory(data_dir(), 150));
  CHECK_EQ(forecaster.universe().at(0).bars.size(), 150U);
  CHECK_EQ(forecaster.universe().at(0).bars.back().date, std::string("2026-11-13"));
  ForecastParams params;
  params.ticker = "SPY";
  const ForecastReport report = forecaster.forecast(params);
  CHECK_EQ(report.bars, 150U);
  CHECK_EQ(report.baseline_count, 125U);
  CHECK_EQ(report.as_of, std::string("2026-11-13"));
}

// ======================================================================= CLI

TEST(cli_parses_flags) {
  {
    const char* argv[] = {"signal-forecaster", "--ticker", "nvda", "--horizon", "5", "--top-k=3",
                          "-m", "12", "--data", "elsewhere", "--lookback=250"};
    const CliOptions options = parse_cli(11, argv);
    CHECK_EQ(*options.ticker, std::string("NVDA"));  // upper-cased
    CHECK_EQ(*options.horizon, 5);
    CHECK_EQ(*options.top_k, 3U);
    CHECK_EQ(*options.min_matches, 12U);
    CHECK_EQ(options.data_dir, std::string("elsewhere"));
    CHECK_EQ(options.lookback, 250U);
    CHECK(!options.scan_all);
  }
  {
    const char* argv[] = {"signal-forecaster"};
    const CliOptions options = parse_cli(1, argv);
    CHECK(!options.scan_all);  // no arguments -> one forecast for the default ticker
    CHECK(!options.ticker.has_value());
    CHECK_EQ(options.data_dir, std::string("data"));
  }
  {
    const char* argv[] = {"signal-forecaster", "--scan", "--help", "--version"};
    const CliOptions options = parse_cli(4, argv);
    CHECK(options.scan_all && options.show_help && options.show_version);
  }
  const auto fails = [](std::vector<const char*> args) {
    args.insert(args.begin(), "signal-forecaster");
    try {
      parse_cli(static_cast<int>(args.size()), args.data());
    } catch (const std::invalid_argument&) {
      return true;
    }
    return false;
  };
  CHECK(fails({"--bogus"}));
  CHECK(fails({"--interactive"}));  // the REPL is not part of this checkpoint
  CHECK(fails({"-i"}));
  CHECK(fails({"--horizon"}));          // missing value
  CHECK(fails({"--horizon", "five"}));  // not a number
  CHECK(fails({"--horizon", "5x"}));
  CHECK(fails({"--top-k", "-1"}));
  CHECK(fails({"--scan=yes"}));
  CHECK(fails({"--ticker", ""}));
  CHECK(fails({"stray"}));
  CHECK(contains(usage_text(), "--horizon"));
  CHECK(!contains(usage_text(), "interactive"));
}

TEST(reports_render_without_a_peer_graph) {
  // A single-ticker universe has no peers; every report must still render.
  Lcg rng(303);
  std::vector<double> returns(180);
  for (double& r : returns) r = 0.01 * rng.normal();
  Universe universe;
  universe.add("SOLO", series_from_returns(returns, rng));
  Forecaster forecaster(std::move(universe));
  CHECK_EQ(forecaster.default_ticker(), std::string("SOLO"));

  ForecastParams params;
  params.ticker = "SOLO";
  params.horizon = 2;
  std::ostringstream out;
  print_forecast(out, forecaster, params);
  print_universe_scan(out, forecaster, params);
  const std::string text = out.str();
  CHECK(contains(text, "no ticker leads it strongly enough"));
  CHECK(contains(text, "nobody"));
  CHECK_NEAR(forecaster.forecast(params).peer_boost.total, 0.0, 0);
}

// ====================================================================== main

int main() {
  int failed_cases = 0;
  for (const test::Case& test_case : test::registry()) {
    const int before = test::failures;
    try {
      test_case.run();
    } catch (const std::exception& error) {
      test::report_failure("(uncaught)", 0, std::string("exception: ") + error.what());
    }
    const bool passed = test::failures == before;
    if (!passed) ++failed_cases;
    std::cout << (passed ? "  ok    " : "  FAIL  ") << test_case.name << '\n';
  }
  std::cout << '\n'
            << test::registry().size() - static_cast<std::size_t>(failed_cases) << '/'
            << test::registry().size() << " tests passed, " << test::checks << " checks, "
            << test::failures << " failures\n";
  return test::failures == 0 ? 0 : 1;
}
