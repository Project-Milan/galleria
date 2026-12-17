#include "galleria/css/style.hpp"

#include <algorithm>
#include <cctype>
#include <functional>

namespace galleria::css {

namespace {

// The user-agent defaults the bundle's own sheets build on (a browser's, for the elements it uses).
constexpr std::string_view kUserAgentSheet = R"(
html, body, div, p, ul, ol, li, h1, h2, h3, h4, h5, h6, header, footer, section, nav, main, article,
aside, form, fieldset, pre, blockquote, figure, figcaption, dl, dt, dd, hr, address, details, summary { display: block }
head, style, script, title, link, meta, template, noscript, base { display: none }
[hidden] { display: none }
body { margin: 8px }
p { margin-top: 1em; margin-bottom: 1em }
h1 { font-size: 2em; font-weight: bold; margin-top: 0.67em; margin-bottom: 0.67em }
h2 { font-size: 1.5em; font-weight: bold; margin-top: 0.83em; margin-bottom: 0.83em }
h3 { font-size: 1.17em; font-weight: bold; margin-top: 1em; margin-bottom: 1em }
b, strong { font-weight: bold }
i, em { font-style: italic }
ul, ol { padding-left: 40px; margin-top: 1em; margin-bottom: 1em }
li { display: list-item }
button, input, textarea, select { display: inline-block }
pre { white-space: pre }
)";

uint64_t pseudoKey(NodeId id, PseudoElement which) {
    return (static_cast<uint64_t>(id) << 8) | static_cast<uint64_t>(which);
}

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

// The rightmost compound's most selective key, for bucketing.
enum class Bucket { Id, Class, Tag, Universal };
Bucket bucketOf(const ComplexSelector& sel, std::string& key) {
    const CompoundSelector& c = sel.compounds.back();
    for (const SimpleSelector& s : c.parts)
        if (s.kind == SimpleSelector::Kind::Id) {
            key = s.value;
            return Bucket::Id;
        }
    for (const SimpleSelector& s : c.parts)
        if (s.kind == SimpleSelector::Kind::Class) {
            key = s.value;
            return Bucket::Class;
        }
    for (const SimpleSelector& s : c.parts)
        if (s.kind == SimpleSelector::Kind::Type) {
            key = s.value;
            return Bucket::Tag;
        }
    return Bucket::Universal;
}

bool mentionsHover(const CompoundSelector& c);
bool hoverBeforeSibling(const ComplexSelector& sel) {
    for (size_t i = 0; i < sel.compounds.size(); ++i) {
        const CompoundSelector& c = sel.compounds[i];
        for (const SimpleSelector& s : c.parts)
            for (const ComplexSelector& arg : s.args)
                if (hoverBeforeSibling(arg)) return true;
        if (!mentionsHover(c)) continue;
        for (size_t k = i; k < sel.combinators.size(); ++k)
            if (sel.combinators[k] == Combinator::NextSibling || sel.combinators[k] == Combinator::SubsequentSibling)
                return true;
    }
    return false;
}
bool mentionsHover(const CompoundSelector& c) {
    for (const SimpleSelector& s : c.parts) {
        if (s.kind == SimpleSelector::Kind::PseudoClass && s.value == "hover") return true;
        for (const ComplexSelector& arg : s.args)
            for (const CompoundSelector& ac : arg.compounds)
                if (mentionsHover(ac)) return true;
    }
    return false;
}

float fontSizeKeyword(std::string_view k) {
    if (k == "xx-small") return 9;
    if (k == "x-small") return 10;
    if (k == "small") return 13;
    if (k == "medium") return 16;
    if (k == "large") return 18;
    if (k == "x-large") return 24;
    if (k == "xx-large") return 32;
    return 0;
}

bool isGlobal(std::string_view v) { return v == "inherit" || v == "initial" || v == "unset" || v == "revert"; }

} // namespace

porta::Vec4 ComputedStyle::color(Property p) const {
    const porta::Vec4 current = p == Property::Color
                                    ? porta::Vec4{0, 0, 0, 1}
                                    : parseColor(get(Property::Color)).value_or(porta::Vec4{0, 0, 0, 1});
    return parseColor(get(p), current).value_or(porta::Vec4{0, 0, 0, 0});
}

std::optional<std::string> substituteVars(std::string_view value, const std::map<std::string, std::string>& custom,
                                          int depth) {
    if (value.find("var(") == std::string_view::npos) return std::string(value);
    if (depth > 16) return std::nullopt; // a reference cycle
    std::string out;
    size_t i = 0;
    while (i < value.size()) {
        const size_t at = value.find("var(", i);
        if (at == std::string_view::npos) {
            out.append(value.substr(i));
            break;
        }
        // "var(" must start a function, not end an identifier ("somevar(").
        if (at > 0 &&
            (std::isalnum(static_cast<unsigned char>(value[at - 1])) || value[at - 1] == '-' || value[at - 1] == '_')) {
            out.append(value.substr(i, at + 4 - i));
            i = at + 4;
            continue;
        }
        out.append(value.substr(i, at - i));
        // The matching ')'.
        size_t j = at + 4;
        int depthParen = 1;
        size_t comma = std::string_view::npos;
        for (; j < value.size() && depthParen > 0; ++j) {
            const char c = value[j];
            if (c == '(') depthParen++;
            else if (c == ')') depthParen--;
            else if (c == ',' && depthParen == 1 && comma == std::string_view::npos) comma = j;
        }
        const size_t close = j - 1; // the ')'
        std::string_view name = value.substr(at + 4, (comma == std::string_view::npos ? close : comma) - at - 4);
        while (!name.empty() && name.front() == ' ') name.remove_prefix(1);
        while (!name.empty() && name.back() == ' ') name.remove_suffix(1);
        const auto it = custom.find(std::string(name));
        std::optional<std::string> replacement;
        if (it != custom.end() && !it->second.empty()) {
            replacement = substituteVars(it->second, custom, depth + 1);
        }
        if (!replacement && comma != std::string_view::npos) {
            std::string_view fallback = value.substr(comma + 1, close - comma - 1);
            while (!fallback.empty() && fallback.front() == ' ') fallback.remove_prefix(1);
            replacement = substituteVars(fallback, custom, depth + 1);
        }
        if (!replacement) return std::nullopt;
        out += *replacement;
        i = close + 1;
    }
    return out;
}

StyleEngine::StyleEngine(std::unique_ptr<CssParser> parser) : mParser(std::move(parser)) {
    ParsedSheet ua;
    ua.text = std::string(kUserAgentSheet);
    ua.sheet = mParser->parse(ua.text);
    ua.url = "ua:";
    mSheets.push_back(std::move(ua));
}

void StyleEngine::setViewport(float width, float height) {
    mViewportW = width;
    mViewportH = height;
}

void StyleEngine::setSheets(const std::vector<SheetInput>& sheets) {
    // mSheets[0] is the user-agent sheet.
    bool changed = sheets.size() + 1 != mSheets.size();
    for (size_t i = 0; !changed && i < sheets.size(); ++i) changed = mSheets[i + 1].text != sheets[i].text;
    if (!changed) return;
    std::vector<ParsedSheet> next;
    next.push_back(std::move(mSheets[0]));
    for (const SheetInput& in : sheets) {
        auto it =
            std::find_if(mSheets.begin() + 1, mSheets.end(), [&](const ParsedSheet& p) { return p.text == in.text; });
        if (it != mSheets.end() && it->text == in.text) {
            next.push_back(std::move(*it));
            it->text.clear(); // moved
        } else {
            ParsedSheet p;
            p.text = in.text;
            p.url = in.url;
            p.sheet = mParser->parse(in.text);
            next.push_back(std::move(p));
        }
    }
    mSheets = std::move(next);
    mIndexDirty = true;
}

void StyleEngine::index() {
    mById.clear();
    mByClass.clear();
    mByTag.clear();
    mUniversal.clear();
    mHoverReachesSiblings = false;
    uint32_t order = 0;
    for (const ParsedSheet& s : mSheets) {
        for (const StyleRule& r : s.sheet.rules) {
            for (uint32_t i = 0; i < r.selectors.size(); ++i) {
                mHoverReachesSiblings = mHoverReachesSiblings || hoverBeforeSibling(r.selectors[i]);
                std::string key;
                const RuleRef ref{&r, i, order};
                switch (bucketOf(r.selectors[i], key)) {
                case Bucket::Id: mById[key].push_back(ref); break;
                case Bucket::Class: mByClass[key].push_back(ref); break;
                case Bucket::Tag: mByTag[key].push_back(ref); break;
                case Bucket::Universal: mUniversal.push_back(ref); break;
                }
            }
            ++order;
        }
    }
    mIndexDirty = false;
}

bool StyleEngine::mediaMatches(const std::string& media) const {
    if (media.empty()) return true;
    // Conditions joined by "and": (orientation: x), (min-width: n), (max-width: n), …
    const std::string m = lower(media);
    size_t i = 0;
    while ((i = m.find('(', i)) != std::string::npos) {
        const size_t close = m.find(')', i);
        if (close == std::string::npos) return false;
        std::string cond = m.substr(i + 1, close - i - 1);
        cond.erase(std::remove(cond.begin(), cond.end(), ' '), cond.end());
        const size_t colon = cond.find(':');
        const std::string feature = cond.substr(0, colon);
        const std::string value = colon == std::string::npos ? "" : cond.substr(colon + 1);
        const auto len = [&](const std::string& v) {
            return parseLength(v, LengthContext{16, mRootFontSize, mViewportW, mViewportH}).value_or(Length{}).px;
        };
        bool ok = true;
        if (feature == "orientation") ok = (value == "landscape") == (mViewportW >= mViewportH);
        else if (feature == "min-width") ok = mViewportW >= len(value);
        else if (feature == "max-width") ok = mViewportW <= len(value);
        else if (feature == "min-height") ok = mViewportH >= len(value);
        else if (feature == "max-height") ok = mViewportH <= len(value);
        else if (feature == "prefers-reduced-motion") ok = value == "no-preference";
        if (!ok) return false;
        i = close + 1;
    }
    return m.find("print") == std::string::npos || m.find("screen") != std::string::npos;
}

void StyleEngine::collect(const Document& doc, NodeId e, PseudoElement which, const MatchContext& ctx,
                          std::vector<Matched>& out) {
    const auto test = [&](const std::vector<RuleRef>& refs) {
        for (const RuleRef& ref : refs) {
            const ComplexSelector& sel = ref.rule->selectors[ref.selector];
            if (sel.pseudoElement != which) continue;
            ++mCandidates;
            if (!mediaMatches(ref.rule->media) || !matches(doc, e, sel, ctx)) continue;
            for (const Declaration& d : ref.rule->declarations)
                out.push_back(Matched{&d, sel.specificity, ref.order, d.important, false});
        }
    };
    if (const auto id = doc.attribute(e, "id")) {
        if (const auto it = mById.find(std::string(*id)); it != mById.end()) test(it->second);
    }
    if (const auto cls = doc.attribute(e, "class")) {
        std::string_view list = *cls;
        std::vector<std::string_view> seen;
        size_t i = 0;
        while (i < list.size()) {
            while (i < list.size() && std::isspace(static_cast<unsigned char>(list[i]))) ++i;
            size_t j = i;
            while (j < list.size() && !std::isspace(static_cast<unsigned char>(list[j]))) ++j;
            if (j > i) {
                const std::string_view c = list.substr(i, j - i);
                if (std::find(seen.begin(), seen.end(), c) == seen.end()) {
                    seen.push_back(c);
                    if (const auto it = mByClass.find(std::string(c)); it != mByClass.end()) test(it->second);
                }
            }
            i = j;
        }
    }
    if (const auto it = mByTag.find(doc.node(e).tag); it != mByTag.end()) test(it->second);
    test(mUniversal);
}

std::unique_ptr<ComputedStyle> StyleEngine::compute(
    const Document& doc, NodeId e, const ComputedStyle* parent, std::vector<Matched>& decls,
    std::vector<std::pair<std::string, std::string>> inlineDecls) const {
    (void)doc;
    (void)e;
    // Cascade order, lowest first: normal rules, inline, then !important rules.
    std::stable_sort(decls.begin(), decls.end(), [](const Matched& a, const Matched& b) {
        if (a.important != b.important) return !a.important;
        if (a.inlineStyle != b.inlineStyle) return !a.inlineStyle;
        if (a.specificity != b.specificity) return a.specificity < b.specificity;
        return a.order < b.order;
    });
    auto out = std::make_unique<ComputedStyle>();
    if (parent) out->custom = parent->custom; // shared until this element sets its own

    // Inline declarations sit between normal and important rules.
    std::vector<std::pair<const std::string*, const std::string*>> ordered;
    ordered.reserve(decls.size() + inlineDecls.size());
    size_t k = 0;
    for (; k < decls.size() && !decls[k].important; ++k)
        ordered.emplace_back(&decls[k].decl->property, &decls[k].decl->value);
    for (const auto& [p, v] : inlineDecls) ordered.emplace_back(&p, &v);
    for (; k < decls.size(); ++k) ordered.emplace_back(&decls[k].decl->property, &decls[k].decl->value);

    // Custom properties first: other values substitute them. Copied from the parent's only when
    // this element declares some.
    std::shared_ptr<CustomProperties> own;
    for (const auto& [p, v] : ordered) {
        if (!p->starts_with("--")) continue;
        if (!own) own = std::make_shared<CustomProperties>(out->vars());
        (*own)[*p] = *v;
    }
    if (own) out->custom = std::move(own);
    const CustomProperties& vars = out->vars();

    std::array<std::string, kPropertyCount> specified;
    std::array<bool, kPropertyCount> set{};
    for (const auto& [p, v] : ordered) {
        if (p->starts_with("--")) continue;
        const std::optional<std::string> value = substituteVars(*v, vars);
        expandShorthand(*p, value ? std::string_view(*value) : std::string_view("unset"),
                        [&](Property prop, std::string_view val) {
                            specified[static_cast<size_t>(prop)] = std::string(val);
                            set[static_cast<size_t>(prop)] = true;
                        });
    }

    // font-size first: em lengths everywhere else resolve against it.
    const float parentSize = parent ? parent->lengths.fontSize : 16.0f;
    const auto fsIndex = static_cast<size_t>(Property::FontSize);
    float fontSize = parentSize;
    if (set[fsIndex] && !isGlobal(specified[fsIndex])) {
        const std::string fs = lower(specified[fsIndex]);
        if (const float kw = fontSizeKeyword(fs)) fontSize = kw;
        else if (fs == "larger") fontSize = parentSize * 1.2f;
        else if (fs == "smaller") fontSize = parentSize / 1.2f;
        else if (const std::optional<Length> l =
                     parseLength(fs, LengthContext{parentSize, mRootFontSize, mViewportW, mViewportH}))
            fontSize = l->resolve(parentSize);
    } else if (set[fsIndex] && specified[fsIndex] == "initial") {
        fontSize = 16;
    }
    out->lengths = LengthContext{fontSize, mRootFontSize, mViewportW, mViewportH};

    for (size_t i = 0; i < kPropertyCount; ++i) {
        const auto prop = static_cast<Property>(i);
        std::string& v = out->values[i];
        const std::string& s = specified[i];
        const bool inherited = propertyInherited(prop);
        if (!set[i] || s == "unset" || s == "revert") {
            v = inherited && parent ? parent->values[i] : std::string(propertyInitial(prop));
        } else if (s == "inherit") {
            v = parent ? parent->values[i] : std::string(propertyInitial(prop));
        } else if (s == "initial") {
            v = std::string(propertyInitial(prop));
        } else {
            v = s;
        }
    }
    out->values[fsIndex] = formatNumber(fontSize) + "px";

    // Lengths that inherit as absolute values.
    for (const Property p : {Property::LineHeight, Property::LetterSpacing}) {
        std::string& v = out->values[static_cast<size_t>(p)];
        if (v == "normal" || parseNumber(v)) continue; // numbers inherit as numbers
        if (const std::optional<Length> l = parseLength(v, out->lengths); l && l->isValue())
            v = formatNumber(l->resolve(fontSize)) + "px";
    }
    // Border widths: none / hidden styles mean no width; keywords become px.
    const Property sides[4][2] = {{Property::BorderTopWidth, Property::BorderTopStyle},
                                  {Property::BorderRightWidth, Property::BorderRightStyle},
                                  {Property::BorderBottomWidth, Property::BorderBottomStyle},
                                  {Property::BorderLeftWidth, Property::BorderLeftStyle}};
    for (const auto& side : sides) {
        std::string& w = out->values[static_cast<size_t>(side[0])];
        const std::string& st = out->values[static_cast<size_t>(side[1])];
        if (st == "none" || st == "hidden") w = "0px";
        else if (w == "thin") w = "1px";
        else if (w == "medium") w = "3px";
        else if (w == "thick") w = "5px";
    }
    // currentcolor resolves against this element's colour.
    for (const Property p : {Property::BorderTopColor, Property::BorderRightColor, Property::BorderBottomColor,
                             Property::BorderLeftColor}) {
        std::string& v = out->values[static_cast<size_t>(p)];
        if (lower(v) == "currentcolor") v = out->values[static_cast<size_t>(Property::Color)];
    }
    return out;
}

void StyleEngine::resolveTree(const Document& doc, NodeId e, const ComputedStyle* parent, const MatchContext& ctx) {
    std::vector<Matched> decls;
    collect(doc, e, PseudoElement::None, ctx, decls);
    // A style="" attribute, then what script set through element.style (which wins).
    std::vector<std::pair<std::string, std::string>> inlineDecls;
    if (const auto attr = doc.attribute(e, "style"))
        for (const Declaration& d : mParser->parseDeclarations(*attr)) inlineDecls.emplace_back(d.property, d.value);
    inlineDecls.insert(inlineDecls.end(), doc.node(e).style.begin(), doc.node(e).style.end());
    std::unique_ptr<ComputedStyle> style = compute(doc, e, parent, decls, std::move(inlineDecls));
    if (e == doc.html()) {
        mRootFontSize = style->lengths.fontSize;
        style->lengths.rootFontSize = mRootFontSize;
    }
    const ComputedStyle* self = style.get();
    mStyles[e] = std::move(style);

    for (const PseudoElement which : {PseudoElement::Before, PseudoElement::After}) {
        std::vector<Matched> pd;
        collect(doc, e, which, ctx, pd);
        if (pd.empty()) continue;
        std::unique_ptr<ComputedStyle> ps = compute(doc, e, self, pd, {});
        const std::string& content = ps->get(Property::Content);
        if (content == "normal" || content == "none") continue;
        mPseudo[pseudoKey(e, which)] = std::move(ps);
    }

    for (const NodeId c : doc.node(e).children)
        if (doc.node(c).type == NodeType::Element) resolveTree(doc, c, self, ctx);
}

void StyleEngine::resolve(const Document& doc, const MatchContext& ctx) {
    if (mIndexDirty) index();
    mCandidates = 0;
    mStyles.clear();
    mStyles.resize(doc.nodeCount() + 1);
    mPseudo.clear();
    mRootFontSize = 16;
    resolveTree(doc, doc.html(), nullptr, ctx);
}

std::vector<NodeId> StyleEngine::resolveSubtrees(const Document& doc, const std::vector<NodeId>& roots,
                                                 const MatchContext& ctx) {
    std::vector<NodeId> done;
    if (mIndexDirty) index();
    for (const NodeId root : roots) {
        if (!root || root >= mStyles.size() || !mStyles[root]) continue; // not styled (yet)
        // A root inside another one is restyled with it.
        if (std::any_of(roots.begin(), roots.end(),
                        [&](NodeId other) { return other != root && doc.contains(other, root); }))
            continue;
        const size_t from = done.size();
        std::vector<NodeId> stack{root};
        while (!stack.empty()) {
            const NodeId n = stack.back();
            stack.pop_back();
            done.push_back(n);
            mPseudo.erase(pseudoKey(n, PseudoElement::Before));
            mPseudo.erase(pseudoKey(n, PseudoElement::After));
            for (const NodeId c : doc.node(n).children)
                if (doc.node(c).type == NodeType::Element) stack.push_back(c);
        }
        if (done.size() == from) continue;
        const NodeId parent = doc.node(root).parent;
        resolveTree(doc, root, parent ? style(parent) : nullptr, ctx);
    }
    return done;
}

const ComputedStyle* StyleEngine::style(NodeId id) const { return id < mStyles.size() ? mStyles[id].get() : nullptr; }

const ComputedStyle* StyleEngine::pseudo(NodeId id, PseudoElement which) const {
    const auto it = mPseudo.find(pseudoKey(id, which));
    return it == mPseudo.end() ? nullptr : it->second.get();
}

const KeyframesRule* StyleEngine::keyframes(std::string_view name) const {
    const KeyframesRule* found = nullptr;
    for (const ParsedSheet& s : mSheets)
        for (const KeyframesRule& k : s.sheet.keyframes)
            if (k.name == name) found = &k; // the last definition wins
    return found;
}

std::vector<const FontFaceRule*> StyleEngine::fontFaces() const {
    std::vector<const FontFaceRule*> out;
    for (const ParsedSheet& s : mSheets)
        for (const FontFaceRule& f : s.sheet.fontFaces) out.push_back(&f);
    return out;
}

} // namespace galleria::css
