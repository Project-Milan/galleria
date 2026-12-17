// Renders a page to a PNG: loads it, lets it run for a while, paints it and draws the result with a
// small software rasterizer. It shows the whole of what a host does with a draw list.
//
//   galleria-render <root> <page> <out.png> [--size 960x540] [--frames 30] [--fixtures file.json]
//                   [--hover x,y] [--background rrggbb]
#include "galleria/engine_bridge.hpp"
#include "galleria/web_view.hpp"
#include "porta/file_io.hpp"
#include "porta/flag.hpp"
#include "porta/image.hpp"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#include <stb_image_write.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace {

constexpr int kChannels = 4;
constexpr float kFrameMs = 1000.0f / 60;

struct Arguments {
    std::string root, page, output, fixtures;
    int width = 960, height = 540;
    int frames = 30;
    bool hasHover = false;
    float hoverX = 0, hoverY = 0;
    porta::Vec4 background{0, 0, 0, 1};
};

// The pixels of the target a command may touch: its rectangle, cut by its clip and the picture.
struct Span {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
};

Span coveredPixels(const galleria::DrawCommand& command, const porta::Image& target) {
    float left = command.rect.x, top = command.rect.y;
    float right = command.rect.x + command.rect.w, bottom = command.rect.y + command.rect.h;
    if (command.clip.isSet) {
        left = std::max(left, command.clip.x);
        top = std::max(top, command.clip.y);
        right = std::min(right, command.clip.x + command.clip.w);
        bottom = std::min(bottom, command.clip.y + command.clip.h);
    }

    // A pixel is covered when its centre is inside.
    Span span;
    span.x0 = std::max(0, static_cast<int>(std::ceil(left - 0.5f)));
    span.y0 = std::max(0, static_cast<int>(std::ceil(top - 0.5f)));
    span.x1 = std::min(target.width, static_cast<int>(std::ceil(right - 0.5f)));
    span.y1 = std::min(target.height, static_cast<int>(std::ceil(bottom - 0.5f)));
    return span;
}

// Source-over blending of a straight-alpha colour onto one pixel.
void blend(porta::Image& target, int x, int y, const porta::Vec4& color) {
    const float alpha = std::clamp(color.w, 0.0f, 1.0f);
    if (alpha <= 0) return;

    uint8_t* pixel = &target.rgba[(static_cast<size_t>(y) * target.width + x) * kChannels];
    const float under = pixel[3] / 255.0f;
    const float outAlpha = alpha + under * (1 - alpha);
    const float channels[3] = {color.x, color.y, color.z};
    for (int i = 0; i < 3; ++i) {
        const float mixed = (channels[i] * alpha + pixel[i] / 255.0f * under * (1 - alpha)) / outAlpha;
        pixel[i] = static_cast<uint8_t>(std::lround(std::clamp(mixed, 0.0f, 1.0f) * 255));
    }
    pixel[3] = static_cast<uint8_t>(std::lround(outAlpha * 255));
}

porta::Vec4 texel(const porta::Image& image, int x, int y) {
    x = std::clamp(x, 0, image.width - 1);
    y = std::clamp(y, 0, image.height - 1);
    const uint8_t* pixel = &image.rgba[(static_cast<size_t>(y) * image.width + x) * kChannels];
    return {pixel[0] / 255.0f, pixel[1] / 255.0f, pixel[2] / 255.0f, pixel[3] / 255.0f};
}

porta::Vec4 mix(const porta::Vec4& a, const porta::Vec4& b, float t) {
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t};
}

// The texture's colour at a point in texture pixels, nearest or linearly filtered. Linear filtering
// weights colours by their alpha, so a transparent neighbour does not darken an edge.
porta::Vec4 sample(const porta::Image& image, float u, float v, bool isBilinear) {
    if (!isBilinear) return texel(image, static_cast<int>(std::floor(u)), static_cast<int>(std::floor(v)));

    const float fx = u - 0.5f, fy = v - 0.5f;
    const int x = static_cast<int>(std::floor(fx)), y = static_cast<int>(std::floor(fy));
    porta::Vec4 corners[4] = {texel(image, x, y), texel(image, x + 1, y), texel(image, x, y + 1),
                              texel(image, x + 1, y + 1)};
    for (porta::Vec4& corner : corners) {
        corner.x *= corner.w;
        corner.y *= corner.w;
        corner.z *= corner.w;
    }

    const float tx = fx - static_cast<float>(x), ty = fy - static_cast<float>(y);
    porta::Vec4 out = mix(mix(corners[0], corners[1], tx), mix(corners[2], corners[3], tx), ty);
    if (out.w > 0) {
        out.x /= out.w;
        out.y /= out.w;
        out.z /= out.w;
    }
    return out;
}

void drawFill(const galleria::DrawCommand& command, porta::Image& target) {
    const Span span = coveredPixels(command, target);
    for (int y = span.y0; y < span.y1; ++y)
        for (int x = span.x0; x < span.x1; ++x) blend(target, x, y, command.color);
}

void drawImage(const galleria::DrawCommand& command, const porta::Image& image, porta::Image& target) {
    // The part of the texture to show: all of it unless the command names a part.
    const bool hasSource = command.uvSize.x != 0 || command.uvSize.y != 0;
    const float sourceW = hasSource ? command.uvSize.x : static_cast<float>(image.width);
    const float sourceH = hasSource ? command.uvSize.y : static_cast<float>(image.height);

    // Stretched over the rectangle, or repeated across it a tile at a time.
    const float tileW = command.isTiled ? sourceW * command.tileScale.x : command.rect.w;
    const float tileH = command.isTiled ? sourceH * command.tileScale.y : command.rect.h;
    if (tileW <= 0 || tileH <= 0) return;

    const Span span = coveredPixels(command, target);
    for (int y = span.y0; y < span.y1; ++y) {
        const float inTileY = std::fmod(static_cast<float>(y) + 0.5f - command.rect.y, tileH) / tileH;
        for (int x = span.x0; x < span.x1; ++x) {
            const float inTileX = std::fmod(static_cast<float>(x) + 0.5f - command.rect.x, tileW) / tileW;
            const porta::Vec4 color =
                sample(image, command.uv.x + inTileX * sourceW, command.uv.y + inTileY * sourceH, command.isBilinear);
            blend(target, x, y,
                  {color.x * command.color.x, color.y * command.color.y, color.z * command.color.z,
                   color.w * command.color.w});
        }
    }
}

porta::Image rasterize(const galleria::DrawList& list, galleria::Painter& painter, const Arguments& args) {
    porta::Image target;
    target.width = args.width;
    target.height = args.height;
    target.rgba.resize(static_cast<size_t>(args.width) * args.height * kChannels);
    for (int y = 0; y < args.height; ++y)
        for (int x = 0; x < args.width; ++x) blend(target, x, y, args.background);

    for (const galleria::DrawCommand& command : list.commands) {
        if (command.kind == galleria::DrawKind::Fill) drawFill(command, target);
        if (command.kind != galleria::DrawKind::Image) continue; // a live image is the host's to draw

        const porta::Image* image = painter.texture(command.texture);
        if (image && image->valid()) drawImage(command, *image, target);
    }

    return target;
}

porta::Vec4 parseColor(const std::string& hex) {
    const unsigned long rgb = std::strtoul(hex.c_str(), nullptr, 16);
    return {static_cast<float>((rgb >> 16) & 0xff) / 255.0f, static_cast<float>((rgb >> 8) & 0xff) / 255.0f,
            static_cast<float>(rgb & 0xff) / 255.0f, 1};
}

bool parseArguments(int argc, char** argv, Arguments& args) {
    constexpr int kPositionalCount = 3;
    if (argc <= kPositionalCount) return false;

    args.root = argv[1];
    args.page = argv[2];
    args.output = argv[3];
    for (int i = kPositionalCount + 1; i + 1 < argc; i += 2) {
        const std::string option = argv[i];
        const char* value = argv[i + 1];
        if (option == "--size") std::sscanf(value, "%dx%d", &args.width, &args.height);
        else if (option == "--frames") args.frames = std::atoi(value);
        else if (option == "--fixtures") args.fixtures = value;
        else if (option == "--background") args.background = parseColor(value);
        else if (option == "--hover") args.hasHover = std::sscanf(value, "%f,%f", &args.hoverX, &args.hoverY) == 2;
        else return false;
    }

    return args.width > 0 && args.height > 0;
}

void printPageLog(int level, const std::string& text) {
    constexpr int kWarning = 2;
    constexpr int kError = 3;
    if (level >= kWarning) std::fprintf(stderr, "[%s] %s\n", level >= kError ? "error" : "warn", text.c_str());
}

} // namespace

int main(int argc, char** argv) {
    porta::flags::boot("GALLERIA_");

    Arguments args;
    if (!parseArguments(argc, argv, args)) {
        std::fprintf(stderr, "usage: galleria-render <root> <page> <out.png> [--size WxH] [--frames N]\n"
                             "                       [--fixtures file.json] [--hover x,y] [--background rrggbb]\n");
        return 2;
    }

    // What the page's engine requests are answered with: nothing, unless a fixture file says more.
    const std::string fixtureText = args.fixtures.empty() ? "{}" : porta::readFile(args.fixtures).value_or("{}");
    galleria::FixtureBridge bridge(nlohmann::json::parse(fixtureText, nullptr, false));

    galleria::WebViewOptions options;
    options.width = args.width;
    options.height = args.height;
    galleria::WebView view(bridge, options);
    view.setLog(printPageLog);
    if (!view.load(args.root, args.page)) {
        std::fprintf(stderr, "could not load %s under %s\n", args.page.c_str(), args.root.c_str());
        return 1;
    }

    // Let the page's scripts, timers, transitions and animations run.
    for (int i = 0; i < args.frames; ++i) {
        if (args.hasHover) view.pointer(args.hoverX, args.hoverY, false);
        view.update(kFrameMs);
    }

    const galleria::DrawList list = view.paint();
    const porta::Image picture = rasterize(list, view.painter(), args);
    const int stride = picture.width * kChannels;
    if (!stbi_write_png(args.output.c_str(), picture.width, picture.height, kChannels, picture.rgba.data(), stride)) {
        std::fprintf(stderr, "could not write %s\n", args.output.c_str());
        return 1;
    }

    std::printf("%zu commands -> %s (%dx%d)\n", list.commands.size(), args.output.c_str(), picture.width,
                picture.height);
    return 0;
}
