// What painting a page produces: an ordered list of rectangles to fill and images to draw, in
// logical pixels with the origin at the top-left. A host turns it into whatever its renderer takes.
// Everything a page shows comes down to these — text is images out of the glyph atlas, borders are
// fills, gradients are baked into textures.
#pragma once
#include "porta/vec.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace galleria {

// A rectangle on screen. `isSet` tells a real one from "none" where a rectangle is optional (a clip).
struct DrawRect {
    float x = 0, y = 0, w = 0, h = 0;
    bool isSet = false;
};

enum class DrawKind : uint8_t {
    Fill,  // a solid rectangle
    Image, // a textured rectangle
    Live,  // a picture the host draws itself each frame (an <img> under a scheme it registered)
};

// One primitive, in painting order. Fields a kind does not use keep their defaults.
struct DrawCommand {
    DrawKind kind = DrawKind::Fill;
    DrawRect rect;          // where it goes, transforms applied
    porta::Vec4 color{1, 1, 1, 1}; // fill colour, or an image's tint; opacity is folded into its alpha
    DrawRect clip;          // when set, nothing is drawn outside it

    // Image: the texture's name (a file's path, or "web:…" for one the painter made, which
    // Painter::texture() supplies). Live: the image's URL.
    std::string texture;
    // Image: the part of the texture to draw, in texture pixels; a zero size means all of it.
    porta::Vec2 uv{0, 0};
    porta::Vec2 uvSize{0, 0};
    // Image: repeat the source across the rectangle, each tile its natural size times tileScale.
    bool isTiled = false;
    porta::Vec2 tileScale{1, 1};
    // Image: sample with linear filtering instead of nearest.
    bool isBilinear = false;
};

struct DrawList {
    std::vector<DrawCommand> commands;
    size_t boxesVisited = 0; // layout boxes walked
    size_t boxesDrawn = 0;   // of those, the ones that drew something
};

} // namespace galleria
