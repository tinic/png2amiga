#pragma once

#include "color_space.hpp"
#include "types.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace png2amiga::dither {

// ---------------------------------------------------------------------------
// Dithering methods
//
// The Amiga uses square pixels in all standard modes, so we do not need
// the 2:1 pixel-ratio variants that png2c64 provides for C64 multicolor.
// ---------------------------------------------------------------------------

enum class Method : unsigned char {
    none,

    // Ordered dithering (threshold-based, no error propagation)
    bayer2x2,
    bayer4x4,
    bayer8x8,
    bayer3x3,       // dispersed-dot 3×3 (non-power-of-2)
    bayer5x5,       // dispersed-dot 5×5 (non-power-of-2)
    bayer6x6,       // dispersed-dot 6×6 (non-power-of-2)
    bayer7x7,       // dispersed-dot 7×7 (non-power-of-2)
    checker,        // 2x2 checkerboard
    clustered_dot,  // 4x4 clustered dot

    // Non-square ordered (for non-square pixel modes)
    h2x4,      // 2 wide x 4 tall (lores interlace, wide pixels)
    v4x2,      // 4 wide x 2 tall (hires, tall pixels)
    bayer4x2,  // Bayer 4 wide x 2 tall (hires)
    bayer2x4,  // Bayer 2 wide x 4 tall (interlace)

    // Horizontal lines
    line2,         // 1x2 alternating rows
    line_checker,  // 2x2 line-biased
    line4,         // 1x4 horizontal gradient
    line8,         // 1x8 horizontal gradient
    rowdot,          // 2x4 five-level row-dot, dots staggered (hand-pixelled C64 style)
    rowdot_aligned,  // 2x4 five-level row-dot, dots aligned column-wise
    rowdot_checker,  // row-dot with a 1x1 checkerboard at 50% (aligned dots, 2x2 tile)

    // Vertical lines
    vline2,         // 2x1 alternating columns
    vline_checker,  // 2x2 column-biased
    vline4,         // 4x1 vertical gradient
    vline8,         // 8x1 finest vertical gradient

    // Additional ordered dithering
    halftone8x8,    // 45-degree clustered dot halftone (newspaper look)
    diagonal8x8,    // 45-degree diagonal clustered dot (64 levels)
    spiral5x5,      // spiral dot growth from center
    hex8x8,         // non-rectangular hexagonal tiling
    hex5x5,         // non-rectangular slanted square tiling
    blue_noise,     // 64x64 blue noise (film-grain look, no visible pattern)
    void_cluster,   // 64x64 Ulichney void-and-cluster (per-rank optimal)
    cluster_noise,  // 64x64 cluster blue noise (wider clusters, libcaca-style)
    fractal16,      // 16×16 self-nested Bayer recursion (Niklasson/Obra Dinn)
    ign,            // Interleaved Gradient Noise (analytical, no LUT)
    ign_triangle,   // IGN with U(0,1)→triangle(-1,1) remap
    white_noise,    // pure random hash per pixel (film grain)
    r2_sequence,    // Martin Roberts R2 low-discrepancy sequence
    r2_triangle,    // R2 with U(0,1)→triangle(-1,1) remap (Wronski 2016)
    crosshatch,     // pen-and-ink crosshatching
    radial,         // concentric circles (engraving look)
    value_noise,    // coherent noise (organic clumping)

    // Error diffusion
    floyd_steinberg,
    atkinson,
    sierra_lite,
    stucki,
    jarvis,

    // Floyd-Steinberg with the residual transported in OKLab instead of
    // sRGB. qe is one perceptual 3-vector, kernel is standard FS,
    // accumulator lives in OKLab. Default strength 0.8 (tuned).
    // Photographic content wins ~0.3–1.0 ΔS2 on 25-image DIV2K; hard-
    // edge / flat-region graphics (logos) regress without --best, so
    // opt-in only. Pairs strongly with --best (palette adapts to the
    // residual transport).
    floyd_steinberg_oklab,

    // Advanced error diffusion
    gilbert,            // Gilbert space-filling-curve error diffusion
    riemersma,          // Riemersma curve dither (exponential-decay error queue)
    structure_fs,       // FS with Laplacian-modulated threshold (dalpil/structure-aware)
    contrast_fs,        // FS with local-contrast modulated threshold (Mould 2009)
    zhoufang,           // Zhou-Fang adaptive-coefficient ED (intensity-dependent)
    yliluoma,           // Yliluoma/Knoll palette-aware pattern dither (8×8 Bayer)
    yliluoma2,          // Yliluoma method 2 — gamma-aware variant
    opt_checker,        // Optimal Checker — palette-aware 2-color greedy pair on a 2×2 cell
    opt_line,           // Optimal Line — 2-color pair, y&1 phase (CRT-scanline friendly)
    opt_line_checker,   // Optimal Line-Checker — 4-color plan, line_checker 2×2 phase
    opt_vline,          // Optimal VLine — 2-color pair, x&1 phase (vertical-stripe variant)
    opt_vline_checker,  // Optimal VLine-Checker — 4-color plan, vline_checker 2×2 phase
    opt_rowdot,          // Optimal Row-Dot — 2-color pair at 0/25/50/75/100%, rowdot 2×4
    opt_rowdot_aligned,  // Optimal Row-Dot with aligned dots — rowdot_aligned 2×4
    opt_rowdot_checker,  // Optimal Row-Dot, checkerboard at 50% — rowdot_checker 2×2
    knoll,              // Knoll pattern dither — N=16 plan on 4×4 Bayer (US 6,606,166 expired 2019)
    tri_tone,           // Yliluoma tri-tone — 2×2 cell, 3 colors (one 50%, two 25%)
    yliluoma1,          // Yliluoma Algorithm 1 — exhaustive pair × ratio search w/ luma threshold
    aseprite_old,       // Aseprite "old" 4×4 — hand-tuned, checker-biased
    libcaca_3x3,        // libcaca hand-tuned 3×3 dispersed dot
    libcaca_6x6,        // libcaca hand-tuned 6×6 dispersed dot
    pegasus_8x8,        // Pegasus/REXPaint 8×8 mosaic (center-biased)
    cranley_bayer,      // Bayer 8×8 with Cranley-Patterson random offset (Quilez)
    quasicrystal,       // Sum-of-cosines quasicrystal pattern (Sloan 2010)
    truchet,            // Truchet-tile threshold pattern

    // Direct Binary Search (Allebach et al. ~1992) — the perceptual-
    // optimum halftone via greedy-descent on an HVS-blurred OKLab cost.
    // Warm-start from FS, then sweep over pixels trying every palette
    // alternative, accepting any toggle that lowers cost. Far slower
    // than ED (5-30s typical) but produces the best quality reachable
    // by any per-pixel dither — every other method approximates this.
    dbs,

    // Smooth (smooth_dither.cpp): per-pixel pair + 1/16 coverage plan on
    // a Bayer layout, then coarse-to-fine blur refinement with no scan
    // direction. Built for gradients: almost no banding. Sliced and
    // strips run it through apply_smooth_post_pass.
    smooth,
};

// ---------------------------------------------------------------------------
// Dithering settings
// ---------------------------------------------------------------------------

struct Settings {
    Method method = Method::floyd_steinberg;
    float strength = 1.0f;      // 0.0 = no dithering, 1.0 = full
    float error_clamp = 0.12f;  // max error magnitude per OKLab channel
    bool serpentine = true;     // alternate scan direction (error diffusion)
};

// ---------------------------------------------------------------------------
// Dither an image to a palette, returning per-pixel palette indices.
//
// This is the primary entry point. It maps each pixel to the nearest
// palette color, using the selected dithering method to distribute
// quantization error.
//
// image:   input image (linear RGB)
// palette: palette colors (linear RGB), max 256 entries
// settings: dithering method and parameters
//
// Returns: vector of palette indices (width * height entries)
// ---------------------------------------------------------------------------

struct DitherResult {
    std::vector<std::uint8_t> indices;  // per-pixel palette index
    float total_error{};                // sum of perceptual squared error
};

DitherResult apply_smooth(const Image& image, std::span<const color_space::OKLab> palette_lab);

// Per-image precompute reused across many apply() calls with the same
// source image but different palettes (pop_search's hot loop). Built
// once outside the loop; passing a non-null pointer to apply() skips
// the per-call sRGB-encode of the source image — which is otherwise
// scalar libsystem powf(x, 1/2.4) per channel per pixel, branch-bound
// at ~5 s of pop_search wall on Apple Silicon. Currently consumed
// only by the error-diffusion path; harmless to pass to apply() under
// any other dither method (ignored).
struct PrecomputedImage {
    std::vector<Color3f> image_s;  // sRGB-encoded source, clamped to [0,1]
    std::size_t width = 0;
    std::size_t height = 0;

    // Idempotent — no-op if width/height already match the image.
    void build(const Image& image);
};

DitherResult apply(const Image& image,
                   std::span<const Color3f> palette,
                   const Settings& settings,
                   const PrecomputedImage* precomputed = nullptr);

// ---------------------------------------------------------------------------
// Returns true if the method is an ordered (non-error-diffusion) method.
// ---------------------------------------------------------------------------

constexpr bool is_ordered(Method m) noexcept {
    switch (m) {
    case Method::none:
    case Method::bayer2x2:
    case Method::bayer4x4:
    case Method::bayer8x8:
    case Method::bayer3x3:
    case Method::bayer5x5:
    case Method::bayer6x6:
    case Method::bayer7x7:
    case Method::checker:
    case Method::h2x4:
    case Method::clustered_dot:
    case Method::line2:
    case Method::line_checker:
    case Method::line4:
    case Method::line8:
    case Method::rowdot:
    case Method::rowdot_aligned:
    case Method::rowdot_checker:
    case Method::vline2:
    case Method::vline_checker:
    case Method::vline4:
    case Method::vline8:
    case Method::v4x2:
    case Method::bayer4x2:
    case Method::bayer2x4:
    case Method::halftone8x8:
    case Method::diagonal8x8:
    case Method::spiral5x5:
    case Method::hex8x8:
    case Method::hex5x5:
    case Method::blue_noise:
    case Method::void_cluster:
    case Method::cluster_noise:
    case Method::fractal16:
    case Method::aseprite_old:
    case Method::libcaca_3x3:
    case Method::libcaca_6x6:
    case Method::pegasus_8x8:
    case Method::cranley_bayer:
    case Method::quasicrystal:
    case Method::truchet:
    case Method::ign:
    case Method::ign_triangle:
    case Method::white_noise:
    case Method::r2_sequence:
    case Method::r2_triangle:
    case Method::crosshatch:
    case Method::radial:
    case Method::value_noise:
        return true;
    default:
        return false;
    }
}

// ---------------------------------------------------------------------------
// Get the raw ordered dither threshold at pixel (x, y).
// Returns value in [-0.5, 0.5]. Returns 0 for non-ordered methods.
// ---------------------------------------------------------------------------

float ordered_threshold(Method method, std::size_t x, std::size_t y);

// ---------------------------------------------------------------------------
// Error-diffusion kernel entry: distribute `weight` of the quantization
// error to the pixel offset (dx, dy) from the current one. Used by callers
// that need to run their own diffusion loop (e.g., copper mode with
// per-scanline palette swaps).
// ---------------------------------------------------------------------------

struct DiffusionEntry {
    int dx;
    int dy;
    float weight;
};

// Returns the kernel for the given error-diffusion method, or an empty
// span for ordered / none. Floyd-Steinberg, Atkinson, Sierra Lite,
// Stucki, Jarvis are supported.
std::span<const DiffusionEntry> error_diffusion_kernel(Method method);

// True if `method` is a structure-aware FS variant that needs per-pixel
// L-channel bias precomputed from the whole image.
bool needs_structure_bias(Method method);

// Precompute per-pixel L-channel bias for structure-aware FS variants.
// Empty if `method` is not a structure-aware variant. The returned vector
// is row-major, width×height, applied as `pixel.L += bias[idx]` before
// nearest-palette selection in the caller's diffusion loop.
std::vector<float> compute_structure_bias(const Image& image, Method method);

// True if `method` is the Riemersma curve dither — caller should add a
// 16-element exponential-decay error queue on top of the FS kernel.
bool needs_riemersma_queue(Method method);

// True if `method` is a Yliluoma palette-aware pattern dither — needs
// per-pixel mixing-plan construction with absolute (x, y) for the Bayer
// indexing. Use `pick_yliluoma_index` instead of routing through
// `apply()` on a 1-row sub-image (which would fix y=0 and stripe).
bool is_yliluoma(Method method);

// Methods that need a discrete palette to operate on: yliluoma family
// (palette-aware ordered) (variable scaling against the nearest palette
// pair), and DBS (sweeps palette indices). HAM modes have no STATIC
// palette but ham.cpp builds a per-pixel reachable set (SET ∪ MODIFY-
// R/G/B variants of prev) and feeds it to the same pickers, so opt-*
// and yliluoma are supported on HAM6/HAM7/HAM8 (including --sliced).
// SNES Mode 7 Direct has no palette table at all — still degenerate.
bool needs_discrete_palette(Method method);

// Per-pixel Yliluoma quantizer. Builds the 64-step mixing plan against
// `palette_lab`, sorts by luma, and picks via Bayer8 at absolute (x,y).
// `mode2` selects Yliluoma method 2 (luma-weighted distance).
std::uint8_t pick_yliluoma_index(const png2amiga::color_space::OKLab& target,
                                 std::span<const png2amiga::color_space::OKLab> palette_lab,
                                 std::size_t x,
                                 std::size_t y,
                                 bool mode2,
                                 float strength);

// Per-pixel Yliluoma 2×2-checker variant — brute-force optimal palette
// PAIR whose average matches target, picked by (x+y)&1 phase. CRT-
// friendly; phosphor + scanline blur averages adjacent pixels.
// `strength` scales how often the phase wins vs collapsing to nearest
// (1.0 = full checker, 0.0 = no visible dither).
std::uint8_t pick_opt_checker_index(const png2amiga::color_space::OKLab& target,
                                    std::span<const png2amiga::color_space::OKLab> palette_lab,
                                    std::size_t x,
                                    std::size_t y,
                                    float strength);

// Same 2-color optimal-pair pick as opt_checker, but the phase
// function is y & 1 — alternating rows. Each scanline alternates
// between the pair's darker and brighter member. Aligns with CRT
// scanline structure; no left/right asymmetry.
std::uint8_t pick_opt_line_index(const png2amiga::color_space::OKLab& target,
                                 std::span<const png2amiga::color_space::OKLab> palette_lab,
                                 std::size_t x,
                                 std::size_t y,
                                 float strength);

// 4-color greedy plan on a 2×2 cell, indexed by the line_checker
// threshold matrix — row-major dominant with a subtle column shift
// inside each row. Produces a 4-tone line-tinted pattern, not a
// 2-tone line.
std::uint8_t pick_opt_line_checker_index(const png2amiga::color_space::OKLab& target,
                                         std::span<const png2amiga::color_space::OKLab> palette_lab,
                                         std::size_t x,
                                         std::size_t y,
                                         float strength);

// Two-color pair at one of five levels (0, 25, 50, 75, 100% of the
// partner), laid out on the rowdot 2×4 rank matrix: 25% = dotted rows
// between solid rows, 50% = alternating solid rows, 75% = the 25%
// pattern with the colors swapped. The pair is anchored on the nearest
// color; strength penalizes partner distance as in opt_line.
std::uint8_t pick_opt_rowdot_index(const png2amiga::color_space::OKLab& target,
                                   std::span<const png2amiga::color_space::OKLab> palette_lab,
                                   std::size_t x,
                                   std::size_t y,
                                   float strength);

// Same as pick_opt_rowdot_index with the dots aligned column-wise
// (rows 2-3 of the rank matrix equal rows 0-1).
std::uint8_t pick_opt_rowdot_aligned_index(
    const png2amiga::color_space::OKLab& target,
    std::span<const png2amiga::color_space::OKLab> palette_lab,
    std::size_t x,
    std::size_t y,
    float strength);

// Same as pick_opt_rowdot_index with a 1x1 checkerboard at 50% (aligned
// dots at 25/75%, so the levels nest; a 2×2 tile).
std::uint8_t pick_opt_rowdot_checker_index(
    const png2amiga::color_space::OKLab& target,
    std::span<const png2amiga::color_space::OKLab> palette_lab,
    std::size_t x,
    std::size_t y,
    float strength);

// Same as pick_opt_line_index but phase = (x & 1) instead of (y & 1).
// Produces a vertical-stripe pattern (column-dominant) — visually
// preferred on tall pixels (hires modes) and orthogonal to the
// CRT-scanline-friendly horizontal version.
std::uint8_t pick_opt_vline_index(const png2amiga::color_space::OKLab& target,
                                  std::span<const png2amiga::color_space::OKLab> palette_lab,
                                  std::size_t x,
                                  std::size_t y,
                                  float strength);

// Same as pick_opt_line_checker_index but uses vline_checker_mat so
// the dominance axis is columns (not rows) with a subtle row shift.
std::uint8_t pick_opt_vline_checker_index(
    const png2amiga::color_space::OKLab& target,
    std::span<const png2amiga::color_space::OKLab> palette_lab,
    std::size_t x,
    std::size_t y,
    float strength);

// Per-pixel Knoll pattern dither (Photoshop's "Pattern", US patent
// 6,606,166 expired 2019). N=16 greedy mixing plan on a 4×4 Bayer cell.
std::uint8_t pick_knoll_index(const png2amiga::color_space::OKLab& target,
                              std::span<const png2amiga::color_space::OKLab> palette_lab,
                              std::size_t x,
                              std::size_t y,
                              float strength);

// Tri-tone — Yliluoma's named 2×2 / 3-color preset. One palette entry
// at 50% (Bayer cells 0 and 1) plus two more at 25% each (cells 2 and
// 3). Implemented as a 4-step greedy plan with palette repeats allowed,
// indexed by Bayer 2×2.
std::uint8_t pick_tri_tone_index(const png2amiga::color_space::OKLab& target,
                                 std::span<const png2amiga::color_space::OKLab> palette_lab,
                                 std::size_t x,
                                 std::size_t y,
                                 float strength);

// ---------------------------------------------------------------------------
// Direct Binary Search post-pass refinement for tiled-palette modes
// (sliced per-line, strips per-strip). The base sliced/strips encoder has
// already filled `indices` with an initial assignment; DBS sweeps
// each pixel and tries every candidate in that pixel's effective
// palette (looked up via `palette_for_pixel(x, y)`). Accepts any
// toggle that lowers the HVS-blurred OKLab cost.
//
// This complements the global-palette `Method::dbs` path in apply()
// by delegating palette resolution to the caller — so sliced/strips can
// supply per-row or per-strip palette spans without the DBS code
// needing to know about sliced/strips layout.
// ---------------------------------------------------------------------------

using PalettePerPixel =
    std::function<std::span<const png2amiga::color_space::OKLab>(std::size_t x, std::size_t y)>;

// Bit i set: palette index i may be used at (x, y). Indices 64+ are
// always allowed.
using AllowedPerPixel = std::function<std::uint64_t(std::size_t x, std::size_t y)>;

// `allowed`, when set, keeps each pixel off indices it may not use
// (Strips' boundary pixels).
void apply_dbs_post_pass(const Image& image,
                         std::vector<std::uint8_t>& indices,  // in/out, size w*h
                         const PalettePerPixel& palette_for_pixel,
                         const AllowedPerPixel& allowed = {},
                         int max_sweeps = 8);

// Smooth for tiled-palette modes: replaces `indices` with a Smooth dither
// in which each pixel indexes palette_for_pixel(x, y). Pixels whose spans
// share data and size share a palette; neighbours on different palettes
// only swap colours both palettes hold. `allowed`, when set, keeps each
// pixel off indices it may not use.
void apply_smooth_post_pass(const Image& image,
                            std::vector<std::uint8_t>& indices,  // out, size w*h
                            const PalettePerPixel& palette_for_pixel,
                            const AllowedPerPixel& allowed = {});

// The tiled-palette refinement for `method`: DBS or Smooth.
bool has_post_pass(Method method);
void apply_post_pass(Method method,
                     const Image& image,
                     std::vector<std::uint8_t>& indices,
                     const PalettePerPixel& palette_for_pixel,
                     const AllowedPerPixel& allowed = {});

// ---------------------------------------------------------------------------
// diffuse_raw_buffer — single source of truth for per-pixel error-diffusion
// scaffolding across all "raw buffer" mode pipelines (HAM, EHB+sliced, copper,
// strips, SNES Mode 7, EHB main path). Owns:
//
//   • input → OKLab conversion
//   • serpentine scan
//   • structure-aware bias map (Laplacian / contrast / Zhou-Fang)
//   • Riemersma 16-element exponential-decay queue
//   • Ostromoukhov 0.6 + 0.8·threshold variable kernel scaling
//   • Ordered dither L/a/b threshold offsets (0.15 / 0.03 / 0.03)
//   • Error-clamping per OKLab channel
//
// The picker is the only mode-specific piece. It is invoked once per
// pixel with the *adjusted* target Lab (bias + error feedback + ordered
// offsets already applied) and returns the chosen output Lab plus, for
// Ostromoukhov, the near/far threshold ratio. Side effects (writing
// indices, raw bytes, HAM ops) are the picker's responsibility.
//
// Returns the accumulated squared OKLab error (sum of |source−chosen|²),
// useful for PSNR-style metrics. Caller pays for the structure-bias and
// Riemersma queue precompute.
// ---------------------------------------------------------------------------

struct PickResult {
    color_space::OKLab chosen_lab;
    // Used only for Method::floyd_steinberg: sqrt(best)/(sqrt(best)+sqrt(2nd))
    // ∈ [0, 0.5]. Pickers without a meaningful "second nearest" (raw grid
    // snap, HAM ops) leave this at 0.5 → unit kernel scale.
    float ostro_threshold = 0.5f;
    // Optional: sRGB of chosen_lab, exactly
    // linear_to_srgb(oklab_to_linear(chosen_lab)).clamped(), for pickers that
    // cache it per palette entry. Null = computed per pixel.
    const Color3f* chosen_srgb = nullptr;
};

using PixelPicker =
    std::function<PickResult(const color_space::OKLab& target, std::size_t x, std::size_t y)>;

// reverse_start flips the initial direction of a serpentine diffusion
// scan. Pickers still receive original image coordinates.
float diffuse_raw_buffer(const Image& image,
                         const Settings& settings,
                         const PixelPicker& pick,
                         bool reverse_start = false);

// diffuse_raw_buffer one row at a time. DiffuseRows holds the per-image
// setup (kernel, bias map, Riemersma weights, optionally the source in OKLab
// and sRGB); DiffuseState holds what carries from row to row. A copy of the
// state taken before row y resumes the scan there with the same result.
// diffuse_raw_buffer is start() + row(0..h-1).
//
// DiffuseSource: the per-pixel source conversions of an image, for callers
// that scan the same pixels many times.
struct DiffuseSource {
    std::size_t width = 0;
    std::vector<color_space::OKLab> lab;  // linear_to_oklab(pixel)
    std::vector<Color3f> srgb;            // linear_to_srgb(pixel).clamped()
};
DiffuseSource diffuse_source(const Image& image);

struct DiffuseState {
    std::vector<Color3f> err_s;
    std::vector<color_space::OKLab> err_lab;
    std::array<Color3f, 16> riem_queue{};
    std::size_t riem_head = 0;
    float total_error = 0.0f;
};

class DiffuseRows {
public:
    // `image`, `settings` and `source` must outlive this object. `source`,
    // if given, holds the conversions of `image`'s pixels, image row y being
    // source row first_row + y.
    DiffuseRows(const Image& image,
                const Settings& settings,
                const DiffuseSource* source = nullptr,
                std::size_t first_row = 0);
    DiffuseRows(const DiffuseRows&) = delete;
    DiffuseRows& operator=(const DiffuseRows&) = delete;
    DiffuseState start() const;
    void row(DiffuseState& st,
             std::size_t y,
             const PixelPicker& pick,
             bool reverse_start = false) const;
    bool diffuses() const { return is_diff_; }
    // Copies into `out` the part of `st` that rows y.. still read: error
    // rows y .. y+reach-1 (rows below are still zero, rows above are done),
    // the Riemersma queue and the total.
    void save(const DiffuseState& st, std::size_t y, DiffuseState& out) const;
    // Makes `st` (whatever it held) the state `saved` was saved from at y.
    void restore(const DiffuseState& saved, std::size_t y, DiffuseState& st) const;

private:
    static constexpr std::size_t kRiemQueue = 16;
    const Image* image_;
    const Settings* settings_;
    std::size_t w_;
    std::size_t h_;
    bool is_ord_{};
    bool is_diff_{};
    bool needs_riem_{};
    bool is_oklab_{};
    std::span<const DiffusionEntry> kernel_;
    std::size_t reach_ = 0;  // rows below the current one the kernel writes
    std::vector<float> bias_map_;
    std::array<float, kRiemQueue> riem_weights_{};
    const color_space::OKLab* src_lab_ = nullptr;  // row 0 of the image
    const Color3f* src_s_ = nullptr;
};

// Per-cell mirrored 3×3 error diffusion for tile / character modes. Each
// cell_w×cell_h cell is diffused on its own inside a 3W×3H buffer whose
// centre is the cell and whose 8 neighbours are its mirror reflections
// (h-flip left/right, v-flip top/bottom, both on corners). Identical
// source cells therefore produce identical index patterns, so tile
// dedup survives dithering. `palette_for_cell(cell)` gives the cell's
// candidate colors (row-major cell index); entries below `k_min` are
// never picked. Writes the centre indices into `indices` (W×H, row-major)
// and returns the summed diffusion error over every 3W×3H buffer.
using CellPalette =
    std::function<std::span<const png2amiga::color_space::OKLab>(std::size_t cell)>;
float diffuse_cells_mirrored(const Image& image,
                             const Settings& settings,
                             std::size_t cell_w,
                             std::size_t cell_h,
                             std::size_t k_min,
                             const CellPalette& palette_for_cell,
                             std::vector<std::uint8_t>& indices);

// True if `method` actually performs error diffusion (has an FS-style
// kernel and isn't an ordered or palette-aware family). Centralised
// because the same 4-clause expression
//   method != none && !is_ordered(m) && !is_yliluoma(m) && !kernel.empty()
// previously appeared verbatim in copper.cpp / scap.cpp / main.cpp /
// api.cpp / ham.cpp — drifting independently when methods were added.
bool uses_error_diffusion(Method method);

// Pick a palette index for a target Lab using the right strategy:
//   • yliluoma family → pick_yliluoma_family_index
//   • everything else → nearest neighbor with second-nearest tracked
//     for ostromoukhov's variable scaling
// `k_min` skips reserved entries (e.g. transparent color 0 in DPF/EHB).
// Out-param `chosen_lab` is the picked palette color. Returns the
// ostromoukhov threshold (sb / (sb+ss) for nearest pair, 0.5 for
// yliluoma — i.e. unit kernel scale).
//
// Replaces the duplicate 25-line if(yli)/else(nearest+second) blocks
// in api.cpp / copper.cpp / scap.cpp×2 / main.cpp.
float pick_palette_index_with_ostro(Method method,
                                    const png2amiga::color_space::OKLab& target,
                                    std::span<const png2amiga::color_space::OKLab> palette_lab,
                                    std::size_t x,
                                    std::size_t y,
                                    float strength,
                                    std::size_t k_min,
                                    std::size_t& chosen_index,
                                    png2amiga::color_space::OKLab& chosen_lab);

// The index pick_palette_index_with_ostro picks for a non-Yliluoma method
// (nearest entry from k_min on, first on ties), without the second-nearest
// distance it also needs for the threshold.
std::size_t nearest_palette_index(const png2amiga::color_space::OKLab& target,
                                  std::span<const png2amiga::color_space::OKLab> palette_lab,
                                  std::size_t k_min = 0);

// Dispatch helper for the yliluoma family — picks the right
// per-pixel quantizer (opt_checker/opt_line/opt_line_checker/knoll/
// tri_tone/yliluoma1/yliluoma/yliluoma2) based on `method`.
//
// Caller must check `is_yliluoma(method)` first; passing a non-yliluoma
// method falls back to plain yliluoma alg-2 greedy. Replaces the
// 8-case switch that was duplicated in copper.cpp / scap.cpp /
// ham.cpp / main.cpp / api.cpp.
std::uint8_t pick_yliluoma_family_index(Method method,
                                        const png2amiga::color_space::OKLab& target,
                                        std::span<const png2amiga::color_space::OKLab> palette_lab,
                                        std::size_t x,
                                        std::size_t y,
                                        float strength);

// Yliluoma Algorithm 1 — exhaustive search over (Color1, Color2, ratio)
// triples. For each unique palette pair (i ≤ j) and each ratio r in
// {1, 2, …, N-1} (N=16 cell area on a 4×4 Bayer), score the linear mix
// against target; pick the best triple. A luminance-difference cutoff
// trims the pair list ("Improvement to Algorithm 1") so the search
// stays tractable on 32+ color palettes.
std::uint8_t pick_yliluoma1_index(const png2amiga::color_space::OKLab& target,
                                  std::span<const png2amiga::color_space::OKLab> palette_lab,
                                  std::size_t x,
                                  std::size_t y,
                                  float strength);

// ----------------------------------------------------------------------
// Canonical string ↔ Method registry.
//
// One source of truth for the dither name table. Previously this lived
// in three places — main.cpp's parse_dither_method, main.cpp's two
// method_to_name functions, and api.cpp's parse_dither — and adding a
// new method silently broke at any of them that wasn't updated. The
// vline / vline-checker miss landed because api.cpp's parse_dither is
// an `if`-chain, not a switch, so the compiler couldn't flag the
// missing entries.
//
// `method_name` returns the canonical CLI / option string for `m`
// (matches the historical names exactly). `parse_method_or_null` is
// the lookup half — empty optional on unknown name. Both walk the same
// constexpr-defined table; the only error policy difference between
// main.cpp (returns Result) and api.cpp (falls back to FS) is the
// wrapper's choice.
//
// To add a new method: add a single row to `kMethodNames` in dither.cpp
// and everything else picks it up automatically.
std::string_view method_name(Method m) noexcept;
std::optional<Method> parse_method_or_null(std::string_view s) noexcept;

}  // namespace png2amiga::dither
