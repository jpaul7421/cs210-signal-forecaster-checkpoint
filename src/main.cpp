#include <exception>
#include <iostream>
#include <stdexcept>

#include "cli.hpp"
#include "config.hpp"
#include "forecaster.hpp"
#include "report.hpp"
#include "universe.hpp"

namespace {

constexpr int kExitOk = 0;
constexpr int kExitRuntimeError = 1;
constexpr int kExitUsageError = 2;

int run(const sf::CliOptions& options) {
  sf::Forecaster forecaster(sf::Universe::load_directory(options.data_dir, options.lookback));

  sf::ForecastParams params;
  params.ticker = options.ticker.value_or(forecaster.default_ticker());
  if (options.horizon) params.horizon = *options.horizon;
  if (options.top_k) params.top_k = *options.top_k;
  if (options.min_matches) params.min_matches = *options.min_matches;
  forecaster.validate(params);

  if (options.scan_all) {
    sf::print_universe_scan(std::cout, forecaster, params);
  } else {
    sf::print_forecast(std::cout, forecaster, params);
  }
  return kExitOk;
}

}  // namespace

int main(int argc, char* argv[]) {
  sf::CliOptions options;
  try {
    options = sf::parse_cli(argc, argv);
  } catch (const std::invalid_argument& error) {
    std::cerr << "signal-forecaster: " << error.what() << "\n\n" << sf::usage_text();
    return kExitUsageError;
  }

  if (options.show_help) {
    std::cout << sf::usage_text();
    return kExitOk;
  }
  if (options.show_version) {
    std::cout << "signal-forecaster " << sf::kVersion << '\n';
    return kExitOk;
  }

  try {
    return run(options);
  } catch (const std::invalid_argument& error) {
    std::cerr << "signal-forecaster: " << error.what() << '\n';
    return kExitUsageError;
  } catch (const std::exception& error) {
    std::cerr << "signal-forecaster: " << error.what() << '\n';
    return kExitRuntimeError;
  }
}
