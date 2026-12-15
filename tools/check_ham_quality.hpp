#pragma once

#include "ham.hpp"
#include "pipeline.hpp"
#include "ssimulacra2.hpp"

#include <algorithm>
#include <cmath>
#include <print>

// Exercise the baseline and the challenger on the same source. A short
// gradient and abrupt hue changes stress different held-channel lifetimes.
inline int check_ham_quality() {
    using namespace png2amiga;
    Image image(96, 48);
    for (std::size_t y = 0; y < image.height(); ++y) {
        for (std::size_t x = 0; x < image.width(); ++x) {
            image[x, y] = color_space::srgb_u8_to_linear(
                static_cast<std::uint8_t>((x * 2 + y) % 256),
                static_cast<std::uint8_t>((y * 5 + (x / 24) * 87) % 256),
                static_cast<std::uint8_t>((x + y * 2) % 256));
        }
    }
    auto score = [&](const Image& decoded) {
        return ssimulacra2::compute(
            image.pixels(), decoded.pixels(), image.width(), image.height());
    };
    ham::HamOptions opts;
    opts.beam_width = 16;
    opts.dither_method = dither::Method::floyd_steinberg;
    opts.dither_strength = 0.80f;
    opts.error_clamp = 0.08f;
    for (bool fixed : {false, true}) {
        if (fixed) {
            for (unsigned i = 0; i < 16; ++i) {
                auto v = static_cast<std::uint8_t>(i * 17);
                opts.external_palette.push_back(color_space::srgb_u8_to_linear(v, v, v));
            }
        }
        auto base = ham::encode_ham6(image, amiga::Chipset::ocs, opts);
        if (!base) return 1;
        auto before = ham::render_ham(base->planes, base->base_palette, 4);
        if (!before) return 1;
        float previous = score(*before);
        for (bool best : {false, true}) {
            opts.best = best;
            auto result = *base;
            Image preview = *before;
            ham::refine_plain_ham6(image, opts, result, preview);
            auto check = ham::render_ham(result.planes, result.base_palette, 4);
            if (!check || !std::ranges::equal(check->pixels(), preview.pixels()) ||
                result.base_palette[0] != base->base_palette[0] ||
                (fixed && result.base_palette != opts.external_palette) ||
                !std::isfinite(score(preview)) || score(preview) < previous) {
                std::println(stderr, "HAM6 refinement failed (fixed={}, best={})", fixed, best);
                return 1;
            }
            previous = score(preview);
        }
    }
    // A stream switch after a MODIFY must inherit the same held color
    // that the preview used. Decode the packed planes independently.
    opts.external_palette.clear();
    opts.best = false;
    for (bool aga : {false, true}) {
        const auto mode = aga ? amiga::Mode::ham8 : amiga::Mode::ham6;
        const auto chipset = aga ? amiga::Chipset::aga : amiga::Chipset::ocs;
        const std::size_t bits = aga ? 6 : 4;
        auto base = ham::encode_ham_copper(image, mode, chipset, opts);
        if (!base) return 1;
        auto before = ham::render_ham_copper(base->planes, base->scanline_palettes, bits);
        if (!before) return 1;
        pipeline::PipelineResult result;
        result.copper = true;
        result.planes = base->planes;
        result.scanline_palettes = base->scanline_palettes;
        result.rendered = *before;
        float error = base->total_error;
        ham::refine_fixed_ham(
            image, {opts.dither_method, opts.dither_strength, opts.error_clamp}, 8, result, error);
        auto decoded = ham::render_ham_copper(result.planes, base->scanline_palettes, bits);
        if (!decoded || !std::ranges::equal(decoded->pixels(), result.rendered.pixels()) ||
            result.scanline_palettes != base->scanline_palettes || !std::isfinite(error) ||
            !std::isfinite(score(*decoded)) || score(*decoded) < score(*before)) {
            std::println(stderr, "Sliced HAM{} refinement failed", bits + 2);
            return 1;
        }
    }
    return 0;
}
