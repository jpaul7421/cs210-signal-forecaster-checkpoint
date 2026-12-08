#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

#include "candle_list.hpp"
#include "dyn_array.hpp"
#include "hash_map.hpp"

namespace sf {

/// One ticker's bar history.
struct TickerSeries {
  std::string ticker;
  CandleList bars;
};

/// The set of tickers loaded for a session, hash-indexed by symbol.
class Universe {
 public:
  /// Loads every `*.csv` in `directory` (ticker = upper-cased file stem), in
  /// alphabetical order. `lookback` > 0 keeps only the most recent bars of
  /// each file. Throws CsvError / std::runtime_error on bad input.
  static Universe load_directory(const std::string& directory, std::size_t lookback = 0);

  /// Adds a ticker. Throws std::invalid_argument on a duplicate or an empty series.
  void add(std::string ticker, CandleList bars);

  [[nodiscard]] std::size_t size() const noexcept { return series_.size(); }
  [[nodiscard]] const TickerSeries& at(std::size_t index) const { return series_.at(index); }
  [[nodiscard]] std::optional<std::size_t> index_of(std::string_view ticker) const noexcept;

 private:
  DynArray<TickerSeries> series_;
  ChainedHashMap<std::size_t> index_;
};

/// Daily close-to-close returns of every ticker on the dates they all share,
/// so that row r means the same trading day for each of them.
class ReturnPanel {
 public:
  explicit ReturnPanel(const Universe& universe);

  [[nodiscard]] std::size_t rows() const noexcept { return dates_.size(); }
  [[nodiscard]] std::size_t tickers() const noexcept { return returns_.size(); }
  [[nodiscard]] const std::string& date(std::size_t row) const { return dates_.at(row); }
  /// Return of `ticker` from row - 1 to row (0 for row 0).
  [[nodiscard]] double ret(std::size_t ticker, std::size_t row) const {
    return returns_.at(ticker).at(row);
  }
  /// Row of a trading date, if every ticker traded on it.
  [[nodiscard]] std::optional<std::size_t> row_of(std::string_view date) const noexcept;

 private:
  DynArray<std::string> dates_;
  DynArray<DynArray<double>> returns_;       // [ticker][row]
  ChainedHashMap<std::size_t> row_by_date_;  // date -> row
};

}  // namespace sf
