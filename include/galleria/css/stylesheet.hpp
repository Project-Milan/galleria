// Parsed stylesheets, and the seam for the parser that produces them. Declaration values stay as
// normalized CSS text (tokens re-serialized, whitespace collapsed): var() substitution works on text,
// and each property parses its own grammar when it is computed.
#pragma once
#include "galleria/css/selector.hpp"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace galleria::css {

struct Declaration {
    std::string property; // lower-case; custom properties keep their case ("--baseFontSize")
    std::string value;
    bool important = false;
};

struct StyleRule {
    SelectorList selectors;
    std::vector<Declaration> declarations;
    std::string media; // the enclosing @media condition ("" = always)
};

struct Keyframe {
    std::vector<float> offsets; // 0..1 (from = 0, to = 1)
    std::vector<Declaration> declarations;
};

struct KeyframesRule {
    std::string name;
    std::vector<Keyframe> frames;
};

struct FontFaceRule {
    std::vector<Declaration> declarations; // font-family, src, font-weight, font-style, coh-font-sdf, …
};

struct StyleSheet {
    std::vector<StyleRule> rules;
    std::vector<KeyframesRule> keyframes;
    std::vector<FontFaceRule> fontFaces;
};

class CssParser {
public:
    virtual ~CssParser() = default;
    virtual StyleSheet parse(std::string_view css) const = 0;
    // A declaration block's contents (a style attribute, a keyframe).
    virtual std::vector<Declaration> parseDeclarations(std::string_view block) const = 0;
};

// Our parser over the CSS Syntax tokenizer.
std::unique_ptr<CssParser> createCssParser();

} // namespace galleria::css
