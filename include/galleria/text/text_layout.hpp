// Lays out a paragraph of styled text runs into lines: white-space processing, line breaking at
// spaces (and anywhere between CJK characters), letter-spacing, kerning, line heights by CSS's
// half-leading model, and alignment. The result is what layout measures and paint draws.
#pragma once
#include "galleria/dom.hpp"
#include "galleria/text/font.hpp"
#include "porta/vec.hpp"

#include <limits>
#include <string>
#include <vector>

namespace galleria {

enum class WhiteSpace : uint8_t { Normal, NoWrap, Pre, PreWrap, PreLine };
enum class TextAlign : uint8_t { Left, Right, Center, Justify };

struct TextStyle {
    std::vector<const FontFile*> faces; // fallback order
    float size = 16;
    float letterSpacing = 0;
    float lineHeight = -1; // px; < 0 = normal
    WhiteSpace whiteSpace = WhiteSpace::Normal;
    bool breakWords = false; // overflow-wrap: anywhere / break-word
    bool upperCase = false;  // text-transform: uppercase
};

struct TextRun {
    std::string text;
    uint32_t style = 0; // index into the styles
    NodeId node = kNoNode; // the text node (or element) it came from
};

struct PositionedGlyph {
    uint32_t codepoint;
    const FontFile* face;
    float x;       // pen x within the line
    float advance;
    uint32_t run;  // index of the TextRun
};

struct TextLine {
    float top = 0;      // within the paragraph
    float height = 0;
    float baseline = 0; // from the paragraph top
    float width = 0;    // ink advance, trailing spaces excluded
    float offsetX = 0;  // alignment shift
    std::vector<PositionedGlyph> glyphs;
};

struct TextLayout {
    std::vector<TextLine> lines;
    float width = 0;  // widest line
    float height = 0;
};

inline constexpr float kUnbounded = std::numeric_limits<float>::infinity();

// `strut` is the block's own style: every line is at least its line height.
TextLayout layoutText(const std::vector<TextRun>& runs, const std::vector<TextStyle>& styles, const TextStyle& strut,
                      float maxWidth, TextAlign align);

} // namespace galleria
