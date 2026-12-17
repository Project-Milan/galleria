// The box tree and the seam for the engine that lays it out.
//
// Boxes come from the document and its computed styles: one per rendered element and ::before /
// ::after, plus anonymous boxes for text. A flex container's children are flex items (text runs
// become anonymous items); a block container stacks its block-level children, and a run of inline
// content (text, inline elements) becomes one paragraph laid out by the text layout.
#pragma once
#include "galleria/css/style.hpp"
#include "galleria/dom.hpp"
#include "galleria/text/font.hpp"
#include "galleria/text/text_layout.hpp"

#include <functional>
#include <memory>
#include <unordered_map>
#include <vector>

namespace galleria {

struct Edges {
    float top = 0, right = 0, bottom = 0, left = 0;
};

struct LayoutBox {
    enum class Kind : uint8_t { Element, Pseudo, Text };
    enum class Formatting : uint8_t { Flex, Block, Inline /* a paragraph: runs, no child boxes */, Replaced };

    Kind kind = Kind::Element;
    Formatting formatting = Formatting::Block;
    NodeId node = kNoNode; // the element (Pseudo: its owner; Text: the first text node)
    css::PseudoElement pseudo = css::PseudoElement::None;
    const css::ComputedStyle* style = nullptr; // Text: the containing element's
    LayoutBox* parent = nullptr;
    std::vector<LayoutBox*> children;

    // Inline content (Formatting::Inline).
    std::vector<TextRun> runs;
    std::vector<TextStyle> runStyles;
    TextStyle strut;
    TextAlign align = TextAlign::Left;
    float textAlpha = 1;        // a text field's placeholder shows dimmed
    std::vector<const css::ComputedStyle*> runCss; // per run: the style it paints with

    // Replaced content (an <img>).
    float intrinsicWidth = 0, intrinsicHeight = 0;
    std::string imageUrl;

    // Results, in CSS pixels. x / y are the border box relative to the parent box; the absolute
    // position is from the viewport's top-left.
    float x = 0, y = 0, width = 0, height = 0;
    float absX = 0, absY = 0;
    Edges border, padding, margin;
    TextLayout text;            // laid out at the content width
    float scrollWidth = 0, scrollHeight = 0;
};

class LayoutTree {
public:
    LayoutBox* root() const { return mRoot; }
    const LayoutBox* box(NodeId node) const {
        const auto it = mByNode.find(node);
        return it == mByNode.end() ? nullptr : it->second;
    }
    LayoutBox* create();
    void setRoot(LayoutBox* r) { mRoot = r; }
    void map(NodeId node, LayoutBox* box) { mByNode.emplace(node, box); }
    size_t size() const { return mBoxes.size(); }
    const std::vector<std::unique_ptr<LayoutBox>>& boxes() const { return mBoxes; }

private:
    std::vector<std::unique_ptr<LayoutBox>> mBoxes;
    std::unordered_map<NodeId, LayoutBox*> mByNode;
    LayoutBox* mRoot = nullptr;
};

struct LayoutInputs {
    const Document* doc = nullptr;
    const css::StyleEngine* styles = nullptr;
    const FontSystem* fonts = nullptr;
    std::function<std::pair<float, float>(const std::string& url)> imageSize; // natural size of an image
};

LayoutTree buildLayoutTree(const LayoutInputs& in);

class LayoutEngine {
public:
    virtual ~LayoutEngine() = default;
    // Lays the tree out in a viewport; fills every box's results.
    virtual void layout(LayoutTree& tree, float viewportWidth, float viewportHeight) = 0;
};

std::unique_ptr<LayoutEngine> createYogaLayout();

// The text style a computed style describes (fonts matched through `fonts`).
TextStyle textStyleFor(const css::ComputedStyle& s, const FontSystem& fonts);

} // namespace galleria
