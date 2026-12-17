// The CSS properties the runtime knows: each longhand with its initial value and whether it
// inherits, and the shorthands that expand into them.
#pragma once
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace galleria::css {

// X(enum, "css-name", inherited, "initial value")
#define GALLERIA_CSS_PROPERTIES(X)                                                                     \
    X(Display, "display", false, "inline")                                                             \
    X(Position, "position", false, "static")                                                           \
    X(Top, "top", false, "auto")                                                                       \
    X(Right, "right", false, "auto")                                                                   \
    X(Bottom, "bottom", false, "auto")                                                                 \
    X(Left, "left", false, "auto")                                                                     \
    X(ZIndex, "z-index", false, "auto")                                                                \
    X(Width, "width", false, "auto")                                                                   \
    X(Height, "height", false, "auto")                                                                 \
    X(MinWidth, "min-width", false, "auto")                                                            \
    X(MinHeight, "min-height", false, "auto")                                                          \
    X(MaxWidth, "max-width", false, "none")                                                            \
    X(MaxHeight, "max-height", false, "none")                                                          \
    /* border-box, not the CSS content-box: the pages this runtime serves never set it, and their   */ \
    /* 100%-wide padded boxes fit their containers only so. */                                         \
    X(BoxSizing, "box-sizing", false, "border-box")                                                    \
    X(AspectRatio, "aspect-ratio", false, "auto")                                                      \
    X(MarginTop, "margin-top", false, "0")                                                             \
    X(MarginRight, "margin-right", false, "0")                                                         \
    X(MarginBottom, "margin-bottom", false, "0")                                                       \
    X(MarginLeft, "margin-left", false, "0")                                                           \
    X(PaddingTop, "padding-top", false, "0")                                                           \
    X(PaddingRight, "padding-right", false, "0")                                                       \
    X(PaddingBottom, "padding-bottom", false, "0")                                                     \
    X(PaddingLeft, "padding-left", false, "0")                                                         \
    X(BorderTopWidth, "border-top-width", false, "medium")                                             \
    X(BorderRightWidth, "border-right-width", false, "medium")                                         \
    X(BorderBottomWidth, "border-bottom-width", false, "medium")                                       \
    X(BorderLeftWidth, "border-left-width", false, "medium")                                           \
    X(BorderTopStyle, "border-top-style", false, "none")                                               \
    X(BorderRightStyle, "border-right-style", false, "none")                                           \
    X(BorderBottomStyle, "border-bottom-style", false, "none")                                         \
    X(BorderLeftStyle, "border-left-style", false, "none")                                             \
    X(BorderTopColor, "border-top-color", false, "currentcolor")                                       \
    X(BorderRightColor, "border-right-color", false, "currentcolor")                                   \
    X(BorderBottomColor, "border-bottom-color", false, "currentcolor")                                 \
    X(BorderLeftColor, "border-left-color", false, "currentcolor")                                     \
    X(BorderTopLeftRadius, "border-top-left-radius", false, "0")                                       \
    X(BorderTopRightRadius, "border-top-right-radius", false, "0")                                     \
    X(BorderBottomRightRadius, "border-bottom-right-radius", false, "0")                               \
    X(BorderBottomLeftRadius, "border-bottom-left-radius", false, "0")                                 \
    X(BorderImageSource, "border-image-source", false, "none")                                         \
    X(BorderImageSlice, "border-image-slice", false, "100%")                                           \
    X(BorderImageWidth, "border-image-width", false, "1")                                              \
    X(BorderImageOutset, "border-image-outset", false, "0")                                            \
    X(BorderImageRepeat, "border-image-repeat", false, "stretch")                                      \
    X(FlexDirection, "flex-direction", false, "row")                                                   \
    X(FlexWrap, "flex-wrap", false, "nowrap")                                                          \
    X(JustifyContent, "justify-content", false, "normal")                                              \
    X(AlignItems, "align-items", false, "normal")                                                      \
    X(AlignSelf, "align-self", false, "auto")                                                          \
    X(AlignContent, "align-content", false, "normal")                                                  \
    X(FlexGrow, "flex-grow", false, "0")                                                               \
    /* 0, not the CSS 1: items only shrink where the page says so (flex: 0 1 auto, flex: 1); the    */ \
    /* pages this runtime serves are written for that. */                                              \
    X(FlexShrink, "flex-shrink", false, "0")                                                           \
    X(FlexBasis, "flex-basis", false, "auto")                                                          \
    X(Order, "order", false, "0")                                                                      \
    X(RowGap, "row-gap", false, "normal")                                                              \
    X(ColumnGap, "column-gap", false, "normal")                                                        \
    X(OverflowX, "overflow-x", false, "visible")                                                       \
    X(OverflowY, "overflow-y", false, "visible")                                                       \
    X(Visibility, "visibility", true, "visible")                                                       \
    X(Opacity, "opacity", false, "1")                                                                  \
    X(Transform, "transform", false, "none")                                                           \
    X(TransformOrigin, "transform-origin", false, "50% 50%")                                           \
    X(PointerEvents, "pointer-events", true, "auto")                                                   \
    X(Cursor, "cursor", true, "auto")                                                                  \
    X(Isolation, "isolation", false, "auto")                                                           \
    X(MixBlendMode, "mix-blend-mode", false, "normal")                                                 \
    X(Color, "color", true, "rgb(0, 0, 0)")                                                            \
    X(FontFamily, "font-family", true, "sans-serif")                                                   \
    X(FontSize, "font-size", true, "16px")                                                             \
    X(FontWeight, "font-weight", true, "normal")                                                       \
    X(FontStyle, "font-style", true, "normal")                                                         \
    X(LineHeight, "line-height", true, "normal")                                                       \
    X(LetterSpacing, "letter-spacing", true, "normal")                                                 \
    X(TextAlign, "text-align", true, "start")                                                          \
    X(WhiteSpace, "white-space", true, "normal")                                                       \
    X(OverflowWrap, "overflow-wrap", true, "normal")                                                   \
    X(WordBreak, "word-break", true, "normal")                                                         \
    X(TextOverflow, "text-overflow", false, "clip")                                                    \
    X(TextDecorationLine, "text-decoration-line", false, "none")                                       \
    X(TextShadow, "text-shadow", true, "none")                                                         \
    X(TextTransform, "text-transform", true, "none")                                                   \
    X(Direction, "direction", true, "ltr")                                                             \
    X(ImageRendering, "image-rendering", true, "auto")                                                 \
    X(UserSelect, "user-select", false, "auto")                                                        \
    X(CaretColor, "caret-color", true, "auto")                                                         \
    X(BackgroundColor, "background-color", false, "transparent")                                       \
    X(BackgroundImage, "background-image", false, "none")                                              \
    X(BackgroundSize, "background-size", false, "auto")                                                \
    X(BackgroundPositionX, "background-position-x", false, "0%")                                       \
    X(BackgroundPositionY, "background-position-y", false, "0%")                                       \
    X(BackgroundRepeat, "background-repeat", false, "repeat")                                          \
    X(BackgroundClip, "background-clip", false, "border-box")                                          \
    X(BackgroundOrigin, "background-origin", false, "padding-box")                                     \
    X(BoxShadow, "box-shadow", false, "none")                                                          \
    X(ClipPath, "clip-path", false, "none")                                                            \
    X(Filter, "filter", false, "none")                                                                 \
    X(MaskImage, "mask-image", false, "none")                                                          \
    X(MaskSize, "mask-size", false, "auto")                                                            \
    X(MaskPosition, "mask-position", false, "0% 0%")                                                   \
    X(MaskRepeat, "mask-repeat", false, "repeat")                                                      \
    X(ObjectFit, "object-fit", false, "fill")                                                          \
    X(Content, "content", false, "normal")                                                             \
    X(TransitionProperty, "transition-property", false, "all")                                         \
    X(TransitionDuration, "transition-duration", false, "0s")                                          \
    X(TransitionTimingFunction, "transition-timing-function", false, "ease")                           \
    X(TransitionDelay, "transition-delay", false, "0s")                                                \
    X(AnimationName, "animation-name", false, "none")                                                  \
    X(AnimationDuration, "animation-duration", false, "0s")                                            \
    X(AnimationTimingFunction, "animation-timing-function", false, "ease")                             \
    X(AnimationDelay, "animation-delay", false, "0s")                                                  \
    X(AnimationIterationCount, "animation-iteration-count", false, "1")                                \
    X(AnimationDirection, "animation-direction", false, "normal")                                      \
    X(AnimationFillMode, "animation-fill-mode", false, "none")                                         \
    X(AnimationPlayState, "animation-play-state", false, "running")                                    \
    X(CohFontSdf, "coh-font-sdf", true, "on")                                                          \
    X(CohSimpleOpacity, "coh-simple-opacity", false, "auto")

enum class Property : uint16_t {
#define GALLERIA_CSS_ENUM(e, name, inherited, initial) e,
    GALLERIA_CSS_PROPERTIES(GALLERIA_CSS_ENUM)
#undef GALLERIA_CSS_ENUM
        Count
};
inline constexpr size_t kPropertyCount = static_cast<size_t>(Property::Count);

std::optional<Property> propertyFromName(std::string_view name); // a longhand (aliases resolved)
std::string_view propertyName(Property p);
bool propertyInherited(Property p);
std::string_view propertyInitial(Property p);

// Expands a declaration into longhands (a longhand passes through). Unknown properties emit nothing.
// The value must already have its var() references substituted.
void expandShorthand(std::string_view property, std::string_view value,
                     const std::function<void(Property, std::string_view)>& emit);

} // namespace galleria::css
