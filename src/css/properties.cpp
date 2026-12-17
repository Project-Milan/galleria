#include "galleria/css/properties.hpp"

#include "galleria/css/values.hpp"

#include <array>
#include <cctype>
#include <unordered_map>

namespace galleria::css {

namespace {

struct Info {
    std::string_view name;
    bool inherited;
    std::string_view initial;
};

constexpr std::array<Info, kPropertyCount> kInfo = {{
#define GALLERIA_CSS_INFO(e, name, inherited, initial) {name, inherited, initial},
    GALLERIA_CSS_PROPERTIES(GALLERIA_CSS_INFO)
#undef GALLERIA_CSS_INFO
}};

const std::unordered_map<std::string_view, Property>& byName() {
    static const std::unordered_map<std::string_view, Property> map = [] {
        std::unordered_map<std::string_view, Property> m;
        for (size_t i = 0; i < kPropertyCount; ++i) m.emplace(kInfo[i].name, static_cast<Property>(i));
        // Prefixed and legacy names.
        m.emplace("-webkit-mask-image", Property::MaskImage);
        m.emplace("-webkit-mask-size", Property::MaskSize);
        m.emplace("-webkit-mask-position", Property::MaskPosition);
        m.emplace("-webkit-mask-repeat", Property::MaskRepeat);
        m.emplace("word-wrap", Property::OverflowWrap);
        m.emplace("grid-row-gap", Property::RowGap);
        m.emplace("grid-column-gap", Property::ColumnGap);
        m.emplace("-webkit-user-select", Property::UserSelect);
        return m;
    }();
    return map;
}

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

bool isGlobalKeyword(std::string_view v) {
    const std::string l = lower(v);
    return l == "inherit" || l == "initial" || l == "unset" || l == "revert";
}

using Emit = std::function<void(Property, std::string_view)>;

// margin: 1px 2px → top/bottom 1px, left/right 2px.
void box(std::string_view value, Property top, Property right, Property bottom, Property left, const Emit& emit) {
    if (isGlobalKeyword(value)) {
        for (Property p : {top, right, bottom, left}) emit(p, value);
        return;
    }
    const std::vector<std::string_view> v = splitSpaces(value);
    if (v.empty() || v.size() > 4) return;
    const std::string_view t = v[0], r = v.size() > 1 ? v[1] : t, b = v.size() > 2 ? v[2] : t,
                           l = v.size() > 3 ? v[3] : r;
    emit(top, t);
    emit(right, r);
    emit(bottom, b);
    emit(left, l);
}

bool isBorderStyle(std::string_view s) {
    static const char* styles[] = {"none",   "hidden", "dotted", "dashed", "solid",
                                   "double", "groove", "ridge",  "inset",  "outset"};
    const std::string l = lower(s);
    for (const char* x : styles)
        if (l == x) return true;
    return false;
}

void borderSide(std::string_view value, Property width, Property style, Property color, const Emit& emit) {
    if (isGlobalKeyword(value)) {
        emit(width, value);
        emit(style, value);
        emit(color, value);
        return;
    }
    std::string_view w = "medium", s = "none", c = "currentcolor";
    for (const std::string_view part : splitSpaces(value)) {
        const std::string l = lower(part);
        if (isBorderStyle(part)) s = part;
        else if (looksLikeLength(part) || l == "thin" || l == "medium" || l == "thick") w = part;
        else if (looksLikeColor(part)) c = part;
    }
    emit(width, w);
    emit(style, s);
    emit(color, c);
}

bool isRepeat(std::string_view s) {
    const std::string l = lower(s);
    return l == "repeat" || l == "repeat-x" || l == "repeat-y" || l == "no-repeat" || l == "space" || l == "round";
}

bool isPositionKeyword(std::string_view s) {
    const std::string l = lower(s);
    return l == "left" || l == "right" || l == "top" || l == "bottom" || l == "center";
}

// background-position's one or two values → x, y.
void position(std::string_view value, std::string& x, std::string& y) {
    const std::vector<std::string_view> v = splitSpaces(value);
    if (v.empty()) return;
    if (v.size() == 1) {
        const std::string l = lower(v[0]);
        if (l == "top" || l == "bottom") {
            x = "50%";
            y = l == "top" ? "0%" : "100%";
        } else {
            x = l == "left" ? "0%" : l == "right" ? "100%" : l == "center" ? "50%" : std::string(v[0]);
            y = "50%";
        }
        return;
    }
    // Two values: horizontal then vertical, unless the keywords say otherwise ("top left").
    std::string_view h = v[0], vert = v[1];
    const std::string a = lower(v[0]), b = lower(v[1]);
    if (a == "top" || a == "bottom" || b == "left" || b == "right") std::swap(h, vert);
    const auto kw = [](std::string_view s, bool horizontal) -> std::string {
        const std::string l = lower(s);
        if (l == "center") return "50%";
        if (horizontal && (l == "left" || l == "right")) return l == "left" ? "0%" : "100%";
        if (!horizontal && (l == "top" || l == "bottom")) return l == "top" ? "0%" : "100%";
        return std::string(s);
    };
    x = kw(h, true);
    y = kw(vert, false);
}

void background(std::string_view value, const Emit& emit) {
    if (isGlobalKeyword(value)) {
        for (Property p : {Property::BackgroundColor, Property::BackgroundImage, Property::BackgroundSize,
                           Property::BackgroundPositionX, Property::BackgroundPositionY, Property::BackgroundRepeat})
            emit(p, value);
        return;
    }
    // One layer (the sheets never stack backgrounds in the shorthand).
    std::string color = "transparent", image = "none", repeat = "repeat", size = "auto", px = "0%", py = "0%";
    std::string posText;
    bool inSize = false;
    for (const std::string_view part : splitSpaces(value)) {
        const std::string l = lower(part);
        if (part == "/") {
            inSize = true;
            continue;
        }
        if (inSize) {
            size = size == "auto" ? std::string(part) : size + " " + std::string(part);
            continue;
        }
        if (l.starts_with("url(") || l.find("gradient(") != std::string::npos || l == "none") image = std::string(part);
        else if (isRepeat(part)) repeat = repeat == "repeat" ? std::string(part) : repeat + " " + std::string(part);
        else if (looksLikeColor(part)) color = std::string(part);
        else if (looksLikeLength(part) || isPositionKeyword(part))
            posText += (posText.empty() ? "" : " ") + std::string(part);
    }
    if (!posText.empty()) position(posText, px, py);
    emit(Property::BackgroundColor, color);
    emit(Property::BackgroundImage, image);
    emit(Property::BackgroundRepeat, repeat);
    emit(Property::BackgroundSize, size);
    emit(Property::BackgroundPositionX, px);
    emit(Property::BackgroundPositionY, py);
}

void flex(std::string_view value, const Emit& emit) {
    const std::string l = lower(value);
    if (isGlobalKeyword(value)) {
        emit(Property::FlexGrow, value);
        emit(Property::FlexShrink, value);
        emit(Property::FlexBasis, value);
        return;
    }
    if (l == "none") {
        emit(Property::FlexGrow, "0");
        emit(Property::FlexShrink, "0");
        emit(Property::FlexBasis, "auto");
        return;
    }
    if (l == "auto") {
        emit(Property::FlexGrow, "1");
        emit(Property::FlexShrink, "1");
        emit(Property::FlexBasis, "auto");
        return;
    }
    // flex: <grow> [<shrink>] [<basis>]; a single number means basis 0.
    std::string grow = "1", shrink = "1", basis = "0%";
    int numbers = 0;
    for (const std::string_view part : splitSpaces(value)) {
        if (parseNumber(part) && !looksLikeLength(part)) {
            (numbers == 0 ? grow : shrink) = std::string(part);
            ++numbers;
        } else if (parseNumber(part) && numbers < 2 && lower(part) == "0") {
            (numbers == 0 ? grow : shrink) = "0";
            ++numbers;
        } else {
            basis = std::string(part);
        }
    }
    emit(Property::FlexGrow, grow);
    emit(Property::FlexShrink, shrink);
    emit(Property::FlexBasis, basis);
}

// transition / animation: comma-separated layers, each a bag of parts in any order. Each longhand
// gets a comma list with one entry per layer.
void transition(std::string_view value, const Emit& emit) {
    std::string props, durations, timings, delays;
    const auto add = [](std::string& list, std::string_view v) { list += (list.empty() ? "" : ", ") + std::string(v); };
    for (const std::string_view layer : splitCommas(value)) {
        std::string prop = "all", dur = "0s", fn = "ease", delay = "0s";
        bool haveDur = false;
        for (const std::string_view part : splitSpaces(layer)) {
            if (parseTime(part)) {
                (haveDur ? delay : dur) = std::string(part);
                haveDur = true;
            } else {
                const std::string l = lower(part);
                if (l == "ease" || l == "linear" || l == "ease-in" || l == "ease-out" || l == "ease-in-out" ||
                    l == "step-start" || l == "step-end" || l.starts_with("cubic-bezier(") || l.starts_with("steps("))
                    fn = std::string(part);
                else prop = std::string(part);
            }
        }
        add(props, prop);
        add(durations, dur);
        add(timings, fn);
        add(delays, delay);
    }
    emit(Property::TransitionProperty, props);
    emit(Property::TransitionDuration, durations);
    emit(Property::TransitionTimingFunction, timings);
    emit(Property::TransitionDelay, delays);
}

void animation(std::string_view value, const Emit& emit) {
    std::string names, durations, timings, delays, counts, directions, fills, states;
    const auto add = [](std::string& list, std::string_view v) { list += (list.empty() ? "" : ", ") + std::string(v); };
    for (const std::string_view layer : splitCommas(value)) {
        std::string name = "none", dur = "0s", fn = "ease", delay = "0s", count = "1", dir = "normal", fill = "none",
                    state = "running";
        bool haveDur = false;
        for (const std::string_view part : splitSpaces(layer)) {
            const std::string l = lower(part);
            if (parseTime(part)) {
                (haveDur ? delay : dur) = std::string(part);
                haveDur = true;
            } else if (l == "ease" || l == "linear" || l == "ease-in" || l == "ease-out" || l == "ease-in-out" ||
                       l == "step-start" || l == "step-end" || l.starts_with("cubic-bezier(") ||
                       l.starts_with("steps(")) {
                fn = std::string(part);
            } else if (l == "infinite" || parseNumber(part)) {
                count = std::string(part);
            } else if (l == "normal" || l == "reverse" || l == "alternate" || l == "alternate-reverse") {
                dir = l;
            } else if (l == "forwards" || l == "backwards" || l == "both") {
                fill = l;
            } else if (l == "running" || l == "paused") {
                state = l;
            } else {
                name = std::string(part);
            }
        }
        add(names, name);
        add(durations, dur);
        add(timings, fn);
        add(delays, delay);
        add(counts, count);
        add(directions, dir);
        add(fills, fill);
        add(states, state);
    }
    emit(Property::AnimationName, names);
    emit(Property::AnimationDuration, durations);
    emit(Property::AnimationTimingFunction, timings);
    emit(Property::AnimationDelay, delays);
    emit(Property::AnimationIterationCount, counts);
    emit(Property::AnimationDirection, directions);
    emit(Property::AnimationFillMode, fills);
    emit(Property::AnimationPlayState, states);
}

void borderImage(std::string_view value, const Emit& emit) {
    if (isGlobalKeyword(value) || lower(value) == "none") {
        emit(Property::BorderImageSource, value);
        if (isGlobalKeyword(value)) {
            emit(Property::BorderImageSlice, value);
            emit(Property::BorderImageWidth, value);
            emit(Property::BorderImageOutset, value);
            emit(Property::BorderImageRepeat, value);
        } else {
            emit(Property::BorderImageSlice, "100%");
            emit(Property::BorderImageWidth, "1");
            emit(Property::BorderImageOutset, "0");
            emit(Property::BorderImageRepeat, "stretch");
        }
        return;
    }
    // <source> || <slice> [/ <width> [/ <outset>]] || <repeat>
    std::string source = "none", slice, width, outset, repeat;
    int section = 0; // 0 slice, 1 width, 2 outset
    for (const std::string_view part : splitSpaces(value)) {
        const std::string l = lower(part);
        if (part == "/") {
            ++section;
            continue;
        }
        if (l.starts_with("url(") || l.find("gradient(") != std::string::npos) source = std::string(part);
        else if (l == "stretch" || l == "repeat" || l == "round" || l == "space")
            repeat += (repeat.empty() ? "" : " ") + l;
        else {
            std::string& dst = section == 0 ? slice : section == 1 ? width : outset;
            dst += (dst.empty() ? "" : " ") + std::string(part);
        }
    }
    emit(Property::BorderImageSource, source);
    emit(Property::BorderImageSlice, slice.empty() ? "100%" : slice);
    emit(Property::BorderImageWidth, width.empty() ? "1" : width);
    emit(Property::BorderImageOutset, outset.empty() ? "0" : outset);
    emit(Property::BorderImageRepeat, repeat.empty() ? "stretch" : repeat);
}

void mask(std::string_view value, const Emit& emit) {
    std::string image = "none", rep = "repeat", size = "auto", pos;
    bool inSize = false;
    for (const std::string_view part : splitSpaces(value)) {
        const std::string l = lower(part);
        if (part == "/") {
            inSize = true;
            continue;
        }
        if (inSize) size = size == "auto" ? std::string(part) : size + " " + std::string(part);
        else if (l.starts_with("url(") || l.find("gradient(") != std::string::npos || l == "none")
            image = std::string(part);
        else if (isRepeat(part)) rep = std::string(part);
        else pos += (pos.empty() ? "" : " ") + std::string(part);
    }
    emit(Property::MaskImage, image);
    emit(Property::MaskRepeat, rep);
    emit(Property::MaskSize, size);
    emit(Property::MaskPosition, pos.empty() ? "0% 0%" : pos);
}

} // namespace

std::optional<Property> propertyFromName(std::string_view name) {
    const auto& m = byName();
    const auto it = m.find(name);
    if (it == m.end()) return std::nullopt;
    return it->second;
}

std::string_view propertyName(Property p) { return kInfo[static_cast<size_t>(p)].name; }
bool propertyInherited(Property p) { return kInfo[static_cast<size_t>(p)].inherited; }
std::string_view propertyInitial(Property p) { return kInfo[static_cast<size_t>(p)].initial; }

void expandShorthand(std::string_view property, std::string_view value, const Emit& emit) {
    if (const std::optional<Property> p = propertyFromName(property)) {
        emit(*p, value);
        return;
    }
    const std::string name = lower(property);
    if (name == "margin")
        box(value, Property::MarginTop, Property::MarginRight, Property::MarginBottom, Property::MarginLeft, emit);
    else if (name == "padding")
        box(value, Property::PaddingTop, Property::PaddingRight, Property::PaddingBottom, Property::PaddingLeft, emit);
    else if (name == "inset") box(value, Property::Top, Property::Right, Property::Bottom, Property::Left, emit);
    else if (name == "border-width")
        box(value, Property::BorderTopWidth, Property::BorderRightWidth, Property::BorderBottomWidth,
            Property::BorderLeftWidth, emit);
    else if (name == "border-style")
        box(value, Property::BorderTopStyle, Property::BorderRightStyle, Property::BorderBottomStyle,
            Property::BorderLeftStyle, emit);
    else if (name == "border-color")
        box(value, Property::BorderTopColor, Property::BorderRightColor, Property::BorderBottomColor,
            Property::BorderLeftColor, emit);
    else if (name == "border-radius") {
        const std::string_view first = value.substr(0, value.find('/')); // horizontal radii only
        box(first, Property::BorderTopLeftRadius, Property::BorderTopRightRadius, Property::BorderBottomRightRadius,
            Property::BorderBottomLeftRadius, emit);
    } else if (name == "border") {
        borderSide(value, Property::BorderTopWidth, Property::BorderTopStyle, Property::BorderTopColor, emit);
        borderSide(value, Property::BorderRightWidth, Property::BorderRightStyle, Property::BorderRightColor, emit);
        borderSide(value, Property::BorderBottomWidth, Property::BorderBottomStyle, Property::BorderBottomColor, emit);
        borderSide(value, Property::BorderLeftWidth, Property::BorderLeftStyle, Property::BorderLeftColor, emit);
        borderImage("none", emit);
    } else if (name == "border-top")
        borderSide(value, Property::BorderTopWidth, Property::BorderTopStyle, Property::BorderTopColor, emit);
    else if (name == "border-right")
        borderSide(value, Property::BorderRightWidth, Property::BorderRightStyle, Property::BorderRightColor, emit);
    else if (name == "border-bottom")
        borderSide(value, Property::BorderBottomWidth, Property::BorderBottomStyle, Property::BorderBottomColor, emit);
    else if (name == "border-left")
        borderSide(value, Property::BorderLeftWidth, Property::BorderLeftStyle, Property::BorderLeftColor, emit);
    else if (name == "border-image") borderImage(value, emit);
    else if (name == "background") background(value, emit);
    else if (name == "background-position") {
        std::string x = "0%", y = "0%";
        if (isGlobalKeyword(value)) x = y = std::string(value);
        else position(value, x, y);
        emit(Property::BackgroundPositionX, x);
        emit(Property::BackgroundPositionY, y);
    } else if (name == "flex") flex(value, emit);
    else if (name == "flex-flow") {
        for (const std::string_view part : splitSpaces(value)) {
            const std::string l = lower(part);
            if (l == "wrap" || l == "nowrap" || l == "wrap-reverse") emit(Property::FlexWrap, part);
            else emit(Property::FlexDirection, part);
        }
    } else if (name == "gap" || name == "grid-gap") {
        const std::vector<std::string_view> v = splitSpaces(value);
        if (v.empty()) return;
        emit(Property::RowGap, v[0]);
        emit(Property::ColumnGap, v.size() > 1 ? v[1] : v[0]);
    } else if (name == "overflow") {
        const std::vector<std::string_view> v = splitSpaces(value);
        if (v.empty()) return;
        emit(Property::OverflowX, v[0]);
        emit(Property::OverflowY, v.size() > 1 ? v[1] : v[0]);
    } else if (name == "transition") transition(value, emit);
    else if (name == "animation") animation(value, emit);
    else if (name == "mask" || name == "-webkit-mask") mask(value, emit);
    else if (name == "text-decoration") {
        for (const std::string_view part : splitSpaces(value)) {
            const std::string l = lower(part);
            if (l == "none" || l == "underline" || l == "overline" || l == "line-through")
                emit(Property::TextDecorationLine, part);
        }
    } else if (name == "place-items") {
        const std::vector<std::string_view> v = splitSpaces(value);
        if (!v.empty()) emit(Property::AlignItems, v[0]);
    }
    // outline, font and anything else: not drawn, so not kept.
}

} // namespace galleria::css
