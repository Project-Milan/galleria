// Reading picture files (PNG, JPEG) into pixels: what a page's url() and <img> sources load through
// unless the host brings a loader of its own.
#pragma once
#include "porta/image.hpp"

#include <string>

namespace galleria {

// The file as RGBA8; an invalid image when it cannot be read or decoded.
porta::Image loadImageFile(const std::string& path);

} // namespace galleria
