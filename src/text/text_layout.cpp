#include "galleria/text/text_layout.hpp"

#include <algorithm>
#include <cmath>

namespace galleria {

namespace {

bool isCjk(uint32_t cp) {
    return (cp >= 0x2E80 && cp <= 0x9FFF) || (cp >= 0xAC00 && cp <= 0xD7AF) || (cp >= 0xF900 && cp <= 0xFAFF) ||
           (cp >= 0xFF00 && cp <= 0xFFEF) || (cp >= 0x3040 && cp <= 0x30FF);
}

uint32_t toUpper(uint32_t cp) {
    if (cp >= 'a' && cp <= 'z') return cp - 32;
    if (cp >= 0xE0 && cp <= 0xFE && cp != 0xF7) return cp - 32;
    if (cp >= 0x430 && cp <= 0x44F) return cp - 32; // Cyrillic
    if (cp >= 0x3B1 && cp <= 0x3C9 && cp != 0x3C2) return cp - 32; // Greek
    return cp;
}

struct Item {
    uint32_t cp;
    uint32_t run;
    bool space;     // a collapsible / breakable space
    bool newline;   // a forced break
    bool breakAfter; // a break opportunity after this item
};

// Per-style line metrics: the inline box's ascent / descent with half-leading applied.
struct LineBox {
    float above = 0, below = 0;
    void add(const TextStyle& s) {
        const FontFile* face = s.faces.empty() ? nullptr : s.faces.front();
        const FontMetrics m = Font(face, s.size).metrics();
        const float content = m.ascent + m.descent;
        const float lh = s.lineHeight >= 0 ? s.lineHeight : m.normalLineHeight();
        const float half = (lh - content) / 2;
        above = std::max(above, m.ascent + half);
        below = std::max(below, m.descent + half);
    }
};

} // namespace

TextLayout layoutText(const std::vector<TextRun>& runs, const std::vector<TextStyle>& styles, const TextStyle& strut,
                      float maxWidth, TextAlign align) {
    // 1. Items, with white-space processing across runs.
    std::vector<Item> items;
    bool lastWasSpace = true; // collapse leading spaces
    for (uint32_t r = 0; r < runs.size(); ++r) {
        const TextStyle& st = styles[runs[r].style];
        const bool collapse = st.whiteSpace == WhiteSpace::Normal || st.whiteSpace == WhiteSpace::NoWrap ||
                              st.whiteSpace == WhiteSpace::PreLine;
        const bool keepNewlines = st.whiteSpace != WhiteSpace::Normal && st.whiteSpace != WhiteSpace::NoWrap;
        const bool wrap = st.whiteSpace != WhiteSpace::NoWrap && st.whiteSpace != WhiteSpace::Pre;
        const std::string& t = runs[r].text;
        size_t i = 0;
        while (i < t.size()) {
            uint32_t cp = nextCodepoint(t, i);
            if (cp == '\r') continue;
            if (cp == '\n' && keepNewlines) {
                items.push_back(Item{cp, r, false, true, true});
                lastWasSpace = collapse;
                continue;
            }
            const bool ws = cp == ' ' || cp == '\t' || cp == '\n' || cp == '\f';
            if (ws) {
                if (collapse) {
                    if (lastWasSpace) continue;
                    cp = ' ';
                }
                items.push_back(Item{cp == '\t' && !collapse ? ' ' : cp, r, true, false, wrap});
                lastWasSpace = true;
                continue;
            }
            if (st.upperCase) cp = toUpper(cp);
            const bool cjk = isCjk(cp);
            if (cjk && !items.empty() && wrap) items.back().breakAfter = true;
            items.push_back(Item{cp, r, false, false, cjk && wrap});
            lastWasSpace = false;
        }
    }

    // 2. Break into lines.
    TextLayout out;
    // A glyph's advance, and the kerning between the glyph before it and it — which moves this
    // glyph (it goes before the glyph, not after it).
    const auto advanceOf = [&](const Item& it, const Item* prev, const FontFile*& face, float& kern) {
        const TextStyle& st = styles[runs[it.run].style];
        face = FontSystem::faceFor(st.faces, it.cp);
        const Font f(face, st.size);
        kern = prev && prev->run == it.run && face ? f.kerning(prev->cp, it.cp) : 0.0f;
        return f.advance(it.cp) + st.letterSpacing;
    };
    const bool breakWordsAny =
        std::any_of(styles.begin(), styles.end(), [](const TextStyle& s) { return s.breakWords; });

    float x = 0;
    size_t lineStart = 0;       // first item of the line
    size_t lastBreak = SIZE_MAX; // item index after which the line may break

    const auto finishLine = [&](size_t endItem /* exclusive */) {
        TextLine l;
        LineBox lb;
        lb.add(strut);
        float w = 0, inkWidth = 0;
        const Item* prev = nullptr;
        for (size_t k = lineStart; k < endItem; ++k) {
            const Item& it = items[k];
            if (it.newline) continue;
            const FontFile* face = nullptr;
            float kern = 0;
            const float a = advanceOf(it, prev, face, kern);
            w += kern; // towards (or away from) the glyph before
            l.glyphs.push_back(PositionedGlyph{it.cp, face, w, a, it.run});
            lb.add(styles[runs[it.run].style]);
            w += a;
            if (!it.space) inkWidth = w;
            prev = &it;
        }
        // Trailing spaces hang (don't count) unless whitespace is preserved.
        const bool preserve =
            !l.glyphs.empty() && styles[runs[l.glyphs.back().run].style].whiteSpace == WhiteSpace::Pre;
        l.width = preserve ? w : inkWidth;
        l.top = out.height;
        l.height = lb.above + lb.below;
        l.baseline = l.top + lb.above;
        out.height += l.height;
        out.width = std::max(out.width, l.width);
        out.lines.push_back(std::move(l));
    };

    const Item* prev = nullptr;
    for (size_t k = 0; k < items.size(); ++k) {
        const Item& it = items[k];
        if (it.newline) {
            finishLine(k + 1);
            lineStart = k + 1;
            lastBreak = SIZE_MAX;
            x = 0;
            prev = nullptr;
            continue;
        }
        const FontFile* face = nullptr;
        float kern = 0;
        const float a = advanceOf(it, prev, face, kern) + kern;
        const bool overflow = x + a > maxWidth + 0.01f && !it.space && k > lineStart;
        if (overflow) {
            if (lastBreak != SIZE_MAX && lastBreak >= lineStart) {
                finishLine(lastBreak + 1);
                lineStart = lastBreak + 1;
            } else if (breakWordsAny) {
                finishLine(k);
                lineStart = k;
            } else {
                // No opportunity yet: the word overflows; keep going to the next break.
                x += a;
                prev = &it;
                if (it.breakAfter) lastBreak = k;
                continue;
            }
            // Skip collapsible spaces at the start of the new line.
            while (lineStart < items.size() && items[lineStart].space &&
                   styles[runs[items[lineStart].run].style].whiteSpace != WhiteSpace::PreWrap)
                ++lineStart;
            lastBreak = SIZE_MAX;
            // Re-measure what moved onto the new line.
            x = 0;
            prev = nullptr;
            for (size_t j = lineStart; j <= k && j < items.size(); ++j) {
                const FontFile* f2 = nullptr;
                float kern = 0;
                x += advanceOf(items[j], prev, f2, kern);
                x += kern;
                prev = &items[j];
                if (items[j].breakAfter && j < k) lastBreak = j;
            }
            if (it.breakAfter) lastBreak = k;
            continue;
        }
        x += a;
        prev = &it;
        if (it.breakAfter) lastBreak = k;
    }
    if (lineStart < items.size() || out.lines.empty()) finishLine(items.size());

    // 3. Alignment.
    const float avail = std::isinf(maxWidth) ? out.width : maxWidth;
    for (TextLine& l : out.lines) {
        if (align == TextAlign::Center) l.offsetX = (avail - l.width) / 2;
        else if (align == TextAlign::Right) l.offsetX = avail - l.width;
    }
    return out;
}

} // namespace galleria
