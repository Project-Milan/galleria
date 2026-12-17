cmake_minimum_required(VERSION 3.20)
project(galleria VERSION 0.1.0 LANGUAGES C CXX)

# Tests and examples build only when galleria is the top-level project, not when it is pulled into
# another build.
option(GALLERIA_BUILD_TESTS "Build galleria's tests" ${PROJECT_IS_TOP_LEVEL})
option(GALLERIA_BUILD_EXAMPLES "Build galleria's example programs" ${PROJECT_IS_TOP_LEVEL})

# --- Dependencies. porta and nlohmann/json are fetched only when the including project has not
#     already provided the target, so a build that carries its own copy of one keeps using it. ---
include(FetchContent)
find_package(Threads REQUIRED)

if(NOT TARGET porta::porta)
    FetchContent_Declare(porta
        GIT_REPOSITORY https://github.com/Project-Milan/porta.git
        GIT_TAG 8db6c7c637abe8b753c3cfdcf183b9585caf9993)
    FetchContent_MakeAvailable(porta)
endif()

if(NOT TARGET nlohmann_json::nlohmann_json)
    FetchContent_Declare(nlohmann_json
        URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
        URL_HASH SHA256=d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    FetchContent_MakeAvailable(nlohmann_json)
endif()

# --- Bundled third-party code (third_party/, each with its own licence). ---

# QuickJS, the JavaScript engine. A project that already builds a `quickjs` target shares it.
if(NOT TARGET quickjs)
    add_library(quickjs STATIC
        third_party/quickjs/quickjs.c
        third_party/quickjs/cutils.c
        third_party/quickjs/libregexp.c
        third_party/quickjs/libunicode.c)
    target_include_directories(quickjs PUBLIC third_party/quickjs)
    target_compile_definitions(quickjs PRIVATE CONFIG_VERSION="2021-03-27" _GNU_SOURCE)
    target_link_libraries(quickjs PUBLIC Threads::Threads)
    if(NOT MSVC)
        target_compile_options(quickjs PRIVATE -w)
    endif()
endif()

# Yoga, the flexbox layout engine, with the changes third_party/yoga/PROVENANCE.txt lists: this copy
# is galleria's own and is not shared.
file(GLOB_RECURSE GALLERIA_YOGA_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/third_party/yoga/yoga/*.cpp)
add_library(galleria_yoga STATIC ${GALLERIA_YOGA_SOURCES})
target_include_directories(galleria_yoga PUBLIC third_party/yoga)
target_compile_features(galleria_yoga PUBLIC cxx_std_20)
if(NOT MSVC)
    target_compile_options(galleria_yoga PRIVATE -w)
endif()

# --- The library. prelude.js (the browser surface, in JavaScript) is embedded at build time. ---
set(GALLERIA_PRELUDE_CPP ${CMAKE_CURRENT_BINARY_DIR}/generated/galleria_prelude.cpp)
add_custom_command(
    OUTPUT ${GALLERIA_PRELUDE_CPP}
    COMMAND ${CMAKE_COMMAND} -DIN=${CMAKE_CURRENT_SOURCE_DIR}/src/prelude.js -DOUT=${GALLERIA_PRELUDE_CPP}
            -DNAMESPACE=galleria -DSYMBOL=kPreludeJs -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_text.cmake
    DEPENDS src/prelude.js cmake/embed_text.cmake
    COMMENT "Embedding galleria's prelude")

add_library(galleria STATIC
    src/dom.cpp
    src/js_engine.cpp
    src/quickjs_engine.cpp
    src/engine_bridge.cpp
    src/router.cpp
    src/facet_registry.cpp
    src/web_view.cpp
    src/image_file.cpp
    src/css/tokenizer.cpp
    src/css/selector.cpp
    src/css/stylesheet.cpp
    src/css/values.cpp
    src/css/properties.cpp
    src/css/style.cpp
    src/css/animation.cpp
    src/text/font.cpp
    src/text/text_layout.cpp
    src/layout/layout_tree.cpp
    src/layout/yoga_layout.cpp
    src/paint/paint.cpp
    ${GALLERIA_PRELUDE_CPP})
add_library(galleria::galleria ALIAS galleria)

target_include_directories(galleria PUBLIC include)
target_include_directories(galleria SYSTEM PRIVATE third_party/stb)
target_compile_features(galleria PUBLIC cxx_std_20)
target_link_libraries(galleria
    PUBLIC porta::porta nlohmann_json::nlohmann_json
    PRIVATE quickjs galleria_yoga)

if(MSVC)
    target_compile_options(galleria PRIVATE /W4)
else()
    target_compile_options(galleria PRIVATE -Wall -Wextra)
    # Single-header C libraries and quickjs.h's inline helpers: their warnings stay out of ours.
    set_source_files_properties(src/text/font.cpp src/image_file.cpp PROPERTIES
        COMPILE_OPTIONS "-Wno-unused-function;-Wno-sign-compare;-Wno-implicit-fallthrough")
    set_source_files_properties(src/quickjs_engine.cpp PROPERTIES
        COMPILE_OPTIONS "-Wno-cast-function-type;-Wno-unused-parameter")
endif()

if(GALLERIA_BUILD_TESTS)
    enable_testing()
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

    add_executable(web_tests tests/web_tests.cpp)
    target_link_libraries(web_tests PRIVATE galleria::galleria)
    add_test(NAME web_tests COMMAND web_tests)
endif()

if(GALLERIA_BUILD_EXAMPLES)
    # galleria-render: a page to a PNG through a small software rasterizer.
    add_executable(galleria-render examples/render.cpp)
    target_link_libraries(galleria-render PRIVATE galleria::galleria)
    target_include_directories(galleria-render SYSTEM PRIVATE third_party/stb)
    if(NOT MSVC)
        set_source_files_properties(examples/render.cpp PROPERTIES COMPILE_OPTIONS "-Wno-unused-function;-Wno-missing-field-initializers")
    endif()
endif()
