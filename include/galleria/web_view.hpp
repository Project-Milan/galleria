// One web UI page: its document, its script engine and its bridge to the game. Loading a page reads
// the shell HTML (the bundle's pages are an empty <div id="root"> plus <script>/<link> tags), runs
// the prelude, then the page's script, which builds the document through the prelude's DOM.
#pragma once
#include "galleria/css/animation.hpp"
#include "galleria/css/style.hpp"
#include "galleria/dom.hpp"
#include "galleria/engine_bridge.hpp"
#include "galleria/js_engine.hpp"
#include "galleria/layout/layout.hpp"
#include "galleria/paint/paint.hpp"
#include "galleria/text/font.hpp"

#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace galleria {

struct WebViewOptions {
    // Reads a picture file a page names; unset = the library's own reader (PNG and JPEG).
    std::function<porta::Image(const std::string& path)> loadImage;
    int width = 1280, height = 720; // viewport, CSS pixels
    // Where compiled scripts are cached between runs ("" = no cache).
    std::string bytecodeCache;
};

// Geometry the script reads back (getBoundingClientRect, scroll sizes). Until a layout is attached
// every box is empty.
struct BoxQuery {
    std::function<std::vector<double>(NodeId)> rect;       // border box, viewport coords: x, y, w, h
    std::function<std::vector<double>(NodeId)> scrollSize; // scrollWidth, scrollHeight
    std::function<NodeId(double, double)> hitTest;          // topmost element at a point
};

class WebView {
public:
    WebView(EngineBridge& bridge, WebViewOptions options = {});
    ~WebView();

    // `root` is the folder that holds the page's URL paths (the site's top folder);
    // `page` the page's path under it, e.g. "ui/index.html". False when the page or its script
    // can't be read or the script fails to run.
    bool load(const std::string& root, const std::string& page);

    // Advances the page by dt milliseconds: delivers queued engine events, runs due timers and one
    // animation frame, settles promise jobs, then moves CSS transitions / animations on and delivers
    // their events.
    void update(double dtMs);

    // Dispatches an input event at a node (kNoNode = the window, or the focused element for keys).
    // `kind` is mouse, pointer, wheel, key, focus or event; `init` the event's init dictionary.
    bool dispatchEvent(NodeId target, const std::string& kind, const std::string& type,
                       const nlohmann::json& init = {});

    // Pointer input in CSS pixels: moves, presses and releases become the mouse / pointer events a
    // browser sends (over, out, move, down, up, click) at the topmost element under the pointer.
    void pointer(float x, float y, bool down);
    // Where the time of the frame went (ms), since the last update(): the page's script (timers,
    // events, React), the cascade, layout and paint. For profiling.
    struct Timings {
        double script = 0, style = 0, layout = 0, paint = 0;
    };
    const Timings& timings() const { return mTimings; }
    // The last paint() returned the picture before it, unchanged (nothing moved).
    bool paintReused() const { return mPaintReused; }

    // The pointer left the page (the window, or another screen took it): hover ends, a press is released.
    void pointerLeave();
    // A mouse wheel turn at a point (deltas in CSS pixels, +y = down): a wheel event to the page, and
    // unless it cancels it, the nearest box that can scroll that way scrolls. True when anything did.
    bool wheel(float x, float y, float deltaX, float deltaY);
    // Typed text for the focused text field (UTF-8, from the platform's text input): inserted at the
    // caret, and the page told (core:keyboard:changed). False when no text field has the focus.
    bool textInput(const std::string& utf8);
    // A text field (input / textarea that can be edited) has the focus.
    bool textFieldFocused() const { return isTextField(mFocused); }
    // Scrolled boxes: where to (x, y), clamped to what the content allows.
    std::pair<float, float> scrollOf(NodeId id) const;
    void setScroll(NodeId id, float x, float y);
    NodeId hitTest(float x, float y);
    // A key press / release ("Enter", "Escape", …) at the focused element.
    void key(const std::string& key, const std::string& code, int keyCode, bool down);

    void resize(int width, int height);
    void setBoxQuery(BoxQuery query) { mBoxes = std::move(query); }

    Document& document() { return mDoc; }
    const Document& document() const { return mDoc; }
    JsEngine& engine() { return *mJs; }

    // The page's stylesheets in document order: <link rel=stylesheet> files, then <style> elements.
    struct SheetSource {
        std::string url;  // the link's href ("" for a <style> element)
        std::string text;
        NodeId element = kNoNode;
    };
    std::vector<SheetSource> styleSheets() const;

    // Resolves styles when the document or its stylesheets changed since the last call.
    const css::StyleEngine& styles();
    // Lays the page out (after styles) when anything changed since the last call.
    const LayoutTree& layout();
    const FontSystem& fonts() const { return mFonts; }
    // Paints the laid-out page into the UI draw list; the painter supplies its textures by name.
    DrawList paint();
    Painter& painter() { return *mPainter; }
    int width() const { return mOptions.width; }
    int height() const { return mOptions.height; }

    // The natural size of an image the page refers to (0 × 0 when it can't be read).
    std::pair<float, float> imageSize(const std::string& url);
    // <img> sources under `scheme` the host draws itself (Painter::setLiveImages); they always load.
    void setLiveImages(std::string scheme, LiveImage image) {
        mPainter->setLiveImages(std::move(scheme), std::move(image));
    }
    // What a live image shows changed: the next paint() draws the page again.
    void repaint() { ++mRenderGeneration; }

    // Script exceptions and console output (level 0 debug .. 3 error).
    using LogFn = std::function<void(int level, const std::string& text)>;
    void setLog(LogFn log) { mLog = std::move(log); }

    // Element state bits (css::ElementState) for :hover / :focus etc.
    uint8_t elementState(NodeId id) const;
    NodeId focused() const { return mFocused; }

    // Reads a file by its URL path ("/ui/x.png" or "ui://ui/x.png") under the page's root.
    std::string resolveUrl(const std::string& url) const;

private:
    void defineNatives();
    void flushEvents();
    void moveHover(NodeId target, nlohmann::json at);
    void log(int level, const std::string& text) const;
    bool runScript(const std::string& path, const std::string& source);

    EngineBridge& mBridge;
    WebViewOptions mOptions;
    Document mDoc;
    std::unique_ptr<JsEngine> mJs;
    std::string mRoot, mPage;
    std::vector<std::pair<std::string, std::string>> mLinkedSheets; // href, text
    std::vector<std::pair<std::string, nlohmann::json>> mPendingEvents;
    BoxQuery mBoxes;
    css::StyleEngine mStyleEngine;
    uint64_t mStyledVersion = ~static_cast<uint64_t>(0);
    css::Animator mAnimator;
    double mClockMs = 0; // the page's time: what update() has advanced
    void loadFonts();
    FontSystem mFonts;
    size_t mFontFacesLoaded = 0;
    std::unique_ptr<LayoutEngine> mLayoutEngine;
    LayoutTree mLayoutTree;
    uint64_t mLaidOutVersion = ~static_cast<uint64_t>(0);
    std::map<std::string, std::pair<float, float>> mImageSizes;
    std::unique_ptr<Painter> mPainter;
    LogFn mLog;
    NodeId mFocused = kNoNode;
    bool mHitsFresh = false; // the painter's hit list is of the page as it is
    Timings mTimings;
    // Counts what changes the picture (restyles, relayouts, animation frames): paint() repaints only
    // when it moved since the last paint.
    uint64_t mRenderGeneration = 1, mPaintedGeneration = 0;
    NodeId mPaintedFocus = kNoNode;
    bool mPaintReused = false;
    DrawList mLastPaint;
    std::unordered_map<NodeId, std::pair<float, float>> mScroll; // scrolled boxes only
    std::set<NodeId> mPendingScroll;                             // scroll events to send
    std::pair<float, float> scrollRange(NodeId id);
    // Text fields.
    std::unordered_map<NodeId, size_t> mCaret; // code point index; default: the end
    double mCaretSince = 0;                    // the caret's last move (blinks from there)
    int mCaretPhase = -1;                      // 0 shown, 1 hidden, -1 no field focused
    bool isTextField(NodeId id) const;
    size_t caretOf(NodeId id) const;
    void moveCaret(NodeId field, size_t to);
    void editField(NodeId field, size_t at, size_t remove, const std::string& insert);
    NodeId mHovered = kNoNode, mPressed = kNoNode;
    bool mPointerDown = false;
    // The pointer moved over other elements: only those whose :hover changed (and what sits under
    // them) restyle, not the page.
    void hoverChanged(NodeId from, NodeId to);
    std::vector<NodeId> mHoverRestyle; // subtrees to restyle on the next styles()
    float mPointerX = -1, mPointerY = -1;
};

// The prelude script (prelude.js), embedded at build time.
extern const char* const kPreludeJs;

} // namespace galleria
