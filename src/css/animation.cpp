#include "galleria/css/animation.hpp"

#include "galleria/css/values.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>

namespace galleria::css {

namespace {

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::string_view at(const std::vector<std::string_view>& list, size_t i, std::string_view fallback) {
    return list.empty() ? fallback : list[i % list.size()];
}

// ---- value interpolation ---------------------------------------------------------

std::string formatLength(const Length& l) {
    if (l.hasPercent && std::fabs(l.px) > 1e-4f)
        return "calc(" + formatNumber(l.px) + "px + " + formatNumber(l.percent) + "%)";
    if (l.hasPercent) return formatNumber(l.percent) + "%";
    return formatNumber(l.px) + "px";
}

std::optional<std::string> lerpLength(std::string_view a, std::string_view b, float t, const LengthContext& ctx) {
    const std::optional<Length> la = parseLength(a, ctx), lb = parseLength(b, ctx);
    if (!la || !lb || !la->isValue() || !lb->isValue()) return std::nullopt;
    Length out;
    out.px = la->px + (lb->px - la->px) * t;
    out.percent = la->percent + (lb->percent - la->percent) * t;
    out.hasPercent = la->hasPercent || lb->hasPercent;
    return formatLength(out);
}

std::optional<std::string> lerpColor(std::string_view a, std::string_view b, float t) {
    const std::optional<porta::Vec4> ca = parseColor(a), cb = parseColor(b);
    if (!ca || !cb) return std::nullopt;
    // Premultiplied, as CSS Color 4 interpolates.
    const float alpha = ca->w + (cb->w - ca->w) * t;
    float rgb[3] = {0, 0, 0};
    if (alpha > 0) {
        const float pa[3] = {ca->x * ca->w, ca->y * ca->w, ca->z * ca->w},
                    pb[3] = {cb->x * cb->w, cb->y * cb->w, cb->z * cb->w};
        for (int i = 0; i < 3; ++i) rgb[i] = (pa[i] + (pb[i] - pa[i]) * t) / alpha;
    }
    const auto ch = [](float v) {
        return std::to_string(static_cast<int>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255)));
    };
    return "rgba(" + ch(rgb[0]) + ", " + ch(rgb[1]) + ", " + ch(rgb[2]) + ", " +
           formatNumber(std::clamp(alpha, 0.0f, 1.0f)) + ")";
}

struct TransformFn {
    std::string name; // lower-case, for matching
    std::vector<std::string> args;
    std::string written; // as written, for output
};

std::vector<TransformFn> parseTransform(std::string_view v) {
    std::vector<TransformFn> out;
    if (lower(v) == "none") return out;
    size_t i = 0;
    while (i < v.size()) {
        while (i < v.size() && v[i] == ' ') ++i;
        const size_t open = v.find('(', i);
        if (open == std::string_view::npos) break;
        size_t close = open + 1;
        for (int depth = 1; close < v.size() && depth > 0; ++close) {
            if (v[close] == '(') depth++;
            else if (v[close] == ')') depth--;
        }
        TransformFn f;
        f.written = std::string(v.substr(i, open - i));
        f.name = lower(f.written);
        for (const std::string_view a : splitCommas(v.substr(open + 1, close - open - 2))) f.args.emplace_back(a);
        out.push_back(std::move(f));
        i = close;
    }
    return out;
}

TransformFn identityOf(const TransformFn& f) {
    TransformFn id{f.name, {}, f.written};
    const bool scale = f.name.starts_with("scale");
    const bool angle = f.name.starts_with("rotate") || f.name.starts_with("skew");
    for (size_t k = 0; k < f.args.size(); ++k) id.args.push_back(scale ? "1" : angle ? "0deg" : "0px");
    return id;
}

std::optional<std::string> lerpTransform(std::string_view a, std::string_view b, float t, const LengthContext& ctx) {
    std::vector<TransformFn> fa = parseTransform(a), fb = parseTransform(b);
    if (fa.empty() && fb.empty()) return std::string("none");
    if (fa.empty())
        for (const TransformFn& f : fb) fa.push_back(identityOf(f));
    if (fb.empty())
        for (const TransformFn& f : fa) fb.push_back(identityOf(f));
    if (fa.size() != fb.size()) return std::nullopt;
    std::string out;
    for (size_t i = 0; i < fa.size(); ++i) {
        if (fa[i].name != fb[i].name || fa[i].args.size() != fb[i].args.size()) return std::nullopt;
        std::string fn = fb[i].written + "(";
        for (size_t k = 0; k < fa[i].args.size(); ++k) {
            const std::string& x = fa[i].args[k];
            const std::string& y = fb[i].args[k];
            std::string v;
            const auto hasAngleUnit = [](const std::string& q) {
                const std::string l = lower(q);
                return l.find("deg") != std::string::npos || l.find("rad") != std::string::npos ||
                       l.find("turn") != std::string::npos;
            };
            const auto ax = parseAngle(x), ay = parseAngle(y);
            const auto nx = parseNumber(x), ny = parseNumber(y);
            if (ax && ay && (hasAngleUnit(x) || hasAngleUnit(y))) {
                v = formatNumber(*ax + (*ay - *ax) * t) + "deg"; // rotate / skew
            } else if (nx && ny && fa[i].name.starts_with("scale")) {
                v = formatNumber(*nx + (*ny - *nx) * t); // scale factors
            } else if (const std::optional<std::string> l = lerpLength(x, y, t, ctx)) {
                v = *l; // translate
            } else if (nx && ny) {
                v = formatNumber(*nx + (*ny - *nx) * t);
            } else {
                return std::nullopt;
            }
            fn += (k ? ", " : "") + v;
        }
        out += (out.empty() ? "" : " ") + fn + ")";
    }
    return out;
}

// Space-separated lists of lengths (background-size, background / mask positions, transform-origin).
std::optional<std::string> lerpLengthList(std::string_view a, std::string_view b, float t, const LengthContext& ctx) {
    const std::vector<std::string_view> la = splitSpaces(a), lb = splitSpaces(b);
    if (la.size() != lb.size() || la.empty()) return std::nullopt;
    std::string out;
    for (size_t i = 0; i < la.size(); ++i) {
        const std::optional<std::string> v = lerpLength(la[i], lb[i], t, ctx);
        if (!v) return std::nullopt;
        out += (i ? " " : "") + *v;
    }
    return out;
}

enum class Type { Discrete, Number, Integer, Length, Color, Transform, LengthList, Visibility };

Type typeOf(Property p) {
    switch (p) {
    case Property::Opacity:
    case Property::FlexGrow:
    case Property::FlexShrink: return Type::Number;
    case Property::ZIndex:
    case Property::Order: return Type::Integer;
    case Property::Color:
    case Property::BackgroundColor:
    case Property::BorderTopColor:
    case Property::BorderRightColor:
    case Property::BorderBottomColor:
    case Property::BorderLeftColor:
    case Property::CaretColor: return Type::Color;
    case Property::Transform: return Type::Transform;
    case Property::BackgroundSize:
    case Property::BackgroundPositionX:
    case Property::BackgroundPositionY:
    case Property::TransformOrigin:
    case Property::MaskSize:
    case Property::MaskPosition: return Type::LengthList;
    case Property::Visibility: return Type::Visibility;
    case Property::Top:
    case Property::Right:
    case Property::Bottom:
    case Property::Left:
    case Property::Width:
    case Property::Height:
    case Property::MinWidth:
    case Property::MinHeight:
    case Property::MaxWidth:
    case Property::MaxHeight:
    case Property::MarginTop:
    case Property::MarginRight:
    case Property::MarginBottom:
    case Property::MarginLeft:
    case Property::PaddingTop:
    case Property::PaddingRight:
    case Property::PaddingBottom:
    case Property::PaddingLeft:
    case Property::BorderTopWidth:
    case Property::BorderRightWidth:
    case Property::BorderBottomWidth:
    case Property::BorderLeftWidth:
    case Property::BorderTopLeftRadius:
    case Property::BorderTopRightRadius:
    case Property::BorderBottomRightRadius:
    case Property::BorderBottomLeftRadius:
    case Property::FlexBasis:
    case Property::RowGap:
    case Property::ColumnGap:
    case Property::FontSize:
    case Property::LetterSpacing:
    case Property::LineHeight: return Type::Length;
    default: return Type::Discrete;
    }
}

// Cubic Bézier y for x (CSS Easing §3.3): solve x(s) = t by Newton, bisection as a fallback.
float bezier(float x1, float y1, float x2, float y2, float x) {
    const auto sample = [](float a, float b, float s) {
        return ((1 - 3 * b + 3 * a) * s + (3 * b - 6 * a)) * s * s + 3 * a * s;
    };
    const auto slope = [](float a, float b, float s) {
        return 3 * (1 - 3 * b + 3 * a) * s * s + 2 * (3 * b - 6 * a) * s + 3 * a;
    };
    float s = x;
    for (int i = 0; i < 8; ++i) {
        const float err = sample(x1, x2, s) - x;
        if (std::fabs(err) < 1e-5f) return sample(y1, y2, s);
        const float d = slope(x1, x2, s);
        if (std::fabs(d) < 1e-6f) break;
        s -= err / d;
    }
    float lo = 0, hi = 1;
    s = x;
    for (int i = 0; i < 30; ++i) {
        const float v = sample(x1, x2, s);
        if (std::fabs(v - x) < 1e-5f) break;
        (v < x ? lo : hi) = s;
        s = (lo + hi) / 2;
    }
    return sample(y1, y2, s);
}

bool transitionableName(std::string_view name, Property p) {
    const std::string n = lower(name);
    if (n == "all") return true;
    if (n == propertyName(p)) return true;
    // A shorthand covers its longhands.
    bool covered = false;
    expandShorthand(n, "0", [&](Property q, std::string_view) { covered = covered || q == p; });
    return covered;
}

} // namespace

float Easing::apply(float t) const {
    t = std::clamp(t, 0.0f, 1.0f);
    switch (kind) {
    case Kind::Linear: return t;
    case Kind::Steps: {
        const float n = static_cast<float>(std::max(steps, 1));
        float step = std::floor(t * n) + (jumpStart ? 1 : 0);
        if (t >= 1) step = n;
        return std::clamp(step / n, 0.0f, 1.0f);
    }
    case Kind::Bezier: return bezier(x1, y1, x2, y2, t);
    }
    return t;
}

Easing parseEasing(std::string_view value) {
    const std::string v = lower(value);
    Easing e;
    const auto curve = [&](float a, float b, float c, float d) {
        e.kind = Easing::Kind::Bezier;
        e.x1 = a;
        e.y1 = b;
        e.x2 = c;
        e.y2 = d;
    };
    if (v == "linear") e.kind = Easing::Kind::Linear;
    else if (v == "ease") curve(0.25f, 0.1f, 0.25f, 1.0f);
    else if (v == "ease-in") curve(0.42f, 0, 1, 1);
    else if (v == "ease-out") curve(0, 0, 0.58f, 1);
    else if (v == "ease-in-out") curve(0.42f, 0, 0.58f, 1);
    else if (v == "step-start") {
        e.kind = Easing::Kind::Steps;
        e.steps = 1;
        e.jumpStart = true;
    } else if (v == "step-end") {
        e.kind = Easing::Kind::Steps;
        e.steps = 1;
    } else if (v.starts_with("cubic-bezier(")) {
        const auto args = splitCommas(std::string_view(v).substr(13, v.size() - 14));
        if (args.size() == 4)
            curve(parseNumber(args[0]).value_or(0), parseNumber(args[1]).value_or(0), parseNumber(args[2]).value_or(1),
                  parseNumber(args[3]).value_or(1));
    } else if (v.starts_with("steps(")) {
        const auto args = splitCommas(std::string_view(v).substr(6, v.size() - 7));
        e.kind = Easing::Kind::Steps;
        e.steps = args.empty() ? 1 : static_cast<int>(parseNumber(args[0]).value_or(1));
        e.jumpStart = args.size() > 1 && (args[1] == "start" || args[1] == "jump-start");
    }
    return e;
}

std::string interpolate(Property p, const std::string& from, const std::string& to, float t, const LengthContext& ctx) {
    if (from == to) return to;
    const Type type = typeOf(p);
    if (type == Type::Visibility) {
        // Visible throughout when either end is visible (CSS Transitions §1).
        if (t <= 0) return from;
        if (t >= 1) return to;
        return from == "visible" || to == "visible" ? "visible" : (t < 0.5f ? from : to);
    }
    if (t <= 0) return from;
    if (t >= 1) return to;
    std::optional<std::string> v;
    switch (type) {
    case Type::Number:
    case Type::Integer: {
        const auto a = parseNumber(from), b = parseNumber(to);
        if (a && b) {
            const float x = *a + (*b - *a) * t;
            v = type == Type::Integer ? std::to_string(static_cast<int>(std::lround(x))) : formatNumber(x);
        }
        break;
    }
    case Type::Length: v = lerpLength(from, to, t, ctx); break;
    case Type::Color: v = lerpColor(from, to, t); break;
    case Type::Transform: v = lerpTransform(from, to, t, ctx); break;
    case Type::LengthList: v = lerpLengthList(from, to, t, ctx); break;
    default: break;
    }
    if (v) return *v;
    return t < 0.5f ? from : to; // discrete
}

bool affectsLayout(Property p) {
    switch (p) {
    case Property::Opacity:
    case Property::Transform:
    case Property::TransformOrigin:
    case Property::Color:
    case Property::BackgroundColor:
    case Property::BackgroundSize:
    case Property::BackgroundPositionX:
    case Property::BackgroundPositionY:
    case Property::BorderTopColor:
    case Property::BorderRightColor:
    case Property::BorderBottomColor:
    case Property::BorderLeftColor:
    case Property::Visibility:
    case Property::ZIndex:
    case Property::MaskSize:
    case Property::MaskPosition:
    case Property::CaretColor:
    case Property::BorderTopLeftRadius:
    case Property::BorderTopRightRadius:
    case Property::BorderBottomRightRadius:
    case Property::BorderBottomLeftRadius: return false;
    default: return true;
    }
}

bool Animator::running() const {
    for (const auto& [id, st] : mNodes) {
        if (!st.transitions.empty()) return true;
        for (const Running& r : st.animations)
            if (!r.ended) return true;
    }
    return false;
}

void Animator::restyled(const Document& doc, StyleEngine& styles, double nowMs, const std::vector<NodeId>* only) {
    mEngine = &styles;
    // Forget elements that left the document.
    for (auto it = mNodes.begin(); it != mNodes.end();) {
        if (!doc.valid(it->first) || !doc.connected(it->first) || !styles.style(it->first)) it = mNodes.erase(it);
        else ++it;
    }
    const size_t count = only ? only->size() : doc.nodeCount();
    for (size_t k = 0; k < count; ++k) {
        const NodeId id = only ? (*only)[k] : static_cast<NodeId>(k + 1);
        ComputedStyle* s = styles.mutableStyle(id);
        if (!s) continue;
        NodeState& st = mNodes[id];
        if (st.seen) {
            // Transitions: values that changed under a transition-* list naming them.
            const std::vector<std::string_view> props = splitCommas(s->get(Property::TransitionProperty));
            const std::vector<std::string_view> durations = splitCommas(s->get(Property::TransitionDuration));
            const std::vector<std::string_view> delays = splitCommas(s->get(Property::TransitionDelay));
            const std::vector<std::string_view> easings = splitCommas(s->get(Property::TransitionTimingFunction));
            for (size_t i = 0; i < kPropertyCount; ++i) {
                const auto p = static_cast<Property>(i);
                if (typeOf(p) == Type::Discrete) {
                    st.last[i] = s->values[i];
                    continue;
                }
                const std::string& now = s->values[i];
                const std::string& before = st.last[i];
                auto running = st.transitions.find(p);
                const bool retarget = running != st.transitions.end() && running->second.to != now;
                if (now != before || retarget) {
                    // The last entry of the list that names the property wins.
                    int match = -1;
                    for (size_t k = 0; k < props.size(); ++k)
                        if (transitionableName(props[k], p)) match = static_cast<int>(k);
                    const float duration =
                        match < 0 ? 0 : parseTime(at(durations, static_cast<size_t>(match), "0s")).value_or(0);
                    const float delay =
                        match < 0 ? 0 : parseTime(at(delays, static_cast<size_t>(match), "0s")).value_or(0);
                    if (duration > 0) {
                        // From where the property is now: the running transition's value, or the old one.
                        std::string from = before;
                        if (running != st.transitions.end()) {
                            const Transition& r = running->second;
                            const float k = r.duration > 0 ? static_cast<float>((nowMs - r.start) / r.duration) : 1;
                            from = interpolate(p, r.from, r.to, r.easing.apply(std::clamp(k, 0.0f, 1.0f)), s->lengths);
                        }
                        if (from != now) {
                            if (running != st.transitions.end())
                                mEvents.push_back({id, "transitioncancel", std::string(propertyName(p)), 0});
                            Transition t{from,
                                         now,
                                         nowMs + delay,
                                         duration,
                                         parseEasing(at(easings, static_cast<size_t>(match), "ease")),
                                         false};
                            st.transitions[p] = std::move(t);
                            mEvents.push_back({id, "transitionrun", std::string(propertyName(p)), 0});
                        } else if (running != st.transitions.end()) {
                            st.transitions.erase(running);
                        }
                    } else if (running != st.transitions.end()) {
                        mEvents.push_back({id, "transitioncancel", std::string(propertyName(p)), 0});
                        st.transitions.erase(running);
                    }
                }
                st.last[i] = now;
            }
        } else {
            st.last = s->values;
            st.seen = true;
        }
        // Animations: one per animation-name entry; a name that stays keeps its clock.
        std::vector<Running> next;
        for (const std::string_view name : splitCommas(s->get(Property::AnimationName))) {
            const std::string n(name);
            if (n == "none" || !styles.keyframes(n)) continue;
            auto keep =
                std::find_if(st.animations.begin(), st.animations.end(), [&](const Running& r) { return r.name == n; });
            if (keep != st.animations.end()) next.push_back(*keep);
            else next.push_back(Running{n, nowMs, -1, false, false});
        }
        for (const Running& r : st.animations)
            if (!r.ended && std::none_of(next.begin(), next.end(), [&](const Running& x) { return x.name == r.name; }))
                mEvents.push_back({id, "animationcancel", r.name, 0});
        st.animations = std::move(next);
    }
    apply(styles, nowMs);
}

Animator::Frame Animator::apply(StyleEngine& styles, double nowMs) {
    mEngine = &styles;
    Frame frame;
    for (auto& [id, st] : mNodes) {
        if (st.transitions.empty() && st.animations.empty()) continue;
        ComputedStyle* s = styles.mutableStyle(id);
        if (!s) continue;
        applyNode(id, st, *s, nowMs, frame);
    }
    return frame;
}

void Animator::applyNode(NodeId id, NodeState& st, ComputedStyle& s, double nowMs, Frame& frame) {
    for (auto it = st.transitions.begin(); it != st.transitions.end();) {
        const Property p = it->first;
        Transition& t = it->second;
        const double elapsed = nowMs - t.start;
        std::string value;
        bool done = false;
        if (elapsed < 0) {
            value = t.from; // in its delay
        } else {
            if (!t.started) {
                t.started = true;
                mEvents.push_back({id, "transitionstart", std::string(propertyName(p)), 0});
            }
            const float k = t.duration > 0 ? static_cast<float>(elapsed / t.duration) : 1.0f;
            if (k >= 1) {
                value = t.to;
                done = true;
            } else {
                value = interpolate(p, t.from, t.to, t.easing.apply(k), s.lengths);
            }
        }
        s.values[static_cast<size_t>(p)] = value;
        frame.active = true;
        frame.layoutDirty = frame.layoutDirty || affectsLayout(p);
        if (done) {
            mEvents.push_back({id, "transitionend", std::string(propertyName(p)), t.duration / 1000.0f});
            it = st.transitions.erase(it);
        } else {
            ++it;
        }
    }

    const std::vector<std::string_view> names = splitCommas(s.get(Property::AnimationName));
    const std::vector<std::string_view> durations = splitCommas(s.get(Property::AnimationDuration));
    const std::vector<std::string_view> delays = splitCommas(s.get(Property::AnimationDelay));
    const std::vector<std::string_view> easings = splitCommas(s.get(Property::AnimationTimingFunction));
    const std::vector<std::string_view> counts = splitCommas(s.get(Property::AnimationIterationCount));
    const std::vector<std::string_view> directions = splitCommas(s.get(Property::AnimationDirection));
    const std::vector<std::string_view> fills = splitCommas(s.get(Property::AnimationFillMode));
    for (Running& r : st.animations) {
        const KeyframesRule* rule = mEngine ? mEngine->keyframes(r.name) : nullptr;
        if (!rule) continue;
        size_t index = 0;
        for (size_t k = 0; k < names.size(); ++k)
            if (names[k] == r.name) index = k;
        const float duration = parseTime(at(durations, index, "0s")).value_or(0);
        const float delay = parseTime(at(delays, index, "0s")).value_or(0);
        const std::string countText = lower(at(counts, index, "1"));
        const double count =
            countText == "infinite" ? std::numeric_limits<double>::infinity() : parseNumber(countText).value_or(1);
        const std::string direction = lower(at(directions, index, "normal"));
        const std::string fill = lower(at(fills, index, "none"));
        const Easing easing = parseEasing(at(easings, index, "ease"));

        const double local = nowMs - r.start - delay;
        const double total = duration * count;
        double progress; // within the iteration, 0..1
        double iteration;
        if (local < 0) {
            if (fill != "backwards" && fill != "both") continue;
            progress = 0;
            iteration = 0;
        } else if (local >= total) {
            if (!r.ended) {
                if (!r.started) mEvents.push_back({id, "animationstart", r.name, 0});
                r.started = r.ended = true;
                mEvents.push_back({id, "animationend", r.name, static_cast<float>(total / 1000.0)});
            }
            if (fill != "forwards" && fill != "both") continue;
            iteration = std::max(0.0, std::ceil(count) - 1);
            progress = count - std::floor(count) > 0 ? count - std::floor(count) : 1.0;
        } else {
            if (!r.started) {
                r.started = true;
                mEvents.push_back({id, "animationstart", r.name, 0});
            }
            iteration = duration > 0 ? std::floor(local / duration) : 0;
            progress = duration > 0 ? std::fmod(local, static_cast<double>(duration)) / duration : 1;
            if (r.iteration >= 0 && static_cast<int>(iteration) != r.iteration)
                mEvents.push_back({id, "animationiteration", r.name, static_cast<float>(local / 1000.0)});
            r.iteration = static_cast<int>(iteration);
            frame.active = true;
        }
        const bool odd = std::fmod(iteration, 2.0) >= 1.0;
        if (direction == "reverse" || (direction == "alternate" && odd) || (direction == "alternate-reverse" && !odd))
            progress = 1 - progress;

        // Each animated property's keyframes (implicit 0% / 100% take the element's own value).
        struct Stop {
            float offset;
            std::string value;
            Easing easing;
        };
        std::map<Property, std::vector<Stop>> tracks;
        for (const Keyframe& f : rule->frames) {
            Easing frameEasing = easing;
            for (const Declaration& d : f.declarations)
                if (d.property == "animation-timing-function") frameEasing = parseEasing(d.value);
            for (const Declaration& d : f.declarations) {
                if (d.property.starts_with("animation")) continue;
                const std::optional<std::string> v = substituteVars(d.value, s.vars());
                if (!v) continue;
                expandShorthand(d.property, *v, [&](Property p, std::string_view value) {
                    for (const float o : f.offsets) tracks[p].push_back(Stop{o, std::string(value), frameEasing});
                });
            }
        }
        for (auto& [p, stops] : tracks) {
            std::stable_sort(stops.begin(), stops.end(),
                             [](const Stop& a, const Stop& b) { return a.offset < b.offset; });
            const std::string& base = st.last[static_cast<size_t>(p)];
            if (stops.front().offset > 0) stops.insert(stops.begin(), Stop{0, base, easing});
            if (stops.back().offset < 1) stops.push_back(Stop{1, base, easing});
            const float t = static_cast<float>(progress);
            size_t k = 0;
            while (k + 1 < stops.size() && stops[k + 1].offset < t) ++k;
            const Stop& a = stops[k];
            const Stop& b = stops[std::min(k + 1, stops.size() - 1)];
            const float span = b.offset - a.offset;
            const float localT = span > 0 ? std::clamp((t - a.offset) / span, 0.0f, 1.0f) : 1.0f;
            s.values[static_cast<size_t>(p)] = interpolate(p, a.value, b.value, a.easing.apply(localT), s.lengths);
            frame.layoutDirty = frame.layoutDirty || affectsLayout(p);
        }
    }
}

} // namespace galleria::css
