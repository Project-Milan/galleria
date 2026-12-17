#include "galleria/image_file.hpp"

// The decoder is kept to this file, so a host with its own copy of it links without a clash.
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#include <stb_image.h>

namespace galleria {

porta::Image loadImageFile(const std::string& path) {
    constexpr int kChannels = 4;

    int width = 0, height = 0, channelsInFile = 0;
    stbi_uc* pixels = stbi_load(path.c_str(), &width, &height, &channelsInFile, kChannels);
    if (!pixels) return {};

    porta::Image image;
    image.width = width;
    image.height = height;
    const size_t byteCount = static_cast<size_t>(width) * static_cast<size_t>(height) * kChannels;
    image.rgba.assign(pixels, pixels + byteCount);
    stbi_image_free(pixels);
    return image;
}

} // namespace galleria
