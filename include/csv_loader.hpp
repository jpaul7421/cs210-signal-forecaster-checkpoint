#pragma once

#include <cstddef>
#include <iosfwd>
#include <stdexcept>
#include <string>
#include <string_view>

#include "candle_list.hpp"

namespace sf {

/// Malformed or inconsistent OHLCV input. The message names the source and
/// the 1-based line number.
class CsvError : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

/// Parses `Date,Open,High,Low,Close,Volume` rows (header required, dates
/// strictly ascending) into a chronological CandleList.
///
/// `max_bars` > 0 keeps only the most recent `max_bars` rows by loading into
/// a sliding-window list, so older bars are evicted as newer ones arrive.
CandleList read_candles(std::istream& in, std::string_view source_name, std::size_t max_bars = 0);

/// Opens `path` and delegates to read_candles. Throws CsvError if the file
/// cannot be opened.
CandleList load_candles(const std::string& path, std::size_t max_bars = 0);

}  // namespace sf
