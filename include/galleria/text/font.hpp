// Fonts for the web UI: the page's @font-face files, matched by family / weight / style, with
// metrics, advances and kerning for layout and glyph bitmaps for painting.
#pragma once
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace galleria {

class FontFile; // one parsed font (a TrueType / OpenType-CFF face)

struct FontMetrics {
    float ascent = 0;  // above the baseline, px at the requested size
    float descent = 0; // below the baseline (positive)
    float lineGap = 0;
    float normalLineHeight() const { return ascent + descent + lineGap; }
};

struct GlyphBitmap {
    int width = 0, height = 0;
    int offsetX = 0, offsetY = 0; // from the pen position on the baseline to the bitmap's top-left
    std::vector<uint8_t> alpha;   // coverage, row-major
};

// A resolved face at a size: what layout measures with.
class Font {
public:
    Font(const FontFile* file, float size) : mFile(file), mSize(size) {}
    const FontFile* file() const { return mFile; }
    float size() const { return mSize; }
    bool valid() const { return mFile != nullptr; }

    FontMetrics metrics() const;
    bool hasGlyph(uint32_t codepoint) const;
    float advance(uint32_t codepoint) const;
    float kerning(uint32_t left, uint32_t right) const;

private:
    const FontFile* mFile;
    float mSize;
};

class FontSystem {
public:
    FontSystem();
    ~FontSystem();

    // Registers a face for a family (from @font-face). `data` is the font file's bytes.
    void addFace(std::string family, int weight, bool italic, std::string data);
    bool hasFamily(std::string_view family) const;
    size_t faceCount() const { return mFaces.size(); }

    // The faces for a font-family list in fallback order (CSS font matching: nearest weight, then style).
    std::vector<const FontFile*> match(std::string_view familyList, int weight, bool italic) const;

    // The first face in `faces` that has the code point (the last resort: the first face).
    static const FontFile* faceFor(const std::vector<const FontFile*>& faces, uint32_t codepoint);

    // A glyph rendered at a size (cached).
    const GlyphBitmap& glyph(const FontFile* face, uint32_t codepoint, float size) const;

private:
    struct Face {
        std::string family; // lower-case
        int weight;
        bool italic;
        std::unique_ptr<FontFile> file;
    };
    std::vector<Face> mFaces;
    mutable std::map<std::tuple<const FontFile*, uint32_t, int>, GlyphBitmap> mGlyphs;
};

// A font-weight value → 100..900.
int parseFontWeight(std::string_view value);
// The family names of a font-family list, unquoted and lower-cased.
std::vector<std::string> parseFamilyList(std::string_view value);
// Decodes one UTF-8 code point at `i` (advancing it); U+FFFD for malformed input.
uint32_t nextCodepoint(std::string_view s, size_t& i);
// How many code points the UTF-8 text holds, and the byte offset of the n-th (the end when past it).
size_t utf8Length(std::string_view s);
size_t utf8Offset(std::string_view s, size_t codepoints);

} // namespace galleria
