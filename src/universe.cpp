#include "universe.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <format>
#include <stdexcept>
#include <vector>

#include "csv_loader.hpp"

namespace sf {

namespace {

std::string to_upper(std::string text) {
  for (char& c : text) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  return text;
}

std::string to_lower(std::string text) {
  for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return text;
}

}  // namespace

Universe Universe::load_directory(const std::string& directory, std::size_t lookback) {
  namespace fs = std::filesystem;
  std::error_code error;
  if (!fs::is_directory(directory, error)) {
    throw std::runtime_error(std::format("data directory '{}' does not exist", directory));
  }

  std::vector<fs::path> files;
  for (const fs::directory_entry& entry : fs::directory_iterator(directory)) {
    if (entry.is_regular_file() && to_lower(entry.path().extension().string()) == ".csv") {
      files.push_back(entry.path());
    }
  }
  if (files.empty()) {
    throw std::runtime_error(std::format("no .csv files found in '{}'", directory));
  }
  std::sort(files.begin(), files.end());

  Universe universe;
  for (const fs::path& file : files) {
    universe.add(to_upper(file.stem().string()), load_candles(file.string(), lookback));
  }
  return universe;
}

void Universe::add(std::string ticker, CandleList bars) {
  if (ticker.empty()) throw std::invalid_argument("Universe::add: ticker is empty");
  if (bars.empty()) {
    throw std::invalid_argument(std::format("Universe::add: {} has no bars", ticker));
  }
  if (index_.contains(ticker)) {
    throw std::invalid_argument(std::format("Universe::add: duplicate ticker {}", ticker));
  }
  index_.insert_or_assign(ticker, series_.size());
  series_.push_back(TickerSeries{std::move(ticker), std::move(bars)});
}

std::optional<std::size_t> Universe::index_of(std::string_view ticker) const noexcept {
  const std::size_t* index = index_.find(ticker);
  return index != nullptr ? std::optional<std::size_t>(*index) : std::nullopt;
}

ReturnPanel::ReturnPanel(const Universe& universe) {
  const std::size_t n = universe.size();
  if (n == 0) return;
  for (std::size_t i = 0; i < n; ++i) returns_.emplace_back();

  // k-way intersection of the (sorted) date columns: repeatedly advance every
  // cursor to the latest date under any cursor; a row is emitted whenever
  // they all agree.
  DynArray<CandleList::ConstIterator> cursor;
  for (std::size_t i = 0; i < n; ++i) cursor.push_back(universe.at(i).bars.begin());
  DynArray<double> previous_close(n, 0.0);

  for (;;) {
    const std::string* latest = nullptr;
    for (std::size_t i = 0; i < n; ++i) {
      if (cursor[i] == universe.at(i).bars.end()) return;
      if (latest == nullptr || cursor[i]->date > *latest) latest = &cursor[i]->date;
    }

    bool aligned = true;
    for (std::size_t i = 0; i < n; ++i) {
      const CandleList::ConstIterator end = universe.at(i).bars.end();
      while (cursor[i] != end && cursor[i]->date < *latest) ++cursor[i];
      if (cursor[i] == end) return;
      if (cursor[i]->date != *latest) aligned = false;
    }
    if (!aligned) continue;

    const std::size_t row = dates_.size();
    row_by_date_.insert_or_assign(*latest, row);
    dates_.push_back(*latest);
    for (std::size_t i = 0; i < n; ++i) {
      const double close = cursor[i]->close;
      returns_[i].push_back(row == 0 ? 0.0 : close / previous_close[i] - 1.0);
      previous_close[i] = close;
    }
    for (std::size_t i = 0; i < n; ++i) ++cursor[i];
  }
}

std::optional<std::size_t> ReturnPanel::row_of(std::string_view date) const noexcept {
  const std::size_t* row = row_by_date_.find(date);
  return row != nullptr ? std::optional<std::size_t>(*row) : std::nullopt;
}

}  // namespace sf
