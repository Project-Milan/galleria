// LayoutEngine on Yoga. Flex containers map directly; a block container is a column whose children
// neither grow nor shrink and stretch across it; paragraphs and images are measured leaves.
#include "galleria/layout/layout.hpp"

#include <yoga/Yoga.h>
#include <yoga/node/Node.h>

#include "galleria/log.hpp"
#include "porta/flag.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <unordered_map>

namespace galleria {

namespace {

using css::Property;

const porta::Flag kLayoutTrace{"GALLERIA_LAYOUT_TRACE",
                               "web UI: print Yoga's styles and results under this element's node id"};

std::string value(YGValue v) {
    switch (v.unit) {
    case YGUnitUndefined: return "undef";
    case YGUnitAuto: return "auto";
    case YGUnitPercent: return std::to_string(v.value) + "%";
    case YGUnitPoint: return std::to_string(v.value);
    default: return "?";
    }
}

void trace(YGNodeRef n, const LayoutBox& b, int depth) {
    if (depth > 6) return;
    PORTA_INFO(
        kLog,
        "{:{}}node {} kind {} fmt {}: pos {} grow {} shrink {} basis {} w {} h {} minH {} aspect {} mT {} mB {} -> {}x{} at {},{} (flex basis {})",
        "", depth * 2, b.node, int(b.kind), int(b.formatting), int(YGNodeStyleGetPositionType(n)),
        YGNodeStyleGetFlexGrow(n), YGNodeStyleGetFlexShrink(n), value(YGNodeStyleGetFlexBasis(n)),
        value(YGNodeStyleGetWidth(n)), value(YGNodeStyleGetHeight(n)), value(YGNodeStyleGetMinHeight(n)),
        YGNodeStyleGetAspectRatio(n), value(YGNodeStyleGetMargin(n, YGEdgeTop)),
        value(YGNodeStyleGetMargin(n, YGEdgeBottom)), YGNodeLayoutGetWidth(n), YGNodeLayoutGetHeight(n),
        YGNodeLayoutGetLeft(n), YGNodeLayoutGetTop(n),
        facebook::yoga::resolveRef(n)->getLayout().computedFlexBasis.unwrap());
    PORTA_INFO(kLog, "{:{}}  dir {} box-sizing {} padding-top {} ({}) -> {}, align-items {} self {}", "", depth * 2,
               int(YGNodeStyleGetFlexDirection(n)), int(YGNodeStyleGetBoxSizing(n)),
               value(YGNodeStyleGetPadding(n, YGEdgeTop)), int(YGNodeStyleGetPadding(n, YGEdgeTop).unit),
               YGNodeLayoutGetPadding(n, YGEdgeTop), int(YGNodeStyleGetAlignItems(n)), int(YGNodeStyleGetAlignSelf(n)));
    for (size_t i = 0; i < b.children.size(); ++i) trace(YGNodeGetChild(n, i), *b.children[i], depth + 1);
}

struct Context {
    LayoutBox* box;
};

float contentWidthLimit(float width, YGMeasureMode mode) {
    return mode == YGMeasureModeUndefined || std::isnan(width) ? kUnbounded : width;
}

// aspect-ratio: "a / b", "a/b" (one token through calc) or a number; 0 = auto.
float aspectRatio(const css::ComputedStyle& s) {
    const std::string& ar = s.get(Property::AspectRatio);
    if (ar == "auto" || ar.empty()) return 0;
    std::string text = ar;
    if (text.starts_with("auto ")) text = text.substr(5);
    const size_t slash = text.find('/');
    const auto num = [](std::string_view v) { return css::parseNumber(v).value_or(0.0f); };
    if (slash == std::string::npos) return num(text);
    const float a = num(std::string_view(text).substr(0, slash)), c = num(std::string_view(text).substr(slash + 1));
    return c > 0 ? a / c : 0;
}

YGSize measure(YGNodeConstRef node, float width, YGMeasureMode widthMode, float height, YGMeasureMode heightMode) {
    auto* ctx = static_cast<Context*>(YGNodeGetContext(node));
    LayoutBox* b = ctx->box;
    if (b->formatting == LayoutBox::Formatting::Replaced) {
        // The natural size, or the aspect-ratio property, ties width and height together.
        const float styleRatio = aspectRatio(*b->style);
        const float ratio = styleRatio > 0           ? styleRatio
                            : b->intrinsicHeight > 0 ? b->intrinsicWidth / b->intrinsicHeight
                                                     : 0;
        float w = b->intrinsicWidth, h = b->intrinsicHeight;
        if (widthMode == YGMeasureModeExactly) {
            w = width;
            if (heightMode != YGMeasureModeExactly && ratio > 0) h = width / ratio;
        } else if (heightMode == YGMeasureModeExactly) {
            h = height;
            if (ratio > 0) w = height * ratio;
        }
        if (heightMode == YGMeasureModeExactly) h = height;
        if (widthMode == YGMeasureModeAtMost && w > width) {
            w = width;
            if (heightMode != YGMeasureModeExactly && ratio > 0) h = width / ratio;
        }
        // No clamping to the height offered: an image overflows a container too short for it.
        return YGSize{w, h};
    }
    const TextLayout t = layoutText(b->runs, b->runStyles, b->strut, contentWidthLimit(width, widthMode), b->align);
    float w = std::ceil(t.width * 64.0f) / 64.0f;
    if (widthMode == YGMeasureModeExactly) w = width;
    else if (widthMode == YGMeasureModeAtMost) {
        // Fit-content: text that had to wrap takes all the width offered, not just its widest line.
        if (t.lines.size() > 1 && w < width &&
            layoutText(b->runs, b->runStyles, b->strut, kUnbounded, b->align).width > width)
            w = width;
        w = std::min(w, width);
    }
    // Text is as tall as its lines: CSS doesn't fit a height to the space offered (it overflows).
    const float h = heightMode == YGMeasureModeExactly ? height : t.height;
    return YGSize{w, h};
}

YGFlexDirection direction(const std::string& v) {
    if (v == "column") return YGFlexDirectionColumn;
    if (v == "column-reverse") return YGFlexDirectionColumnReverse;
    if (v == "row-reverse") return YGFlexDirectionRowReverse;
    return YGFlexDirectionRow;
}

YGJustify justify(const std::string& v) {
    if (v == "center") return YGJustifyCenter;
    if (v == "flex-end" || v == "end" || v == "right") return YGJustifyFlexEnd;
    if (v == "space-between") return YGJustifySpaceBetween;
    if (v == "space-around") return YGJustifySpaceAround;
    if (v == "space-evenly") return YGJustifySpaceEvenly;
    return YGJustifyFlexStart;
}

YGAlign align(const std::string& v, YGAlign normal) {
    if (v == "center") return YGAlignCenter;
    if (v == "flex-start" || v == "start" || v == "self-start") return YGAlignFlexStart;
    if (v == "flex-end" || v == "end" || v == "self-end") return YGAlignFlexEnd;
    if (v == "stretch") return YGAlignStretch;
    if (v == "baseline") return YGAlignBaseline;
    if (v == "space-between") return YGAlignSpaceBetween;
    if (v == "space-around") return YGAlignSpaceAround;
    if (v == "space-evenly") return YGAlignSpaceEvenly;
    return normal; // normal / auto
}

// A length onto one of Yoga's setters: points, percent, or auto (when the property allows it).
template <class Points, class Percent, class Auto>
void setLength(const std::optional<css::Length>& l, Points points, Percent percent, Auto autoFn) {
    if (!l) return;
    if (l->isAuto()) {
        autoFn();
        return;
    }
    if (!l->isValue()) return; // none / normal: Yoga's default (no constraint)
    if (l->hasPercent && l->px == 0) percent(l->percent);
    else points(l->px); // a calc() mixing px and % keeps only its px part
}

void applyEdges(YGNodeRef n, const css::ComputedStyle& s, Property top, Property right, Property bottom, Property left,
                int kind) {
    const std::pair<Property, YGEdge> edges[4] = {
        {top, YGEdgeTop}, {right, YGEdgeRight}, {bottom, YGEdgeBottom}, {left, YGEdgeLeft}};
    for (const auto& [p, e] : edges) {
        const std::optional<css::Length> l = s.length(p);
        const YGEdge edge = e;
        switch (kind) {
        case 0: // margin
            setLength(
                l, [&](float v) { YGNodeStyleSetMargin(n, edge, v); },
                [&](float v) { YGNodeStyleSetMarginPercent(n, edge, v); }, [&] { YGNodeStyleSetMarginAuto(n, edge); });
            break;
        case 1: // padding
            setLength(
                l, [&](float v) { YGNodeStyleSetPadding(n, edge, v); },
                [&](float v) { YGNodeStyleSetPaddingPercent(n, edge, v); }, [] {});
            break;
        case 2: // border
            if (l && l->isValue()) YGNodeStyleSetBorder(n, edge, l->px);
            break;
        case 3: // inset
            setLength(
                l, [&](float v) { YGNodeStyleSetPosition(n, edge, v); },
                [&](float v) { YGNodeStyleSetPositionPercent(n, edge, v); }, [] {});
            break;
        }
    }
}

bool isRow(const LayoutBox& b) {
    if (b.formatting != LayoutBox::Formatting::Flex) return false;
    const std::string& d = b.style->get(Property::FlexDirection);
    return d == "row" || d == "row-reverse";
}

bool sizeSet(const css::ComputedStyle& s, Property p) {
    const std::optional<css::Length> l = s.length(p);
    return l && l->isValue();
}

// Whether a box's width / height is definite before its content is measured (CSS Flexbox §9.8):
// set explicitly, or stretched by a block or a stretching container. `afterLines`: also once its
// flex line's cross size is known (§9.8), which lets items grow into a stretched box but doesn't
// make percentages of it resolvable while the line is still being sized from content.
bool definite(const LayoutBox& b, bool horizontal, bool afterLines = false) {
    if (b.kind == LayoutBox::Kind::Text || !b.parent) return !b.parent; // the root has the viewport
    const css::ComputedStyle& s = *b.style;
    if (sizeSet(s, horizontal ? Property::Width : Property::Height)) return true;
    const std::string& pos = s.get(Property::Position);
    if (pos == "absolute" || pos == "fixed") {
        return horizontal ? sizeSet(s, Property::Left) && sizeSet(s, Property::Right)
                          : sizeSet(s, Property::Top) && sizeSet(s, Property::Bottom);
    }
    const LayoutBox& p = *b.parent;
    if (p.formatting == LayoutBox::Formatting::Block)
        return horizontal && definite(p, true, afterLines); // blocks fill their width
    // A flex item: its cross size is definite when stretched in a definite container; its main
    // size when it grows in a definite container.
    const bool parentRow = isRow(p);
    const bool mainAxis = horizontal == parentRow;
    if (mainAxis) return s.number(Property::FlexGrow, 0) > 0 && definite(p, horizontal, afterLines);
    const std::string& self = s.get(Property::AlignSelf);
    const std::string& items = p.style->get(Property::AlignItems);
    const bool stretch =
        self == "stretch" || ((self == "auto" || self == "normal") && (items == "stretch" || items == "normal"));
    if (!stretch) return false;
    if (definite(p, horizontal, afterLines)) return true;
    if (!afterLines) return false;
    // Stretched to its line's cross size: a panel stretched to its row's height lets its own column
    // grow into it. Not in a scroll container, where growing into the scrolled extent runs away.
    const std::string& overflow = p.style->get(horizontal ? Property::OverflowX : Property::OverflowY);
    return overflow == "visible" || overflow == "hidden" || overflow == "clip";
}

// A percentage width against a containing block sized by its content is cyclic (CSS Sizing §5.2.1):
// while the container is sized the box counts as `auto`, then the percentage resolves against the
// container's final width (a label's 100% in a fit-content button; a 100% box with padding,
// which then overflows its container). Yoga would instead take the percentage of the space
// on offer, pushing the container out to its maximum. The width when it is, else nullopt.
std::optional<css::Length> cyclicPercentWidth(const LayoutBox& b) {
    if (b.kind != LayoutBox::Kind::Element || !b.parent || b.parent->kind != LayoutBox::Kind::Element)
        return std::nullopt;
    const css::ComputedStyle& s = *b.style;
    const std::string& position = s.get(Property::Position);
    if (position == "absolute" || position == "fixed") return std::nullopt; // their containing block isn't the parent
    const std::optional<css::Length> width = s.length(Property::Width);
    if (!width || !width->isValue() || !width->hasPercent || definite(*b.parent, true)) return std::nullopt;
    return width;
}

void applyStyle(YGNodeRef n, const LayoutBox& b, bool inBlockFlow) {
    const css::ComputedStyle& s = *b.style;
    // A flex item's automatic minimum size (min-height: auto): it doesn't shrink below its content.
    // Yoga has no such minimum; for the items whose content size is their measure — text and images
    // in a column — not shrinking is the same thing.
    const bool inColumn = b.parent && b.parent->formatting == LayoutBox::Formatting::Flex && !isRow(*b.parent);
    if (b.kind == LayoutBox::Kind::Text) {
        // Anonymous paragraphs carry no box properties of their own.
        YGNodeStyleSetFlexShrink(n, inBlockFlow || inColumn ? 0.0f : 1.0f);
        return;
    }
    const std::string& position = s.get(Property::Position);
    YGNodeStyleSetPositionType(n, position == "absolute" || position == "fixed"    ? YGPositionTypeAbsolute
                                  : position == "relative" || position == "sticky" ? YGPositionTypeRelative
                                                                                   : YGPositionTypeStatic);
    if (position != "static") applyEdges(n, s, Property::Top, Property::Right, Property::Bottom, Property::Left, 3);

    // A cyclic percentage width counts as auto while the container is sized (read() resolves it).
    if (cyclicPercentWidth(b)) YGNodeStyleSetWidthAuto(n);
    else
        setLength(
            s.length(Property::Width), [&](float v) { YGNodeStyleSetWidth(n, v); },
            [&](float v) { YGNodeStyleSetWidthPercent(n, v); }, [&] { YGNodeStyleSetWidthAuto(n); });
    setLength(
        s.length(Property::Height), [&](float v) { YGNodeStyleSetHeight(n, v); },
        [&](float v) { YGNodeStyleSetHeightPercent(n, v); }, [&] { YGNodeStyleSetHeightAuto(n); });
    setLength(
        s.length(Property::MinWidth), [&](float v) { YGNodeStyleSetMinWidth(n, v); },
        [&](float v) { YGNodeStyleSetMinWidthPercent(n, v); }, [] {});
    setLength(
        s.length(Property::MinHeight), [&](float v) { YGNodeStyleSetMinHeight(n, v); },
        [&](float v) { YGNodeStyleSetMinHeightPercent(n, v); }, [] {});
    setLength(
        s.length(Property::MaxWidth), [&](float v) { YGNodeStyleSetMaxWidth(n, v); },
        [&](float v) { YGNodeStyleSetMaxWidthPercent(n, v); }, [] {});
    setLength(
        s.length(Property::MaxHeight), [&](float v) { YGNodeStyleSetMaxHeight(n, v); },
        [&](float v) { YGNodeStyleSetMaxHeightPercent(n, v); }, [] {});
    YGNodeStyleSetBoxSizing(n,
                            s.get(Property::BoxSizing) == "border-box" ? YGBoxSizingBorderBox : YGBoxSizingContentBox);

    applyEdges(n, s, Property::MarginTop, Property::MarginRight, Property::MarginBottom, Property::MarginLeft, 0);
    applyEdges(n, s, Property::PaddingTop, Property::PaddingRight, Property::PaddingBottom, Property::PaddingLeft, 1);
    applyEdges(n, s, Property::BorderTopWidth, Property::BorderRightWidth, Property::BorderBottomWidth,
               Property::BorderLeftWidth, 2);

    // Images apply their aspect ratio in the measure function: Yoga's aspect ratio on a measured
    // leaf inside a content-sized flex line inflates the line without bound.
    if (const float ar = aspectRatio(s); ar > 0 && b.formatting != LayoutBox::Formatting::Replaced)
        YGNodeStyleSetAspectRatio(n, ar);

    const std::string& ox = s.get(Property::OverflowX);
    const std::string& oy = s.get(Property::OverflowY);
    const auto overflow = [](const std::string& v) {
        return v == "hidden" || v == "clip"   ? YGOverflowHidden
               : v == "scroll" || v == "auto" ? YGOverflowScroll
                                              : YGOverflowVisible;
    };
    YGNodeStyleSetOverflow(n, std::max(overflow(ox), overflow(oy)));

    if (inBlockFlow) {
        // A block's children: their flex properties don't apply.
        YGNodeStyleSetFlexGrow(n, 0);
        YGNodeStyleSetFlexShrink(n, 0);
        YGNodeStyleSetFlexBasisAuto(n);
    } else {
        // Growing needs free space: in a container whose main size comes from its content there is
        // none (inside a scroll container Yoga would otherwise grow into an unbounded size).
        const bool parentDefinite = !b.parent || definite(*b.parent, isRow(*b.parent));
        const bool canGrow = !b.parent || definite(*b.parent, isRow(*b.parent), true);
        YGNodeStyleSetFlexGrow(n, canGrow ? s.number(Property::FlexGrow, 0) : 0.0f);
        const bool autoMinimum =
            inColumn && b.formatting == LayoutBox::Formatting::Replaced && s.get(Property::MinHeight) == "auto";
        YGNodeStyleSetFlexShrink(n, autoMinimum ? 0.0f : s.number(Property::FlexShrink, 1));
        const std::string& basis = s.get(Property::FlexBasis);
        const std::optional<css::Length> basisLength = s.length(Property::FlexBasis);
        // A percentage basis in a content-sized container behaves as `content` (flex: 1 is 0%).
        const bool indefinitePercent = basisLength && basisLength->hasPercent && !parentDefinite;
        if (basis == "content" || indefinitePercent) YGNodeStyleSetFlexBasisAuto(n);
        else
            setLength(
                s.length(Property::FlexBasis), [&](float v) { YGNodeStyleSetFlexBasis(n, v); },
                [&](float v) { YGNodeStyleSetFlexBasisPercent(n, v); }, [&] { YGNodeStyleSetFlexBasisAuto(n); });
        YGNodeStyleSetAlignSelf(n, align(s.get(Property::AlignSelf), YGAlignAuto));
    }

    // As a container.
    if (b.formatting == LayoutBox::Formatting::Flex) {
        YGNodeStyleSetFlexDirection(n, direction(s.get(Property::FlexDirection)));
        const std::string& wrap = s.get(Property::FlexWrap);
        YGNodeStyleSetFlexWrap(n, wrap == "wrap"           ? YGWrapWrap
                                  : wrap == "wrap-reverse" ? YGWrapWrapReverse
                                                           : YGWrapNoWrap);
        YGNodeStyleSetJustifyContent(n, justify(s.get(Property::JustifyContent)));
        YGNodeStyleSetAlignItems(n, align(s.get(Property::AlignItems), YGAlignStretch));
        YGNodeStyleSetAlignContent(n, align(s.get(Property::AlignContent), YGAlignStretch));
        const auto gap = [&](Property p, YGGutter g) {
            if (s.get(p) == "normal") return;
            setLength(
                s.length(p), [&](float v) { YGNodeStyleSetGap(n, g, v); },
                [&](float v) { YGNodeStyleSetGapPercent(n, g, v); }, [] {});
        };
        gap(Property::RowGap, YGGutterRow);
        gap(Property::ColumnGap, YGGutterColumn);
    } else {
        YGNodeStyleSetFlexDirection(n, YGFlexDirectionColumn);
        YGNodeStyleSetAlignItems(n, YGAlignStretch);
        YGNodeStyleSetJustifyContent(n, YGJustifyFlexStart);
    }
}

class YogaLayout final : public LayoutEngine {
public:
    YogaLayout() {
        mConfig = YGConfigNew();
        YGConfigSetUseWebDefaults(mConfig, true);
        YGConfigSetPointScaleFactor(mConfig, 0); // fractional layout, like a browser; paint snaps
        // Recompute flex bases in every layout pass rather than reusing the first (as browsers do).
        YGConfigSetExperimentalFeatureEnabled(mConfig, YGExperimentalFeatureWebFlexBasis, true);
    }
    ~YogaLayout() override { YGConfigFree(mConfig); }

    void layout(LayoutTree& tree, float viewportWidth, float viewportHeight) override {
        if (!tree.root()) return;
        // A flex item in a column doesn't shrink below its content (min-height: auto); Yoga has no
        // such minimum, so lay out, raise the minimum of each item whose content ended up taller,
        // and lay out again until nothing moves.
        YGNodeRef root = nullptr;
        mMinHeights.clear();
        for (int pass = 0; pass < 6; ++pass) {
            if (root) YGNodeFreeRecursive(root);
            mContexts.clear();
            mContexts.reserve(tree.size());
            root = build(tree.root(), false);
            YGNodeCalculateLayout(root, viewportWidth, viewportHeight, YGDirectionLTR);
            read(tree.root(), root, 0, 0);
            if (!raiseMinimums(tree.root())) break;
        }
        traceLayout(tree, root);
        if (const LayoutBox* away = ranAway(*tree.root(), viewportHeight * 8))
            PORTA_WARN(kLog, "web layout ran away: node {} is {}px tall", away->node, away->height);
        YGNodeFreeRecursive(root);
    }

private:
    // GALLERIA_LAYOUT_TRACE: Yoga's inputs and results under one element.
    void traceLayout(const LayoutTree& tree, YGNodeRef root) const {
        const NodeId want = kLayoutTrace.as<unsigned>(0);
        if (!want) return;
        std::function<void(YGNodeRef, const LayoutBox&)> find = [&](YGNodeRef n, const LayoutBox& b) {
            if (b.node == want && b.kind == LayoutBox::Kind::Element) {
                trace(n, b, 0);
                return;
            }
            for (size_t i = 0; i < b.children.size(); ++i) find(YGNodeGetChild(n, i), *b.children[i]);
        };
        find(root, *tree.root());
    }

    // The deepest box taller than `limit`, or null: a layout gone wrong (boxes millions of px tall).
    static const LayoutBox* ranAway(const LayoutBox& b, float limit) {
        for (const LayoutBox* c : b.children)
            if (const LayoutBox* r = ranAway(*c, limit)) return r;
        return b.height > limit ? &b : nullptr;
    }

    // The items whose content outgrew them in the last pass get it as their minimum height.
    bool raiseMinimums(LayoutBox* b) {
        bool changed = false;
        for (LayoutBox* c : b->children) changed = raiseMinimums(c) || changed;
        if (b->kind != LayoutBox::Kind::Element || !b->parent || b->parent->formatting != LayoutBox::Formatting::Flex ||
            isRow(*b->parent))
            return changed;
        const css::ComputedStyle& s = *b->style;
        const std::string& pos = s.get(Property::Position);
        if (s.get(Property::MinHeight) != "auto" || s.get(Property::OverflowY) != "visible" || pos == "absolute" ||
            pos == "fixed")
            return changed;
        if (sizeSet(s, Property::Height)) return changed; // a set height is its own minimum
        // The content's extent: in-flow children's margin boxes, or the text, plus padding and border.
        float content = 0;
        if (b->formatting == LayoutBox::Formatting::Inline) content = b->text.height;
        for (const LayoutBox* c : b->children) {
            if (c->kind != LayoutBox::Kind::Text) {
                const std::string& cp = c->style->get(Property::Position);
                if (cp == "absolute" || cp == "fixed") continue;
            }
            content = std::max(content, c->y - b->border.top - b->padding.top + c->height + c->margin.bottom);
        }
        const float needed =
            std::min(content + b->padding.top + b->padding.bottom + b->border.top + b->border.bottom, 100000.0f);
        if (needed <= b->height + 0.5f) return changed;
        float& minimum = mMinHeights[b];
        if (needed <= minimum + 0.5f) return changed;
        minimum = needed;
        return true;
    }

    YGNodeRef build(LayoutBox* b, bool inBlockFlow) {
        YGNodeRef n = YGNodeNewWithConfig(mConfig);
        mContexts.push_back(Context{b});
        YGNodeSetContext(n, &mContexts.back());
        applyStyle(n, *b, inBlockFlow);
        if (const auto it = mMinHeights.find(b); it != mMinHeights.end()) YGNodeStyleSetMinHeight(n, it->second);
        if (b->formatting == LayoutBox::Formatting::Inline || b->formatting == LayoutBox::Formatting::Replaced) {
            YGNodeSetMeasureFunc(n, &measure);
            return n;
        }
        const bool block = b->formatting == LayoutBox::Formatting::Block;
        size_t i = 0;
        float previousBottom = 0; // the in-flow sibling before's bottom margin (block flow)
        for (LayoutBox* c : b->children) {
            YGNodeRef child = build(c, block);
            if (block && c->kind != LayoutBox::Kind::Text) collapseMargin(child, *c, previousBottom);
            else if (block) previousBottom = 0;
            YGNodeInsertChild(n, child, i++);
        }
        return n;
    }

    // Block flow: a box's top margin and the previous sibling's bottom margin collapse into the
    // larger (both positive) or their sum (mixed signs), so the top margin gives up the overlap.
    static void collapseMargin(YGNodeRef child, const LayoutBox& c, float& previousBottom) {
        const std::string& pos = c.style->get(Property::Position);
        if (pos == "absolute" || pos == "fixed") return;
        const std::optional<css::Length> top = c.style->length(Property::MarginTop);
        const std::optional<css::Length> bottom = c.style->length(Property::MarginBottom);
        const bool pxTop = top && top->isValue() && !top->hasPercent;
        const float mt = pxTop ? top->px : 0;
        if (pxTop && previousBottom != 0) {
            float collapsed;
            if (mt >= 0 && previousBottom >= 0) collapsed = std::max(mt, previousBottom);
            else if (mt < 0 && previousBottom < 0) collapsed = std::min(mt, previousBottom);
            else collapsed = mt + previousBottom;
            YGNodeStyleSetMargin(child, YGEdgeTop, collapsed - previousBottom);
        }
        previousBottom = bottom && bottom->isValue() && !bottom->hasPercent ? bottom->px : 0;
    }

    void read(LayoutBox* b, YGNodeRef n, float parentX, float parentY) {
        b->x = YGNodeLayoutGetLeft(n);
        b->y = YGNodeLayoutGetTop(n);
        b->width = YGNodeLayoutGetWidth(n);
        b->height = YGNodeLayoutGetHeight(n);
        b->absX = parentX + b->x;
        b->absY = parentY + b->y;
        b->border = Edges{YGNodeLayoutGetBorder(n, YGEdgeTop), YGNodeLayoutGetBorder(n, YGEdgeRight),
                          YGNodeLayoutGetBorder(n, YGEdgeBottom), YGNodeLayoutGetBorder(n, YGEdgeLeft)};
        b->padding = Edges{YGNodeLayoutGetPadding(n, YGEdgeTop), YGNodeLayoutGetPadding(n, YGEdgeRight),
                           YGNodeLayoutGetPadding(n, YGEdgeBottom), YGNodeLayoutGetPadding(n, YGEdgeLeft)};
        b->margin = Edges{YGNodeLayoutGetMargin(n, YGEdgeTop), YGNodeLayoutGetMargin(n, YGEdgeRight),
                          YGNodeLayoutGetMargin(n, YGEdgeBottom), YGNodeLayoutGetMargin(n, YGEdgeLeft)};
        if (const std::optional<css::Length> pct = cyclicPercentWidth(*b)) {
            // Sized as auto; now the percentage of the container's final content width.
            const LayoutBox& p = *b->parent;
            const float containing = p.width - p.padding.left - p.padding.right - p.border.left - p.border.right;
            float w = pct->resolve(std::max(0.0f, containing));
            if (b->style->get(Property::BoxSizing) != "border-box")
                w += b->padding.left + b->padding.right + b->border.left + b->border.right;
            b->width = std::max(w, b->padding.left + b->padding.right + b->border.left + b->border.right);
        }
        if (b->formatting == LayoutBox::Formatting::Inline) {
            const float content = b->width - b->padding.left - b->padding.right - b->border.left - b->border.right;
            b->text = layoutText(b->runs, b->runStyles, b->strut, std::max(0.0f, content) + 0.01f, b->align);
            // Alignment against the box's own content width, not the measured one.
            for (TextLine& l : b->text.lines) {
                if (b->align == TextAlign::Center) l.offsetX = (content - l.width) / 2;
                else if (b->align == TextAlign::Right) l.offsetX = content - l.width;
            }
        }
        float maxRight = b->width, maxBottom = b->height;
        for (size_t i = 0; i < b->children.size(); ++i) {
            YGNodeRef c = YGNodeGetChild(n, i);
            read(b->children[i], c, b->absX, b->absY);
            // Scrollable overflow: a child's box, and what spills out of it unless it clips.
            const LayoutBox* ch = b->children[i];
            const bool clipsX = ch->style && ch->style->get(Property::OverflowX) != "visible";
            const bool clipsY = ch->style && ch->style->get(Property::OverflowY) != "visible";
            maxRight = std::max(maxRight, ch->x + (clipsX ? ch->width : std::max(ch->width, ch->scrollWidth)));
            maxBottom = std::max(maxBottom, ch->y + (clipsY ? ch->height : std::max(ch->height, ch->scrollHeight)));
        }
        if (b->formatting == LayoutBox::Formatting::Inline) maxBottom = std::max(maxBottom, b->text.height);
        b->scrollWidth = maxRight;
        b->scrollHeight = maxBottom;
    }

    YGConfigRef mConfig;
    std::vector<Context> mContexts;
    std::unordered_map<const LayoutBox*, float> mMinHeights; // content-based minimums found so far
};

} // namespace

std::unique_ptr<LayoutEngine> createYogaLayout() { return std::make_unique<YogaLayout>(); }

} // namespace galleria
