#include "cli.hpp"

#include <cctype>
#include <charconv>
#include <format>
#include <stdexcept>
#include <string_view>

namespace sf {

namespace {

template <typename Number>
Number parse_number(std::string_view flag, std::string_view text) {
  Number value{};
  const char* const last = text.data() + text.size();
  const auto [end, error] = std::from_chars(text.data(), last, value);
  if (text.empty() || error != std::errc() || end != last) {
    throw std::invalid_argument(std::format("{} expects a whole number, got '{}'", flag, text));
  }
  return value;
}

std::string to_upper(std::string_view text) {
  std::string out(text);
  for (char& c : out) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  return out;
}

}  // namespace

CliOptions parse_cli(int argc, const char* const argv[]) {
  CliOptions options;

  for (int i = 1; i < argc; ++i) {
    std::string_view flag = argv[i];
    std::optional<std::string_view> inline_value;
    if (flag.starts_with("--")) {
      if (const std::size_t equals = flag.find('='); equals != std::string_view::npos) {
        inline_value = flag.substr(equals + 1);
        flag = flag.substr(0, equals);
      }
    }

    // Fetches the flag's value from `--flag=value` or the next argument.
    const auto value = [&]() -> std::string_view {
      if (inline_value) return *inline_value;
      if (i + 1 >= argc) throw std::invalid_argument(std::format("{} expects a value", flag));
      return argv[++i];
    };
    const auto no_value = [&] {
      if (inline_value) throw std::invalid_argument(std::format("{} does not take a value", flag));
    };

    if (flag == "--ticker" || flag == "-t") {
      options.ticker = to_upper(value());
      if (options.ticker->empty()) throw std::invalid_argument("--ticker expects a symbol");
    } else if (flag == "--horizon" || flag == "-H") {
      options.horizon = parse_number<int>(flag, value());
    } else if (flag == "--top-k" || flag == "-k") {
      options.top_k = parse_number<std::size_t>(flag, value());
    } else if (flag == "--min-matches" || flag == "-m") {
      options.min_matches = parse_number<std::size_t>(flag, value());
    } else if (flag == "--data" || flag == "-d") {
      options.data_dir = std::string(value());
      if (options.data_dir.empty()) throw std::invalid_argument("--data expects a directory");
    } else if (flag == "--lookback" || flag == "-l") {
      options.lookback = parse_number<std::size_t>(flag, value());
    } else if (flag == "--scan") {
      no_value();
      options.scan_all = true;
    } else if (flag == "--help" || flag == "-h") {
      no_value();
      options.show_help = true;
    } else if (flag == "--version") {
      no_value();
      options.show_version = true;
    } else {
      throw std::invalid_argument(std::format("unknown option '{}'", flag));
    }
  }
  return options;
}

std::string usage_text() {
  return "signal-forecaster - OHLCV candlestick pattern matching & probabilistic return "
         "forecaster (build checkpoint)\n"
         "\n"
         "Usage:\n"
         "  signal-forecaster [--ticker SYM] [--horizon N] [--top-k K] [options]\n"
         "  signal-forecaster --scan [--horizon N] [--top-k K] [options]\n"
         "\n"
         "Options:\n"
         "  -t, --ticker SYM       ticker to forecast (default: NVDA if loaded)\n"
         "  -H, --horizon N        forecast horizon in trading days, 1-60 (default: 5)\n"
         "  -k, --top-k K          number of signals to show (default: 5)\n"
         "  -m, --min-matches M    fewest historical matches for a signature (default: 8)\n"
         "  -d, --data DIR         directory of <TICKER>.csv files (default: data)\n"
         "  -l, --lookback N       train on only the most recent N bars per ticker\n"
         "      --scan             rank active signals across every loaded ticker\n"
         "  -h, --help             show this help\n"
         "      --version          show the version\n"
         "\n"
         "CSV format: Date,Open,High,Low,Close,Volume with ISO dates in ascending order.\n";
}

}  // namespace sf
