// Deterministic generator for the synthetic OHLCV files in data/.
//
//   build/generate_data [output_dir]        (or: make data)
//
// The series are NOT market data. They are simulated so the forecaster has
// structure to discover, and that structure is documented here:
//
//  * Regimes. One market factor moves through scripted bull / bear / chop
//    segments with different drift and volatility; every ticker loads on it.
//  * Sector. NVDA and AMD share a second (semiconductor) factor.
//  * Lead-lag. Part of a leader's return shows up in a follower later:
//        NVDA -> AMD  (1 day)     MSFT -> AAPL (1 day)
//        SPY  -> MSFT (1 day)     SPY  -> NVDA (2 days)
//  * Planted candle patterns. Each ticker occasionally prints an event
//    candle whose next few sessions drift in a known direction:
//        accumulation   big up candle on a volume spike  -> drifts up
//        distribution   big down candle on a volume spike -> drifts down
//        hammer         long lower wick on heavy volume   -> drifts up
//        shooting star  long upper wick on heavy volume   -> drifts down
//        bull engulfing engulfs a down candle on volume   -> drifts up
//        bear engulfing engulfs an up candle on volume    -> drifts down
//
// Output is identical on every platform: the only randomness is the fully
// specified std::mt19937_64 stream, turned into normals by Box-Muller here
// rather than by the implementation-defined std::normal_distribution.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <fstream>
#include <iostream>
#include <numbers>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

// ---------------------------------------------------------------- randomness

class Rng {
 public:
  explicit Rng(std::uint64_t seed) : engine_(seed) {}

  /// Uniform in (0, 1).
  double uniform() {
    return (static_cast<double>(engine_() >> 11) + 0.5) * (1.0 / 9007199254740992.0);
  }

  /// Standard normal via Box-Muller.
  double normal() {
    if (has_spare_) {
      has_spare_ = false;
      return spare_;
    }
    const double radius = std::sqrt(-2.0 * std::log(uniform()));
    const double angle = 2.0 * std::numbers::pi * uniform();
    spare_ = radius * std::sin(angle);
    has_spare_ = true;
    return radius * std::cos(angle);
  }

 private:
  std::mt19937_64 engine_;
  double spare_ = 0.0;
  bool has_spare_ = false;
};

// ------------------------------------------------------------------ calendar

/// Days since 1970-01-01 for a proleptic Gregorian date (Howard Hinnant's
/// days_from_civil).
long days_from_civil(int y, int m, int d) {
  y -= m <= 2;
  const long era = (y >= 0 ? y : y - 399) / 400;
  const long yoe = y - era * 400;
  const long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + doe - 719468;
}

std::string civil_from_days(long z) {
  z += 719468;
  const long era = (z >= 0 ? z : z - 146096) / 146097;
  const long doe = z - era * 146097;
  const long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const long mp = (5 * doy + 2) / 153;
  const long d = doy - (153 * mp + 2) / 5 + 1;
  const long m = mp < 10 ? mp + 3 : mp - 9;
  const long y = yoe + era * 400 + (m <= 2 ? 1 : 0);
  return std::format("{:04}-{:02}-{:02}", y, m, d);
}

/// Weekdays from 2024-11-18 to 2026-11-13 minus US market holidays: 500 sessions.
std::vector<std::string> trading_days() {
  static const std::array<const char*, 20> kHolidays = {
      "2024-11-28", "2024-12-25", "2025-01-01", "2025-01-20", "2025-02-17",
      "2025-04-18", "2025-05-26", "2025-06-19", "2025-07-04", "2025-09-01",
      "2025-11-27", "2025-12-25", "2026-01-01", "2026-01-19", "2026-02-16",
      "2026-04-03", "2026-05-25", "2026-06-19", "2026-07-03", "2026-09-07"};
  std::vector<std::string> days;
  const long first = days_from_civil(2024, 11, 18);
  const long last = days_from_civil(2026, 11, 13);
  for (long day = first; day <= last; ++day) {
    const long weekday = ((day % 7) + 11) % 7;  // 0 = Sunday (1970-01-01 was a Thursday)
    if (weekday == 0 || weekday == 6) continue;
    const std::string date = civil_from_days(day);
    if (std::find(kHolidays.begin(), kHolidays.end(), date) != kHolidays.end()) continue;
    days.push_back(date);
  }
  return days;
}

// -------------------------------------------------------------------- market

struct Regime {
  const char* name;
  std::size_t sessions;
  double drift;       // market factor mean per session
  double volatility;  // market factor stdev per session
  double volume;      // volume multiplier
};

// Scripted so the regimes are easy to point at on a chart.
constexpr std::array<Regime, 7> kRegimes = {{
    {"bull", 120, +0.0011, 0.0075, 1.00},
    {"bear", 55, -0.0020, 0.0145, 1.30},
    {"chop", 65, +0.0001, 0.0100, 1.05},
    {"bull", 130, +0.0011, 0.0075, 1.00},
    {"bear", 45, -0.0020, 0.0145, 1.30},
    {"chop", 35, +0.0001, 0.0100, 1.05},
    {"bull", 50, +0.0011, 0.0075, 1.00},
}};

const Regime& regime_on(std::size_t session) {
  std::size_t end = 0;
  for (const Regime& regime : kRegimes) {
    end += regime.sessions;
    if (session < end) return regime;
  }
  return kRegimes.back();
}

enum Ticker : std::size_t { SPY, MSFT, AAPL, NVDA, AMD, kTickerCount };

struct Lead {
  Ticker leader;
  std::size_t lag;
  double weight;  // share of the leader's return passed on
};

struct Spec {
  const char* name;
  double start_price;
  double market_beta;
  double sector_beta;  // loading on the semiconductor factor
  double idio_vol;     // idiosyncratic stdev per session in a calm market
  double typical_vol;  // approximate total stdev per session; scales events and wicks
  double base_volume;
  double event_rate;   // scales how often planted events fire
  std::vector<Lead> leads;
};

const std::array<Spec, kTickerCount> kSpecs = {{
    {"SPY", 590.0, 1.00, 0.0, 0.0012, 0.0100, 62e6, 0.5, {}},
    {"MSFT", 415.0, 1.05, 0.0, 0.0095, 0.0145, 21e6, 1.0, {{SPY, 1, 0.40}}},
    {"AAPL", 228.0, 1.00, 0.0, 0.0100, 0.0150, 54e6, 1.0, {{MSFT, 1, 0.38}}},
    {"NVDA", 140.0, 1.50, 1.0, 0.0170, 0.0270, 205e6, 1.0, {{SPY, 2, 0.90}}},
    {"AMD", 138.0, 1.40, 0.8, 0.0180, 0.0290, 44e6, 1.0, {{NVDA, 1, 0.42}}},
}};

constexpr double kSectorVol = 0.0110;
constexpr std::uint64_t kDefaultSeed = 217;

struct Bar {
  double open, high, low, close;
  long long volume;
};

enum class Shape { Ordinary, Marubozu, Hammer, Star, BullEngulfing, BearEngulfing };

struct EventState {
  int drift_sessions = 0;  // sessions of follow-through still to come
  double drift = 0.0;      // per-session drift during follow-through
};

double round_cents(double price) { return std::round(price * 100.0) / 100.0; }

/// Builds the session's candle from its close-to-close return and shape.
Bar make_bar(const Spec& spec, const Bar& previous, double ret, Shape shape, double volume_boost,
             double regime_volume, Rng& rng) {
  const double sigma = spec.typical_vol;
  const double prior = previous.close;
  double open = 0.0;
  double close = prior * (1.0 + ret);
  double upper = 0.0;
  double lower = 0.0;

  switch (shape) {
    case Shape::Ordinary:
      // Part of the move happens overnight; both wicks are noise.
      open = prior * (1.0 + 0.30 * ret + 0.20 * sigma * rng.normal());
      upper = prior * 0.35 * sigma * std::fabs(rng.normal());
      lower = prior * 0.35 * sigma * std::fabs(rng.normal());
      break;
    case Shape::Marubozu:
      // Opens near the prior close and trends all session: a full body.
      open = prior * (1.0 + 0.08 * ret + 0.04 * sigma * rng.normal());
      upper = prior * 0.08 * sigma * std::fabs(rng.normal());
      lower = prior * 0.08 * sigma * std::fabs(rng.normal());
      break;
    case Shape::Hammer: {
      const double body = prior * sigma * (0.25 + 0.20 * rng.uniform());
      open = close - body;
      lower = body * (2.6 + 1.2 * rng.uniform());
      upper = body * 0.15 * rng.uniform();
      break;
    }
    case Shape::Star: {
      const double body = prior * sigma * (0.25 + 0.20 * rng.uniform());
      open = close + body;
      upper = body * (2.6 + 1.2 * rng.uniform());
      lower = body * 0.15 * rng.uniform();
      break;
    }
    case Shape::BullEngulfing:
      // Opens below the prior (down) candle's close and closes above its open.
      open = previous.close * (1.0 - sigma * (0.05 + 0.15 * rng.uniform()));
      close = previous.open * (1.0 + sigma * (0.15 + 0.50 * rng.uniform()));
      upper = prior * 0.10 * sigma * std::fabs(rng.normal());
      lower = prior * 0.10 * sigma * std::fabs(rng.normal());
      break;
    case Shape::BearEngulfing:
      // Mirror image: opens above the prior (up) candle's close, closes below its open.
      open = previous.close * (1.0 + sigma * (0.05 + 0.15 * rng.uniform()));
      close = previous.open * (1.0 - sigma * (0.15 + 0.50 * rng.uniform()));
      upper = prior * 0.10 * sigma * std::fabs(rng.normal());
      lower = prior * 0.10 * sigma * std::fabs(rng.normal());
      break;
  }

  Bar bar{};
  bar.open = round_cents(open);
  bar.close = round_cents(close);
  bar.high = std::max({round_cents(std::max(open, close) + upper), bar.open, bar.close});
  bar.low = std::min({round_cents(std::min(open, close) - lower), bar.open, bar.close});
  bar.low = std::max(bar.low, 0.01);

  // Volume rises with the size of the move, the regime and any event.
  const double realised = std::fabs(bar.close / prior - 1.0);
  const double surprise = std::max(0.0, realised / sigma - 1.0);
  const double volume = spec.base_volume * std::exp(0.22 * rng.normal()) * (1.0 + 0.35 * surprise) *
                        regime_volume * volume_boost;
  bar.volume = std::llround(volume / 100.0) * 100;
  return bar;
}

void write_csv(const std::string& path, const std::vector<std::string>& dates,
               const std::vector<Bar>& bars) {
  std::ofstream out(path);
  if (!out) throw std::runtime_error("cannot write " + path);
  out << "Date,Open,High,Low,Close,Volume\n";
  for (std::size_t i = 0; i < bars.size(); ++i) {
    out << std::format("{},{:.2f},{:.2f},{:.2f},{:.2f},{}\n", dates[i], bars[i].open, bars[i].high,
                       bars[i].low, bars[i].close, bars[i].volume);
  }
}

}  // namespace

int main(int argc, char* argv[]) {
  const std::string output_dir = argc > 1 ? argv[1] : "data";
  // An alternative seed is only useful for experiments; data/ uses kDefaultSeed.
  const std::uint64_t seed = argc > 2 ? std::stoull(argv[2]) : kDefaultSeed;
  const std::vector<std::string> dates = trading_days();
  const std::size_t sessions = dates.size();

  Rng factor_rng(seed);
  std::vector<Rng> ticker_rng;
  for (std::size_t i = 0; i < kTickerCount; ++i) ticker_rng.emplace_back(seed * 1000 + i + 1);

  std::array<std::vector<double>, kTickerCount> returns;
  std::array<std::vector<Bar>, kTickerCount> bars;
  std::array<EventState, kTickerCount> events;
  for (std::size_t i = 0; i < kTickerCount; ++i) {
    returns[i].assign(sessions, 0.0);
    bars[i].reserve(sessions);
  }

  for (std::size_t t = 0; t < sessions; ++t) {
    const Regime& regime = regime_on(t);
    const double stress = regime.volatility / 0.0100;  // scales every noise source
    const double market = regime.drift + regime.volatility * factor_rng.normal();
    const double sector = kSectorVol * stress * factor_rng.normal();

    for (std::size_t i = 0; i < kTickerCount; ++i) {
      const Spec& spec = kSpecs[i];
      Rng& rng = ticker_rng[i];
      EventState& event = events[i];
      const double sigma = spec.typical_vol;

      double ret = spec.market_beta * market + spec.sector_beta * sector +
                   spec.idio_vol * stress * rng.normal();
      for (const Lead& lead : spec.leads) {
        if (t >= lead.lag) ret += lead.weight * returns[lead.leader][t - lead.lag];
      }
      // A planted event's follow-through runs to completion before the next
      // event may start, so the effects never cancel each other out.
      const bool following_through = event.drift_sessions > 0;
      if (following_through) {
        ret += event.drift;
        --event.drift_sessions;
      }

      Shape shape = Shape::Ordinary;
      double volume_boost = 1.0;
      if (t == 0) {
        // Session 0 only anchors the series at its starting price.
        ret = 0.0;
      } else if (!following_through) {
        // Bullish and bearish events are mirror images, so they add structure
        // without adding drift.
        const double draw = rng.uniform() / spec.event_rate;
        const Bar& previous = bars[i].back();
        const double previous_body = (previous.close - previous.open) / previous.close;
        if (draw < 0.040) {  // accumulation
          ret = sigma * (1.7 + 0.6 * std::fabs(rng.normal()));
          shape = Shape::Marubozu;
          volume_boost = 2.2 + 0.6 * rng.uniform();
          event = {4, +0.45 * sigma};
        } else if (draw < 0.080) {  // distribution
          ret = -sigma * (1.7 + 0.6 * std::fabs(rng.normal()));
          shape = Shape::Marubozu;
          volume_boost = 2.2 + 0.6 * rng.uniform();
          event = {4, -0.45 * sigma};
        } else if (draw < 0.110) {  // hammer
          ret = +0.20 * sigma * rng.uniform();
          shape = Shape::Hammer;
          volume_boost = 2.1 + 0.5 * rng.uniform();
          event = {3, +0.50 * sigma};
        } else if (draw < 0.140) {  // shooting star
          ret = -0.20 * sigma * rng.uniform();
          shape = Shape::Star;
          volume_boost = 2.1 + 0.5 * rng.uniform();
          event = {3, -0.50 * sigma};
        } else if (draw < 0.180 && previous_body < -0.3 * sigma) {  // bullish engulfing
          shape = Shape::BullEngulfing;  // sets its own close from the prior candle
          volume_boost = 2.1 + 0.5 * rng.uniform();
          event = {3, +0.45 * sigma};
        } else if (draw < 0.180 && previous_body > +0.3 * sigma) {  // bearish engulfing
          shape = Shape::BearEngulfing;
          volume_boost = 2.1 + 0.5 * rng.uniform();
          event = {3, -0.45 * sigma};
        }
      }

      const Bar anchor{spec.start_price, spec.start_price, spec.start_price, spec.start_price, 0};
      const Bar& previous = t == 0 ? anchor : bars[i].back();
      const Bar bar = make_bar(spec, previous, ret, shape, volume_boost, regime.volume, rng);
      returns[i][t] = bar.close / previous.close - 1.0;  // what followers will see
      bars[i].push_back(bar);
    }
  }

  for (std::size_t i = 0; i < kTickerCount; ++i) {
    const std::string path = output_dir + "/" + kSpecs[i].name + ".csv";
    write_csv(path, dates, bars[i]);
    std::cout << path << ": " << sessions << " sessions, " << dates.front() << " .. "
              << dates.back() << ", close " << bars[i].front().close << " -> "
              << bars[i].back().close << '\n';
  }
  return 0;
}
