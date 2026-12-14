#include "degas.hpp"
#include "palette.hpp"

#include <fstream>

namespace png2amiga::degas {

// Degas Elite file format:
//   Byte 0-1:     Resolution (0=low 320x200x16, 1=med 640x200x4, 2=hi 640x400 mono)
//   Byte 2-33:    Palette (16 entries, 2 bytes each, big-endian)
//   Byte 34-32033: Bitplane data (32000 bytes, word-interleaved)
// Total: 32034 bytes always.

Result<std::vector<std::uint8_t>> encode(const bitplane::BitplaneData& planes,
                                         std::span<const Color3f> palette,
                                         amiga::Mode mode) {

    if (!amiga::is_atari(mode)) {
        return std::unexpected{
            Error{ErrorCode::unsupported_mode, "Degas output requires an Atari ST/STE mode"}};
    }

    if (planes.layout != bitplane::Layout::word_interleaved) {
        return std::unexpected{Error{ErrorCode::invalid_dimensions,
                                     "Degas output requires word-interleaved bitplane data"}};
    }

    bool is_med = (mode == amiga::Mode::stf_med || mode == amiga::Mode::ste_med);
    bool is_hi = amiga::is_atari_hi(mode);
    bool is_stf = amiga::is_stf(mode);

    std::vector<std::uint8_t> out(32034, 0);

    // Resolution word (big-endian): 0=low, 1=medium, 2=high
    out[0] = 0;
    out[1] = is_hi ? 2 : (is_med ? 1 : 0);

    // Palette: 16 entries, 2 bytes each (big-endian)
    for (std::size_t i = 0; i < 16 && i < palette.size(); ++i) {
        auto word = is_stf ? palette::linear_to_stf(palette[i])
                           : palette::ste_word(palette::linear_to_ocs(palette[i]));
        out[2 + i * 2] = static_cast<std::uint8_t>(word >> 8);
        out[2 + i * 2 + 1] = static_cast<std::uint8_t>(word & 0xFF);
    }

    // Bitplane data: copy up to 32000 bytes
    auto copy_size = std::min(planes.data.size(), std::size_t{32000});
    std::copy_n(planes.data.begin(), copy_size, out.begin() + 34);

    return out;
}

Result<void> save(std::string_view path,
                  const bitplane::BitplaneData& planes,
                  std::span<const Color3f> palette,
                  amiga::Mode mode) {
    auto data = encode(planes, palette, mode);
    if (!data) return std::unexpected{data.error()};

    auto path_str = std::string(path);
    std::ofstream file(path_str, std::ios::binary);
    if (!file) {
        return std::unexpected{Error{ErrorCode::write_failed, "Failed to open file: " + path_str}};
    }
    file.write(reinterpret_cast<const char*>(data->data()),
               static_cast<std::streamsize>(data->size()));
    return {};
}

}  // namespace png2amiga::degas
