#include "galleria/web_view.hpp"

#include "galleria/css/selector.hpp"
#include "galleria/image_file.hpp"
#include "porta/file_io.hpp"
#include "porta/image.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <map>

namespace galleria {

namespace {

// Adds the time it lived to `into` (ms).
class Stopwatch {
public:
    explicit Stopwatch(double& into) : mInto(into), mStart(std::chrono::steady_clock::now()) {}
    ~Stopwatch() {
        mInto += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - mStart).count();
    }
    Stopwatch(const Stopwatch&) = delete;
    Stopwatch& operator=(const Stopwatch&) = delete;

private:
    double& mInto;
    std::chrono::steady_clock::time_point mStart;
};

// Attribute values of a tag's `name="..."` in shell HTML.
std::string attr(std::string_view tag, std::string_view name) {
    const std::string key = std::string(name) + "=\"";
    const size_t at = tag.find(key);
    if (at == std::string_view::npos) return {};
    const size_t start = at + key.size();
    const size_t end = tag.find('"', start);
    return std::string(tag.substr(start, end - start));
}

// The <tag ...> openings of one kind, in order.
std::vector<std::string_view> tags(std::string_view html, std::string_view name) {
    std::vector<std::string_view> out;
    const std::string open = "<" + std::string(name);
    for (size_t at = html.find(open); at != std::string_view::npos; at = html.find(open, at + 1)) {
        const size_t end = html.find('>', at);
        if (end == std::string_view::npos) break;
        out.push_back(html.substr(at, end - at + 1));
    }
    return out;
}

JsValue idList(const std::vector<NodeId>& ids) {
    std::vector<double> out(ids.begin(), ids.end());
    return out;
}

} // namespace

WebView::WebView(EngineBridge& bridge, WebViewOptions options)
    : mBridge(bridge), mOptions(std::move(options)), mJs(createQuickJsEngine()), mLayoutEngine(createYogaLayout()) {
    mJs->setErrorHandler([this](const std::string& text) { log(3, text); });
    mBridge.attach(
        [this](const std::string& event, const nlohmann::json& args) { mPendingEvents.emplace_back(event, args); });
    defineNatives();
    mPainter = std::make_unique<Painter>(
        mFonts, [this](const std::string& url) { return resolveUrl(url); },
        mOptions.loadImage ? mOptions.loadImage : loadImageFile);
    mPainter->setScrollOf([this](NodeId id) { return scrollOf(id); });
    // Geometry the script reads comes from the layout, laid out on demand.
    mBoxes.rect = [this](NodeId id) -> std::vector<double> {
        const LayoutBox* b = layout().box(id);
        if (!b) return {0, 0, 0, 0};
        const ClientRect r = clientRect(*b, [this](NodeId n) { return scrollOf(n); });
        return {r.x, r.y, r.width, r.height};
    };
    mBoxes.scrollSize = [this](NodeId id) -> std::vector<double> {
        const LayoutBox* b = layout().box(id);
        if (!b) return {0, 0};
        return {b->scrollWidth, b->scrollHeight};
    };
}

WebView::~WebView() { mBridge.attach(nullptr); }

void WebView::log(int level, const std::string& text) const {
    if (mLog) mLog(level, text);
}

std::string WebView::resolveUrl(const std::string& url) const {
    // A file the game hands the page from outside the bundle: its own path.
    if (url.starts_with("file://")) return url.substr(7);
    std::string path = url;
    for (const char* scheme : {"ui://", "coui://uiresources/", "coui://"}) {
        if (path.starts_with(scheme)) {
            path = path.substr(std::string_view(scheme).size());
            break;
        }
    }
    if (const size_t q = path.find_first_of("?#"); q != std::string::npos) path.resize(q);
    while (path.starts_with("/")) path.erase(0, 1);
    return mRoot + "/" + path;
}

void WebView::defineNatives() {
    Document& d = mDoc;
    const auto def = [this](const char* name, NativeFn fn) { mJs->defineNative("__native", name, std::move(fn)); };

    def("createElement",
        [&d](const JsArgs& a) -> JsValue { return static_cast<double>(d.createElement(a.string(0))); });
    def("createText", [&d](const JsArgs& a) -> JsValue { return static_cast<double>(d.createText(a.string(0))); });
    def("createComment",
        [&d](const JsArgs& a) -> JsValue { return static_cast<double>(d.createComment(a.string(0))); });
    def("createFragment", [&d](const JsArgs&) -> JsValue { return static_cast<double>(d.createFragment()); });
    def("docNodes", [&d](const JsArgs&) -> JsValue {
        return std::vector<double>{static_cast<double>(d.document()), static_cast<double>(d.html()),
                                   static_cast<double>(d.head()), static_cast<double>(d.body())};
    });

    def("nodeType", [&d](const JsArgs& a) -> JsValue {
        const NodeId id = a.id(0);
        return d.valid(id) ? static_cast<double>(static_cast<int>(d.node(id).type)) : 0.0;
    });
    def("tag", [&d](const JsArgs& a) -> JsValue { return d.valid(a.id(0)) ? d.node(a.id(0)).tag : std::string(); });
    def("parent", [&d](const JsArgs& a) -> JsValue {
        return d.valid(a.id(0)) ? static_cast<double>(d.node(a.id(0)).parent) : 0.0;
    });
    def("children", [&d](const JsArgs& a) -> JsValue {
        return d.valid(a.id(0)) ? idList(d.node(a.id(0)).children) : JsValue(std::vector<double>{});
    });
    def("connected", [&d](const JsArgs& a) -> JsValue { return d.connected(a.id(0)); });
    def("contains", [&d](const JsArgs& a) -> JsValue { return d.contains(a.id(0), a.id(1)); });
    def("insertBefore", [&d](const JsArgs& a) -> JsValue { return d.insertBefore(a.id(0), a.id(1), a.id(2)); });
    def("removeChild", [&d](const JsArgs& a) -> JsValue { return d.removeChild(a.id(0), a.id(1)); });
    def("textContent", [&d](const JsArgs& a) -> JsValue { return d.textContent(a.id(0)); });
    def("setTextContent", [&d](const JsArgs& a) -> JsValue {
        d.setTextContent(a.id(0), a.string(1));
        return JsUndefined{};
    });
    def("data", [&d](const JsArgs& a) -> JsValue { return d.valid(a.id(0)) ? d.node(a.id(0)).text : std::string(); });
    def("setData", [&d](const JsArgs& a) -> JsValue {
        d.setData(a.id(0), a.string(1));
        return JsUndefined{};
    });

    def("getAttribute", [&d](const JsArgs& a) -> JsValue {
        const auto v = d.attribute(a.id(0), a.string(1));
        return v ? JsValue(std::string(*v)) : JsValue(JsNull{});
    });
    def("setAttribute", [&d](const JsArgs& a) -> JsValue {
        d.setAttribute(a.id(0), a.string(1), a.string(2));
        return JsUndefined{};
    });
    def("removeAttribute", [&d](const JsArgs& a) -> JsValue {
        d.removeAttribute(a.id(0), a.string(1));
        return JsUndefined{};
    });
    def("attributeNames", [&d](const JsArgs& a) -> JsValue {
        // Names joined by a separator the script splits (lists of strings don't cross the seam).
        std::string out;
        if (d.valid(a.id(0)))
            for (const auto& [k, v] : d.node(a.id(0)).attributes) out += (out.empty() ? "" : "\n") + k;
        return out;
    });

    def("setStyle", [&d](const JsArgs& a) -> JsValue {
        d.setStyle(a.id(0), a.string(1), a.string(2));
        return JsUndefined{};
    });
    def("getStyle", [&d](const JsArgs& a) -> JsValue {
        const auto v = d.style(a.id(0), a.string(1));
        return v ? std::string(*v) : std::string();
    });
    def("styleNames", [&d](const JsArgs& a) -> JsValue {
        std::string out;
        if (d.valid(a.id(0)))
            for (const auto& [k, v] : d.node(a.id(0)).style) out += (out.empty() ? "" : "\n") + k;
        return out;
    });
    def("computedStyle", [this](const JsArgs& a) -> JsValue {
        const css::ComputedStyle* s = styles().style(a.id(0));
        if (!s) return std::string();
        const std::string name = a.string(1);
        if (name.starts_with("--")) {
            const auto it = s->vars().find(name);
            return it == s->vars().end() ? std::string() : it->second;
        }
        const std::optional<css::Property> p = css::propertyFromName(name);
        return p ? s->get(*p) : std::string();
    });

    def("elementById", [&d](const JsArgs& a) -> JsValue { return static_cast<double>(d.elementById(a.string(0))); });
    def("matches", [this](const JsArgs& a) -> JsValue {
        const auto list = css::parseSelectorList(a.string(1));
        if (!list) return false;
        css::MatchContext ctx{[this](NodeId n) { return elementState(n); }};
        return css::matchesAny(mDoc, a.id(0), *list, ctx);
    });
    def("query", [this](const JsArgs& a) -> JsValue {
        static std::map<std::string, std::optional<css::SelectorList>> cache;
        const std::string text = a.string(1);
        auto it = cache.find(text);
        if (it == cache.end()) it = cache.emplace(text, css::parseSelectorList(text)).first;
        if (!it->second) {
            log(2, "querySelector: unsupported selector '" + text + "'");
            return std::vector<double>{};
        }
        css::MatchContext ctx{[this](NodeId n) { return elementState(n); }};
        return idList(css::querySelectorAll(mDoc, a.id(0), *it->second, a.boolean(2), ctx));
    });

    def("rect", [this](const JsArgs& a) -> JsValue {
        return mBoxes.rect ? JsValue(mBoxes.rect(a.id(0))) : JsValue(std::vector<double>{0, 0, 0, 0});
    });
    def("box", [this](const JsArgs& a) -> JsValue {
        return mBoxes.rect ? JsValue(mBoxes.rect(a.id(0))) : JsValue(std::vector<double>{0, 0, 0, 0});
    });
    def("scrollSize", [this](const JsArgs& a) -> JsValue {
        return mBoxes.scrollSize ? JsValue(mBoxes.scrollSize(a.id(0))) : JsValue(std::vector<double>{0, 0});
    });
    def("scroll", [this](const JsArgs& a) -> JsValue {
        const auto [x, y] = scrollOf(a.id(0));
        return std::vector<double>{x, y};
    });
    def("setScroll", [this](const JsArgs& a) -> JsValue {
        setScroll(a.id(0), static_cast<float>(a.number(1)), static_cast<float>(a.number(2)));
        return JsUndefined{};
    });
    def("hitTest", [this](const JsArgs& a) -> JsValue {
        return mBoxes.hitTest ? static_cast<double>(mBoxes.hitTest(a.number(0), a.number(1))) : 0.0;
    });
    def("imageSize", [](const JsArgs&) -> JsValue { return std::vector<double>{0, 0}; });
    // Whether an <img> source loads (its load event) or not (its error event).
    def("imageLoads", [this](const JsArgs& a) -> JsValue {
        const std::string url = a.string(0);
        return mPainter->liveImage(url) != nullptr || imageSize(url).first > 0;
    });
    def("setFocus", [this](const JsArgs& a) -> JsValue {
        if (mFocused != a.id(0)) mCaretSince = mClockMs; // a field just focused shows its caret at once
        mFocused = a.id(0);
        return JsUndefined{};
    });
    // Text fields: the value and caret (code points), which typing edits natively.
    def("inputValue", [&d](const JsArgs& a) -> JsValue { return d.value(a.id(0)); });
    def("setInputValue", [this, &d](const JsArgs& a) -> JsValue {
        d.setValue(a.id(0), a.string(1));
        mCaret[a.id(0)] = utf8Length(d.value(a.id(0))); // as browsers do: the caret goes to the end
        return JsUndefined{};
    });
    def("caret", [this](const JsArgs& a) -> JsValue { return static_cast<double>(caretOf(a.id(0))); });
    def("setCaret", [this, &d](const JsArgs& a) -> JsValue {
        mCaret[a.id(0)] =
            std::min<size_t>(static_cast<size_t>(std::max(0.0, a.number(1))), utf8Length(d.value(a.id(0))));
        ++mRenderGeneration;
        return JsUndefined{};
    });
    def("pageInfo", [this](const JsArgs&) -> JsValue {
        // A list of numbers can't carry the URL, so the URL rides in a separate string call.
        return std::vector<double>{0, static_cast<double>(mOptions.width), static_cast<double>(mOptions.height)};
    });
    def("pageUrl", [this](const JsArgs&) -> JsValue { return "coui://uiresources/" + mPage; });
    def("matchMedia", [](const JsArgs&) -> JsValue { return false; });

    def("log", [this](const JsArgs& a) -> JsValue {
        log(static_cast<int>(a.number(0)), a.string(1));
        return JsUndefined{};
    });
    def("engineTrigger", [this](const JsArgs& a) -> JsValue {
        const nlohmann::json args = nlohmann::json::parse(a.string(1), nullptr, false);
        mBridge.trigger(a.string(0), args.is_discarded() ? nlohmann::json::array() : args);
        return JsUndefined{};
    });
    def("command", [this](const JsArgs& a) -> JsValue {
        const nlohmann::json args = nlohmann::json::parse(a.string(2), nullptr, false);
        const std::optional<nlohmann::json> r =
            mBridge.command(a.string(0), a.string(1), args.is_discarded() ? nlohmann::json::array() : args);
        return r ? JsValue(r->dump()) : JsValue(JsUndefined{});
    });
    def("method", [this](const JsArgs& a) -> JsValue {
        const nlohmann::json args = nlohmann::json::parse(a.string(1), nullptr, false);
        const std::optional<nlohmann::json> r =
            mBridge.onMethod(a.string(0), args.is_discarded() ? nlohmann::json::array() : args);
        return r ? JsValue(r->dump()) : JsValue(JsUndefined{});
    });
}

bool WebView::runScript(const std::string& path, const std::string& source) {
    if (mOptions.bytecodeCache.empty()) return mJs->eval(source, path);
    std::error_code ec;
    std::filesystem::create_directories(mOptions.bytecodeCache, ec);
    const std::string cached = mOptions.bytecodeCache + "/" + std::filesystem::path(path).filename().string() + "." +
                               std::to_string(source.size()) + ".qjsbc";
    if (const std::optional<std::string> bytes = porta::readFile(cached)) {
        JsBytecode code;
        code.bytes.assign(bytes->begin(), bytes->end());
        if (mJs->run(code)) return true;
    }
    const JsBytecode code = mJs->compile(source, path);
    if (code.bytes.empty()) return false;
    std::ofstream(cached, std::ios::binary)
        .write(reinterpret_cast<const char*>(code.bytes.data()), static_cast<std::streamsize>(code.bytes.size()));
    return mJs->run(code);
}

bool WebView::load(const std::string& root, const std::string& page) {
    mRoot = root;
    mPage = page;
    const std::optional<std::string> html = porta::readFile(mRoot + "/" + mPage);
    if (!html) {
        log(3, "no page " + mRoot + "/" + mPage);
        return false;
    }
    for (const std::string_view link : tags(*html, "link")) {
        if (attr(link, "rel") != "stylesheet") continue;
        const std::string href = attr(link, "href");
        if (const std::optional<std::string> text = porta::readFile(resolveUrl(href)))
            mLinkedSheets.emplace_back(href, *text);
        else log(2, "missing stylesheet " + href);
    }
    if (!mJs->eval(kPreludeJs, "prelude.js")) return false;
    flushEvents();
    for (const std::string_view script : tags(*html, "script")) {
        const std::string src = attr(script, "src");
        if (src.empty()) continue;
        const std::optional<std::string> source = porta::readFile(resolveUrl(src));
        if (!source) {
            log(3, "missing script " + src);
            return false;
        }
        if (!runScript(src, *source)) return false;
        mJs->runJobs();
    }
    mJs->call("__fire", std::vector<JsValue>{std::string("DOMContentLoaded")});
    mJs->call("__fire", std::vector<JsValue>{std::string("load")});
    mJs->runJobs();
    return true;
}

void WebView::flushEvents() {
    // Delivering an event can queue more (a handler that subscribes to something already known).
    for (int round = 0; round < 8 && !mPendingEvents.empty(); ++round) {
        std::vector<std::pair<std::string, nlohmann::json>> events;
        events.swap(mPendingEvents);
        for (const auto& [name, args] : events) {
            mJs->call("__engineEmit", std::vector<JsValue>{name, args.dump()});
            mJs->runJobs();
        }
    }
}

void WebView::update(double dtMs) {
    mTimings = {};
    // The previous frame's rendering is what this frame's script changes transition from.
    styles();
    mClockMs += dtMs;
    mHitsFresh = false; // the page moves on: hit testing paints again unless the frame is painted
    // The focused text field's caret blinks (on 530 ms, off 530 ms, from its last move).
    const int phase = isTextField(mFocused) ? static_cast<int>((mClockMs - mCaretSince) / 530.0) % 2 : -1;
    if (phase != mCaretPhase) {
        mCaretPhase = phase;
        ++mRenderGeneration;
    }
    {
        const Stopwatch sw(mTimings.script);
        // Scroll events for what scrolled since the last frame (they don't bubble).
        for (const NodeId n : std::exchange(mPendingScroll, {}))
            if (mDoc.connected(n)) dispatchEvent(n, "ui", "scroll", {{"bubbles", false}});
        flushEvents();
        mJs->call("__tick", std::vector<JsValue>{dtMs});
        mJs->runJobs();
        flushEvents();
    }
    // CSS transitions and animations: a fresh cascade starts them; otherwise move them on.
    const bool restyle = mStyledVersion != mDoc.version();
    styles();
    if (!restyle && mAnimator.running()) {
        const css::Animator::Frame frame = mAnimator.apply(mStyleEngine, mClockMs);
        ++mRenderGeneration; // animated values moved
        if (frame.layoutDirty) mLaidOutVersion = ~static_cast<uint64_t>(0);
    }
    for (const css::AnimationEvent& e : mAnimator.takeEvents()) {
        if (!mDoc.connected(e.node)) continue;
        const bool transition = e.type.starts_with("transition");
        nlohmann::json init = {{"bubbles", true}, {"elapsedTime", e.elapsed}};
        init[transition ? "propertyName" : "animationName"] = e.name;
        dispatchEvent(e.node, transition ? "transition" : "animation", e.type, init);
    }
}

bool WebView::dispatchEvent(NodeId target, const std::string& kind, const std::string& type,
                            const nlohmann::json& init) {
    const JsValue r = mJs->call("__dispatchEvent", std::vector<JsValue>{static_cast<double>(target), kind, type,
                                                                        init.is_null() ? "{}" : init.dump()});
    mJs->runJobs();
    flushEvents();
    const bool* b = std::get_if<bool>(&r);
    return b ? *b : true;
}

void WebView::loadFonts() {
    const std::vector<const css::FontFaceRule*> faces = mStyleEngine.fontFaces();
    if (faces.size() == mFontFacesLoaded) return;
    for (size_t i = mFontFacesLoaded; i < faces.size(); ++i) {
        std::string family, src, weight = "normal", style = "normal";
        for (const css::Declaration& d : faces[i]->declarations) {
            if (d.property == "font-family") family = d.value;
            else if (d.property == "src") src = d.value;
            else if (d.property == "font-weight") weight = d.value;
            else if (d.property == "font-style") style = d.value;
        }
        const std::vector<std::string> names = parseFamilyList(family);
        const size_t open = src.find("url(");
        if (names.empty() || open == std::string::npos) continue;
        const size_t close = src.find(')', open);
        std::string url = src.substr(open + 4, close - open - 4);
        if (url.size() >= 2 && (url.front() == '"' || url.front() == '\'')) url = url.substr(1, url.size() - 2);
        if (const std::optional<std::string> data = porta::readFile(resolveUrl(url)))
            mFonts.addFace(names[0], parseFontWeight(weight), style == "italic" || style == "oblique", *data);
        else log(2, "missing font " + url);
    }
    mFontFacesLoaded = faces.size();
}

std::pair<float, float> WebView::imageSize(const std::string& url) {
    if (const LiveImage* live = mPainter->liveImage(url))
        return live->size ? live->size(url) : std::pair<float, float>{0, 0};
    const auto it = mImageSizes.find(url);
    if (it != mImageSizes.end()) return it->second;
    std::pair<float, float> size{0, 0};
    // The PNG header: the IHDR chunk's width and height, big-endian, at bytes 16..23.
    if (const std::optional<std::string> data = porta::readFile(resolveUrl(url));
        data && data->size() >= 24 && data->compare(1, 3, "PNG") == 0) {
        const auto be = [&](size_t at) {
            return (static_cast<uint32_t>(static_cast<uint8_t>((*data)[at])) << 24) |
                   (static_cast<uint32_t>(static_cast<uint8_t>((*data)[at + 1])) << 16) |
                   (static_cast<uint32_t>(static_cast<uint8_t>((*data)[at + 2])) << 8) |
                   static_cast<uint32_t>(static_cast<uint8_t>((*data)[at + 3]));
        };
        size = {static_cast<float>(be(16)), static_cast<float>(be(20))};
    }
    mImageSizes.emplace(url, size);
    return size;
}

const LayoutTree& WebView::layout() {
    styles();
    if (mLaidOutVersion != mDoc.version()) {
        const Stopwatch sw(mTimings.layout);
        LayoutInputs in;
        in.doc = &mDoc;
        in.styles = &mStyleEngine;
        in.fonts = &mFonts;
        in.imageSize = [this](const std::string& url) { return imageSize(url); };
        mLayoutTree = buildLayoutTree(in);
        mLayoutEngine->layout(mLayoutTree, static_cast<float>(mOptions.width), static_cast<float>(mOptions.height));
        mLaidOutVersion = mDoc.version();
        ++mRenderGeneration;
    }
    return mLayoutTree;
}

DrawList WebView::paint() {
    const LayoutTree& tree = layout();
    // Nothing moved since the last paint (no restyle, relayout or animation frame, same focus):
    // the same picture. Painting is most of an idle frame's cost.
    if (mPaintedGeneration == mRenderGeneration && mPaintedFocus == mFocused) {
        mPaintReused = true;
        mHitsFresh = true; // the painter's hit list is still this picture's
        return mLastPaint;
    }
    const Stopwatch sw(mTimings.paint);
    const bool field = isTextField(mFocused);
    mPainter->setCaret(field ? mFocused : kNoNode, field ? caretOf(mFocused) : 0, field && mCaretPhase == 0);
    mLastPaint = mPainter->paint(tree, static_cast<float>(mOptions.width), static_cast<float>(mOptions.height));
    mPaintedGeneration = mRenderGeneration;
    mPaintedFocus = mFocused;
    mPaintReused = false;
    mHitsFresh = true;
    return mLastPaint;
}

const css::StyleEngine& WebView::styles() {
    if (mStyledVersion != mDoc.version()) {
        const Stopwatch sw(mTimings.style);
        std::vector<css::SheetInput> inputs;
        for (const SheetSource& s : styleSheets()) inputs.push_back({s.text, s.url});
        mStyleEngine.setViewport(static_cast<float>(mOptions.width), static_cast<float>(mOptions.height));
        mStyleEngine.setSheets(inputs);
        css::MatchContext ctx{[this](NodeId n) { return elementState(n); }};
        mStyleEngine.resolve(mDoc, ctx);
        loadFonts();
        mStyledVersion = mDoc.version();
        ++mRenderGeneration;
        mAnimator.restyled(mDoc, mStyleEngine, mClockMs);
        mHoverRestyle.clear();
    } else if (!mHoverRestyle.empty()) {
        const Stopwatch sw(mTimings.style);
        css::MatchContext ctx{[this](NodeId n) { return elementState(n); }};
        const std::vector<NodeId> restyled = mStyleEngine.resolveSubtrees(mDoc, std::exchange(mHoverRestyle, {}), ctx);
        ++mRenderGeneration;
        mAnimator.restyled(mDoc, mStyleEngine, mClockMs, &restyled);
    }
    return mStyleEngine;
}

NodeId WebView::hitTest(float x, float y) {
    // What was drawn on top there, in the last paint: painting order (stacking contexts), the boxes
    // where transforms put them (a drawer slid off screen isn't hit where its layout box is) and
    // the clips they were drawn under.
    if (!mHitsFresh) paint();
    const std::vector<Painter::Hit>& hits = mPainter->hits();
    for (auto it = hits.rbegin(); it != hits.rend(); ++it) {
        const Painter::Hit& h = *it;
        if (!h.target || x < h.x || y < h.y || x >= h.x + h.w || y >= h.y + h.h) continue;
        if (h.clip.isSet && (x < h.clip.x || y < h.clip.y || x >= h.clip.x + h.clip.w || y >= h.clip.y + h.clip.h))
            continue;
        return h.node;
    }
    return kNoNode;
}

// The pointer moved from the hovered element to `target` (none: it left the page), as browsers
// report it: out at the old element, leave at each element it left (deepest first, not bubbling),
// over at the new one, enter at each element it entered (outermost first). Pages keep hover and
// press states on enter / leave, so without them the states stick.
void WebView::moveHover(NodeId target, nlohmann::json at) {
    const NodeId old = mHovered;
    // The elements from a node up to (not including) the first one that also contains `other`.
    const auto exclusive = [this](NodeId from, NodeId other) {
        std::vector<NodeId> chain;
        for (NodeId n = from; n && !(other && mDoc.contains(n, other)); n = mDoc.node(n).parent) chain.push_back(n);
        return chain;
    };
    nlohmann::json bubbling = at;
    bubbling["relatedTarget"] = static_cast<double>(target);
    nlohmann::json single = bubbling;
    single["bubbles"] = false;
    single["cancelable"] = false;
    if (old) {
        dispatchEvent(old, "pointer", "pointerout", bubbling);
        dispatchEvent(old, "mouse", "mouseout", bubbling);
        for (const NodeId n : exclusive(old, target)) {
            dispatchEvent(n, "pointer", "pointerleave", single);
            dispatchEvent(n, "mouse", "mouseleave", single);
        }
    }
    mHovered = target;
    if (target) {
        bubbling["relatedTarget"] = static_cast<double>(old);
        single["relatedTarget"] = static_cast<double>(old);
        dispatchEvent(target, "pointer", "pointerover", bubbling);
        dispatchEvent(target, "mouse", "mouseover", bubbling);
        std::vector<NodeId> entered = exclusive(target, old);
        for (auto it = entered.rbegin(); it != entered.rend(); ++it) {
            dispatchEvent(*it, "pointer", "pointerenter", single);
            dispatchEvent(*it, "mouse", "mouseenter", single);
        }
    }
}

void WebView::hoverChanged(NodeId from, NodeId to) {
    // The outermost element each side leaves or enters (below the ancestor both share): it and its
    // descendants are all a :hover rule can reach, unless one reaches on to later siblings. With
    // nothing on the other side (the pointer came from, or left to, outside the page) that is the
    // root element: the climb stops below the document node, which has no style to resolve from.
    const auto outermost = [this](NodeId start, NodeId other) {
        NodeId top = kNoNode;
        for (NodeId n = start; n && mDoc.node(n).type == NodeType::Element; n = mDoc.node(n).parent) {
            if (other && mDoc.contains(n, other)) break;
            top = n;
        }
        return top;
    };
    for (NodeId top : {outermost(from, to), outermost(to, from)}) {
        if (!top) continue;
        if (mStyleEngine.hoverReachesSiblings() && mDoc.node(top).parent) top = mDoc.node(top).parent;
        mHoverRestyle.push_back(top);
    }
    mLaidOutVersion = ~static_cast<uint64_t>(0);
}

std::pair<float, float> WebView::scrollOf(NodeId id) const {
    const auto it = mScroll.find(id);
    return it == mScroll.end() ? std::pair<float, float>{0, 0} : it->second;
}

// How far a box can scroll: its content's extent past its padding box (0 when it doesn't spill).
std::pair<float, float> WebView::scrollRange(NodeId id) {
    const LayoutBox* b = layout().box(id);
    if (!b) return {0, 0};
    const float clientW = b->width - b->border.left - b->border.right,
                clientH = b->height - b->border.top - b->border.bottom;
    return {std::max(0.0f, b->scrollWidth - clientW), std::max(0.0f, b->scrollHeight - clientH)};
}

void WebView::setScroll(NodeId id, float x, float y) {
    const auto [maxX, maxY] = scrollRange(id);
    const std::pair<float, float> to{std::clamp(x, 0.0f, maxX), std::clamp(y, 0.0f, maxY)};
    if (to == scrollOf(id)) return;
    if (to.first == 0 && to.second == 0) mScroll.erase(id);
    else mScroll[id] = to;
    ++mRenderGeneration;   // the content moved: repaint
    mHitsFresh = false;    // and hit testing follows it
    mPendingScroll.insert(id); // the page hears of it on its next frame, as browsers send scroll events
}

bool WebView::wheel(float x, float y, float deltaX, float deltaY) {
    const NodeId target = hitTest(x, y);
    if (!target) return false;
    const nlohmann::json init = {{"clientX", x},     {"clientY", y},    {"deltaX", deltaX},
                                 {"deltaY", deltaY}, {"bubbles", true}, {"cancelable", true}};
    if (!dispatchEvent(target, "wheel", "wheel", init)) return true; // the page handled it
    // The default action: the nearest box that scrolls that way and has room to.
    const LayoutTree& tree = layout();
    for (NodeId n = target; n; n = mDoc.node(n).parent) {
        const LayoutBox* b = tree.box(n);
        if (!b || b->kind != LayoutBox::Kind::Element || !b->style) continue;
        const auto scrolls = [&](css::Property p) {
            const std::string& o = b->style->get(p);
            return o == "scroll" || o == "auto";
        };
        const auto [maxX, maxY] = scrollRange(n);
        const auto [sx, sy] = scrollOf(n);
        const bool canY = scrolls(css::Property::OverflowY) && ((deltaY > 0 && sy < maxY) || (deltaY < 0 && sy > 0));
        const bool canX = scrolls(css::Property::OverflowX) && ((deltaX > 0 && sx < maxX) || (deltaX < 0 && sx > 0));
        if (!canX && !canY) continue;
        setScroll(n, sx + (canX ? deltaX : 0), sy + (canY ? deltaY : 0));
        return true;
    }
    return false;
}

void WebView::pointerLeave() {
    if (mPointerDown) pointer(mPointerX, mPointerY, false); // a press can't outlive the pointer
    if (mHovered) {
        mStyledVersion = mLaidOutVersion = ~static_cast<uint64_t>(0);
        moveHover(kNoNode, {{"clientX", mPointerX},
                            {"clientY", mPointerY},
                            {"bubbles", true},
                            {"cancelable", true},
                            {"buttons", 0},
                            {"button", 0}});
    }
}

void WebView::pointer(float x, float y, bool down) {
    const NodeId target = hitTest(x, y);
    // :hover / :active follow the pointer: restyle when they change. A press changes :active up the
    // whole chain (the page restyles); a move only the elements it left and entered.
    if (down != mPointerDown) mStyledVersion = mLaidOutVersion = ~static_cast<uint64_t>(0);
    else if (target != mHovered) hoverChanged(mHovered, target);
    const nlohmann::json at = {{"clientX", x},
                               {"clientY", y},
                               {"screenX", x},
                               {"screenY", y},
                               {"bubbles", true},
                               {"cancelable", true},
                               {"buttons", down ? 1 : 0},
                               {"button", 0}};
    if (target != mHovered) moveHover(target, at);
    if (x != mPointerX || y != mPointerY) {
        mPointerX = x;
        mPointerY = y;
        if (target) {
            dispatchEvent(target, "pointer", "pointermove", at);
            dispatchEvent(target, "mouse", "mousemove", at);
        }
    }
    if (down && !mPointerDown) {
        mPressed = target;
        if (target) {
            dispatchEvent(target, "pointer", "pointerdown", at);
            dispatchEvent(target, "mouse", "mousedown", at);
        }
    } else if (!down && mPointerDown) {
        if (target) {
            dispatchEvent(target, "pointer", "pointerup", at);
            dispatchEvent(target, "mouse", "mouseup", at);
        }
        // A click goes to the nearest element that contains both the press and the release.
        NodeId common = mPressed;
        while (common && !mDoc.contains(common, target)) common = mDoc.node(common).parent;
        if (common && target) dispatchEvent(common, "mouse", "click", at);
        mPressed = kNoNode;
    }
    mPointerDown = down;
}

void WebView::key(const std::string& key, const std::string& code, int keyCode, bool down) {
    const bool notPrevented =
        dispatchEvent(kNoNode, "key", down ? "keydown" : "keyup",
                      {{"key", key}, {"code", code}, {"keyCode", keyCode}, {"bubbles", true}, {"cancelable", true}});
    // The focused text field's editing keys, as the game's engine edits it (unless the page took them).
    if (!down || !notPrevented || !isTextField(mFocused)) return;
    const NodeId field = mFocused;
    const std::string value = mDoc.value(field);
    const size_t length = utf8Length(value), at = caretOf(field);
    switch (keyCode) {
    case 8: // Backspace
        if (at > 0) editField(field, at - 1, 1, "");
        break;
    case 46: // Delete
        if (at < length) editField(field, at, 1, "");
        break;
    case 37: moveCaret(field, at > 0 ? at - 1 : 0); break; // Left
    case 39: moveCaret(field, std::min(length, at + 1)); break; // Right
    case 36: moveCaret(field, 0); break; // Home
    case 35: moveCaret(field, length); break; // End
    case 13: mBridge.emit("core:keyboard:submitted"); break;
    case 27: mBridge.emit("core:keyboard:dismissed"); break;
    default: break;
    }
}

bool WebView::textInput(const std::string& utf8) {
    if (!isTextField(mFocused) || utf8.empty()) return false;
    std::string text;
    for (size_t i = 0; i < utf8.size();) {
        const size_t from = i;
        if (nextCodepoint(utf8, i) >= 0x20) text += utf8.substr(from, i - from); // no control characters
    }
    if (!text.empty()) editField(mFocused, caretOf(mFocused), 0, text);
    return true;
}

bool WebView::isTextField(NodeId id) const {
    if (!id || id >= mDoc.nodeCount()) return false;
    const Node& n = mDoc.node(id);
    return n.type == NodeType::Element && (n.tag == "input" || n.tag == "textarea") &&
           !mDoc.attribute(id, "disabled") && !mDoc.attribute(id, "readonly");
}

size_t WebView::caretOf(NodeId id) const {
    const auto it = mCaret.find(id);
    const size_t length = utf8Length(mDoc.value(id));
    return it == mCaret.end() ? length : std::min(it->second, length);
}

void WebView::moveCaret(NodeId field, size_t to) {
    mCaret[field] = to;
    mCaretSince = mClockMs;
    ++mRenderGeneration;
}

// Removes `remove` code points at `at` and inserts `insert` there (what fits under maxlength; the rest
// is reported invalid), then tells the page as the game's engine does: core:keyboard:changed.
void WebView::editField(NodeId field, size_t at, size_t remove, const std::string& insert) {
    const std::string value = mDoc.value(field);
    const size_t from = utf8Offset(value, at), to = utf8Offset(value, at + remove);
    const std::string removed = value.substr(from, to - from);
    std::string added = insert, invalid;
    std::optional<std::string_view> max = mDoc.attribute(field, "maxlength");
    if (!max) max = mDoc.attribute(field, "maxLength");
    if (max) {
        const long limit = std::atol(std::string(*max).c_str());
        const size_t room =
            limit > 0 ? static_cast<size_t>(
                            std::max<long>(0, limit - static_cast<long>(utf8Length(value)) + static_cast<long>(remove)))
                      : SIZE_MAX;
        if (utf8Length(added) > room) {
            const size_t cut = utf8Offset(added, room);
            invalid = added.substr(cut);
            added.resize(cut);
        }
    }
    mDoc.setValue(field, value.substr(0, from) + added + value.substr(to));
    mCaret[field] = at + utf8Length(added);
    mCaretSince = mClockMs;
    ++mRenderGeneration;
    mBridge.emit("core:keyboard:changed", nlohmann::json::array({{{"addedChars", added},
                                                                  {"removedChars", removed},
                                                                  {"invalidChars", invalid},
                                                                  {"index", static_cast<int>(at)}}}));
}

void WebView::resize(int width, int height) {
    mOptions.width = width;
    mOptions.height = height;
    mStyledVersion = ~static_cast<uint64_t>(0);
    mLaidOutVersion = ~static_cast<uint64_t>(0);
    mJs->call("__fire", std::vector<JsValue>{std::string("resize")});
}

uint8_t WebView::elementState(NodeId id) const {
    uint8_t s = 0;
    if (mHovered && mDoc.contains(id, mHovered)) s |= css::StateHover;
    if (mPressed && mPointerDown && mDoc.contains(id, mPressed)) s |= css::StateActive;
    if (mFocused && id == mFocused) s |= css::StateFocus;
    if (mFocused && id != mFocused && mDoc.contains(id, mFocused)) s |= css::StateFocusWithin;
    return s;
}

std::vector<WebView::SheetSource> WebView::styleSheets() const {
    std::vector<SheetSource> out;
    for (const auto& [href, text] : mLinkedSheets) out.push_back({href, text, kNoNode});
    std::vector<NodeId> styles;
    std::function<void(NodeId)> walk = [&](NodeId n) {
        for (const NodeId c : mDoc.node(n).children) {
            if (mDoc.node(c).type != NodeType::Element) continue;
            if (mDoc.node(c).tag == "style") styles.push_back(c);
            walk(c);
        }
    };
    walk(mDoc.document());
    for (const NodeId s : styles) out.push_back({"", mDoc.textContent(s), s});
    return out;
}

} // namespace galleria
