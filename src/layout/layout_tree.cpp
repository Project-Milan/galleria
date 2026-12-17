#include "galleria/layout/layout.hpp"
#include "galleria/text/font.hpp"

namespace galleria {

LayoutBox* LayoutTree::create() {
    mBoxes.push_back(std::make_unique<LayoutBox>());
    return mBoxes.back().get();
}

namespace {

using css::Property;

bool isInlineLevel(const css::ComputedStyle& s) { return s.get(Property::Display) == "inline"; }

WhiteSpace whiteSpaceOf(const css::ComputedStyle& s) {
    const std::string& v = s.get(Property::WhiteSpace);
    if (v == "nowrap") return WhiteSpace::NoWrap;
    if (v == "pre") return WhiteSpace::Pre;
    if (v == "pre-wrap" || v == "break-spaces") return WhiteSpace::PreWrap;
    if (v == "pre-line") return WhiteSpace::PreLine;
    return WhiteSpace::Normal;
}

TextAlign alignOf(const css::ComputedStyle& s) {
    const std::string& v = s.get(Property::TextAlign);
    const bool rtl = s.get(Property::Direction) == "rtl";
    if (v == "center" || v == "-webkit-center") return TextAlign::Center;
    if (v == "right" || (v == "end" && !rtl) || (v == "start" && rtl)) return TextAlign::Right;
    if (v == "justify") return TextAlign::Justify;
    return TextAlign::Left;
}

// The text a ::before / ::after shows: its content string(s), quotes removed.
std::string contentText(const std::string& content) {
    std::string out;
    for (const std::string_view part : css::splitSpaces(content)) {
        if (part.size() >= 2 && (part.front() == '"' || part.front() == '\'')) {
            std::string_view inner = part.substr(1, part.size() - 2);
            for (size_t i = 0; i < inner.size(); ++i) {
                if (inner[i] == '\\' && i + 1 < inner.size()) ++i;
                out += inner[i];
            }
        }
    }
    return out;
}

bool allWhitespace(std::string_view s) {
    for (const char c : s)
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r' && c != '\f') return false;
    return true;
}

class Builder {
public:
    Builder(const LayoutInputs& in, LayoutTree& tree) : mInputs(in), mTree(tree), mDoc(*in.doc), mStyles(*in.styles) {}

    void run() {
        LayoutBox* root = element(mDoc.html(), nullptr);
        mTree.setRoot(root);
    }

private:
    const css::ComputedStyle* styleOf(NodeId n) const { return mStyles.style(n); }

    // Whether an element's whole subtree is inline-level content (text + inline elements).
    bool inlineSubtree(NodeId n) const {
        const css::ComputedStyle* s = styleOf(n);
        if (!s || s->displayNone()) return true; // contributes nothing
        if (!isInlineLevel(*s) || mDoc.node(n).tag == "img") return false;
        if (mStyles.pseudo(n, css::PseudoElement::Before) || mStyles.pseudo(n, css::PseudoElement::After)) return false;
        for (const NodeId c : mDoc.node(n).children)
            if (mDoc.node(c).type == NodeType::Element && !inlineSubtree(c)) return false;
        return true;
    }

    LayoutBox* element(NodeId n, LayoutBox* parent) {
        const css::ComputedStyle* s = styleOf(n);
        if (!s || s->displayNone()) return nullptr;
        LayoutBox* b = mTree.create();
        b->node = n;
        b->style = s;
        b->parent = parent;
        mTree.map(n, b);
        const std::string& display = s->get(Property::Display);
        if (mDoc.node(n).tag == "img") {
            b->formatting = LayoutBox::Formatting::Replaced;
            if (const auto src = mDoc.attribute(n, "src")) b->imageUrl = std::string(*src);
            if (const auto src = mDoc.attribute(n, "src"); src && mInputs.imageSize) {
                const auto [w, h] = mInputs.imageSize(std::string(*src));
                b->intrinsicWidth = w;
                b->intrinsicHeight = h;
            }
            return b;
        }
        const std::string& tag = mDoc.node(n).tag;
        if (tag == "input" || tag == "textarea") {
            // A text field: one line of its value (or its placeholder, dimmed), not wrapped.
            b->formatting = LayoutBox::Formatting::Inline;
            setParagraph(b, *s);
            std::string text = mDoc.value(n);
            if (const auto type = mDoc.attribute(n, "type"); type && *type == "password") {
                std::string dots;
                for (size_t i = 0, count = utf8Length(text); i < count; ++i) dots += "\xE2\x80\xA2"; // •
                text = dots;
            }
            if (text.empty())
                if (const auto ph = mDoc.attribute(n, "placeholder")) {
                    text = std::string(*ph);
                    b->textAlpha = 0.5f;
                }
            if (!text.empty()) {
                addRun(b, text, *s, n);
                b->runStyles.back().whiteSpace = WhiteSpace::Pre;
            }
            b->strut.whiteSpace = WhiteSpace::Pre;
            return b;
        }
        b->formatting =
            display == "flex" || display == "inline-flex" ? LayoutBox::Formatting::Flex : LayoutBox::Formatting::Block;
        children(b, n);
        return b;
    }

    LayoutBox* pseudo(NodeId owner, css::PseudoElement which, LayoutBox* parent) {
        const css::ComputedStyle* s = mStyles.pseudo(owner, which);
        if (!s || s->displayNone()) return nullptr;
        LayoutBox* b = mTree.create();
        b->kind = LayoutBox::Kind::Pseudo;
        b->node = owner;
        b->pseudo = which;
        b->style = s;
        b->parent = parent;
        const std::string& display = s->get(Property::Display);
        b->formatting = display == "flex" ? LayoutBox::Formatting::Flex : LayoutBox::Formatting::Block;
        const std::string text = contentText(s->get(Property::Content));
        if (!text.empty()) {
            b->formatting = LayoutBox::Formatting::Inline;
            setParagraph(b, *s);
            addRun(b, text, *s, owner);
        }
        return b;
    }

    void setParagraph(LayoutBox* b, const css::ComputedStyle& s) {
        b->strut = textStyleFor(s, *mInputs.fonts);
        b->align = alignOf(s);
    }

    void addRun(LayoutBox* b, std::string text, const css::ComputedStyle& s, NodeId node) {
        b->runStyles.push_back(textStyleFor(s, *mInputs.fonts));
        b->runCss.push_back(&s);
        b->runs.push_back(TextRun{std::move(text), static_cast<uint32_t>(b->runStyles.size() - 1), node});
    }

    // Inline content of an inline subtree, as runs styled by their elements.
    void collectRuns(LayoutBox* b, NodeId n) {
        for (const NodeId c : mDoc.node(n).children) {
            const Node& node = mDoc.node(c);
            if (node.type == NodeType::Text) addRun(b, node.text, *styleOf(n), c);
            else if (node.type == NodeType::Element) {
                const css::ComputedStyle* cs = styleOf(c);
                if (cs && !cs->displayNone()) collectRuns(b, c);
            }
        }
    }

    // An anonymous paragraph box for inline content inside `parent` (whose style it shares).
    LayoutBox* anonymousText(LayoutBox* parent) {
        LayoutBox* t = mTree.create();
        t->kind = LayoutBox::Kind::Text;
        t->formatting = LayoutBox::Formatting::Inline;
        t->style = parent->style;
        t->node = kNoNode;
        t->parent = parent;
        setParagraph(t, *parent->style);
        return t;
    }

    void children(LayoutBox* b, NodeId n) {
        const css::ComputedStyle& s = *b->style;
        const bool flex = b->formatting == LayoutBox::Formatting::Flex;
        const bool preserve = whiteSpaceOf(s) == WhiteSpace::Pre || whiteSpaceOf(s) == WhiteSpace::PreWrap;
        const std::vector<NodeId>& kids = mDoc.node(n).children;

        // A block whose content is all inline: the box itself is the paragraph.
        if (!flex && !mStyles.pseudo(n, css::PseudoElement::Before) && !mStyles.pseudo(n, css::PseudoElement::After)) {
            bool allInline = true, anyText = false;
            for (const NodeId c : kids) {
                const Node& k = mDoc.node(c);
                if (k.type == NodeType::Element && !inlineSubtree(c)) allInline = false;
                if (k.type == NodeType::Text && (preserve || !allWhitespace(k.text))) anyText = true;
                if (k.type == NodeType::Element) anyText = true;
            }
            if (allInline && anyText) {
                b->formatting = LayoutBox::Formatting::Inline;
                setParagraph(b, s);
                collectRuns(b, n);
                return;
            }
        }

        if (LayoutBox* before = pseudo(n, css::PseudoElement::Before, b)) b->children.push_back(before);
        LayoutBox* openText = nullptr; // the anonymous paragraph collecting a run of inline content
        for (const NodeId c : kids) {
            const Node& k = mDoc.node(c);
            if (k.type == NodeType::Text) {
                if (!preserve && allWhitespace(k.text)) continue; // inter-element whitespace
                if (flex) {
                    LayoutBox* t = anonymousText(b);
                    t->node = c;
                    addRun(t, k.text, s, c);
                    b->children.push_back(t);
                } else {
                    if (!openText) {
                        openText = anonymousText(b);
                        openText->node = c;
                        b->children.push_back(openText);
                    }
                    addRun(openText, k.text, s, c);
                }
                continue;
            }
            if (k.type != NodeType::Element) continue;
            const css::ComputedStyle* cs = styleOf(c);
            if (!cs || cs->displayNone()) continue;
            // Inline elements inside a block join the current paragraph; in a flex container
            // every child is a flex item.
            if (!flex && inlineSubtree(c)) {
                if (!openText) {
                    openText = anonymousText(b);
                    openText->node = c;
                    b->children.push_back(openText);
                }
                collectRuns(openText, c);
                mTree.map(c, openText);
                continue;
            }
            openText = nullptr;
            if (LayoutBox* child = element(c, b)) b->children.push_back(child);
        }
        if (LayoutBox* after = pseudo(n, css::PseudoElement::After, b)) b->children.push_back(after);
    }

    const LayoutInputs& mInputs;
    LayoutTree& mTree;
    const Document& mDoc;
    const css::StyleEngine& mStyles;
};

} // namespace

TextStyle textStyleFor(const css::ComputedStyle& s, const FontSystem& fonts) {
    TextStyle t;
    t.size = s.fontSize();
    t.faces = fonts.match(s.get(Property::FontFamily), parseFontWeight(s.get(Property::FontWeight)),
                          s.get(Property::FontStyle) == "italic" || s.get(Property::FontStyle) == "oblique");
    const std::string& ls = s.get(Property::LetterSpacing);
    if (ls != "normal")
        if (const auto l = s.length(Property::LetterSpacing)) t.letterSpacing = l->px;
    const std::string& lh = s.get(Property::LineHeight);
    if (lh != "normal") {
        if (const std::optional<float> n = css::parseNumber(lh)) t.lineHeight = *n * t.size;
        else if (const auto l = s.length(Property::LineHeight)) t.lineHeight = l->resolve(t.size);
    }
    t.whiteSpace = whiteSpaceOf(s);
    const std::string& ow = s.get(Property::OverflowWrap);
    t.breakWords = ow == "anywhere" || ow == "break-word" || s.get(Property::WordBreak) == "break-all";
    t.upperCase = s.get(Property::TextTransform) == "uppercase";
    return t;
}

LayoutTree buildLayoutTree(const LayoutInputs& in) {
    LayoutTree tree;
    if (in.doc && in.styles && in.fonts) Builder(in, tree).run();
    return tree;
}

} // namespace galleria
