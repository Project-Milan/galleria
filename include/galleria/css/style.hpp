// The cascade: stylesheets + inline styles → a computed style per element (and per ::before /
// ::after). Values are kept as computed text with var() substituted and inheritance applied; typed
// readers parse them against the element's own length context.
#pragma once
#include "galleria/css/properties.hpp"
#include "galleria/css/selector.hpp"
#include "galleria/css/stylesheet.hpp"
#include "galleria/css/values.hpp"
#include "galleria/dom.hpp"

#include <array>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace galleria::css {

using CustomProperties = std::map<std::string, std::string>; // --name → value

struct ComputedStyle {
    std::array<std::string, kPropertyCount> values;
    // The custom properties in effect (inherited), shared with the parent unless this element sets
    // some: a theme's hundreds of variables aren't copied to every element on every restyle.
    std::shared_ptr<const CustomProperties> custom;
    LengthContext lengths; // fontSize is this element's computed font-size

    const CustomProperties& vars() const {
        static const CustomProperties kNone;
        return custom ? *custom : kNone;
    }
    const std::string& get(Property p) const { return values[static_cast<size_t>(p)]; }
    std::string_view keyword(Property p) const { return get(p); }
    bool is(Property p, std::string_view keyword) const { return get(p) == keyword; }
    std::optional<Length> length(Property p) const { return parseLength(get(p), lengths); }
    float number(Property p, float fallback = 0) const { return parseNumber(get(p)).value_or(fallback); }
    porta::Vec4 color(Property p) const;
    float fontSize() const { return lengths.fontSize; }
    bool displayNone() const { return get(Property::Display) == "none"; }
};

// One stylesheet's rules with a parse of their text, kept while the text stays the same.
struct SheetInput {
    std::string text;
    std::string url; // base for relative url()s
};

class StyleEngine {
public:
    explicit StyleEngine(std::unique_ptr<CssParser> parser = createCssParser());

    void setViewport(float width, float height);
    // Sets the stylesheets (document order). Re-parses only sheets whose text changed.
    void setSheets(const std::vector<SheetInput>& sheets);
    // Resolves every element's style.
    void resolve(const Document& doc, const MatchContext& ctx = {});
    // Resolves again the elements under each root (inclusive) against their parents' styles as
    // they are, after an interaction state changed there and the document didn't; returns them.
    std::vector<NodeId> resolveSubtrees(const Document& doc, const std::vector<NodeId>& roots, const MatchContext& ctx);
    // Some rule's :hover reaches later siblings (`a:hover + b`, `a:hover ~ b`).
    bool hoverReachesSiblings() const { return mHoverReachesSiblings; }

    const ComputedStyle* style(NodeId id) const;
    // For the animator, which writes animated values over the computed ones.
    ComputedStyle* mutableStyle(NodeId id) { return id < mStyles.size() ? mStyles[id].get() : nullptr; }
    const ComputedStyle* pseudo(NodeId id, PseudoElement which) const;

    const KeyframesRule* keyframes(std::string_view name) const;
    std::vector<const FontFaceRule*> fontFaces() const;
    const CssParser& parser() const { return *mParser; }

    // Matching statistics of the last resolve (for profiling).
    size_t candidatesTested() const { return mCandidates; }

private:
    struct RuleRef {
        const StyleRule* rule;
        uint32_t selector; // index into rule->selectors
        uint32_t order;    // source order across all sheets
    };
    struct Matched {
        const Declaration* decl;
        std::array<uint16_t, 3> specificity;
        uint32_t order;
        bool important;
        bool inlineStyle;
    };

    void index();
    bool mediaMatches(const std::string& media) const;
    void collect(const Document& doc, NodeId e, PseudoElement which, const MatchContext& ctx,
                 std::vector<Matched>& out);
    std::unique_ptr<ComputedStyle> compute(const Document& doc, NodeId e, const ComputedStyle* parent,
                                           std::vector<Matched>& decls,
                                           std::vector<std::pair<std::string, std::string>> inlineDecls) const;
    void resolveTree(const Document& doc, NodeId e, const ComputedStyle* parent, const MatchContext& ctx);

    std::unique_ptr<CssParser> mParser;
    struct ParsedSheet {
        std::string text;
        std::string url;
        StyleSheet sheet;
    };
    std::vector<ParsedSheet> mSheets;
    bool mIndexDirty = true;
    bool mHoverReachesSiblings = false;

    std::unordered_map<std::string, std::vector<RuleRef>> mById, mByClass, mByTag;
    std::vector<RuleRef> mUniversal;
    float mViewportW = 1280, mViewportH = 720;
    float mRootFontSize = 16;

    std::vector<std::unique_ptr<ComputedStyle>> mStyles;  // by NodeId
    std::unordered_map<uint64_t, std::unique_ptr<ComputedStyle>> mPseudo; // (id << 8 | pseudo)
    size_t mCandidates = 0;
};

// var() substitution against a custom-property map; nullopt when a reference has no value or
// fallback (the declaration is then invalid at computed-value time).
std::optional<std::string> substituteVars(std::string_view value, const std::map<std::string, std::string>& custom,
                                          int depth = 0);

} // namespace galleria::css
