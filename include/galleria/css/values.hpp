// CSS value grammars over normalized value text: component splitting, lengths (with calc() and
// em / rem / vw / vh), colours, times, angles and numbers.
#pragma once
#include "porta/vec.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace galleria::css {

// Top-level parts of a value: split on whitespace (or commas), keeping functions and their
// arguments whole. "1px solid rgba(0, 0, 0, 0.5)" → {"1px", "solid", "rgba(0, 0, 0, 0.5)"}.
std::vector<std::string_view> splitSpaces(std::string_view value);
std::vector<std::string_view> splitCommas(std::string_view value);

// What lengths resolve against.
struct LengthContext {
    float fontSize = 16;     // the element's computed font-size (em)
    float rootFontSize = 16; // <html>'s (rem)
    float viewportWidth = 1280, viewportHeight = 720;
};

// A length as px plus a share of a reference size: calc(100% - 2rem) is {-32, 100}.
struct Length {
    enum class Kind : uint8_t { Value, Auto, None, Normal } kind = Kind::Value;
    float px = 0;
    float percent = 0;
    bool hasPercent = false;

    bool isAuto() const { return kind == Kind::Auto; }
    bool isValue() const { return kind == Kind::Value; }
    float resolve(float reference) const { return px + (hasPercent ? percent * reference / 100.0f : 0.0f); }
    static Length pixels(float v) { return Length{Kind::Value, v, 0, false}; }
};

// <length-percentage> | auto | none | normal; a bare 0 is a length. Accepts calc().
std::optional<Length> parseLength(std::string_view value, const LengthContext& ctx);
// A <number> (calc() allowed), e.g. flex-grow, opacity.
std::optional<float> parseNumber(std::string_view value);
// Opacity-style <number> | <percentage> → 0..1 for percentages.
std::optional<float> parseAlphaValue(std::string_view value);
// <time> in milliseconds.
std::optional<float> parseTime(std::string_view value);
// <angle> in degrees (a bare 0 is allowed).
std::optional<float> parseAngle(std::string_view value);

// <color>: #rgb / #rgba / #rrggbb / #rrggbbaa, rgb() / rgba() (comma or space syntax), the named
// colours, transparent, currentcolor (→ `current`). RGBA 0..1.
std::optional<porta::Vec4> parseColor(std::string_view value, const porta::Vec4& current = porta::Vec4{0, 0, 0, 1});
bool looksLikeColor(std::string_view part);
bool looksLikeLength(std::string_view part); // a dimension, percentage, 0, or a calc()

// Formats a float the way computed values read back ("12px", "0.5").
std::string formatNumber(float v);

} // namespace galleria::css
