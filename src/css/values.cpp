#include "galleria/css/values.hpp"

#include "galleria/css/tokenizer.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <map>
#include <unordered_map>

namespace galleria::css {

namespace {

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return s;
}

std::vector<std::string_view> split(std::string_view value, bool commas) {
    std::vector<std::string_view> out;
    int depth = 0;
    size_t start = 0;
    char quote = 0;
    const auto push = [&](size_t end) {
        std::string_view part = trim(value.substr(start, end - start));
        if (!part.empty()) out.push_back(part);
    };
    for (size_t i = 0; i < value.size(); ++i) {
        const char c = value[i];
        if (quote) {
            if (c == '\\') ++i;
            else if (c == quote) quote = 0;
            continue;
        }
        if (c == '"' || c == '\'') quote = c;
        else if (c == '(') depth++;
        else if (c == ')') depth--;
        else if (depth == 0 && (commas ? c == ',' : std::isspace(static_cast<unsigned char>(c)) != 0)) {
            push(i);
            start = i + 1;
        }
    }
    push(value.size());
    return out;
}

// A calc() operand: a plain number, or a length with an optional percentage part.
struct CalcValue {
    bool isNumber = true;
    float number = 0; // isNumber
    float px = 0, percent = 0;
    bool hasPercent = false;
};

bool unitToPx(std::string_view unit, double v, const LengthContext& ctx, float& out) {
    const std::string u = lower(unit);
    if (u == "px") out = static_cast<float>(v);
    else if (u == "rem") out = static_cast<float>(v * ctx.rootFontSize);
    else if (u == "em") out = static_cast<float>(v * ctx.fontSize);
    else if (u == "vw") out = static_cast<float>(v * ctx.viewportWidth / 100.0);
    else if (u == "vh") out = static_cast<float>(v * ctx.viewportHeight / 100.0);
    else if (u == "vmin") out = static_cast<float>(v * std::min(ctx.viewportWidth, ctx.viewportHeight) / 100.0);
    else if (u == "vmax") out = static_cast<float>(v * std::max(ctx.viewportWidth, ctx.viewportHeight) / 100.0);
    else if (u == "pt") out = static_cast<float>(v * 4.0 / 3.0);
    else if (u == "cm") out = static_cast<float>(v * 96.0 / 2.54);
    else if (u == "mm") out = static_cast<float>(v * 96.0 / 25.4);
    else if (u == "in") out = static_cast<float>(v * 96.0);
    else if (u == "ch" || u == "ex") out = static_cast<float>(v * ctx.fontSize * 0.5);
    else return false;
    return true;
}

class Calc {
public:
    Calc(const std::vector<Token>& t, size_t begin, size_t end, const LengthContext& ctx)
        : mTokens(t), mPos(begin), mEnd(end), mCtx(ctx) {}

    std::optional<CalcValue> run() {
        std::optional<CalcValue> v = sum();
        skip();
        if (!v || mPos != mEnd) return std::nullopt;
        return v;
    }

private:
    void skip() {
        while (mPos < mEnd && mTokens[mPos].type == TokenType::Whitespace) ++mPos;
    }
    bool delim(char c) const {
        return mPos < mEnd && mTokens[mPos].type == TokenType::Delim && mTokens[mPos].value[0] == c;
    }

    std::optional<CalcValue> sum() {
        std::optional<CalcValue> left = product();
        if (!left) return std::nullopt;
        for (;;) {
            skip();
            int sign = 0;
            if (delim('+')) sign = 1;
            else if (delim('-')) sign = -1;
            else return left;
            ++mPos;
            std::optional<CalcValue> right = product();
            if (!right || right->isNumber != left->isNumber) return std::nullopt;
            left->number += sign * right->number;
            left->px += sign * right->px;
            left->percent += sign * right->percent;
            left->hasPercent = left->hasPercent || right->hasPercent;
        }
    }

    std::optional<CalcValue> product() {
        std::optional<CalcValue> left = operand();
        if (!left) return std::nullopt;
        for (;;) {
            skip();
            const bool mul = delim('*'), div = delim('/');
            if (!mul && !div) return left;
            ++mPos;
            std::optional<CalcValue> right = operand();
            if (!right) return std::nullopt;
            if (div) {
                if (!right->isNumber || right->number == 0) return std::nullopt;
                scale(*left, 1.0f / right->number);
            } else if (right->isNumber) {
                scale(*left, right->number);
            } else if (left->isNumber) {
                const float k = left->number;
                left = right;
                scale(*left, k);
            } else {
                return std::nullopt; // length × length
            }
        }
    }

    static void scale(CalcValue& v, float k) {
        v.number *= k;
        v.px *= k;
        v.percent *= k;
    }

    std::optional<CalcValue> operand() {
        skip();
        if (mPos >= mEnd) return std::nullopt;
        const Token& t = mTokens[mPos];
        CalcValue v;
        if (t.type == TokenType::Number) {
            v.number = static_cast<float>(t.number);
            ++mPos;
            return v;
        }
        if (t.type == TokenType::Percentage) {
            v.isNumber = false;
            v.percent = static_cast<float>(t.number);
            v.hasPercent = true;
            ++mPos;
            return v;
        }
        if (t.type == TokenType::Dimension) {
            v.isNumber = false;
            if (!unitToPx(t.unit, t.number, mCtx, v.px)) return std::nullopt;
            ++mPos;
            return v;
        }
        if (t.type == TokenType::LeftParen || (t.type == TokenType::Function && lower(t.value) == "calc")) {
            ++mPos;
            std::optional<CalcValue> inner = sum();
            skip();
            if (!inner || mPos >= mEnd || mTokens[mPos].type != TokenType::RightParen) return std::nullopt;
            ++mPos;
            return inner;
        }
        if (t.type == TokenType::Function) {
            const std::string name = lower(t.value);
            if (name == "min" || name == "max") {
                ++mPos;
                std::vector<CalcValue> args;
                for (;;) {
                    std::optional<CalcValue> a = sum();
                    if (!a) return std::nullopt;
                    args.push_back(*a);
                    skip();
                    if (mPos < mEnd && mTokens[mPos].type == TokenType::Comma) {
                        ++mPos;
                        continue;
                    }
                    break;
                }
                if (mPos >= mEnd || mTokens[mPos].type != TokenType::RightParen) return std::nullopt;
                ++mPos;
                // Without a reference size a percentage can't be compared; take the px parts.
                CalcValue best = args[0];
                for (const CalcValue& a : args) {
                    const float x = a.isNumber ? a.number : a.px, y = best.isNumber ? best.number : best.px;
                    if ((name == "min" && x < y) || (name == "max" && x > y)) best = a;
                }
                return best;
            }
        }
        return std::nullopt;
    }

    const std::vector<Token>& mTokens;
    size_t mPos, mEnd;
    const LengthContext& mCtx;
};

std::optional<CalcValue> evaluate(std::string_view value, const LengthContext& ctx) {
    const std::vector<Token> t = tokenize(value);
    return Calc(t, 0, t.size(), ctx).run();
}

const std::map<std::string, uint32_t>& namedColors() {
    static const std::map<std::string, uint32_t> colors = {
        {"black", 0x000000},      {"white", 0xffffff},     {"red", 0xff0000},       {"green", 0x008000},
        {"blue", 0x0000ff},       {"yellow", 0xffff00},    {"gray", 0x808080},      {"grey", 0x808080},
        {"silver", 0xc0c0c0},     {"maroon", 0x800000},    {"purple", 0x800080},    {"fuchsia", 0xff00ff},
        {"magenta", 0xff00ff},    {"lime", 0x00ff00},      {"olive", 0x808000},     {"navy", 0x000080},
        {"teal", 0x008080},       {"aqua", 0x00ffff},      {"cyan", 0x00ffff},      {"orange", 0xffa500},
        {"pink", 0xffc0cb},       {"gold", 0xffd700},      {"brown", 0xa52a2a},     {"darkgray", 0xa9a9a9},
        {"darkgrey", 0xa9a9a9},   {"lightgray", 0xd3d3d3}, {"lightgrey", 0xd3d3d3}, {"dimgray", 0x696969},
        {"whitesmoke", 0xf5f5f5}, {"gainsboro", 0xdcdcdc}, {"darkred", 0x8b0000},   {"darkgreen", 0x006400},
    };
    return colors;
}

int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    c = static_cast<char>(c | 0x20);
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

} // namespace

std::vector<std::string_view> splitSpaces(std::string_view value) { return split(value, false); }
std::vector<std::string_view> splitCommas(std::string_view value) { return split(value, true); }

std::optional<Length> parseLength(std::string_view value, const LengthContext& ctx) {
    value = trim(value);
    const std::string v = lower(value);
    if (v == "auto") return Length{Length::Kind::Auto};
    if (v == "none") return Length{Length::Kind::None};
    if (v == "normal") return Length{Length::Kind::Normal};
    const std::optional<CalcValue> c = evaluate(value, ctx);
    if (!c) return std::nullopt;
    if (c->isNumber) {
        if (c->number != 0) return std::nullopt; // unitless lengths other than 0
        return Length::pixels(0);
    }
    Length out;
    out.px = c->px;
    out.percent = c->percent;
    out.hasPercent = c->hasPercent;
    return out;
}

std::optional<float> parseNumber(std::string_view value) {
    value = trim(value);
    // A plain number ("1", "0.5", "-2"), which is nearly every call (opacity, flex factors, z-index,
    // line-height), without tokenizing it as a calc() expression.
    if (!value.empty() && value.size() < 32 && value.find_first_not_of("0123456789.-") == std::string_view::npos &&
        value.find('-', 1) == std::string_view::npos) {
        float n = 0;
        const auto [end, ec] = std::from_chars(value.data(), value.data() + value.size(), n);
        if (ec == std::errc() && end == value.data() + value.size()) return n;
    }
    const std::optional<CalcValue> c = evaluate(value, LengthContext{});
    if (!c || !c->isNumber) return std::nullopt;
    return c->number;
}

std::optional<float> parseAlphaValue(std::string_view value) {
    value = trim(value);
    if (!value.empty() && value.back() == '%') {
        const std::optional<float> n = parseNumber(value.substr(0, value.size() - 1));
        if (!n) return std::nullopt;
        return *n / 100.0f;
    }
    return parseNumber(value);
}

std::optional<float> parseTime(std::string_view value) {
    const std::vector<Token> t = tokenize(trim(value));
    if (t.size() != 1) return std::nullopt;
    if (t[0].type == TokenType::Number && t[0].number == 0) return 0.0f;
    if (t[0].type != TokenType::Dimension) return std::nullopt;
    const std::string u = lower(t[0].unit);
    if (u == "ms") return static_cast<float>(t[0].number);
    if (u == "s") return static_cast<float>(t[0].number * 1000.0);
    return std::nullopt;
}

std::optional<float> parseAngle(std::string_view value) {
    const std::vector<Token> t = tokenize(trim(value));
    if (t.size() != 1) return std::nullopt;
    if (t[0].type == TokenType::Number && t[0].number == 0) return 0.0f;
    if (t[0].type != TokenType::Dimension) return std::nullopt;
    const std::string u = lower(t[0].unit);
    const double n = t[0].number;
    if (u == "deg") return static_cast<float>(n);
    if (u == "rad") return static_cast<float>(n * 180.0 / 3.14159265358979323846);
    if (u == "grad") return static_cast<float>(n * 0.9);
    if (u == "turn") return static_cast<float>(n * 360.0);
    return std::nullopt;
}

namespace {
std::optional<porta::Vec4> parseColorText(std::string_view value, const porta::Vec4& current);
}

std::optional<porta::Vec4> parseColor(std::string_view value, const porta::Vec4& current) {
    // Painting reads the same few colour strings for every box every frame: remember them. Values
    // naming currentColor depend on `current`, so they're always parsed.
    thread_local std::unordered_map<std::string, std::optional<porta::Vec4>> memo;
    const auto names = [](std::string_view v, std::string_view word) {
        return std::search(v.begin(), v.end(), word.begin(), word.end(),
                           [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == b; }) != v.end();
    };
    if (names(value, "currentcolor")) return parseColorText(value, current);
    std::string key(value);
    if (const auto it = memo.find(key); it != memo.end()) return it->second;
    if (memo.size() > 4096) memo.clear();
    const std::optional<porta::Vec4> c = parseColorText(value, current);
    memo.emplace(std::move(key), c);
    return c;
}

namespace {
std::optional<porta::Vec4> parseColorText(std::string_view value, const porta::Vec4& current) {
    value = trim(value);
    if (value.empty()) return std::nullopt;
    const std::string v = lower(value);
    if (v == "transparent") return porta::Vec4{0, 0, 0, 0};
    if (v == "currentcolor") return current;
    if (v[0] == '#') {
        const std::string_view h = std::string_view(v).substr(1);
        int d[8];
        for (size_t i = 0; i < h.size() && i < 8; ++i)
            if ((d[i] = hexDigit(h[i])) < 0) return std::nullopt;
        if (h.size() == 3 || h.size() == 4) {
            porta::Vec4 c{d[0] * 17 / 255.0f, d[1] * 17 / 255.0f, d[2] * 17 / 255.0f, 1};
            if (h.size() == 4) c.w = d[3] * 17 / 255.0f;
            return c;
        }
        if (h.size() == 6 || h.size() == 8) {
            porta::Vec4 c{(d[0] * 16 + d[1]) / 255.0f, (d[2] * 16 + d[3]) / 255.0f, (d[4] * 16 + d[5]) / 255.0f, 1};
            if (h.size() == 8) c.w = (d[6] * 16 + d[7]) / 255.0f;
            return c;
        }
        return std::nullopt;
    }
    if (v.starts_with("rgb(") || v.starts_with("rgba(")) {
        const size_t open = v.find('('), close = v.rfind(')');
        if (close == std::string::npos || close < open) return std::nullopt;
        std::string inner = v.substr(open + 1, close - open - 1);
        for (char& c : inner)
            if (c == ',' || c == '/') c = ' ';
        const std::vector<std::string_view> parts = splitSpaces(inner);
        if (parts.size() != 3 && parts.size() != 4) return std::nullopt;
        float rgb[3];
        for (int i = 0; i < 3; ++i) {
            std::string_view p = parts[static_cast<size_t>(i)];
            const bool pct = !p.empty() && p.back() == '%';
            const std::optional<float> n = parseNumber(pct ? p.substr(0, p.size() - 1) : p);
            if (!n) return std::nullopt;
            rgb[i] = std::clamp(pct ? *n / 100.0f : *n / 255.0f, 0.0f, 1.0f);
        }
        float a = 1;
        if (parts.size() == 4) {
            const std::optional<float> n = parseAlphaValue(parts[3]);
            if (!n) return std::nullopt;
            a = std::clamp(*n, 0.0f, 1.0f);
        }
        return porta::Vec4{rgb[0], rgb[1], rgb[2], a};
    }
    const auto& named = namedColors();
    if (const auto it = named.find(v); it != named.end())
        return porta::Vec4{((it->second >> 16) & 0xff) / 255.0f, ((it->second >> 8) & 0xff) / 255.0f,
                           (it->second & 0xff) / 255.0f, 1};
    return std::nullopt;
}
} // namespace

bool looksLikeColor(std::string_view part) {
    const std::string v = lower(trim(part));
    if (v.empty()) return false;
    if (v[0] == '#' || v.starts_with("rgb") || v.starts_with("hsl") || v == "transparent" || v == "currentcolor")
        return true;
    return namedColors().count(v) != 0;
}

bool looksLikeLength(std::string_view part) {
    part = trim(part);
    if (part.empty()) return false;
    const std::string v = lower(part);
    if (v.starts_with("calc(") || v.starts_with("min(") || v.starts_with("max(")) return true;
    const std::vector<Token> t = tokenize(part);
    if (t.size() != 1) return false;
    if (t[0].type == TokenType::Dimension || t[0].type == TokenType::Percentage) return true;
    return t[0].type == TokenType::Number && t[0].number == 0;
}

std::string formatNumber(float v) {
    if (std::fabs(v - std::round(v)) < 1e-4f) return std::to_string(static_cast<long long>(std::lround(v)));
    char buf[32];
    const auto r = std::to_chars(buf, buf + sizeof(buf), v);
    return std::string(buf, r.ptr);
}

} // namespace galleria::css
