#include "galleria/paint/paint.hpp"

#include "galleria/css/values.hpp"
#include "galleria/log.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <functional>

namespace galleria {

using css::Property;

// ---- glyph atlas ---------------------------------------------------------------

const GlyphAtlas::Entry& GlyphAtlas::get(const FontSystem& fonts, const FontFile* face, uint32_t codepoint,
                                         float size) {
    const auto key = std::make_tuple(face, codepoint, static_cast<int>(std::lround(size * 4)));
    auto it = mEntries.find(key);
    if (it != mEntries.end()) return it->second;
    const GlyphBitmap& g = fonts.glyph(face, codepoint, size);
    Entry e;
    e.width = g.width;
    e.height = g.height;
    e.offsetX = g.offsetX;
    e.offsetY = g.offsetY;
    if (g.width > 0 && g.height > 0 && g.width < kPageSize && g.height < kPageSize) {
        // Shelf packing with a pixel of padding so samples never bleed into a neighbour.
        if (mPages.empty() || mShelfX + g.width + 1 > kPageSize) {
            mShelfX = 0;
            mShelfY += mShelfH + 1;
            mShelfH = 0;
        }
        if (mPages.empty() || mShelfY + g.height + 1 > kPageSize) {
            porta::Image page;
            page.width = page.height = kPageSize;
            page.rgba.assign(static_cast<size_t>(kPageSize) * kPageSize * 4, 0);
            for (size_t i = 0; i < page.rgba.size(); i += 4) page.rgba[i] = page.rgba[i + 1] = page.rgba[i + 2] = 255;
            mPages.push_back(std::move(page));
            mPageVersions.push_back(0);
            mShelfX = mShelfY = mShelfH = 0;
        }
        porta::Image& page = mPages.back();
        for (int y = 0; y < g.height; ++y)
            for (int x = 0; x < g.width; ++x)
                page.rgba[(static_cast<size_t>(mShelfY + y) * kPageSize + static_cast<size_t>(mShelfX + x)) * 4 + 3] =
                    g.alpha[static_cast<size_t>(y) * static_cast<size_t>(g.width) + static_cast<size_t>(x)];
        e.page = static_cast<int>(mPages.size()) - 1;
        e.x = mShelfX;
        e.y = mShelfY;
        mShelfX += g.width + 1;
        mShelfH = std::max(mShelfH, g.height);
        ++mPageVersions.back();
        ++mVersion;
    }
    return mEntries.emplace(key, e).first->second;
}

int GlyphAtlas::pageOf(std::string_view name) {
    // "web:glyphs/<atlas>.<page>@<version>"
    if (!name.starts_with("web:glyphs/")) return -1;
    const size_t dot = name.find('.', 11), at = name.find('@', 11);
    if (dot == std::string_view::npos || at == std::string_view::npos || at < dot) return -1;
    int page = -1;
    std::from_chars(name.data() + dot + 1, name.data() + at, page);
    return page;
}

// ---- gradients -----------------------------------------------------------------

namespace {

struct Stop {
    porta::Vec4 color;
    float pos; // 0..1 along the gradient line; NaN = to be spread
};

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& ch : out) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return out;
}

// Colour stops "color [pos [pos]]", positions against `lineLength` px.
std::vector<Stop> parseStops(const std::vector<std::string_view>& parts, size_t first, float lineLength) {
    std::vector<Stop> stops;
    const css::LengthContext ctx{16, 16, 1280, 720};
    for (size_t i = first; i < parts.size(); ++i) {
        const std::vector<std::string_view> p = css::splitSpaces(parts[i]);
        if (p.empty()) continue;
        const std::optional<porta::Vec4> c = css::parseColor(p[0]);
        if (!c) continue;
        const auto at = [&](std::string_view v) {
            const std::optional<css::Length> l = css::parseLength(v, ctx);
            return l ? l->resolve(lineLength) / std::max(lineLength, 1e-3f) : NAN;
        };
        stops.push_back(Stop{*c, p.size() > 1 ? at(p[1]) : NAN});
        if (p.size() > 2) stops.push_back(Stop{*c, at(p[2])});
    }
    if (stops.empty()) return stops;
    // Fix up positions (CSS Images §3.5.4): ends default to 0 / 1, positions never go backwards,
    // missing ones spread evenly between their neighbours.
    if (std::isnan(stops.front().pos)) stops.front().pos = 0;
    if (std::isnan(stops.back().pos)) stops.back().pos = 1;
    float maxSoFar = stops.front().pos;
    for (Stop& s : stops) {
        if (!std::isnan(s.pos)) {
            s.pos = std::max(s.pos, maxSoFar);
            maxSoFar = s.pos;
        }
    }
    for (size_t i = 0; i < stops.size();) {
        if (!std::isnan(stops[i].pos)) {
            ++i;
            continue;
        }
        size_t j = i;
        while (j < stops.size() && std::isnan(stops[j].pos)) ++j;
        const float a = stops[i - 1].pos, b = stops[j].pos;
        for (size_t k = i; k < j; ++k)
            stops[k].pos = a + (b - a) * static_cast<float>(k - i + 1) / static_cast<float>(j - i + 1);
        i = j;
    }
    return stops;
}

// Interpolated in premultiplied colour, as browsers do.
porta::Vec4 sample(const std::vector<Stop>& stops, float t) {
    if (stops.empty()) return {};
    if (t <= stops.front().pos) return stops.front().color;
    if (t >= stops.back().pos) return stops.back().color;
    for (size_t i = 1; i < stops.size(); ++i) {
        if (t > stops[i].pos) continue;
        const Stop& a = stops[i - 1];
        const Stop& b = stops[i];
        const float span = b.pos - a.pos;
        const float k = span <= 0 ? 1 : (t - a.pos) / span;
        const float alpha = a.color.w + (b.color.w - a.color.w) * k;
        porta::Vec4 out{0, 0, 0, alpha};
        if (alpha > 0) {
            out.x = (a.color.x * a.color.w + (b.color.x * b.color.w - a.color.x * a.color.w) * k) / alpha;
            out.y = (a.color.y * a.color.w + (b.color.y * b.color.w - a.color.y * a.color.w) * k) / alpha;
            out.z = (a.color.z * a.color.w + (b.color.z * b.color.w - a.color.z * a.color.w) * k) / alpha;
        }
        return out;
    }
    return stops.back().color;
}

void put(porta::Image& img, int x, int y, const porta::Vec4& c) {
    uint8_t* p = &img.rgba[(static_cast<size_t>(y) * static_cast<size_t>(img.width) + static_cast<size_t>(x)) * 4];
    p[0] = static_cast<uint8_t>(std::clamp(c.x, 0.0f, 1.0f) * 255 + 0.5f);
    p[1] = static_cast<uint8_t>(std::clamp(c.y, 0.0f, 1.0f) * 255 + 0.5f);
    p[2] = static_cast<uint8_t>(std::clamp(c.z, 0.0f, 1.0f) * 255 + 0.5f);
    p[3] = static_cast<uint8_t>(std::clamp(c.w, 0.0f, 1.0f) * 255 + 0.5f);
}

// linear-gradient([<angle> | to <side>]?, stops) baked at w × h.
bool bakeLinear(std::string_view args, int w, int h, porta::Image& img) {
    const std::vector<std::string_view> parts = css::splitCommas(args);
    if (parts.empty()) return false;
    float angle = 180; // to bottom
    size_t first = 0;
    const std::string head = lower(parts[0]);
    if (const std::optional<float> a = css::parseAngle(parts[0])) {
        angle = *a;
        first = 1;
    } else if (head.starts_with("to ")) {
        const bool top = head.find("top") != std::string::npos, bottom = head.find("bottom") != std::string::npos;
        const bool left = head.find("left") != std::string::npos, right = head.find("right") != std::string::npos;
        angle = top ? (left ? 315 : right ? 45 : 0) : bottom ? (left ? 225 : right ? 135 : 180) : left ? 270 : 90;
        first = 1;
    }
    const float rad = angle * 3.14159265358979f / 180.0f;
    const float sx = std::sin(rad), sy = -std::cos(rad); // the gradient line's direction (y down)
    const float len = std::fabs(w * sx) + std::fabs(h * sy);
    const std::vector<Stop> stops = parseStops(parts, first, len);
    if (stops.empty()) return false;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const float dx = x + 0.5f - w / 2.0f, dy = y + 0.5f - h / 2.0f;
            put(img, x, y, sample(stops, (dx * sx + dy * sy) / std::max(len, 1e-3f) + 0.5f));
        }
    return true;
}

// radial-gradient([<shape> || <size>]? [at <position>]?, stops) baked at w × h.
bool bakeRadial(std::string_view args, int w, int h, porta::Image& img) {
    const std::vector<std::string_view> parts = css::splitCommas(args);
    if (parts.empty()) return false;
    const css::LengthContext ctx{16, 16, 1280, 720};
    float cx = w / 2.0f, cy = h / 2.0f;
    bool circle = false;
    std::string sizeKeyword = "farthest-corner";
    float rx = -1, ry = -1;
    size_t first = 0;
    if (!css::parseColor(css::splitSpaces(parts[0]).empty() ? "" : css::splitSpaces(parts[0])[0])) {
        first = 1;
        const std::vector<std::string_view> p = css::splitSpaces(parts[0]);
        std::vector<std::string_view> sizes;
        size_t i = 0;
        for (; i < p.size() && lower(p[i]) != "at"; ++i) {
            const std::string l = lower(p[i]);
            if (l == "circle") circle = true;
            else if (l == "ellipse") circle = false;
            else if (l.find("side") != std::string::npos || l.find("corner") != std::string::npos) sizeKeyword = l;
            else sizes.push_back(p[i]);
        }
        if (!sizes.empty()) {
            const auto len = [&](std::string_view v, float ref) {
                const std::optional<css::Length> l = css::parseLength(v, ctx);
                return l ? l->resolve(ref) : 0.0f;
            };
            rx = len(sizes[0], static_cast<float>(w));
            ry = sizes.size() > 1 ? len(sizes[1], static_cast<float>(h)) : rx;
        }
        if (i < p.size()) { // at <x> <y>
            std::vector<std::string_view> pos(p.begin() + static_cast<long>(i) + 1, p.end());
            const auto coord = [&](std::string_view v, float ref) {
                const std::string l = lower(v);
                if (l == "left" || l == "top") return 0.0f;
                if (l == "right" || l == "bottom") return ref;
                if (l == "center") return ref / 2;
                const std::optional<css::Length> len = css::parseLength(v, ctx);
                return len ? len->resolve(ref) : ref / 2;
            };
            if (!pos.empty()) cx = coord(pos[0], static_cast<float>(w));
            if (pos.size() > 1) cy = coord(pos[1], static_cast<float>(h));
        }
    }
    if (rx < 0) {
        const float l = cx, r = w - cx, t = cy, b = h - cy;
        const float sideX = sizeKeyword.find("closest") != std::string::npos ? std::min(l, r) : std::max(l, r);
        const float sideY = sizeKeyword.find("closest") != std::string::npos ? std::min(t, b) : std::max(t, b);
        if (sizeKeyword.find("side") != std::string::npos) {
            rx = sideX;
            ry = sideY;
        } else { // corners: the ellipse through the corner keeps the side ratio
            rx = sideX * std::sqrt(2.0f);
            ry = sideY * std::sqrt(2.0f);
        }
        if (circle)
            rx = ry = sizeKeyword.find("side") != std::string::npos ? std::min(sideX, sideY) : std::hypot(sideX, sideY);
    }
    const std::vector<Stop> stops = parseStops(parts, first, std::max(rx, 1.0f));
    if (stops.empty()) return false;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const float dx = (x + 0.5f - cx) / std::max(rx, 1e-3f), dy = (y + 0.5f - cy) / std::max(ry, 1e-3f);
            put(img, x, y, sample(stops, std::sqrt(dx * dx + dy * dy)));
        }
    return true;
}

DrawRect rect(float x, float y, float w, float h) {
    DrawRect r;
    r.x = x;
    r.y = y;
    r.w = w;
    r.h = h;
    r.isSet = true;
    return r;
}

DrawRect intersect(const DrawRect& a, const DrawRect& b) {
    if (!a.isSet) return b;
    if (!b.isSet) return a;
    const float x0 = std::max(a.x, b.x), y0 = std::max(a.y, b.y);
    const float x1 = std::min(a.x + a.w, b.x + b.w), y1 = std::min(a.y + a.h, b.y + b.h);
    return rect(x0, y0, std::max(0.0f, x1 - x0), std::max(0.0f, y1 - y0));
}

// The url inside url(…), unquoted.
std::string urlOf(std::string_view v) {
    const size_t open = v.find('(');
    const size_t close = v.rfind(')');
    if (open == std::string_view::npos || close == std::string_view::npos || close < open) return {};
    std::string_view u = v.substr(open + 1, close - open - 1);
    while (!u.empty() && u.front() == ' ') u.remove_prefix(1);
    while (!u.empty() && u.back() == ' ') u.remove_suffix(1);
    if (u.size() >= 2 && (u.front() == '"' || u.front() == '\'')) u = u.substr(1, u.size() - 2);
    return std::string(u);
}

struct Shadow {
    float x = 0, y = 0;
    porta::Vec4 color{0, 0, 0, 1};
};

std::vector<Shadow> parseShadows(const css::ComputedStyle& s, Property p) {
    std::vector<Shadow> out;
    const std::string& v = s.get(p);
    if (v == "none" || v.empty()) return out;
    const porta::Vec4 current = s.color(Property::Color);
    for (const std::string_view layer : css::splitCommas(v)) {
        Shadow sh;
        sh.color = current;
        int lengths = 0;
        bool inset = false;
        for (const std::string_view part : css::splitSpaces(layer)) {
            if (lower(part) == "inset") inset = true;
            else if (const std::optional<css::Length> l = css::parseLength(part, s.lengths); l && l->isValue()) {
                if (lengths == 0) sh.x = l->px;
                else if (lengths == 1) sh.y = l->px;
                ++lengths;
            } else if (const std::optional<porta::Vec4> c = css::parseColor(part, current)) {
                sh.color = *c;
            }
        }
        if (!inset && lengths >= 2) out.push_back(sh);
    }
    return out;
}

} // namespace

// Applies a transform list to the context about the box's transform origin (translate / scale;
// a rotation is noted and skipped).
bool applyTransform(const LayoutBox& box, float& a, float& b, float& c, float& d, float& e, float& f,
                    std::string& skipped) {
    const std::string& t = box.style->get(Property::Transform);
    if (t == "none" || t.empty()) return false;
    // The origin, in page coordinates.
    float ox = box.absX + box.width / 2, oy = box.absY + box.height / 2;
    const std::vector<std::string_view> origin = css::splitSpaces(box.style->get(Property::TransformOrigin));
    const auto originCoord = [&](std::string_view v, float start, float size) {
        const std::string l = lower(v);
        if (l == "left" || l == "top") return start;
        if (l == "right" || l == "bottom") return start + size;
        if (l == "center") return start + size / 2;
        const std::optional<css::Length> len = css::parseLength(v, box.style->lengths);
        return len ? start + len->resolve(size) : start + size / 2;
    };
    if (!origin.empty()) ox = originCoord(origin[0], box.absX, box.width);
    if (origin.size() > 1) oy = originCoord(origin[1], box.absY, box.height);

    // Compose: M = T(origin) · fn1 · fn2 · … · T(−origin), onto the context's matrix.
    const auto mul = [&](float a2, float b2, float c2, float d2, float e2, float f2) {
        const float na = a * a2 + c * b2, nb = b * a2 + d * b2;
        const float nc = a * c2 + c * d2, nd = b * c2 + d * d2;
        const float ne = a * e2 + c * f2 + e, nf = b * e2 + d * f2 + f;
        a = na;
        b = nb;
        c = nc;
        d = nd;
        e = ne;
        f = nf;
    };
    mul(1, 0, 0, 1, ox, oy);
    size_t i = 0;
    const std::string_view text = t;
    while (i < text.size()) {
        const size_t open = text.find('(', i);
        if (open == std::string_view::npos) break;
        size_t close = open + 1;
        for (int depth = 1; close < text.size() && depth > 0; ++close) {
            if (text[close] == '(') depth++;
            else if (text[close] == ')') depth--;
        }
        std::string name = lower(text.substr(i, open - i));
        name.erase(std::remove(name.begin(), name.end(), ' '), name.end());
        const std::vector<std::string_view> args = css::splitCommas(text.substr(open + 1, close - open - 2));
        const auto len = [&](size_t k, float ref) {
            if (k >= args.size()) return 0.0f;
            const std::optional<css::Length> l = css::parseLength(args[k], box.style->lengths);
            return l ? l->resolve(ref) : 0.0f;
        };
        const auto num = [&](size_t k, float fallback) {
            return k < args.size() ? css::parseNumber(args[k]).value_or(fallback) : fallback;
        };
        if (name == "translate" || name == "translate3d") mul(1, 0, 0, 1, len(0, box.width), len(1, box.height));
        else if (name == "translatex") mul(1, 0, 0, 1, len(0, box.width), 0);
        else if (name == "translatey") mul(1, 0, 0, 1, 0, len(0, box.height));
        else if (name == "scale" || name == "scale3d") {
            const float sx = num(0, 1);
            mul(sx, 0, 0, num(1, sx), 0, 0);
        } else if (name == "scalex") mul(num(0, 1), 0, 0, 1, 0, 0);
        else if (name == "scaley") mul(1, 0, 0, num(0, 1), 0, 0);
        else if (name == "rotate" || name == "rotatez") {
            const float deg = args.empty() ? 0 : css::parseAngle(args[0]).value_or(0);
            if (std::fmod(std::fabs(deg), 360.0f) > 0.01f) skipped = "transform: rotate";
        } else {
            skipped = "transform: " + name;
        }
        i = close;
        while (i < text.size() && text[i] == ' ') ++i;
    }
    mul(1, 0, 0, 1, -ox, -oy);
    return true;
}

ClientRect clientRect(const LayoutBox& box, const ScrollOf& scrollOf) {
    // Compose from the root down: each ancestor's transform applies to everything inside it, and a
    // scrolled ancestor moves what's inside it.
    std::vector<const LayoutBox*> chain;
    for (const LayoutBox* b = &box; b; b = b->parent) chain.push_back(b);
    float a = 1, bb = 0, c = 0, d = 1, e = 0, f = 0;
    std::string skipped;
    for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
        if ((*it)->kind == LayoutBox::Kind::Text) continue;
        applyTransform(**it, a, bb, c, d, e, f, skipped);
        if (*it == &box || !scrollOf) continue;
        const auto [sx, sy] = scrollOf((*it)->node);
        e -= a * sx + c * sy;
        f -= bb * sx + d * sy;
    }
    const float x0 = a * box.absX + c * box.absY + e, y0 = bb * box.absX + d * box.absY + f;
    const float x1 = a * (box.absX + box.width) + c * (box.absY + box.height) + e;
    const float y1 = bb * (box.absX + box.width) + d * (box.absY + box.height) + f;
    return ClientRect{std::min(x0, x1), std::min(y0, y1), std::fabs(x1 - x0), std::fabs(y1 - y0)};
}

// ---- painter ---------------------------------------------------------------------

Painter::Painter(const FontSystem& fonts, std::function<std::string(const std::string&)> resolveUrl,
                 std::function<porta::Image(const std::string&)> loadImage)
    : mFonts(fonts), mResolveUrl(std::move(resolveUrl)), mLoadImage(std::move(loadImage)) {}

const porta::Image* Painter::texture(const std::string& name) {
    if (name.starts_with("web:glyphs/")) return mAtlas.page(GlyphAtlas::pageOf(name));
    if (const auto it = mGenerated.find(name); it != mGenerated.end()) return &it->second;
    if (name.starts_with("web:mask/")) {
        // A mask image as white with its alpha: tinted, it fills the mask's shape with a colour.
        const porta::Image* src = texture(name.substr(9));
        if (!src) return nullptr;
        porta::Image m = *src;
        for (size_t i = 0; i < m.rgba.size(); i += 4) m.rgba[i] = m.rgba[i + 1] = m.rgba[i + 2] = 255;
        return &mGenerated.emplace(name, std::move(m)).first->second;
    }
    if (const auto it = mFiles.find(name); it != mFiles.end()) return &it->second;
    // A file that didn't load is asked for again a while later rather than never: a box drawn with it
    // (a button's border-image) is otherwise left blank for the page's life by one failed read.
    const auto now = std::chrono::steady_clock::now();
    const auto missed = mMissed.find(name);
    if (missed != mMissed.end() && now - missed->second < std::chrono::seconds(2)) return nullptr;
    porta::Image img = mLoadImage ? mLoadImage(name) : porta::Image{};
    if (!img.valid()) {
        if (missed == mMissed.end()) PORTA_WARN(kLog, "web: image {} didn't load", name);
        mMissed[name] = now;
        return nullptr;
    }
    if (missed != mMissed.end()) {
        PORTA_INFO(kLog, "web: image {} loaded on a retry", name);
        mMissed.erase(missed);
    }
    return &mFiles.emplace(name, std::move(img)).first->second;
}

bool Painter::textureSize(const std::string& name, float& width, float& height) {
    const porta::Image* img = texture(name);
    if (!img) return false;
    width = static_cast<float>(img->width);
    height = static_cast<float>(img->height);
    return true;
}

std::string Painter::gradientTexture(const std::string& gradient, int width, int height) {
    // Smooth content: bake at most 512 px a side and let it stretch.
    const int w = std::clamp(width, 1, 512), h = std::clamp(height, 1, 512);
    const std::string name = "web:gradient/" + std::to_string(std::hash<std::string>{}(gradient)) + "/" +
                             std::to_string(w) + "x" + std::to_string(h);
    if (mGenerated.count(name)) return name;
    porta::Image img;
    img.width = w;
    img.height = h;
    img.rgba.assign(static_cast<size_t>(w) * static_cast<size_t>(h) * 4, 0);
    const std::string l = lower(gradient);
    const size_t open = gradient.find('('), close = gradient.rfind(')');
    const std::string_view args = std::string_view(gradient).substr(open + 1, close - open - 1);
    bool ok = false;
    if (l.starts_with("linear-gradient(")) ok = bakeLinear(args, w, h, img);
    else if (l.starts_with("radial-gradient(")) ok = bakeRadial(args, w, h, img);
    else note("gradient: " + l.substr(0, l.find('(')));
    if (!ok) return {};
    mGenerated.emplace(name, std::move(img));
    return name;
}

bool Painter::layerTexture(const std::string& layer, float boxWidth, float boxHeight, std::string& name, float& w,
                           float& h) {
    const std::string l = lower(layer);
    if (l.starts_with("url(")) {
        name = mResolveUrl(urlOf(layer));
        return textureSize(name, w, h);
    }
    if (l.find("gradient(") != std::string::npos) {
        name = gradientTexture(layer, static_cast<int>(std::ceil(boxWidth)), static_cast<int>(std::ceil(boxHeight)));
        w = boxWidth;
        h = boxHeight;
        return !name.empty();
    }
    return false;
}

void Painter::emit(DrawCommand cmd, const Context& ctx, DrawList& out) const {
    // Transform the rect (translate and scale keep it axis-aligned).
    const float x0 = ctx.a * cmd.rect.x + ctx.c * cmd.rect.y + ctx.e;
    const float y0 = ctx.b * cmd.rect.x + ctx.d * cmd.rect.y + ctx.f;
    const float x1 = ctx.a * (cmd.rect.x + cmd.rect.w) + ctx.c * (cmd.rect.y + cmd.rect.h) + ctx.e;
    const float y1 = ctx.b * (cmd.rect.x + cmd.rect.w) + ctx.d * (cmd.rect.y + cmd.rect.h) + ctx.f;
    cmd.rect = rect(std::min(x0, x1), std::min(y0, y1), std::fabs(x1 - x0), std::fabs(y1 - y0));
    if (cmd.rect.w <= 0 || cmd.rect.h <= 0) return;
    cmd.color.w *= ctx.opacity;
    if (cmd.color.w <= 0) return;
    if (ctx.clip.isSet) {
        const DrawRect visible = intersect(ctx.clip, cmd.rect);
        if (visible.w <= 0 || visible.h <= 0) return;
        cmd.clip = ctx.clip;
    }
    out.commands.push_back(std::move(cmd));
}

DrawList Painter::paint(const LayoutTree& tree, float viewportWidth, float viewportHeight) {
    DrawList out;
    if (!tree.root()) return out;
    Context ctx;
    ctx.clip = rect(0, 0, viewportWidth, viewportHeight);
    mControlsVisited = mControlsDrawn = 0;
    mHits.clear();
    if (enter(*tree.root(), ctx)) paintStackingContext(*tree.root(), ctx, out);
    out.boxesVisited = mControlsVisited;
    out.boxesDrawn = mControlsDrawn;
    return out;
}

// CSS painting order (CSS 2 Appendix E): a stacking context paints its own background, then the
// stacking contexts with negative z-index, then its in-flow content, then the positioned boxes with
// z-index auto / 0 and contexts that act as z 0 (opacity, transforms), then positive z-index — each
// group in tree order. A positioned box deep inside the flow is lifted out of it into its context's
// layers: a relative box with z-index 1 paints over a later sibling of an ancestor.

namespace {

bool positioned(const LayoutBox& b) {
    return b.kind != LayoutBox::Kind::Text && b.style->get(Property::Position) != "static";
}

// Forms a stacking context of its own: positioned with a z-index, or opacity below 1, or a
// transform (those last two act as z-index 0). A positioned box with z-index auto doesn't: it is
// painted in its context's z 0 layer, and its own positioned descendants belong to that context.
bool formsContext(const LayoutBox& b) {
    if (b.kind == LayoutBox::Kind::Text) return false;
    if (positioned(b) && b.style->get(Property::ZIndex) != "auto") return true;
    return b.style->number(Property::Opacity, 1) < 1.0f || b.style->get(Property::Transform) != "none";
}

int zIndex(const LayoutBox& b) {
    if (!positioned(b) || b.style->get(Property::ZIndex) == "auto") return 0;
    return static_cast<int>(b.style->number(Property::ZIndex, 0));
}

} // namespace

// clip-path: inset(top right bottom left) (one to four lengths, as margins; percentages of the
// border box; the corners' "round" ignored) clips the box and what it holds. False for other shapes.
bool Painter::insetClip(const LayoutBox& box, std::string_view value, Context& ctx) const {
    if (!value.starts_with("inset(") || !value.ends_with(")")) return false;
    std::string_view args = value.substr(6, value.size() - 7);
    if (const size_t round = args.find(" round "); round != std::string_view::npos) args = args.substr(0, round);
    std::vector<css::Length> sides;
    for (size_t i = 0; i < args.size();) {
        while (i < args.size() && args[i] == ' ') ++i;
        size_t j = i;
        while (j < args.size() && args[j] != ' ') ++j;
        if (j > i) {
            const std::optional<css::Length> l = css::parseLength(args.substr(i, j - i), box.style->lengths);
            if (!l || sides.size() == 4) return false;
            sides.push_back(*l);
        }
        i = j;
    }
    if (sides.empty()) return false;
    const css::Length top = sides[0], right = sides.size() > 1 ? sides[1] : top,
                      bottom = sides.size() > 2 ? sides[2] : top, left = sides.size() > 3 ? sides[3] : right;
    const float t = top.resolve(box.height), r = right.resolve(box.width), b = bottom.resolve(box.height),
                l = left.resolve(box.width);
    const float w = std::max(0.0f, box.width - l - r), h = std::max(0.0f, box.height - t - b);
    ctx.clip =
        intersect(ctx.clip, rect(ctx.a * (box.absX + l) + ctx.e, ctx.d * (box.absY + t) + ctx.f, w * ctx.a, h * ctx.d));
    return true;
}

bool Painter::enter(const LayoutBox& box, Context& ctx) {
    ++mControlsVisited;
    if (box.kind == LayoutBox::Kind::Text) return true;
    const css::ComputedStyle& s = *box.style;
    ctx.opacity *= std::clamp(s.number(Property::Opacity, 1), 0.0f, 1.0f);
    if (ctx.opacity <= 0.001f) return false;
    std::string skipped;
    applyTransform(box, ctx.a, ctx.b, ctx.c, ctx.d, ctx.e, ctx.f, skipped);
    if (!skipped.empty()) note(skipped);
    for (const Property p : {Property::BoxShadow, Property::Filter})
        if (s.get(p) != "none") note(std::string(css::propertyName(p)));
    if (const std::string& clip = s.get(Property::ClipPath); clip != "none" && !insetClip(box, clip, ctx))
        note("clip-path");
    return true;
}

void Painter::paintOwn(const LayoutBox& box, const Context& ctx, DrawList& out) {
    const css::ComputedStyle& s = *box.style;
    const size_t before = out.commands.size();
    const bool visible = s.get(Property::Visibility) == "visible";
    if (box.kind == LayoutBox::Kind::Element) // where it landed (translate / scale keep it axis-aligned)
        mHits.push_back(Hit{box.node, ctx.a * box.absX + ctx.e, ctx.d * box.absY + ctx.f, box.width * ctx.a,
                            box.height * ctx.d, ctx.clip, visible && s.get(Property::PointerEvents) != "none"});
    if (visible && box.kind != LayoutBox::Kind::Text) {
        background(box, ctx, out);
        if (!borderImage(box, ctx, out)) borders(box, ctx, out);
        if (box.formatting == LayoutBox::Formatting::Replaced) image(box, ctx, out);
    }
    if (visible && box.formatting == LayoutBox::Formatting::Inline) text(box, ctx, out);
    if (visible && mCaretVisible && box.node == mCaretNode && box.kind == LayoutBox::Kind::Element)
        caret(box, ctx, out);
    if (out.commands.size() > before) ++mControlsDrawn;
}

Painter::Context Painter::childContext(const LayoutBox& box, Context ctx) const {
    if (box.kind == LayoutBox::Kind::Text) return ctx;
    const css::ComputedStyle& s = *box.style;
    if (s.get(Property::OverflowX) != "visible" || s.get(Property::OverflowY) != "visible") {
        // Clip to the padding box (transformed: translate / scale keep it axis-aligned).
        const float px = box.absX + box.border.left, py = box.absY + box.border.top;
        const float pw = box.width - box.border.left - box.border.right,
                    ph = box.height - box.border.top - box.border.bottom;
        const float x0 = ctx.a * px + ctx.e, y0 = ctx.d * py + ctx.f;
        ctx.clip = intersect(ctx.clip, rect(x0, y0, pw * ctx.a, ph * ctx.d));
        // A scrolled box moves its content (under the clip of its own box).
        if (mScrollOf) {
            const auto [sx, sy] = mScrollOf(box.node);
            ctx.e -= ctx.a * sx + ctx.c * sy;
            ctx.f -= ctx.b * sx + ctx.d * sy;
        }
    }
    return ctx;
}

void Painter::paintStackingContext(const LayoutBox& box, const Context& ctx, DrawList& out) {
    paintOwn(box, ctx, out);
    // The flow first, into its own list: it also finds the layered boxes, negative ones included,
    // which paint under it.
    DrawList flow;
    std::vector<Layered> layers;
    paintFlow(box, childContext(box, ctx), flow, layers);
    std::stable_sort(layers.begin(), layers.end(), [](const Layered& a, const Layered& b) { return a.z < b.z; });
    const auto append = [&out](DrawList& list) {
        out.commands.insert(out.commands.end(), std::make_move_iterator(list.commands.begin()),
                            std::make_move_iterator(list.commands.end()));
    };
    auto paintLayer = [&](Layered& l) {
        if (!l.context) return append(l.painted);
        Context c = l.ctx;
        if (enter(*l.box, c)) paintStackingContext(*l.box, c, out);
    };
    size_t i = 0;
    for (; i < layers.size() && layers[i].z < 0; ++i) paintLayer(layers[i]);
    append(flow);
    for (; i < layers.size(); ++i) paintLayer(layers[i]);
}

void Painter::paintFlow(const LayoutBox& box, const Context& ctx, DrawList& out, std::vector<Layered>& layers) {
    for (const LayoutBox* c : box.children) {
        if (formsContext(*c)) { // painted whole, in its z layer
            layers.push_back(Layered{c, ctx, zIndex(*c), true, {}});
            continue;
        }
        Context cc = ctx;
        if (!enter(*c, cc)) continue;
        if (!positioned(*c)) { // in the flow
            paintOwn(*c, cc, out);
            paintFlow(*c, childContext(*c, cc), out, layers);
            continue;
        }
        // Positioned, z-index auto: its box and its own flow go in the z 0 layer, in tree order;
        // what it holds that is layered joins this context's layers after it.
        const size_t at = layers.size();
        layers.push_back(Layered{c, cc, 0, false, {}});
        DrawList painted;
        paintOwn(*c, cc, painted);
        paintFlow(*c, childContext(*c, cc), painted, layers);
        layers[at].painted = std::move(painted);
    }
}

bool Painter::mask(const LayoutBox& box, const Context& ctx, DrawList& out) {
    const css::ComputedStyle& s = *box.style;
    const std::string& image = s.get(Property::MaskImage);
    if (!lower(image).starts_with("url(")) return false;
    const std::string file = mResolveUrl(urlOf(image));
    float iw = 0, ih = 0;
    if (!textureSize(file, iw, ih) || iw <= 0 || ih <= 0) return true; // a missing mask hides the element
    if (s.get(Property::BackgroundImage) != "none") note("mask-image over background-image");
    const porta::Vec4 color = s.color(Property::BackgroundColor);
    if (color.w <= 0) return true;
    // The mask positioned like a background image in the border box (mask-origin border-box).
    const float aw = box.width, ah = box.height;
    const std::string& size = s.get(Property::MaskSize);
    float w = iw, h = ih;
    if (size == "contain" || size == "cover") {
        const float k = size == "cover" ? std::max(aw / iw, ah / ih) : std::min(aw / iw, ah / ih);
        w = iw * k;
        h = ih * k;
    } else if (size != "auto") {
        const std::vector<std::string_view> wh = css::splitSpaces(size);
        const std::optional<css::Length> lw = wh.empty() ? std::nullopt : css::parseLength(wh[0], s.lengths);
        const std::optional<css::Length> lh = wh.size() > 1 ? css::parseLength(wh[1], s.lengths) : std::nullopt;
        if (lw && lw->isValue()) w = lw->resolve(aw);
        if (lh && lh->isValue()) h = lh->resolve(ah);
        else if (lw && lw->isValue()) h = ih * w / iw;
    }
    std::string px = "0%", py = "0%";
    {
        const std::vector<std::string_view> pos = css::splitSpaces(s.get(Property::MaskPosition));
        const auto kw = [](std::string_view v, bool horizontal) -> std::string {
            const std::string l = lower(v);
            if (l == "center") return "50%";
            if (l == (horizontal ? "left" : "top")) return "0%";
            if (l == (horizontal ? "right" : "bottom")) return "100%";
            return std::string(v);
        };
        if (pos.size() == 1) px = py = kw(pos[0], true) == "50%" ? "50%" : kw(pos[0], true);
        if (pos.size() >= 2) {
            px = kw(pos[0], true);
            py = kw(pos[1], false);
        }
        if (pos.size() == 1 && px != "50%") py = "50%";
    }
    const auto offset = [&](const std::string& v, float area, float img) {
        const std::optional<css::Length> l = css::parseLength(v, s.lengths);
        if (!l || !l->isValue()) return 0.0f;
        return l->px + (l->hasPercent ? l->percent * (area - img) / 100.0f : 0.0f);
    };
    if (s.get(Property::MaskRepeat) != "no-repeat" && (std::fabs(w - aw) > 0.5f || std::fabs(h - ah) > 0.5f))
        note("mask-repeat: " + s.get(Property::MaskRepeat));
    DrawCommand c;
    c.kind = DrawKind::Image;
    c.texture = "web:mask/" + file;
    c.rect = rect(box.absX + offset(px, aw, w), box.absY + offset(py, ah, h), w, h);
    c.color = color;
    const std::string& rendering = s.get(Property::ImageRendering);
    c.isBilinear = rendering != "pixelated" && rendering != "crisp-edges";
    Context clipped = ctx;
    clipped.clip = intersect(
        ctx.clip, rect(ctx.a * box.absX + ctx.e, ctx.d * box.absY + ctx.f, box.width * ctx.a, box.height * ctx.d));
    emit(c, clipped, out);
    return true;
}

void Painter::background(const LayoutBox& box, const Context& ctx, DrawList& out) {
    const css::ComputedStyle& s = *box.style;
    if (mask(box, ctx, out)) return;
    const porta::Vec4 color = s.color(Property::BackgroundColor);
    if (color.w > 0) {
        DrawCommand c;
        c.kind = DrawKind::Fill;
        c.rect = rect(box.absX, box.absY, box.width, box.height);
        c.color = color;
        emit(c, ctx, out);
    }
    const std::string& images = s.get(Property::BackgroundImage);
    if (images == "none" || images.empty()) return;
    // The positioning area is the padding box.
    const float ax = box.absX + box.border.left, ay = box.absY + box.border.top;
    const float aw = box.width - box.border.left - box.border.right,
                ah = box.height - box.border.top - box.border.bottom;
    const std::vector<std::string_view> layers = css::splitCommas(images);
    const std::vector<std::string_view> sizes = css::splitCommas(s.get(Property::BackgroundSize));
    const std::vector<std::string_view> repeats = css::splitCommas(s.get(Property::BackgroundRepeat));
    const std::vector<std::string_view> posX = css::splitCommas(s.get(Property::BackgroundPositionX));
    const std::vector<std::string_view> posY = css::splitCommas(s.get(Property::BackgroundPositionY));
    const bool smooth =
        s.get(Property::ImageRendering) != "pixelated" && s.get(Property::ImageRendering) != "crisp-edges";
    // The first layer is on top: paint from the last.
    for (size_t li = layers.size(); li-- > 0;) {
        const std::string layer(layers[li]);
        std::string name;
        float iw = 0, ih = 0;
        if (!layerTexture(layer, aw, ah, name, iw, ih) || iw <= 0 || ih <= 0) continue;
        const bool gradient = name.starts_with("web:gradient/");
        // background-size.
        const std::string size = std::string(sizes.empty() ? "auto" : sizes[std::min(li, sizes.size() - 1)]);
        float w = iw, h = ih;
        if (size == "cover" || size == "contain") {
            const float k = size == "cover" ? std::max(aw / iw, ah / ih) : std::min(aw / iw, ah / ih);
            w = iw * k;
            h = ih * k;
        } else if (size != "auto") {
            const std::vector<std::string_view> wh = css::splitSpaces(size);
            const std::optional<css::Length> lw = wh.empty() ? std::nullopt : css::parseLength(wh[0], s.lengths);
            const std::optional<css::Length> lh = wh.size() > 1 ? css::parseLength(wh[1], s.lengths) : std::nullopt;
            const bool wAuto = !lw || lw->isAuto(), hAuto = !lh || lh->isAuto();
            if (!wAuto) w = lw->resolve(aw);
            if (!hAuto) h = lh->resolve(ah);
            if (!wAuto && hAuto) h = ih * w / iw;
            if (wAuto && !hAuto) w = iw * h / ih;
        }
        if (gradient && size == "auto") {
            w = aw;
            h = ah;
        }
        const auto offset = [&](const std::vector<std::string_view>& list, float area, float img) {
            const std::string_view v = list.empty() ? "0%" : list[std::min(li, list.size() - 1)];
            const std::optional<css::Length> l = css::parseLength(v, s.lengths);
            if (!l || !l->isValue()) return 0.0f;
            return l->px + (l->hasPercent ? l->percent * (area - img) / 100.0f : 0.0f);
        };
        const float x = ax + offset(posX, aw, w), y = ay + offset(posY, ah, h);
        const std::string repeat = std::string(repeats.empty() ? "repeat" : repeats[std::min(li, repeats.size() - 1)]);
        DrawCommand c;
        c.kind = DrawKind::Image;
        c.texture = name;
        c.isBilinear = smooth || gradient;
        if (repeat == "no-repeat" || gradient || (std::fabs(w - aw) < 0.5f && std::fabs(h - ah) < 0.5f)) {
            c.rect = rect(x, y, w, h);
        } else {
            // Repeat over the padding box from the positioned tile.
            const float sx = repeat == "repeat-y" ? x : x - std::ceil((x - ax) / w) * w;
            const float sy = repeat == "repeat-x" ? y : y - std::ceil((y - ay) / h) * h;
            const float ex = repeat == "repeat-y" ? x + w : ax + aw, ey = repeat == "repeat-x" ? y + h : ay + ah;
            c.rect = rect(sx, sy, ex - sx, ey - sy);
            c.isTiled = true;
            c.tileScale = porta::Vec2{w / iw, h / ih};
        }
        Context clipped = ctx;
        clipped.clip = intersect(
            ctx.clip, rect(ctx.a * box.absX + ctx.e, ctx.d * box.absY + ctx.f, box.width * ctx.a, box.height * ctx.d));
        emit(c, clipped, out);
    }
}

void Painter::borders(const LayoutBox& box, const Context& ctx, DrawList& out) {
    const css::ComputedStyle& s = *box.style;
    const auto side = [&](float x, float y, float w, float h, Property color) {
        const porta::Vec4 c = s.color(color);
        if (w <= 0 || h <= 0 || c.w <= 0) return;
        DrawCommand cmd;
        cmd.kind = DrawKind::Fill;
        cmd.rect = rect(x, y, w, h);
        cmd.color = c;
        emit(cmd, ctx, out);
    };
    const Edges& b = box.border;
    side(box.absX, box.absY, box.width, b.top, Property::BorderTopColor);
    side(box.absX, box.absY + box.height - b.bottom, box.width, b.bottom, Property::BorderBottomColor);
    side(box.absX, box.absY + b.top, b.left, box.height - b.top - b.bottom, Property::BorderLeftColor);
    side(box.absX + box.width - b.right, box.absY + b.top, b.right, box.height - b.top - b.bottom,
         Property::BorderRightColor);
}

bool Painter::borderImage(const LayoutBox& box, const Context& ctx, DrawList& out) {
    const css::ComputedStyle& s = *box.style;
    const std::string& source = s.get(Property::BorderImageSource);
    if (source == "none" || source.empty()) return false;
    std::string name;
    float iw = 0, ih = 0;
    if (!layerTexture(source, box.width, box.height, name, iw, ih) || iw <= 0 || ih <= 0) return false;

    // border-image-slice: 1–4 numbers (image px) or percentages, and `fill`.
    float slice[4] = {iw, ih, iw, ih};
    bool fill = false;
    {
        std::vector<float> v;
        for (const std::string_view part : css::splitSpaces(s.get(Property::BorderImageSlice))) {
            if (lower(part) == "fill") {
                fill = true;
                continue;
            }
            const bool pct = !part.empty() && part.back() == '%';
            const std::optional<float> n = css::parseNumber(pct ? part.substr(0, part.size() - 1) : part);
            if (!n) continue;
            v.push_back(pct ? -*n : *n); // negative marks a percentage
        }
        if (!v.empty()) {
            const float t = v[0], r = v.size() > 1 ? v[1] : t, b = v.size() > 2 ? v[2] : t, l = v.size() > 3 ? v[3] : r;
            const auto res = [](float x, float ref) { return x < 0 ? -x * ref / 100.0f : x; };
            slice[0] = res(t, ih);
            slice[1] = res(r, iw);
            slice[2] = res(b, ih);
            slice[3] = res(l, iw);
        }
    }
    // border-image-width: numbers multiply the border width; lengths / percentages are direct.
    float width[4] = {box.border.top, box.border.right, box.border.bottom, box.border.left};
    {
        const std::vector<std::string_view> v = css::splitSpaces(s.get(Property::BorderImageWidth));
        if (!v.empty()) {
            const std::string_view parts[4] = {v[0], v.size() > 1 ? v[1] : v[0], v.size() > 2 ? v[2] : v[0],
                                               v.size() > 3 ? v[3] : (v.size() > 1 ? v[1] : v[0])};
            const float borders[4] = {box.border.top, box.border.right, box.border.bottom, box.border.left};
            const float refs[4] = {box.height, box.width, box.height, box.width};
            for (int i = 0; i < 4; ++i) {
                if (lower(parts[i]) == "auto") width[i] = slice[i];
                else if (const std::optional<float> n = css::parseNumber(parts[i])) width[i] = *n * borders[i];
                else if (const std::optional<css::Length> l = css::parseLength(parts[i], s.lengths); l && l->isValue())
                    width[i] = l->resolve(refs[i]);
            }
        }
        // Too-wide borders scale down together (CSS Backgrounds §6.4).
        const float fx = (width[1] + width[3]) > box.width ? box.width / (width[1] + width[3]) : 1.0f;
        const float fy = (width[0] + width[2]) > box.height ? box.height / (width[0] + width[2]) : 1.0f;
        const float f = std::min(fx, fy);
        for (float& w : width) w *= f;
    }
    float outset[4] = {0, 0, 0, 0};
    {
        const std::vector<std::string_view> v = css::splitSpaces(s.get(Property::BorderImageOutset));
        if (!v.empty()) {
            const std::string_view parts[4] = {v[0], v.size() > 1 ? v[1] : v[0], v.size() > 2 ? v[2] : v[0],
                                               v.size() > 3 ? v[3] : (v.size() > 1 ? v[1] : v[0])};
            const float borders[4] = {box.border.top, box.border.right, box.border.bottom, box.border.left};
            for (int i = 0; i < 4; ++i) {
                if (const std::optional<float> n = css::parseNumber(parts[i])) outset[i] = *n * borders[i];
                else if (const std::optional<css::Length> l = css::parseLength(parts[i], s.lengths); l && l->isValue())
                    outset[i] = l->px;
            }
        }
    }
    const float x0 = box.absX - outset[3], y0 = box.absY - outset[0];
    const float x1 = box.absX + box.width + outset[1], y1 = box.absY + box.height + outset[2];
    const bool smooth =
        s.get(Property::ImageRendering) != "pixelated" && s.get(Property::ImageRendering) != "crisp-edges";
    const std::string repeat = s.get(Property::BorderImageRepeat);
    const bool tileEdges = repeat.starts_with("repeat") || repeat.starts_with("round");

    // Destination and source columns / rows.
    const float dx[4] = {x0, x0 + width[3], x1 - width[1], x1};
    const float dy[4] = {y0, y0 + width[0], y1 - width[2], y1};
    const float sx[4] = {0, slice[3], iw - slice[1], iw};
    const float sy[4] = {0, slice[0], ih - slice[2], ih};
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) {
            if (row == 1 && col == 1 && !fill) continue;
            const float w = dx[col + 1] - dx[col], h = dy[row + 1] - dy[row];
            const float sw = sx[col + 1] - sx[col], sh = sy[row + 1] - sy[row];
            if (w <= 0 || h <= 0 || sw <= 0 || sh <= 0) continue;
            DrawCommand c;
            c.kind = DrawKind::Image;
            c.texture = name;
            c.rect = rect(dx[col], dy[row], w, h);
            c.uv = porta::Vec2{sx[col], sy[row]};
            c.uvSize = porta::Vec2{sw, sh};
            c.isBilinear = smooth;
            if (tileEdges && (row == 1) != (col == 1)) note("border-image-repeat: " + repeat);
            emit(c, ctx, out);
        }
    }
    return true;
}

const LiveImage* Painter::liveImage(const std::string& url) const {
    for (const auto& [scheme, image] : mLiveImages)
        if (url.starts_with(scheme)) return &image;
    return nullptr;
}

// The host draws it into the content box as the page shows it: transformed (translate and scale keep
// it axis-aligned), faded and clipped like the box.
void Painter::paintLiveImage(const std::string& url, const DrawRect& content, const Context& ctx, DrawList& out) const {
    const float x0 = ctx.a * content.x + ctx.c * content.y + ctx.e;
    const float y0 = ctx.b * content.x + ctx.d * content.y + ctx.f;
    const float x1 = ctx.a * (content.x + content.w) + ctx.c * (content.y + content.h) + ctx.e;
    const float y1 = ctx.b * (content.x + content.w) + ctx.d * (content.y + content.h) + ctx.f;
    const DrawRect onScreen = rect(std::min(x0, x1), std::min(y0, y1), std::fabs(x1 - x0), std::fabs(y1 - y0));
    if (onScreen.w <= 0 || onScreen.h <= 0 || ctx.opacity <= 0) return;

    DrawCommand live;
    live.kind = DrawKind::Live;
    live.rect = onScreen;
    live.color.w = ctx.opacity;
    live.texture = url;
    if (ctx.clip.isSet) live.clip = ctx.clip;
    out.commands.push_back(std::move(live));
}

void Painter::image(const LayoutBox& box, const Context& ctx, DrawList& out) {
    if (box.imageUrl.empty()) return;
    // The content box, filled (object-fit: fill).
    const DrawRect content =
        rect(box.absX + box.border.left + box.padding.left, box.absY + box.border.top + box.padding.top,
             box.width - box.border.left - box.border.right - box.padding.left - box.padding.right,
             box.height - box.border.top - box.border.bottom - box.padding.top - box.padding.bottom);
    if (liveImage(box.imageUrl)) {
        paintLiveImage(box.imageUrl, content, ctx, out);
        return;
    }

    const std::string name = mResolveUrl(box.imageUrl);
    float w = 0, h = 0;
    if (!textureSize(name, w, h)) return;
    DrawCommand c;
    c.kind = DrawKind::Image;
    c.texture = name;
    c.rect = content;
    const std::string& rendering = box.style->get(Property::ImageRendering);
    c.isBilinear = rendering != "pixelated" && rendering != "crisp-edges";
    emit(c, ctx, out);
}

// The focused text field's caret: a thin bar in the text colour before the glyph at its index (after
// the last one at the end), a line tall. A placeholder doesn't move it: it sits at the start.
void Painter::caret(const LayoutBox& box, const Context& ctx, DrawList& out) {
    const float ox = box.absX + box.border.left + box.padding.left;
    const float oy = box.absY + box.border.top + box.padding.top;
    float x = 0, top = 0, height = box.strut.size * 1.2f;
    if (!box.text.lines.empty()) {
        const TextLine& line = box.text.lines.front();
        top = line.top;
        height = line.height;
        x = line.offsetX;
        if (box.textAlpha >= 1.0f && !line.glyphs.empty()) {
            const size_t k = std::min<size_t>(mCaretIndex, line.glyphs.size());
            x += k < line.glyphs.size() ? line.glyphs[k].x : line.glyphs.back().x + line.glyphs.back().advance;
        }
    }
    DrawCommand c;
    c.kind = DrawKind::Fill;
    c.rect = rect(std::round(ox + x), std::round(oy + top), std::max(1.0f, std::round(box.strut.size / 10.0f)), height);
    c.color = box.style->color(Property::Color);
    emit(c, ctx, out);
}

void Painter::text(const LayoutBox& box, const Context& ctx, DrawList& out) {
    if (box.text.lines.empty()) return;
    const float ox = box.absX + box.border.left + box.padding.left;
    const float oy = box.absY + box.border.top + box.padding.top;
    // Shadows under all of the text, then the text.
    for (int pass = 0; pass < 2; ++pass) {
        for (const TextLine& line : box.text.lines) {
            for (const PositionedGlyph& g : line.glyphs) {
                if (g.codepoint == ' ' || g.codepoint == '\t') continue;
                const css::ComputedStyle& rs = *box.runCss[box.runs[g.run].style];
                const TextStyle& ts = box.runStyles[box.runs[g.run].style];
                const GlyphAtlas::Entry& e = mAtlas.get(mFonts, g.face, g.codepoint, ts.size);
                if (e.page < 0) continue;
                // Whole-pixel pen positions keep the pixel fonts crisp.
                const float px = std::round(ox + line.offsetX + g.x) + static_cast<float>(e.offsetX);
                const float py = std::round(oy + line.baseline) + static_cast<float>(e.offsetY);
                DrawCommand c;
                c.kind = DrawKind::Image;
                c.texture = mAtlas.pageName(e.page);
                c.uv = porta::Vec2{static_cast<float>(e.x), static_cast<float>(e.y)};
                c.uvSize = porta::Vec2{static_cast<float>(e.width), static_cast<float>(e.height)};
                if (pass == 0) {
                    for (const Shadow& sh : parseShadows(rs, Property::TextShadow)) {
                        c.rect = rect(px + sh.x, py + sh.y, static_cast<float>(e.width), static_cast<float>(e.height));
                        c.color = sh.color;
                        emit(c, ctx, out);
                    }
                } else {
                    c.rect = rect(px, py, static_cast<float>(e.width), static_cast<float>(e.height));
                    c.color = rs.color(Property::Color);
                    c.color.w *= box.textAlpha; // a text field's placeholder
                    emit(c, ctx, out);
                }
            }
        }
    }
}

} // namespace galleria
