#include "pattern_encoder.hpp"

#include <cmath>

namespace sf {

namespace {

bool is_up(CandleToken token) noexcept {
  return token == CandleToken::Up || token == CandleToken::BigUp;
}

bool is_down(CandleToken token) noexcept {
  return token == CandleToken::Down || token == CandleToken::BigDown;
}

/// Direction-only name used inside multi-candle sequences.
std::string_view coarse_name(CandleToken token, const Candle& candle) noexcept {
  if (token == CandleToken::Doji) return "DOJI";
  return candle.is_bullish() ? "UP" : "DN";
}

std::string join(std::string_view a, char separator, std::string_view b) {
  std::string out;
  out.reserve(a.size() + 1 + b.size());
  out.append(a).push_back(separator);
  out.append(b);
  return out;
}

}  // namespace

std::string_view token_name(CandleToken token) noexcept {
  switch (token) {
    case CandleToken::Doji: return "DOJI";
    case CandleToken::Hammer: return "HAMMER";
    case CandleToken::Star: return "STAR";
    case CandleToken::BigUp: return "BIG_UP";
    case CandleToken::BigDown: return "BIG_DN";
    case CandleToken::Up: return "UP";
    case CandleToken::Down: return "DN";
  }
  return "?";
}

CandleToken PatternEncoder::classify(const Candle& candle, double atr) const noexcept {
  const double range = candle.range();
  const double body = std::fabs(candle.body());
  if (range <= 0.0 || body <= config_.doji_body_fraction * range) return CandleToken::Doji;

  const double upper = candle.upper_wick();
  const double lower = candle.lower_wick();
  if (lower >= config_.long_wick_ratio * body && upper <= config_.short_wick_ratio * body) {
    return CandleToken::Hammer;
  }
  if (upper >= config_.long_wick_ratio * body && lower <= config_.short_wick_ratio * body) {
    return CandleToken::Star;
  }

  const bool big = atr > 0.0 && body >= config_.big_body_atr * atr;
  if (candle.is_bullish()) return big ? CandleToken::BigUp : CandleToken::Up;
  return big ? CandleToken::BigDown : CandleToken::Down;
}

std::string_view PatternEncoder::volume_tag(double volume_ratio) const noexcept {
  if (volume_ratio >= config_.volume_spike) return "VOL_SPIKE";
  if (volume_ratio <= config_.volume_dry) return "VOL_DRY";
  return "VOL_NORM";
}

std::string_view PatternEncoder::breakout_tag(const BarFeatures& features) const noexcept {
  if (features.high_span > config_.breakout_span) return "BREAKOUT";
  if (features.low_span > config_.breakout_span) return "BREAKDOWN";
  return "";
}

std::string PatternEncoder::pair_shape(const Candle& current, const Candle& previous,
                                       CandleToken current_token,
                                       CandleToken previous_token) const {
  const bool real_bodies =
      current_token != CandleToken::Doji && previous_token != CandleToken::Doji;
  const bool body_grew = std::fabs(current.body()) > std::fabs(previous.body());

  if (real_bodies && body_grew && previous.is_bearish() && current.is_bullish() &&
      current.open <= previous.close && current.close >= previous.open) {
    return "BULL_ENGULF";
  }
  if (real_bodies && body_grew && previous.is_bullish() && current.is_bearish() &&
      current.open >= previous.close && current.close <= previous.open) {
    return "BEAR_ENGULF";
  }
  if (current.low > previous.high) return "GAP_UP";
  if (current.high < previous.low) return "GAP_DN";
  return join(coarse_name(previous_token, previous), '>', coarse_name(current_token, current));
}

std::string PatternEncoder::triple_shape(const Candle& c0, const Candle& c1, const Candle& c2,
                                         CandleToken t0, CandleToken t1, CandleToken t2) const {
  if (is_up(t2) && is_up(t1) && is_up(t0) && c1.close > c2.close && c0.close > c1.close) {
    return "THREE_SOLDIERS";
  }
  if (is_down(t2) && is_down(t1) && is_down(t0) && c1.close < c2.close && c0.close < c1.close) {
    return "THREE_CROWS";
  }

  // Star reversals: a decisive candle, a small-bodied pause, then a candle
  // that retraces past the midpoint of the first body.
  const bool small_middle = std::fabs(c1.body()) <= 0.5 * std::fabs(c2.body());
  const double first_midpoint = 0.5 * (c2.open + c2.close);
  if (is_down(t2) && small_middle && is_up(t0) && c0.close > first_midpoint) {
    return "MORNING_STAR";
  }
  if (is_up(t2) && small_middle && is_down(t0) && c0.close < first_midpoint) {
    return "EVENING_STAR";
  }

  std::string out = join(coarse_name(t2, c2), '>', coarse_name(t1, c1));
  out.push_back('>');
  out.append(coarse_name(t0, c0));
  return out;
}

DynArray<Signature> PatternEncoder::encode(const Candle& current, const Candle* previous,
                                           const Candle* before_previous,
                                           const BarFeatures& features) const {
  const std::string_view volume = volume_tag(features.volume_ratio);
  const std::string_view breakout = breakout_tag(features);

  DynArray<Signature> out;
  out.reserve(9);
  const auto emit = [&](const std::string& shape, int candles) {
    out.push_back(Signature{shape, candles});
    out.push_back(Signature{join(shape, '_', volume), candles});
    if (!breakout.empty()) out.push_back(Signature{join(shape, '_', breakout), candles});
  };

  // All candles in the window are sized against the current bar's ATR.
  const CandleToken t0 = classify(current, features.atr);
  emit(std::string(token_name(t0)), 1);
  if (previous == nullptr) return out;

  const CandleToken t1 = classify(*previous, features.atr);
  emit(pair_shape(current, *previous, t0, t1), 2);
  if (before_previous == nullptr) return out;

  const CandleToken t2 = classify(*before_previous, features.atr);
  emit(triple_shape(current, *previous, *before_previous, t0, t1, t2), 3);
  return out;
}

DynArray<Signature> PatternEncoder::encode(const CandleList& bars,
                                           CandleList::ConstIterator current,
                                           const BarFeatures& features) const {
  const CandleList::ConstIterator one_back = bars.behind(current, 1);
  const CandleList::ConstIterator two_back = bars.behind(current, 2);
  const Candle* previous = one_back != bars.end() ? &*one_back : nullptr;
  const Candle* before_previous = two_back != bars.end() ? &*two_back : nullptr;
  return encode(*current, previous, before_previous, features);
}

}  // namespace sf
