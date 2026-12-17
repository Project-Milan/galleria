#include "galleria/text/font.hpp"

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include <stb_truetype.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <unordered_map>

namespace galleria {

class FontFile {
public:
    static std::unique_ptr<FontFile> load(std::string data) {
        auto f = std::unique_ptr<FontFile>(new FontFile());
        f->mData = std::move(data);
        const auto* bytes = reinterpret_cast<const unsigned char*>(f->mData.data());
        const int offset = stbtt_GetFontOffsetForIndex(bytes, 0);
        if (offset < 0 || !stbtt_InitFont(&f->mInfo, bytes, offset)) return nullptr;
        stbtt_GetFontVMetrics(&f->mInfo, &f->mAscent, &f->mDescent, &f->mLineGap);
        // OS/2 typo metrics when the font asks for them is what browsers use on some platforms; the
        // hhea metrics are the common choice and what stb gives.
        f->mUnitsPerEm = static_cast<float>(f->unitsPerEmFromHead());
        return f;
    }

    float scaleFor(float px) const { return px / mUnitsPerEm; }
    int glyphIndex(uint32_t cp) const {
        const auto it = mGlyphCache.find(cp);
        if (it != mGlyphCache.end()) return it->second;
        const int g = stbtt_FindGlyphIndex(&mInfo, static_cast<int>(cp));
        mGlyphCache.emplace(cp, g);
        return g;
    }
    float advanceUnits(uint32_t cp) const {
        int adv = 0, lsb = 0;
        stbtt_GetGlyphHMetrics(&mInfo, glyphIndex(cp), &adv, &lsb);
        return static_cast<float>(adv);
    }
    float kernUnits(uint32_t a, uint32_t b) const {
        // stb walks the kerning tables on every call; text is laid out and painted every frame.
        const uint64_t key = (static_cast<uint64_t>(a) << 32) | b;
        const auto it = mKernCache.find(key);
        if (it != mKernCache.end()) return it->second;
        const auto k = static_cast<float>(stbtt_GetGlyphKernAdvance(&mInfo, glyphIndex(a), glyphIndex(b)));
        mKernCache.emplace(key, k);
        return k;
    }
    FontMetrics metrics(float px) const {
        const float s = scaleFor(px);
        return FontMetrics{mAscent * s, -mDescent * s, mLineGap * s};
    }
    GlyphBitmap render(uint32_t cp, float px) const {
        GlyphBitmap out;
        const float s = scaleFor(px);
        int w = 0, h = 0, xo = 0, yo = 0;
        unsigned char* bmp = stbtt_GetGlyphBitmap(&mInfo, s, s, glyphIndex(cp), &w, &h, &xo, &yo);
        if (bmp) {
            out.width = w;
            out.height = h;
            out.offsetX = xo;
            out.offsetY = yo;
            out.alpha.assign(bmp, bmp + static_cast<size_t>(w) * static_cast<size_t>(h));
            stbtt_FreeBitmap(bmp, nullptr);
        }
        return out;
    }

private:
    FontFile() = default;
    int unitsPerEmFromHead() const {
        // head.unitsPerEm (offset 18); stb's ScaleForMappingEmToPixels(1) is 1 / unitsPerEm.
        const float s = stbtt_ScaleForMappingEmToPixels(&mInfo, 1.0f);
        return s > 0 ? static_cast<int>(std::lround(1.0f / s)) : 1000;
    }

    std::string mData;
    stbtt_fontinfo mInfo{};
    int mAscent = 0, mDescent = 0, mLineGap = 0;
    float mUnitsPerEm = 1000;
    mutable std::unordered_map<uint32_t, int> mGlyphCache;
    mutable std::unordered_map<uint64_t, float> mKernCache; // (a << 32 | b) → units
};

FontMetrics Font::metrics() const {
    if (!mFile) return FontMetrics{mSize * 0.8f, mSize * 0.2f, 0};
    return mFile->metrics(mSize);
}

bool Font::hasGlyph(uint32_t cp) const { return mFile && mFile->glyphIndex(cp) != 0; }

float Font::advance(uint32_t cp) const {
    if (!mFile) return mSize * 0.5f;
    return mFile->advanceUnits(cp) * mFile->scaleFor(mSize);
}

float Font::kerning(uint32_t a, uint32_t b) const {
    if (!mFile) return 0;
    return mFile->kernUnits(a, b) * mFile->scaleFor(mSize);
}

FontSystem::FontSystem() = default;
FontSystem::~FontSystem() = default;

namespace {

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

} // namespace

void FontSystem::addFace(std::string family, int weight, bool italic, std::string data) {
    std::unique_ptr<FontFile> file = FontFile::load(std::move(data));
    if (!file) return;
    mFaces.push_back(Face{lower(family), weight, italic, std::move(file)});
}

bool FontSystem::hasFamily(std::string_view family) const {
    const std::string f = lower(family);
    return std::any_of(mFaces.begin(), mFaces.end(), [&](const Face& x) { return x.family == f; });
}

std::vector<const FontFile*> FontSystem::match(std::string_view familyList, int weight, bool italic) const {
    std::vector<const FontFile*> out;
    for (const std::string& family : parseFamilyList(familyList)) {
        const Face* best = nullptr;
        int bestScore = 1 << 30;
        for (const Face& f : mFaces) {
            if (f.family != family) continue;
            // Nearest weight (heavier preferred above 500, lighter below), style mismatch costs more.
            int d = std::abs(f.weight - weight);
            if ((weight >= 500) != (f.weight >= weight)) d += 50;
            const int score = d + (f.italic != italic ? 1000 : 0);
            if (score < bestScore) {
                bestScore = score;
                best = &f;
            }
        }
        if (best && std::find(out.begin(), out.end(), best->file.get()) == out.end()) out.push_back(best->file.get());
    }
    return out;
}

const FontFile* FontSystem::faceFor(const std::vector<const FontFile*>& faces, uint32_t cp) {
    for (const FontFile* f : faces)
        if (f->glyphIndex(cp) != 0) return f;
    return faces.empty() ? nullptr : faces.front();
}

const GlyphBitmap& FontSystem::glyph(const FontFile* face, uint32_t cp, float size) const {
    const auto key = std::make_tuple(face, cp, static_cast<int>(std::lround(size * 4)));
    auto it = mGlyphs.find(key);
    if (it == mGlyphs.end()) it = mGlyphs.emplace(key, face ? face->render(cp, size) : GlyphBitmap{}).first;
    return it->second;
}

int parseFontWeight(std::string_view value) {
    const std::string v = lower(value);
    if (v == "normal") return 400;
    if (v == "bold") return 700;
    if (v == "lighter") return 300;
    if (v == "bolder") return 700;
    const int n = std::atoi(v.c_str());
    return n >= 1 && n <= 1000 ? n : 400;
}

std::vector<std::string> parseFamilyList(std::string_view value) {
    std::vector<std::string> out;
    std::string cur;
    char quote = 0;
    const auto push = [&] {
        size_t a = 0, b = cur.size();
        while (a < b && std::isspace(static_cast<unsigned char>(cur[a]))) ++a;
        while (b > a && std::isspace(static_cast<unsigned char>(cur[b - 1]))) --b;
        if (b > a) out.push_back(lower(cur.substr(a, b - a)));
        cur.clear();
    };
    for (const char c : value) {
        if (quote) {
            if (c == quote) quote = 0;
            else cur += c;
        } else if (c == '"' || c == '\'') {
            quote = c;
        } else if (c == ',') {
            push();
        } else {
            cur += c;
        }
    }
    push();
    return out;
}

uint32_t nextCodepoint(std::string_view s, size_t& i) {
    const auto b = [&](size_t k) { return static_cast<unsigned char>(s[k]); };
    const unsigned char c = b(i);
    if (c < 0x80) {
        ++i;
        return c;
    }
    int len = (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 0;
    if (len == 0 || i + static_cast<size_t>(len) > s.size()) {
        ++i;
        return 0xFFFD;
    }
    uint32_t cp = c & (0xFF >> (len + 1));
    for (int k = 1; k < len; ++k) {
        const unsigned char cc = b(i + static_cast<size_t>(k));
        if ((cc & 0xC0) != 0x80) {
            ++i;
            return 0xFFFD;
        }
        cp = (cp << 6) | (cc & 0x3F);
    }
    i += static_cast<size_t>(len);
    return cp;
}

} // namespace galleria

namespace galleria {

size_t utf8Length(std::string_view s) {
    size_t n = 0;
    for (size_t i = 0; i < s.size(); ++n) nextCodepoint(s, i);
    return n;
}

size_t utf8Offset(std::string_view s, size_t codepoints) {
    size_t i = 0;
    for (size_t n = 0; n < codepoints && i < s.size(); ++n) nextCodepoint(s, i);
    return i;
}

} // namespace galleria
