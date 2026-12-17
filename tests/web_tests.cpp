// The document tree, CSS tokens, selectors and the cascade, layout, animations, the engine bridge
// protocol, and a small page driven through the prelude.
#include "galleria/css/animation.hpp"
#include "galleria/css/selector.hpp"
#include "galleria/css/style.hpp"
#include "galleria/css/stylesheet.hpp"
#include "galleria/css/tokenizer.hpp"
#include "galleria/css/values.hpp"
#include "galleria/dom.hpp"
#include "galleria/engine_bridge.hpp"
#include "galleria/layout/layout.hpp"
#include "galleria/web_view.hpp"
#include "porta/flag.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>

namespace {

int failures = 0;
void check(bool ok, const char* what) {
    std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) failures++;
}

namespace web = galleria;
namespace css = galleria::css;

void documentTree() {
    std::printf("document tree\n");
    web::Document d;
    const web::NodeId root = d.elementById("root");
    check(root != web::kNoNode && d.node(root).tag == "div", "the shell has <div id=root> in <body>");
    check(d.node(root).parent == d.body(), "root's parent is body");

    const web::NodeId a = d.createElement("DIV");
    const web::NodeId b = d.createElement("span");
    const web::NodeId t = d.createText("hello");
    check(d.node(a).tag == "div", "tag names are lower-cased");
    d.appendChild(root, a);
    d.appendChild(a, t);
    d.insertBefore(a, b, t);
    check(d.node(a).children.size() == 2 && d.node(a).children[0] == b, "insertBefore places before the reference");
    check(d.textContent(root) == "hello", "textContent concatenates text");
    check(!d.insertBefore(a, root, web::kNoNode), "a node can't go inside its own subtree");

    d.appendChild(root, t); // moves
    check(d.node(a).children.size() == 1 && d.node(t).parent == root, "appending an attached node moves it");

    const web::NodeId frag = d.createFragment();
    const web::NodeId f1 = d.createElement("p"), f2 = d.createElement("p");
    d.appendChild(frag, f1);
    d.appendChild(frag, f2);
    d.appendChild(a, frag);
    check(d.node(a).children.size() == 3 && d.node(frag).children.empty(),
          "a fragment's children move, not the fragment");

    d.setAttribute(a, "Class", "x y");
    check(d.attribute(a, "class") == "x y", "attribute names are case-insensitive");
    d.setStyle(a, "left", "4px");
    d.setStyle(a, "left", "5px");
    check(d.style(a, "left") == "5px" && d.node(a).style.size() == 1, "inline styles replace by property");
    d.setStyle(a, "left", "");
    check(!d.style(a, "left"), "an empty value removes the property");

    const uint64_t v = d.version();
    d.setData(t, "bye");
    check(d.version() > v && d.textContent(root) == "bye", "changes bump the version");
    d.setTextContent(a, "only");
    check(d.node(a).children.size() == 1 && d.textContent(a) == "only", "setTextContent replaces the children");
}

void tokens() {
    std::printf("css tokens\n");
    const auto t = css::tokenize(".a-b{margin:-1.5px 2em;color:#fff;background:url(x.png) no-repeat}/*c*/@media x");
    check(t.size() > 10 && t[0].type == css::TokenType::Delim && t[1].type == css::TokenType::Ident &&
              t[1].value == "a-b",
          ".a-b is a delim and an ident");
    bool dim = false, hash = false, url = false, at = false;
    for (const css::Token& k : t) {
        if (k.type == css::TokenType::Dimension && k.unit == "px" && k.number == -1.5) dim = true;
        if (k.type == css::TokenType::Hash && k.value == "fff") hash = true;
        if (k.type == css::TokenType::Url && k.value == "x.png") url = true;
        if (k.type == css::TokenType::AtKeyword && k.value == "media") at = true;
    }
    check(dim && hash && url && at, "dimensions, hashes, urls and at-keywords");
    const auto esc = css::tokenize("\\31 23 \"a\\\"b\"");
    check(esc.size() == 3 && esc[0].value == "123" && esc[2].value == "a\"b", "escapes resolve in idents and strings");
}

void selectors() {
    std::printf("css selectors\n");
    web::Document d;
    const web::NodeId root = d.elementById("root");
    const web::NodeId list = d.createElement("ul");
    d.setAttribute(list, "class", "menu big");
    d.appendChild(root, list);
    web::NodeId items[3];
    for (int i = 0; i < 3; ++i) {
        items[i] = d.createElement("li");
        d.appendChild(list, items[i]);
    }
    d.setAttribute(items[1], "id", "mid");
    d.setAttribute(items[2], "dir", "rtl");

    const auto m = [&](web::NodeId e, const char* s) {
        const auto l = css::parseSelectorList(s);
        return l && css::matchesAny(d, e, *l);
    };
    check(m(list, ".menu.big") && !m(list, ".menu.small"), "compound classes");
    check(m(items[1], ".menu > li#mid") && m(items[1], "body li") && !m(items[1], "span li"), "child and descendant");
    check(m(items[0], "li:first-child") && m(items[2], "li:last-child") && m(items[1], "li:nth-child(2)"),
          "structural");
    check(m(items[2], "li:nth-child(2n+1)") && !m(items[1], "li:nth-child(odd)"), "nth-child an+b");
    check(m(items[1], "li + li") && m(items[2], "#mid ~ li") && !m(items[0], "li + li"), "sibling combinators");
    check(m(items[2], "[dir=rtl]") && m(items[2], ":not(#mid)") && !m(items[1], ":not(#mid)"), "attributes and :not");
    check(!m(items[0], "li::before") &&
              css::parseSelectorList("li::before")->at(0).pseudoElement == css::PseudoElement::Before,
          "pseudo-elements are recorded, not matched");
    const auto spec = css::parseSelectorList("#a .b > li:hover")->at(0).specificity;
    check(spec[0] == 1 && spec[1] == 2 && spec[2] == 1, "specificity counts ids, classes, types");
    check(!css::parseSelectorList(".a >"), "a dangling combinator is invalid");
    const auto found = css::querySelectorAll(d, d.document(), *css::parseSelectorList("li"), false);
    check(found.size() == 3 && found[0] == items[0], "querySelectorAll in tree order");
}

void stylesheets() {
    std::printf("css stylesheets and values\n");
    const auto parser = css::createCssParser();
    const css::StyleSheet s = parser->parse(R"(
        .a, .b > i { color: red; margin: 1px 2px !important }
        @media (orientation:landscape) { .c { width: 1rem } }
        @keyframes spin { from { opacity: 0 } 50%, to { opacity: 1 } }
        @font-face { font-family: Example Sans v2; src: url(ui://ui/fonts/x.otf) }
        .bad >> { color: blue }
        @import url(x.css);
        .d { }
    )");
    check(s.rules.size() == 2 && s.rules[0].selectors.size() == 2,
          "rules with selector lists; invalid and empty ones dropped");
    check(s.rules[0].declarations.size() == 2 && s.rules[0].declarations[1].important &&
              s.rules[0].declarations[1].value == "1px 2px",
          "declarations keep normalized values and !important");
    check(s.rules[1].media == "(orientation:landscape)", "@media wraps its rules");
    check(s.keyframes.size() == 1 && s.keyframes[0].frames.size() == 2 && s.keyframes[0].frames[1].offsets.size() == 2,
          "@keyframes with selectors");
    check(s.fontFaces.size() == 1 && s.fontFaces[0].declarations[1].value == "url(ui://ui/fonts/x.otf)", "@font-face");

    const css::LengthContext ctx{10, 20, 1000, 500};
    const auto len = [&](const char* v) { return css::parseLength(v, ctx); };
    check(len("2rem")->px == 40 && len("1.5em")->px == 15 && len("10vw")->px == 100, "rem, em, vw");
    const auto mixed = len("calc(100% - 2rem)");
    check(mixed && mixed->px == -40 && mixed->percent == 100 && mixed->resolve(200) == 160,
          "calc keeps px and % apart");
    check(len("calc(4px*260*2)")->px == 2080 && len("calc((1rem + 2px)*-1)")->px == -22,
          "calc products and parentheses");
    check(!len("calc(100%-2rem)") && !len("12") && len("0")->px == 0, "invalid calc, unitless lengths");
    const auto c = css::parseColor("rgba(255, 0, 0, 0.5)");
    check(c && c->x == 1 && c->w == 0.5f, "rgba()");
    check(css::parseColor("#0f08")->w == 0x88 / 255.0f && css::parseColor("white")->y == 1 &&
              css::parseColor("transparent")->w == 0,
          "hex, named, transparent");
    check(css::parseTime("275ms") == 275.0f && css::parseTime("0.5s") == 500.0f, "times");

    const std::map<std::string, std::string> vars{{"--a", "4px"}, {"--b", "var(--a)"}, {"--loop", "var(--loop)"}};
    check(css::substituteVars("calc(var(--b)*2)", vars) == "calc(4px*2)", "var() resolves through other vars");
    check(css::substituteVars("var(--missing, 1px)", vars) == "1px" && !css::substituteVars("var(--missing)", vars),
          "fallbacks; a missing var invalidates");
    check(!css::substituteVars("var(--loop)", vars), "cycles invalidate");
}

void cascade() {
    std::printf("css cascade\n");
    web::Document d;
    const web::NodeId root = d.elementById("root");
    const web::NodeId box = d.createElement("div");
    d.setAttribute(box, "class", "box big");
    d.setAttribute(box, "id", "main");
    d.appendChild(root, box);
    const web::NodeId label = d.createElement("span");
    d.appendChild(box, label);
    d.appendChild(label, d.createText("hi"));
    d.setStyle(d.html(), "font-size", "20px");
    d.setStyle(box, "padding-left", "3px");

    css::StyleEngine engine;
    engine.setViewport(800, 600);
    engine.setSheets({{R"(
        html { --unit: 4px }
        .box { color: red; padding: 1px; margin: calc(var(--unit)*2) 0; font-size: 1.5rem; border: 2px solid; line-height: 1.5em }
        #main { color: blue }
        .big { color: green }
        div { color: black !important; display: flex }
        .box span { font-size: 0.5em }
        .box::before { content: "x"; color: white }
        @media (orientation:portrait) { .box { width: 10px } }
    )",
                       ""}});
    engine.resolve(d);
    const css::ComputedStyle* b = engine.style(box);
    const css::ComputedStyle* l = engine.style(label);
    check(b && l, "every element has a style");
    check(b->get(css::Property::Color) == "black", "!important beats higher specificity");
    check(b->get(css::Property::PaddingLeft) == "3px" && b->get(css::Property::PaddingTop) == "1px",
          "inline beats rules; shorthands expand");
    check(b->length(css::Property::MarginTop)->px == 8, "var() inside calc() inside a shorthand");
    check(b->fontSize() == 30 && l->fontSize() == 15, "rem uses the root font size, em the parent's");
    check(b->get(css::Property::LineHeight) == "45px" && l->get(css::Property::LineHeight) == "45px",
          "em line-height inherits as px");
    check(b->get(css::Property::BorderTopColor) == "black" && b->get(css::Property::BorderLeftWidth) == "2px",
          "border shorthand; currentcolor resolved");
    check(l->get(css::Property::Color) == "black" && l->get(css::Property::Display) == "inline",
          "inheritance vs initial");
    check(b->get(css::Property::Width) == "auto", "@media that doesn't match is ignored");
    const css::ComputedStyle* before = engine.pseudo(box, css::PseudoElement::Before);
    check(before && before->get(css::Property::Content) == "\"x\"" && before->get(css::Property::Color) == "white",
          "::before");
    check(l->vars().count("--unit") == 1, "custom properties inherit");
}

void layout() {
    std::printf("layout\n");
    web::Document d;
    const web::NodeId root = d.elementById("root");
    const auto el = [&](web::NodeId parent, const char* cls, const char* text = nullptr) {
        const web::NodeId e = d.createElement("div");
        d.setAttribute(e, "class", cls);
        d.appendChild(parent, e);
        if (text) d.appendChild(e, d.createText(text));
        return e;
    };
    const web::NodeId bar = el(root, "bar");
    const web::NodeId a = el(bar, "a");
    const web::NodeId b = el(bar, "b");
    const web::NodeId block1 = el(root, "block", "one");
    const web::NodeId block2 = el(root, "block", "two");
    const web::NodeId abs = el(bar, "abs");
    const web::NodeId para = el(root, "para", "aaaa bbbb cccc");

    css::StyleEngine styles;
    styles.setViewport(400, 300);
    styles.setSheets({{R"(
        * { box-sizing: content-box; flex-shrink: 1 } body { margin: 0 }
        .bar { display: flex; height: 50px; padding: 5px; position: relative }
        .a { width: 100px } .b { flex: 1; margin-left: 10px }
        .block { height: 20px; margin: 4px 0 }
        .abs { position: absolute; right: 0; top: 0; width: 7px; height: 7px }
        .para { width: 50px; font-size: 10px; line-height: 12px }
    )",
                       ""}});
    styles.resolve(d);
    web::FontSystem fonts; // no faces: fallback metrics (half an em per character)
    web::LayoutInputs in{&d, &styles, &fonts, {}};
    web::LayoutTree tree = web::buildLayoutTree(in);
    web::createYogaLayout()->layout(tree, 400, 300);
    const auto at = [&](web::NodeId n, float x, float y, float w, float h) {
        const web::LayoutBox* bx = tree.box(n);
        const bool ok = bx && bx->absX == x && bx->absY == y && bx->width == w && bx->height == h;
        if (!ok && bx) std::printf("    got %g %g %g %g\n", bx->absX, bx->absY, bx->width, bx->height);
        return ok;
    };
    check(at(bar, 0, 0, 400, 60), "a block-level flex container fills the width; padding adds to height");
    check(at(a, 5, 5, 100, 50) && at(b, 115, 5, 280, 50),
          "flex items: fixed width, flex: 1 takes the rest, cross-stretched");
    check(at(abs, 393, 0, 7, 7), "absolute against the positioned container");
    check(at(block1, 0, 64, 400, 20) && at(block2, 0, 88, 400, 20), "blocks stack; adjacent vertical margins collapse");
    const web::LayoutBox* p = tree.box(para);
    check(p && p->text.lines.size() == 2 && p->height == 24, "a paragraph wraps at its width, line-height per line");
}

void flexSizing() {
    std::printf("flex sizing\n");
    web::Document d;
    const web::NodeId root = d.elementById("root");
    const auto el = [&](web::NodeId parent, const char* cls, const char* text = nullptr) {
        const web::NodeId e = d.createElement("div");
        d.setAttribute(e, "class", cls);
        d.appendChild(parent, e);
        if (text) d.appendChild(e, d.createText(text));
        return e;
    };
    const web::NodeId col = el(root, "col");
    const web::NodeId padded = el(col, "padded");
    const web::NodeId plain = el(col, "plain");
    const web::NodeId row = el(root, "row");
    const web::NodeId wrapped = el(row, "wrapped", "aaaa bbbb cccc");
    const web::NodeId outer = el(root, "outer");
    const web::NodeId inner = el(outer, "inner");
    el(inner, "tall");
    const web::NodeId header = el(root, "header");
    const web::NodeId title = el(header, "title");
    el(title, "label", "abcd");
    const web::NodeId gap = el(header, "gap");
    el(header, "button");

    css::StyleEngine styles;
    styles.setViewport(400, 300);
    styles.setSheets({{R"(
        * { box-sizing: content-box; flex-shrink: 1 } body { margin: 0 }
        .col { display: flex; flex-direction: column; height: 100px }
        .padded { height: 60px; padding: 20px 0; min-height: 0 }
        .plain { height: 100px; min-height: 0 }
        .row { display: flex; width: 50px; font-size: 10px; line-height: 12px }
        .outer { display: flex; flex-direction: column; height: 50px; overflow: hidden }
        .inner { display: flex; flex-direction: column; height: 10px; flex-shrink: 0 }
        .tall { height: 100px; flex-shrink: 0 }
        .header { display: flex; flex-direction: row; font-size: 10px; line-height: 12px; height: 0; align-items: center }
        .title { display: flex; flex-direction: column; padding: 0 5px }
        .label { display: flex; flex-direction: row }
        .gap { flex: 1 1 0% }
        .button { width: 30px; height: 10px }
    )",
                       ""}});
    styles.resolve(d);
    web::FontSystem fonts; // fallback metrics: half an em per character
    web::LayoutInputs in{&d, &styles, &fonts, {}};
    web::LayoutTree tree = web::buildLayoutTree(in);
    web::createYogaLayout()->layout(tree, 400, 300);
    const auto h = [&](web::NodeId n) { return tree.box(n) ? tree.box(n)->height : -1; };
    // 100 px too much; shrink weighs the inner sizes 60 and 100: 37.5 and 62.5 px.
    check(std::fabs(h(padded) - 62.5f) < 0.01f && std::fabs(h(plain) - 37.5f) < 0.01f,
          "flex-shrink scales by the size without padding and border");
    check(tree.box(wrapped) && tree.box(wrapped)->width == 50,
          "wrapped text takes the width offered, not its widest line");
    check(tree.box(outer) && tree.box(outer)->scrollHeight == 100, "scroll height counts what spills out of a child");
    if (tree.box(title) && tree.box(gap))
        std::printf("    title %g gap %g\n", tree.box(title)->width, tree.box(gap)->width);
    check(tree.box(title) && tree.box(title)->width == 30 && tree.box(gap)->width == 340,
          "a column item in a row is as wide as its content; flex: 1 takes the rest");
}

// A column too short for items that can't shrink: every item freezes at its minimum. Yoga's shrink
// total then cancels to a float residue, not 0, which once sent the items to ~1e8 px.
void frozenShrink() {
    std::printf("frozen shrink\n");
    web::Document d;
    const web::NodeId root = d.elementById("root");
    const web::NodeId col = d.createElement("div");
    d.setAttribute(col, "class", "col");
    d.appendChild(root, col);
    const float heights[] = {255.33333f, 96, 316.88889f, 424, 96, 348.88889f, 96, 312};
    std::string sheet = "body { margin: 0 } div { display: flex; flex-direction: column } .col { height: 200px }";
    std::vector<web::NodeId> items;
    for (size_t i = 0; i < std::size(heights); ++i) {
        const web::NodeId e = d.createElement("div");
        d.setAttribute(e, "class", "i" + std::to_string(i));
        d.appendChild(col, e);
        items.push_back(e);
        sheet += " .i" + std::to_string(i) + " { height: " + std::to_string(heights[i]) +
                 "px; min-height: " + std::to_string(heights[i]) + "px }";
    }
    css::StyleEngine styles;
    styles.setViewport(400, 300);
    styles.setSheets({{sheet, ""}});
    styles.resolve(d);
    web::FontSystem fonts;
    web::LayoutInputs in{&d, &styles, &fonts, {}};
    web::LayoutTree tree = web::buildLayoutTree(in);
    web::createYogaLayout()->layout(tree, 400, 300);
    bool ok = true;
    for (size_t i = 0; i < items.size(); ++i) {
        const web::LayoutBox* bx = tree.box(items[i]);
        if (!bx || std::fabs(bx->height - heights[i]) > 0.01f) {
            ok = false;
            if (bx) std::printf("    item %zu: %g, wanted %g\n", i, bx->height, heights[i]);
        }
    }
    check(ok, "items frozen at their minimum keep it");
}

void animations() {
    std::printf("css transitions and animations\n");
    const css::Easing linear = css::parseEasing("linear"), ease = css::parseEasing("ease"),
                      steps = css::parseEasing("steps(4, end)");
    check(linear.apply(0.3f) == 0.3f && std::fabs(ease.apply(0.5f) - 0.8024f) < 0.002f && steps.apply(0.3f) == 0.25f,
          "easing curves");
    const css::LengthContext ctx{};
    check(css::interpolate(css::Property::Transform, "none", "translateY(10px)", 0.5f, ctx) == "translateY(5px)",
          "transform from none");
    check(css::interpolate(css::Property::Visibility, "hidden", "visible", 0.1f, ctx) == "visible",
          "visibility is visible in between");

    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "galleria_tests_animations";
    std::filesystem::create_directories(dir / "ui");
    std::ofstream(dir / "ui" / "page.html")
        << R"(<!doctype html><html><head><link href="/ui/page.css" rel="stylesheet"><script src="/ui/page.js"></script></head><body><div id="root"></div></body></html>)";
    std::ofstream(dir / "ui" / "page.css") << R"(
        .box { opacity: 0; transition: opacity 100ms linear }
        .box.on { opacity: 1 }
        @keyframes grow { from { width: 0px } to { width: 100px } }
        .bar { animation: grow 200ms linear forwards; height: 4px }
    )";
    std::ofstream(dir / "ui" / "page.js") << R"JS(
        const root = document.getElementById('root');
        const box = document.createElement('div'); box.className = 'box'; root.appendChild(box);
        const bar = document.createElement('div'); bar.className = 'bar'; root.appendChild(bar);
        box.addEventListener('transitionend', (e) => root.setAttribute('data-ended', e.propertyName));
        bar.addEventListener('animationend', (e) => root.setAttribute('data-anim', e.animationName));
        setTimeout(() => box.classList.add('on'), 16);
    )JS";
    web::FixtureBridge b(nlohmann::json::object());
    web::WebView view(b);
    check(view.load(dir.string(), "ui/page.html"), "the page loads");
    const web::Document& d = view.document();
    const web::NodeId root = d.elementById("root");
    const web::NodeId box = d.node(root).children[0], bar = d.node(root).children[1];
    view.update(16); // the class changes: the transition starts
    view.update(16);
    view.update(16);
    view.update(16); // 48 ms in
    const float mid = view.styles().style(box)->number(css::Property::Opacity, -1);
    check(mid > 0.4f && mid < 0.6f, "opacity is halfway through a 100 ms linear transition");
    for (int i = 0; i < 6; ++i) view.update(16);
    check(view.styles().style(box)->number(css::Property::Opacity, -1) == 1 &&
              d.attribute(root, "data-ended") == "opacity",
          "the transition ends at the new value and fires transitionend");
    for (int i = 0; i < 10; ++i) view.update(16);
    const web::LayoutBox* bb = view.layout().box(bar);
    check(bb && bb->width == 100 && d.attribute(root, "data-anim") == "grow",
          "a keyframes animation fills forwards and fires animationend");
}

void bridge() {
    std::printf("engine bridge\n");
    web::FixtureBridge b(nlohmann::json::parse(R"({
        "facets": {"core.x": {"v": 1}},
        "queries": {"q.flag/example.a": {"enabled": true}, "q.flag": {"enabled": false}},
        "commands": {"t.translate": "$translate", "t.echo": "$arg0"}
    })"));
    b.setLang(web::parseLang("##comment\na.b=Hello %1$s and %2$s\t## trailing\nplain=x\n"));
    std::vector<std::pair<std::string, nlohmann::json>> sent;
    b.attach([&](const std::string& e, const nlohmann::json& a) { sent.emplace_back(e, a); });

    b.trigger("facet:request", nlohmann::json::array({"core.x", "core.x", nlohmann::json::object()}));
    check(sent.size() == 1 && sent[0].first == "facet:updated:core.x" && sent[0].second[0]["v"] == 1,
          "a facet request is answered");
    b.trigger("facet:request", nlohmann::json::array({"core.x"}));
    check(sent.size() == 1, "a second request of a live facet sends nothing new");
    b.trigger("query:subscribe/q.flag", nlohmann::json::array({7, "example.a"}));
    b.trigger("query:subscribe/q.flag", nlohmann::json::array({8, "example.b"}));
    check(sent.size() == 3 && sent[1].first == "query:subscribed/7" && sent[1].second[0]["enabled"] == true &&
              sent[2].second[0]["enabled"] == false,
          "queries match by parameters, then by name");
    b.publishQuery(7, {{"enabled", false}});
    check(sent.back().first == "query:updated/7", "later query values are updates");
    const auto tr = b.command("t", "translate", nlohmann::json::array({"a.b", {"x", 2}}));
    check(tr && *tr == "Hello x and 2", "$translate formats positional arguments");
    check(b.command("t", "echo", nlohmann::json::array({"z"})) == nlohmann::json("z"), "$arg0 echoes");
    check(!b.command("t", "missing", nlohmann::json::array()), "unknown commands have no value");
}

// :hover follows the pointer from the moment it comes onto the page, and ends when it leaves.
void hover() {
    std::printf("hover\n");
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "galleria_tests_hover";
    std::filesystem::create_directories(dir);
    std::ofstream(dir / "page.html")
        << R"(<!doctype html><html><head><link href="/page.css" rel="stylesheet"><script src="/page.js"></script></head><body><div id="root"></div></body></html>)";
    std::ofstream(dir / "page.css") << R"(
        #box { position: absolute; left: 10px; top: 10px; width: 100px; height: 50px; background-color: rgb(1, 2, 3); }
        #box:hover { background-color: rgb(4, 5, 6); }
    )";
    std::ofstream(dir / "page.js") << R"JS(
        const box = document.createElement('div');
        box.id = 'box';
        document.getElementById('root').appendChild(box);
    )JS";

    web::FixtureBridge bridge(nlohmann::json::object());
    web::WebView view(bridge, {});
    check(view.load(dir.string(), "page.html"), "the page loads");
    view.update(16);
    const web::NodeId box = view.document().elementById("box");
    const auto background = [&] { return view.styles().style(box)->get(css::Property::BackgroundColor); };
    check(background() == "rgb(1, 2, 3)", "not hovered before the pointer arrives");

    view.pointer(50, 30, false);
    view.update(16);
    check(background() == "rgb(4, 5, 6)", "hovered when the pointer comes onto the page over it");

    view.pointerLeave();
    view.update(16);
    check(background() == "rgb(1, 2, 3)", "no longer hovered once the pointer has left the page");
}

// A page of our own: a script using the DOM, timers, events and the engine bus.
void syntheticPage() {
    std::printf("synthetic page\n");
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "galleria_tests_page";
    std::filesystem::create_directories(dir / "ui");
    std::ofstream(dir / "ui" / "page.html")
        << R"(<!doctype html><html><head><script defer="defer" src="/ui/page.js"></script></head><body><div id="root"></div></body></html>)";
    std::ofstream(dir / "ui" / "page.js") << R"JS(
      const root = document.getElementById('root');
      const title = document.createElement('h1');
      title.className = 'title';
      title.style.leftPX = 12;
      title.style.backgroundColor = 'red';
      title.appendChild(document.createTextNode('waiting'));
      root.appendChild(title);
      let clicks = 0;
      root.addEventListener('click', (e) => { clicks++; title.setAttribute('data-clicks', String(clicks)); e.stopPropagation(); });
      document.body.addEventListener('click', () => { title.setAttribute('data-body', 'yes'); });
      engine.on('facet:updated:example.locale', (v) => { title.firstChild.nodeValue = 'locale ' + v.locale; });
      engine.trigger('facet:request', 'example.locale', 'example.locale', {});
      setTimeout(() => { root.appendChild(document.createElement('footer')); }, 100);
      Promise.resolve().then(() => root.setAttribute('data-promise', 'ran'));
      const hit = __commands__.example.answer.callable(41);
      root.setAttribute('data-command', String(hit));
      root.setAttribute('data-query', String(document.querySelectorAll('h1.title').length));
    )JS";

    web::FixtureBridge b(nlohmann::json::parse(
        R"({"facets": {"example.locale": {"locale": "en-GB"}}, "commands": {"example.answer": 42}})"));
    web::WebView view(b);
    std::vector<std::string> errors;
    view.setLog([&](int level, const std::string& text) {
        if (level >= 3) errors.push_back(text);
    });
    const bool loaded = view.load(dir.string(), "ui/page.html");
    check(loaded, "the page loads");
    web::Document& d = view.document();
    const web::NodeId root = d.elementById("root");
    const web::NodeId title = d.node(root).children.empty() ? web::kNoNode : d.node(root).children[0];
    check(title && d.node(title).tag == "h1" && d.attribute(title, "class") == "title", "the script built the tree");
    check(d.style(title, "left") == "12px" && d.style(title, "background-color") == "red",
          "style properties, incl. leftPX");
    check(d.attribute(root, "data-promise") == "ran", "promise jobs ran");
    check(d.attribute(root, "data-command") == "42" && d.attribute(root, "data-query") == "1",
          "commands and querySelectorAll");

    view.update(16);
    check(d.textContent(title) == "locale en-GB", "the facet value arrived on the next update");
    check(d.node(root).children.size() == 1, "the timer hasn't fired yet");
    for (int i = 0; i < 6; ++i) view.update(16);
    check(d.node(root).children.size() == 2, "the 100 ms timer fired after enough frames");

    view.dispatchEvent(title, "mouse", "click", {{"bubbles", true}});
    check(d.attribute(title, "data-clicks") == "1" && !d.attribute(title, "data-body"), "events bubble and stop");
    check(b.requests().size() == 2 && b.requests()[0] == "facet example.locale" &&
              b.requests()[1] == "command example.answer",
          "the bridge saw the traffic in order");
    check(errors.empty(), "no script errors");
    for (const std::string& e : errors) std::printf("    %s\n", e.c_str());
}

} // namespace

int main() {
    porta::flags::boot("GALLERIA_");
    documentTree();
    tokens();
    selectors();
    stylesheets();
    cascade();
    layout();
    flexSizing();
    frozenShrink();
    animations();
    bridge();
    syntheticPage();
    hover();
    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
