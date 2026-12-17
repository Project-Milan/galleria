// Paints a laid-out page into the UI draw list: backgrounds (colours, images, gradients), borders,
// border-image as nine-slices, images, text with its shadows, opacity, overflow clipping, 2D
// translate / scale transforms and z-order. Textures are named by the file they come from, or
// "web:…" for what the painter makes itself (the glyph atlas, baked gradients), which texture()
// supplies; the GPU backends and the CPU rasterizer both read them through that.
#pragma once
#include "galleria/css/style.hpp"
#include "galleria/layout/layout.hpp"
#include "galleria/paint/draw_list.hpp"
#include "galleria/text/font.hpp"
#include "porta/image.hpp"

#include <atomic>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

namespace galleria {

// Glyph bitmaps packed into atlas pages (white, coverage in alpha).
class GlyphAtlas {
public:
    struct Entry {
        int page = -1;
        int x = 0, y = 0, width = 0, height = 0;
        int offsetX = 0, offsetY = 0; // from the pen on the baseline to the bitmap's top-left
    };
    const Entry& get(const FontSystem& fonts, const FontFile* face, uint32_t codepoint, float size);
    const porta::Image* page(int index) const {
        return index >= 0 && index < static_cast<int>(mPages.size()) ? &mPages[static_cast<size_t>(index)] : nullptr;
    }
    // A page's texture name: this atlas's own id (a page opened again has a new atlas: its pages
    // aren't the old one's), the page, and its version after "@" ("web:glyphs/4.0@3"). A page that
    // gained glyphs is a new name, so a renderer that caches textures by name uploads it afresh (and
    // may drop the versions before it).
    std::string pageName(int index) const {
        return "web:glyphs/" + std::to_string(mId) + "." + std::to_string(index) + "@" +
               std::to_string(mPageVersions[static_cast<size_t>(index)]);
    }
    // The page a name from pageName() means (-1 when it isn't one).
    static int pageOf(std::string_view name);
    uint64_t version() const { return mVersion; }

private:
    static constexpr int kPageSize = 1024;
    static inline std::atomic<uint32_t> nextId{1};
    const uint32_t mId = nextId++;
    std::vector<porta::Image> mPages;
    std::vector<uint32_t> mPageVersions;
    int mShelfX = 0, mShelfY = 0, mShelfH = 0;
    std::map<std::tuple<const FontFile*, uint32_t, int>, Entry> mEntries;
    uint64_t mVersion = 0;
};

// Composes a box's own transform (translate / scale about its transform-origin) onto the 2D affine
// x' = a·x + c·y + e, y' = b·x + d·y + f. False when it has none; `skipped` names what was ignored
// (a rotation).
bool applyTransform(const LayoutBox& box, float& a, float& b, float& c, float& d, float& e, float& f,
                    std::string& skipped);

// A box's border box as the page sees it (getBoundingClientRect): through its own and its
// ancestors' transforms.
struct ClientRect {
    float x = 0, y = 0, width = 0, height = 0;
};
// An element's scroll offset (x, y), for the boxes that scroll their content.
using ScrollOf = std::function<std::pair<float, float>(NodeId)>;

ClientRect clientRect(const LayoutBox& box, const ScrollOf& scrollOf = {});

// An image its host draws itself each paint, under a URL scheme the page uses as an <img> src (a live
// player model). The painter leaves a DrawKind::Live command where it goes — its rectangle the
// image's content box on screen, its colour's alpha the opacity the page leaves it, its texture the
// URL — for the host to draw when it takes the list.
struct LiveImage {
    // Its natural size in CSS pixels (what an <img> without a size is laid out at).
    std::function<std::pair<float, float>(const std::string& url)> size;
};

class Painter {
public:
    // `resolveUrl` maps a url() / src the page uses to the texture name (the file path) it loads from;
    // `loadImage` reads one (for natural sizes and the CPU rasterizer).
    Painter(const FontSystem& fonts, std::function<std::string(const std::string& url)> resolveUrl,
            std::function<porta::Image(const std::string& path)> loadImage);

    DrawList paint(const LayoutTree& tree, float viewportWidth, float viewportHeight);

    // The element boxes the last paint() painted, in painting order: where each landed on screen
    // (transforms applied), the clip it was under, and whether it takes pointer events. Hit testing
    // reads it backwards, so what's drawn on top is what's hit.
    struct Hit {
        NodeId node;
        float x, y, w, h;
        DrawRect clip;
        bool target; // pointer-events not none, and visible
    };
    const std::vector<Hit>& hits() const { return mHits; }

    // Draws the <img> sources that start with `scheme` (such as "model://").
    void setLiveImages(std::string scheme, LiveImage image) { mLiveImages[std::move(scheme)] = std::move(image); }
    // The live image a URL names (null when it is a file).
    const LiveImage* liveImage(const std::string& url) const;
    // A texture the host supplies under `name` (a live image's, "web:live/…"); a new picture wants a
    // new name, as renderers cache textures by name.
    void setTexture(const std::string& name, porta::Image image) { mGenerated[name] = std::move(image); }

    // Where scrolled boxes are scrolled to (their content is painted moved by it).
    void setScrollOf(ScrollOf scrollOf) { mScrollOf = std::move(scrollOf); }
    // The focused text field's caret (code point index into its value), drawn while `visible`.
    void setCaret(NodeId node, size_t index, bool visible) {
        mCaretNode = node;
        mCaretIndex = index;
        mCaretVisible = visible;
    }

    // A texture by name: a generated one, or a file (loaded once). Null when it can't be had.
    const porta::Image* texture(const std::string& name);
    bool textureSize(const std::string& name, float& width, float& height);

    // What paint() met that it doesn't draw (property: count), for coverage.
    const std::map<std::string, int>& unsupported() const { return mUnsupported; }

private:
    struct Context {
        float a = 1, b = 0, c = 0, d = 1, e = 0, f = 0; // 2D affine: x' = a·x + c·y + e, y' = b·x + d·y + f
        float opacity = 1;
        DrawRect clip; // .isSet = active
    };

    // A box painted in its stacking context's layers: a stacking context of its own (painted when
    // its turn comes, under `ctx`), or a positioned box with z-index auto, already painted with its
    // flow into `painted`.
    struct Layered {
        const LayoutBox* box;
        Context ctx;
        int z;
        bool context;
        DrawList painted;
    };
    // The box's opacity and transform onto `ctx`; false when it's fully transparent.
    bool enter(const LayoutBox& box, Context& ctx);
    bool insetClip(const LayoutBox& box, std::string_view value, Context& ctx) const;
    // Its background, borders, image and text.
    void paintOwn(const LayoutBox& box, const Context& ctx, DrawList& out);
    // What its children paint under: its overflow clip.
    Context childContext(const LayoutBox& box, Context ctx) const;
    void paintStackingContext(const LayoutBox& box, const Context& ctx, DrawList& out);
    // The in-flow descendants, in tree order; layered ones are collected instead.
    void paintFlow(const LayoutBox& box, const Context& ctx, DrawList& out, std::vector<Layered>& layers);
    size_t mControlsVisited = 0, mControlsDrawn = 0;
    std::vector<Hit> mHits;
    ScrollOf mScrollOf;
    NodeId mCaretNode = kNoNode;
    size_t mCaretIndex = 0;
    bool mCaretVisible = false;
    void caret(const LayoutBox& box, const Context& ctx, DrawList& out);
    void background(const LayoutBox& box, const Context& ctx, DrawList& out);
    // mask-image: the background colour through the mask's alpha. False when there is no mask.
    bool mask(const LayoutBox& box, const Context& ctx, DrawList& out);
    void borders(const LayoutBox& box, const Context& ctx, DrawList& out);
    bool borderImage(const LayoutBox& box, const Context& ctx, DrawList& out);
    void text(const LayoutBox& box, const Context& ctx, DrawList& out);
    void image(const LayoutBox& box, const Context& ctx, DrawList& out);
    void paintLiveImage(const std::string& url, const DrawRect& content, const Context& ctx, DrawList& out) const;

    // An image layer (url(…) or a gradient) as a texture name and its natural size.
    bool layerTexture(const std::string& layer, float boxWidth, float boxHeight, std::string& name, float& w, float& h);
    std::string gradientTexture(const std::string& gradient, int width, int height);

    void emit(DrawCommand cmd, const Context& ctx, DrawList& out) const;
    void note(const std::string& what) { mUnsupported[what]++; }

    const FontSystem& mFonts;
    std::function<std::string(const std::string&)> mResolveUrl;
    std::function<porta::Image(const std::string&)> mLoadImage;
    GlyphAtlas mAtlas;
    std::map<std::string, porta::Image> mFiles;      // loaded file textures
    std::map<std::string, std::chrono::steady_clock::time_point> mMissed; // files that didn't load, and when
    std::map<std::string, porta::Image> mGenerated;  // baked gradients
    std::map<std::string, int> mUnsupported;
    std::map<std::string, LiveImage> mLiveImages; // by scheme
};

} // namespace galleria
