#pragma once

#include <iosfwd>

#include "config.hpp"
#include "dyn_array.hpp"
#include "forecaster.hpp"
#include "signal_max_heap.hpp"

namespace sf {

/// Text renderers for the CLI. Each writes a self-contained block to `out`
/// and may throw std::invalid_argument for bad parameters.

/// Full single-ticker forecast: context, ranked signal table and peer boost.
void print_forecast(std::ostream& out, Forecaster& forecaster, const ForecastParams& params);

/// Top-k active signals across the whole universe.
void print_universe_scan(std::ostream& out, Forecaster& forecaster, const ForecastParams& params);

/// Ranked signal table. `with_ticker` adds a ticker column.
void print_signal_table(std::ostream& out, const DynArray<Signal>& signals, bool with_ticker);

}  // namespace sf
