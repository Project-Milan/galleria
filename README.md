# galleria

A small web UI runtime in C++20, built for the performance a video game needs: it runs a page's
JavaScript on a document of its own, styles it with CSS, lays it out with flexbox and paints it into
a list of rectangles and images that any renderer can draw. It was written to run the bundled web
interface of Minecraft: Bedrock Edition (known as Ore UI) outside the game.

> Galleria is part of [Project Milan](https://github.com/Project-Milan). It is unofficial and is not
> affiliated with, endorsed by, or connected to Microsoft or Mojang. It contains none of their code
> and none of the game's files: no pages, scripts, styles, images or fonts.

Galleria is not a browser. It covers what a bundled, script-built interface uses and little more,
and it does not draw to a screen: a host takes the draw list and renders it. It runs inside the
host's own frame loop, updated and painted once per frame alongside the rest of the game, with no
browser process or window behind it.

![The example page, rendered by galleria](docs/example.png)

The picture above is `examples/page`, a page made for this repository, rendered by the
`galleria-render` example. Below, the same page with the pointer over the middle card: `:hover` and
a CSS transition have moved it and coloured its border.

![The example page with the pointer over a card](docs/example-hover.png)

## What is in it

| Header | What it gives |
|---|---|
| `galleria/web_view.hpp` | One page: loading, the frame update, pointer, wheel and key input, hit testing, painting |
| `galleria/paint/draw_list.hpp` | What painting produces: fills, images and placeholders for pictures the host draws itself |
| `galleria/paint/paint.hpp` | The painter, and the textures it makes (the glyph atlas, baked gradients) |
| `galleria/engine_bridge.hpp` | The page's `window.engine` message bus as an interface a host implements, and a bridge that answers from a JSON file |
| `galleria/facet_registry.hpp` | A bridge assembled from named providers of values and commands |
| `galleria/router.hpp` | The page's navigation history |
| `galleria/dom.hpp` | The document tree |
| `galleria/css/` | Tokenizer, selectors, stylesheets, the cascade with custom properties, transitions and keyframe animations |
| `galleria/layout/` | The layout tree and flexbox layout |
| `galleria/text/` | Font files, font matching, line breaking |
| `galleria/js_engine.hpp` | The seam to the JavaScript engine |
| `galleria/image_file.hpp` | Reading PNG and JPEG files |

## What is not in it

- **A renderer.** Painting stops at the draw list. `examples/render.cpp` shows a complete software
  rasterizer for it in about a hundred lines; a GPU host batches the same commands into quads.
- **An HTML parser.** From a page's HTML, only its stylesheet links and scripts are read. The
  document starts as `<body><div id="root"></div></body>` and the page builds the rest from script,
  as a bundled React interface does. Markup assigned to `innerHTML` is not parsed.
- **Block and inline layout as CSS defines them.** Boxes are laid out with flexbox; text wraps inside
  its box.
- **All of CSS.** 117 properties are parsed. Rounded corners, box shadows, filters, blend modes and
  text decorations are among those not drawn yet. Gradients, border images, masks, `clip-path:
  inset()`, opacity, 2D transforms and stacking order are.
- **The game.** What a page asks its engine for (the player's name, the list of worlds, a
  translation) is the host's to answer, through `EngineBridge`.

## Showing a page

A view is loaded once, then updated and painted every frame from the program's own loop.

```cpp
#include "galleria/engine_bridge.hpp"
#include "galleria/web_view.hpp"

galleria::FixtureBridge bridge(nlohmann::json::object()); // answers nothing
galleria::WebViewOptions options;
options.width = 1280;
options.height = 720;

galleria::WebView view(bridge, options);
view.load("path/to/site", "index.html");

while (running) {
    view.pointer(mouseX, mouseY, isMouseDown);
    view.update(frameTimeMs);

    const galleria::DrawList list = view.paint();
    for (const galleria::DrawCommand& command : list.commands) {
        // Fill: a solid rectangle. Image: a textured one; view.painter().texture(name)
        // has the pixels of the textures galleria made itself. Live: the host's own picture.
    }
}
```

Coordinates are CSS pixels with the origin at the top-left. Every command is an axis-aligned
rectangle with a colour and, optionally, a clip rectangle; an image command adds a texture name, a
source rectangle, tiling and a filtering hint.

## Talking to the page

The interface this runtime was written for talks to its host over an object named `engine` on the
window: it asks for named values ("facets"), subscribes to named queries and calls named commands.
`EngineBridge` turns that traffic into virtual calls. `FacetRegistry` is a ready-made bridge to
which a host registers a function per name; `FixtureBridge` answers from a JSON document, which is
enough for tests and for looking at a page on its own.

A page that does not use `window.engine`, like the example page, needs none of this.

## Building

Galleria needs a C++20 compiler and CMake 3.20. [porta](https://github.com/Project-Milan/porta) and
nlohmann/json are fetched when it is configured. QuickJS, Yoga and the stb headers it uses are in
`third_party/`.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build
```

To use it from another CMake project, add this repository as a subdirectory (or through
`FetchContent`) and link `galleria::galleria`. A porta, nlohmann/json or `quickjs` target the
including project already provides is used as it is.

The build also makes `galleria-render`, which renders a page to a PNG:

```sh
build/galleria-render examples/page index.html example.png
build/galleria-render examples/page index.html hover.png --hover 480,290 --frames 40
```

The environment variable `GALLERIA_LAYOUT_TRACE` logs the layout engine's inputs and results under
one element; `GALLERIA_FLAGS=help` describes it.

## Licence

Public domain, under the [Unlicense](LICENSE). No copyright is claimed. The code in `third_party/`
and the example page's fonts keep their own licences; see `third_party/README.md`.

This project makes heavy use of Claude and Claude Code, Anthropic's AI model and coding tool.
