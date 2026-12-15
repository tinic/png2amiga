#pragma once

#include "dither.hpp"

namespace png2amiga::cell_scan {

// Run after the first scan has fixed all cell attributes. The picker
// writes one local index per pixel, and decode resolves that index using
// the actual registers visible there. Pack the final indices afterward.
using Decode = std::function<Color3f(std::size_t, std::size_t, std::uint8_t)>;
void refine(const Image& source,
            const dither::Settings& settings,
            std::vector<std::uint8_t>& indices,
            const dither::PixelPicker& pick,
            const Decode& decode);

}  // namespace png2amiga::cell_scan
