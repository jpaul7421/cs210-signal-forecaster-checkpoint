#include "report.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <optional>
#include <ostream>
#include <string>

namespace sf {

namespace {

constexpr std::size_t kRuleWidth = 96;

std::string rule(char fill = '-') { return std::string(kRuleWidth, fill); }

/// 0.0123 -> "+1.23"
std::string signed_percent(double fraction, int decimals = 2) {
  return std::format("{:+.{}f}", fraction * 100.0, decimals);
}

std::string percent(double fraction, int decimals = 1) {
  return std::format("{:.{}f}", fraction * 100.0, decimals);
}

/// 0.713 -> "71st"
std::string ordinal_percentile(double fraction) {
  const int value = static_cast<int>(std::lround(std::clamp(fraction, 0.0, 1.0) * 100.0));
  const int last_two = value % 100;
  const char* suffix = "th";
  if (last_two < 11 || last_two > 13) {
    switch (value % 10) {
      case 1: suffix = "st"; break;
      case 2: suffix = "nd"; break;
      case 3: suffix = "rd"; break;
      default: break;
    }
  }
  return std::format("{}{}", value, suffix);
}

const char* call_name(int direction) {
  return direction > 0 ? "LONG" : (direction < 0 ? "SHORT" : "FLAT");
}

std::string path_text(const LeadLagGraph& graph, const DynArray<std::size_t>& path) {
  std::string out;
  for (std::size_t i = 0; i < path.size(); ++i) {
    if (i > 0) out += " -> ";
    out += graph.name(path[i]);
  }
  return out;
}

/// Tickers that `ticker` leads, grouped by BFS hop count over the lead-lag graph.
void print_leads(std::ostream& out, const LeadLagGraph& graph, const std::string& ticker) {
  const std::optional<std::size_t> node = graph.find(ticker);
  if (!node) return;
  out << std::format("\n Tickers {} leads (BFS tiers over the lead-lag graph):\n", ticker);
  const DynArray<int> hops = graph.bfs_hops(*node);
  int deepest = 0;
  for (const int h : hops) deepest = std::max(deepest, h);
  if (deepest == 0) out << "   nobody\n";
  for (int tier = 1; tier <= deepest; ++tier) {
    std::string names;
    for (std::size_t i = 0; i < hops.size(); ++i) {
      if (hops[i] != tier) continue;
      if (!names.empty()) names += ", ";
      names += graph.name(i);
    }
    out << std::format("   hop {}: {}\n", tier, names);
  }
}

void print_peer_parts(std::ostream& out, const LeadLagGraph& graph, const PeerBoost& boost) {
  for (const PeerContribution& part : boost.parts) {
    out << std::format("   {:<24} lag {}d | strength {:+.2f} | leader move {:>6}% | boost {:>6}%\n",
                       path_text(graph, part.path), part.lag_days, part.strength,
                       signed_percent(part.leader_move), signed_percent(part.contribution));
  }
}

}  // namespace

void print_signal_table(std::ostream& out, const DynArray<Signal>& signals, bool with_ticker) {
  std::size_t width = 24;
  for (const Signal& signal : signals) width = std::max(width, signal.signature.size());

  const std::string ticker_header = with_ticker ? std::format("{:<6} ", "Ticker") : "";
  const std::string header =
      std::format("  {:>2}  {}{:<{}}  {:>1}  {:>7}  {:>6}  {:>8}  {:>7}  {:>7}  {:>5}  {}", "#",
                  ticker_header, "Signal", width, "k", "Matches", "Win %", "ExpRet %", "Peer %",
                  "Fcst %", "Conv", "Call");
  const std::string line(header.size(), '-');
  out << line << '\n' << header << '\n' << line << '\n';

  std::size_t rank = 0;
  for (const Signal& signal : signals) {
    const std::string ticker = with_ticker ? std::format("{:<6} ", signal.ticker) : "";
    out << std::format("  {:>2}  {}{:<{}}  {:>1}  {:>7}  {:>6}  {:>8}  {:>7}  {:>7}  {:>5.2f}  {}\n",
                       ++rank, ticker, signal.signature, width, signal.candles, signal.matches,
                       percent(signal.win_rate), signed_percent(signal.expected_return),
                       signed_percent(signal.peer_boost), signed_percent(signal.forecast),
                       signal.conviction, call_name(signal.direction()));
  }
  out << line << '\n';
}

void print_forecast(std::ostream& out, Forecaster& forecaster, const ForecastParams& params) {
  const ForecastReport report = forecaster.forecast(params);
  const BarFeatures& f = report.features;
  const Universe& universe = forecaster.universe();

  std::string tickers;
  for (std::size_t i = 0; i < universe.size(); ++i) {
    if (i > 0) tickers += ' ';
    tickers += universe.at(i).ticker;
  }

  out << rule('=') << '\n'
      << std::format(" signal-forecaster | {} | horizon +{}d | as of {} | close {:.2f}\n",
                     params.ticker, params.horizon, report.as_of, report.last_close)
      << rule('=') << '\n';
  out << std::format(" Universe   {}  ({} bars for {}, {} .. {})\n", tickers, report.bars,
                     params.ticker, report.first_date, report.as_of);
  out << std::format(" Regime     realized vol {}% ({} pct) | volume {:.2f}x avg ({} pct)\n",
                     percent(f.realized_vol), ordinal_percentile(report.volatility_percentile),
                     f.volume_ratio, ordinal_percentile(report.volume_percentile));

  std::string breakout;
  if (f.high_span > 1) breakout = std::format(" | {}-bar high", f.high_span);
  if (f.low_span > 1) breakout = std::format(" | {}-bar low", f.low_span);
  out << std::format(" Levels     support {:.2f} | resistance {:.2f} ({}-bar window){}\n", f.support,
                     f.resistance, forecaster.config().features.window, breakout);
  out << std::format(" Baseline   {} setups | win {}% | avg {}% per {}d\n", report.baseline_count,
                     percent(report.baseline_win_rate), signed_percent(report.baseline_mean),
                     params.horizon);
  out << std::format(" Similar vol ({}% .. {}%): {} setups | win {}% | avg {}%\n",
                     percent(report.band_low), percent(report.band_high),
                     report.similar_volatility.count, percent(report.similar_volatility.win_rate()),
                     signed_percent(report.similar_volatility.mean_return));

  out << std::format("\n Top-{} signals active on {} (ranked by conviction)\n", params.top_k,
                     report.as_of);
  if (report.signals.empty()) {
    out << std::format("   none: no active signature has {} or more historical matches\n",
                       params.min_matches);
  } else {
    print_signal_table(out, report.signals, false);
  }
  out << std::format("   {} active signatures, {} skipped with fewer than {} matches\n",
                     report.active_signatures, report.thin_signatures, params.min_matches);

  out << std::format("\n Peer-graph boost for {}: {}% over +{}d\n", params.ticker,
                     signed_percent(report.peer_boost.total), params.horizon);
  if (report.peer_boost.parts.empty()) {
    out << "   no ticker leads it strongly enough\n";
  } else {
    print_peer_parts(out, forecaster.peers().graph(), report.peer_boost);
  }
  print_leads(out, forecaster.peers().graph(), params.ticker);
  out << rule('=') << '\n';
}

void print_universe_scan(std::ostream& out, Forecaster& forecaster, const ForecastParams& params) {
  const DynArray<Signal> signals = forecaster.scan_universe(params);
  out << std::format(" Universe scan: top-{} active signals over +{}d (min {} matches)\n",
                     params.top_k, params.horizon, params.min_matches);
  if (signals.empty()) {
    out << "   none: no active signature has enough historical matches\n";
    return;
  }
  print_signal_table(out, signals, true);
}

}  // namespace sf
