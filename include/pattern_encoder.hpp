#pragma once

#include <string>
#include <string_view>

#include "candle.hpp"
#include "candle_list.hpp"
#include "config.hpp"
#include "dyn_array.hpp"
#include "features.hpp"

namespace sf {

/// Discrete shape of a single candle.
enum class CandleToken { Doji, Hammer, Star, BigUp, BigDown, Up, Down };

[[nodiscard]] std::string_view token_name(CandleToken token) noexcept;

/// A hash-table key describing the last `candles` bars.
struct Signature {
  std::string text;
  int candles = 1;
};

/// Turns the most recent 1-3 candles plus their context into signatures.
///
/// For each k in {1, 2, 3} the encoder names the k-candle shape:
///
///   k = 1   the candle's token, from the full seven-letter alphabet
///   k >= 2  a classic pattern when one applies (BULL_ENGULF, GAP_UP,
///           THREE_SOLDIERS, MORNING_STAR, ...), otherwise the sequence of
///           candle directions, e.g. "DN>DN>UP"
///
/// Sequences deliberately use only direction (UP / DN / DOJI): 27 possible
/// three-candle keys instead of 343, so they still collect enough matches to
/// be useful on a few hundred bars.
///
/// Each shape is emitted at up to three levels of specificity:
///
///     BULL_ENGULF                 shape only
///     BULL_ENGULF_VOL_SPIKE       + volume tag (VOL_SPIKE / VOL_NORM / VOL_DRY)
///     BULL_ENGULF_BREAKOUT        + breakout tag, only on a new N-bar high / low
///
/// The coarser keys act as a back-off: they accumulate matches quickly while
/// the more specific ones are still too rare to trust.
class PatternEncoder {
 public:
  explicit PatternEncoder(const EncoderConfig& config = {}) noexcept : config_(config) {}

  /// Classifies one candle; `atr` scales what counts as a big body.
  [[nodiscard]] CandleToken classify(const Candle& candle, double atr) const noexcept;
  [[nodiscard]] std::string_view volume_tag(double volume_ratio) const noexcept;
  /// "BREAKOUT", "BREAKDOWN" or "" (no tag).
  [[nodiscard]] std::string_view breakout_tag(const BarFeatures& features) const noexcept;

  /// Signatures for the bar `current`, given the one and two bars before it
  /// (either may be null near the start of the series).
  [[nodiscard]] DynArray<Signature> encode(const Candle& current, const Candle* previous,
                                           const Candle* before_previous,
                                           const BarFeatures& features) const;

  /// Same, walking the list's back links from `current` to find the earlier bars.
  [[nodiscard]] DynArray<Signature> encode(const CandleList& bars,
                                           CandleList::ConstIterator current,
                                           const BarFeatures& features) const;

 private:
  [[nodiscard]] std::string pair_shape(const Candle& current, const Candle& previous,
                                       CandleToken current_token,
                                       CandleToken previous_token) const;
  [[nodiscard]] std::string triple_shape(const Candle& c0, const Candle& c1, const Candle& c2,
                                         CandleToken t0, CandleToken t1, CandleToken t2) const;

  EncoderConfig config_;
};

}  // namespace sf
