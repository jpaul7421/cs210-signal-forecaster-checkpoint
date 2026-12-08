#include "csv_loader.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <format>
#include <fstream>
#include <istream>

namespace sf {

namespace {

constexpr std::size_t kColumns = 6;

std::string_view trim(std::string_view text) noexcept {
  const auto is_space = [](char c) { return std::isspace(static_cast<unsigned char>(c)) != 0; };
  while (!text.empty() && is_space(text.front())) text.remove_prefix(1);
  while (!text.empty() && is_space(text.back())) text.remove_suffix(1);
  return text;
}

/// Splits `line` on commas into exactly kColumns trimmed fields.
bool split_fields(std::string_view line, std::string_view (&fields)[kColumns]) noexcept {
  std::size_t count = 0;
  while (true) {
    const std::size_t comma = line.find(',');
    if (count == kColumns) return false;
    fields[count++] = trim(line.substr(0, comma));
    if (comma == std::string_view::npos) break;
    line.remove_prefix(comma + 1);
  }
  return count == kColumns;
}

bool parse_number(std::string_view text, double& out) noexcept {
  if (text.empty()) return false;
  const char* const last = text.data() + text.size();
  const auto [end, error] = std::from_chars(text.data(), last, out);
  return error == std::errc() && end == last && std::isfinite(out);
}

bool is_iso_date(std::string_view text) noexcept {
  if (text.size() != 10 || text[4] != '-' || text[7] != '-') return false;
  for (const std::size_t i : {0U, 1U, 2U, 3U, 5U, 6U, 8U, 9U}) {
    if (std::isdigit(static_cast<unsigned char>(text[i])) == 0) return false;
  }
  const int month = (text[5] - '0') * 10 + (text[6] - '0');
  const int day = (text[8] - '0') * 10 + (text[9] - '0');
  return month >= 1 && month <= 12 && day >= 1 && day <= 31;
}

bool equals_ignoring_case(std::string_view a, std::string_view b) noexcept {
  return a.size() == b.size() &&
         std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
           return std::tolower(static_cast<unsigned char>(x)) ==
                  std::tolower(static_cast<unsigned char>(y));
         });
}

[[noreturn]] void fail(std::string_view source, std::size_t line, std::string_view what) {
  throw CsvError(std::format("{}:{}: {}", source, line, what));
}

}  // namespace

CandleList read_candles(std::istream& in, std::string_view source_name, std::size_t max_bars) {
  static constexpr std::string_view kHeader[kColumns] = {"date", "open",  "high",
                                                         "low",  "close", "volume"};
  CandleList bars(max_bars);
  std::string line;
  std::string previous_date;
  std::size_t line_number = 0;
  bool header_seen = false;

  while (std::getline(in, line)) {
    ++line_number;
    const std::string_view row = trim(line);
    if (row.empty()) continue;

    std::string_view fields[kColumns];
    if (!split_fields(row, fields)) {
      fail(source_name, line_number, "expected 6 comma-separated columns");
    }

    if (!header_seen) {
      for (std::size_t i = 0; i < kColumns; ++i) {
        if (!equals_ignoring_case(fields[i], kHeader[i])) {
          fail(source_name, line_number, "header must be Date,Open,High,Low,Close,Volume");
        }
      }
      header_seen = true;
      continue;
    }

    Candle candle;
    double volume = 0.0;
    if (!is_iso_date(fields[0])) fail(source_name, line_number, "date must be YYYY-MM-DD");
    if (!parse_number(fields[1], candle.open) || !parse_number(fields[2], candle.high) ||
        !parse_number(fields[3], candle.low) || !parse_number(fields[4], candle.close) ||
        !parse_number(fields[5], volume)) {
      fail(source_name, line_number, "non-numeric price or volume");
    }
    if (candle.open <= 0.0 || candle.low <= 0.0 || candle.close <= 0.0) {
      fail(source_name, line_number, "prices must be positive");
    }
    if (candle.high < std::max(candle.open, candle.close) ||
        candle.low > std::min(candle.open, candle.close)) {
      fail(source_name, line_number, "high/low do not bracket open and close");
    }
    if (volume < 0.0 || volume > 9.0e18) {
      fail(source_name, line_number, "volume is out of range");
    }
    candle.date = std::string(fields[0]);
    if (!previous_date.empty() && candle.date <= previous_date) {
      fail(source_name, line_number, "dates must be strictly ascending");
    }
    candle.volume = std::llround(volume);

    previous_date = candle.date;
    bars.push_back(std::move(candle));
  }

  if (!header_seen) fail(source_name, line_number, "file is empty (no header row)");
  if (bars.empty()) fail(source_name, line_number, "no data rows");
  return bars;
}

CandleList load_candles(const std::string& path, std::size_t max_bars) {
  std::ifstream file(path);
  if (!file) throw CsvError(std::format("{}: cannot open file", path));
  return read_candles(file, path, max_bars);
}

}  // namespace sf
