#pragma once

#include "amiga.hpp"
#include "dither.hpp"
#include "types.hpp"

#include <cstddef>
#include <span>
#include <string_view>
#include <vector>

namespace png2amiga::quantize {

// ---------------------------------------------------------------------------
// Palette quantization algorithms
//
// Given an image, find the best N colors to represent it.
// Unlike png2c64 (which quantizes per cell due to VIC-II constraints),
// the Amiga uses a single global palette for standard bitplane modes,
// so this is a straightforward whole-image quantization.
// ---------------------------------------------------------------------------

enum class Algorithm : unsigned char {
    median_cut,      // Median-cut: fast, good general quality
    ocs_bruteforce,  // OCS: greedy search over all 4096 OCS colors
    pnn,             // Pairwise Nearest Neighbor (agglomerative, OKLab)
    gpu_restart,     // Lloyd k-means in OKLab + parallel restarts on Apple
                     // GPU. Wins over median_cut by mean ΔS2 ~+3 across
                     // K ∈ {8..256}; falls back to median_cut at runtime
                     // when Metal is unavailable. macOS-only build path.
};

// String name for an Algorithm — matches the CLI --quantizer values
// 1:1 so callers can print it directly in status lines.
inline std::string_view name_of(Algorithm a) noexcept {
    switch (a) {
    case Algorithm::median_cut:
        return "median-cut";
    case Algorithm::ocs_bruteforce:
        return "ocs-bruteforce";
    case Algorithm::pnn:
        return "pnn";
    case Algorithm::gpu_restart:
        return "gpu-restart";
    }
    return "unknown";
}

// One-stop resolver. Maps (mode, chipset, --quantizer string) to the
// Algorithm that will actually run. All dispatch sites — api.cpp,
// main.cpp, ham.cpp, copper.cpp, status-line printers — call this so
// the choice is made in exactly one place.
//
// Precedence:
//   1. Explicit user choice ("median-cut" / "ocs-bruteforce" / "pnn" /
//      "gpu-restart"). gpu-restart silently falls back to median-cut
//      when the runtime Metal device probe fails (non-Apple / no GPU).
//   2. CLI legacy alias "fast" = median-cut.
//   3. Auto ("" / "auto"): chipset- and mode-aware defaults
//      (see body for the table).
Algorithm resolve_algorithm(amiga::Mode mode,
                            amiga::Chipset chipset,
                            std::string_view user_choice) noexcept;

// ---------------------------------------------------------------------------
// Generate an N-color palette from an image.
//
// image:     input image (linear RGB)
// max_colors: maximum number of colors in the palette (2-256)
// algo:      quantization algorithm
// pnn_bins:  PNN histogram bins per OKLab axis (0 = kPnnBins); other
//            algorithms ignore it
//
// Returns a Palette with at most max_colors entries.
// ---------------------------------------------------------------------------

Result<Palette> quantize(const Image& image,
                         std::size_t max_colors,
                         Algorithm algo = Algorithm::median_cut,
                         int palette_diversity = 0,
                         int pnn_bins = 0);

// ---------------------------------------------------------------------------
// Median-cut quantization (direct interface)
//
// colors: input color samples (linear RGB). Duplicates are fine.
// max_colors: target palette size.
//
// Returns palette sorted by perceptual luminance (OKLab L).
// ---------------------------------------------------------------------------

Palette median_cut(std::span<const Color3f> colors,
                   std::size_t max_colors,
                   int palette_diversity = 0);

// ---------------------------------------------------------------------------
// Pairwise Nearest Neighbor quantization (direct interface)
//
// Agglomerative clustering in OKLab space. Each starting cluster is a
// histogram bin; at each step the pair of clusters with the lowest joint
// variance merge cost (Ward's linkage) is merged until `max_colors` remain.
//
// Better than median-cut at low palette counts (≤32). Slower than
// median-cut but comparable to ocs_bruteforce.
// ---------------------------------------------------------------------------

// `bins`: continuous-space histogram bins per OKLab axis (snap_to_ocs
// starts from the 4096 OCS colours instead).
inline constexpr int kPnnBins = 24;
Palette pnn_quantize(std::span<const Color3f> colors,
                     std::size_t max_colors,
                     int palette_diversity = 0,
                     bool snap_to_ocs = false,
                     int bins = kPnnBins);

// Explicit PNN uses discrete representatives on OCS. An automatic PNN
// selection uses the standard continuous-space path.
inline Result<Palette> plain_palette(const Image& image,
                                     std::size_t count,
                                     amiga::Mode mode,
                                     amiga::Chipset chipset,
                                     std::string_view choice,
                                     int diversity,
                                     int bins) {
    if (choice == "pnn")
        return pnn_quantize(image.pixels(),
                            count,
                            diversity,
                            chipset != amiga::Chipset::aga,
                            bins > 0 ? bins : kPnnBins);
    return quantize(image, count, resolve_algorithm(mode, chipset, choice), diversity, bins);
}

// PNN bins for a plain single-palette encode. AGA lores/hires with 16+
// colours use 48: mean S2 on examples/*.jpg at 320 wide, 24 -> 48 bins,
// d4 41.18 -> 42.08, d5 60.65 -> 61.34, d6 71.91 -> 72.86,
// d7 79.77 -> 80.18, d8 84.16 -> 85.10 (at most +0.1 s); d2-d3 gain
// nothing. DPF (16-colour PF2) gains as d4. Every other caller keeps
// kPnnBins.
inline int plain_pnn_bins(amiga::Mode mode, amiga::Chipset chipset, std::size_t max_colors) {
    using M = amiga::Mode;
    const bool plain = mode == M::lores || mode == M::lores_interlace || mode == M::hires ||
                       mode == M::hires_interlace;
    return plain && chipset == amiga::Chipset::aga && max_colors >= 16 ? 48 : kPnnBins;
}

// ---------------------------------------------------------------------------
// Palette diversity pass (ham_convert-inspired).
//
// Iteratively finds the closest pair of palette entries in OKLab and, if
// they are closer than a level-dependent threshold, merges one to the
// midpoint and reseeds the other from the cluster with highest total error.
// Runs k-means refinement after each candidate swap. Only commits the swap
// if it lowers global palette SSE and does not collapse palette slots to
// the same discrete color (when snap_to_ocs is true).
//
// diversity_level: 0 = off, 1 = conservative, 5 = aggressive.
// snap_to_ocs: if true, snap each refined entry to OCS 12-bit precision.
// ---------------------------------------------------------------------------

void diversify_palette(Palette& palette,
                       std::span<const Color3f> pixels,
                       int diversity_level,
                       bool snap_to_ocs);

// ---------------------------------------------------------------------------
// Dither-aware palette refinement.
//
// Assign each pixel to the nearest OKLab color and weight its centroid
// contribution by the agreement of neighboring assignments. The plain
// palette fitter evaluates actual dithered frames after this step.
//
// Locked slots (e.g., color 0 = black) are never moved.
// ---------------------------------------------------------------------------

Result<Palette> refine_with_dither(const Image& image,
                                   const Palette& initial_palette,
                                   const dither::Settings& dither_settings,
                                   amiga::Chipset chipset,
                                   amiga::Mode mode = amiga::Mode::lores,
                                   std::size_t max_iterations = 4,
                                   const std::vector<bool>& locked = {});

// ---------------------------------------------------------------------------
// EGA histogram quantizer: pick K distinct slots directly from the 64-entry
// IrgbIRGB gamut. K-means++ seeding over the histogram, then Lloyd refinement
// that re-assigns each bucket to its nearest picked slot and snaps centroids
// back to the closest still-available EGA entry. Much better slot utilization
// than continuous median-cut + post-snap, which collapses ~30% of slots.
// ---------------------------------------------------------------------------
Palette ega_histogram(const Image& image, std::size_t K);

// Same picker over an arbitrary small fixed gamut (e.g. the 27-color Amstrad
// CPC palette). Pixels are bucketed to their nearest gamut entry in OKLab.
Palette gamut_histogram(const Image& image, std::size_t K, std::span<const Color3f> gamut);


}  // namespace png2amiga::quantize
