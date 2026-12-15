#include "ham.hpp"
#include "color_space.hpp"
#include "dither.hpp"
#include "palette.hpp"
#include "palette_locks.hpp"
#include "pipeline.hpp"
#include "quantize.hpp"
#include "quantize_metal.hpp"
#include "ssimulacra2.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <mutex>
#include <thread>
#include <vector>

namespace png2amiga::ham {

// SRGBColor / HamPixelResult / HamPrecomp / encode_ham_pixel are
// declared in ham.hpp. Their definitions live in this TU.
SRGBColor linear_to_srgb8(Color3f c) {
    auto srgb = color_space::linear_to_srgb(c).clamped();
    return {
        static_cast<std::uint8_t>(std::lround(srgb.r * 255.0f)),
        static_cast<std::uint8_t>(std::lround(srgb.g * 255.0f)),
        static_cast<std::uint8_t>(std::lround(srgb.b * 255.0f)),
    };
}

Color3f srgb8_to_linear(SRGBColor c) {
    return color_space::srgb_u8_to_linear(c.r, c.g, c.b);
}

// HamPrecomp definition (declared in ham.hpp).
Color3f ordered_dither_target(
    Color3f c, dither::Method method, std::size_t x, std::size_t y, float strength) {
    auto lab = color_space::linear_to_oklab(c);
    float threshold = dither::ordered_threshold(method, x, y);
    lab.L += threshold * strength * 0.15f;
    lab.a += threshold * strength * 0.03f;
    lab.b += threshold * strength * 0.03f;
    auto linear = color_space::oklab_to_linear(lab);
    return {
        std::clamp(linear.r, 0.0f, 1.0f),
        std::clamp(linear.g, 0.0f, 1.0f),
        std::clamp(linear.b, 0.0f, 1.0f),
    };
}

HamPrecomp::HamPrecomp(std::span<const Color3f> palette, std::size_t db)
    : data_bits(db), num_data_values(std::size_t{1} << db) {
    palette_lab.resize(palette.size());
    for (std::size_t i = 0; i < palette.size(); ++i)
        palette_lab[i] = color_space::linear_to_oklab(palette[i]);
    expand_lut.resize(num_data_values);
    for (std::size_t v = 0; v < num_data_values; ++v)
        expand_lut[v] = expand_to_8bit(static_cast<std::uint8_t>(v), db);
}

namespace {

// ===========================================================================
using OKLab = color_space::OKLab;

// ===========================================================================
// Error diffusion kernels (same as dither.cpp)
// ===========================================================================

// Error-diffusion kernels live in dither.cpp; HAM uses
// dither::uses_error_diffusion to gate its pre-dither pass.

// ===========================================================================
// HAM encoding core (generic for any data_bits)
//
// For each scanline, we process pixels left to right. At each pixel we
// choose the operation (set palette color, or modify R/G/B) that produces
// the color closest to the target.
//
// The "previous pixel color" state carries across the scanline. At the
// start of each scanline it resets to the background color (palette[0]).
// ===========================================================================

// ---------------------------------------------------------------------------
// Generic HAM pixel encoding (greedy)
//
// Works for any data_bits (2-6). The value space is:
//   - 2^data_bits SET operations (palette index)
//   - 3 * 2^data_bits MODIFY operations (R, G, B channels)
// ---------------------------------------------------------------------------

// Encode a HAM value: combine control bits and data bits.
// HAM6 (6 planes): control in bits 5-4 (top 2), data in bits 3-0
// Standard Amiga HAM convention: control bits live in the TOP 2 bits of
// the encoded value (i.e. the highest-numbered bitplanes), data in the
// remaining low bits. Holds for HAM6 (planes 4-5 control, 0-3 data) and
// HAM8 (planes 6-7 control, 0-5 data) — the chip and every standard
// reader (DPaint, ViewTek, RECOIL) interpret it this way.
constexpr std::uint8_t make_ham_value(std::uint8_t control,
                                      std::uint8_t data,
                                      std::size_t data_bits) noexcept {
    return static_cast<std::uint8_t>((control << data_bits) | data);
}

// Extract control and data from a HAM value (inverse of make_ham_value):
// control = top 2 bits, data = low data_bits bits. Same convention for
// HAM6 (data_bits=4) and HAM8 (data_bits=6).
constexpr std::pair<std::uint8_t, std::uint8_t> split_ham_value(std::uint8_t value,
                                                                std::size_t data_bits) noexcept {
    auto data_mask = static_cast<std::uint8_t>((1u << data_bits) - 1u);
    return {static_cast<std::uint8_t>(value >> data_bits),
            static_cast<std::uint8_t>(value & data_mask)};
}

// HAM op-selection scorers. Two metrics are compiled in:
// - sRGB-MSE: matches our reported PSNR metric and HAM hardware
//   semantics (per-channel sRGB DAC). Default. +0.5..+1 dB headline.
// - OKLab²: perceptually uniform. Better on banded/HDR content
//   (chuck31 is +3.5 OKLab-dB better here) at the cost of PSNR.
//
// Both score functions return values scaled to OKLab²-magnitude so
// cumulative_error and refine_triple's skip_threshold_per_pixel are
// commensurate across both metrics.
//
// Selection is compile-time per encode_scanline_* call via a HamMetric
// template parameter — `if constexpr` eliminates the branch entirely
// from the hot inner loop. Caller dispatches once per scanline.
inline float score_srgb_mse(SRGBColor a, SRGBColor b) {
    int dr = static_cast<int>(a.r) - static_cast<int>(b.r);
    int dg = static_cast<int>(a.g) - static_cast<int>(b.g);
    int db = static_cast<int>(a.b) - static_cast<int>(b.b);
    return static_cast<float>(dr * dr + dg * dg + db * db) * (1.0f / 65536.0f);
}

inline float score_oklab2(const OKLab& a, const OKLab& b) {
    float dL = a.L - b.L;
    float da = a.a - b.a;
    float db_ = a.b - b.b;
    return color_space::fma_dist_sq(dL, da, db_);
}

template<HamMetric M>
HamPixelResult encode_ham_pixel_t(SRGBColor prev,
                                  Color3f target,
                                  const HamPrecomp& pre,
                                  std::span<const SRGBColor> base_srgb) {

    auto data_bits = pre.data_bits;

    HamPixelResult best;
    best.error = std::numeric_limits<float>::max();

    auto target_srgb = linear_to_srgb8(target);
    [[maybe_unused]] OKLab target_lab;
    if constexpr (M == HamMetric::oklab2) target_lab = color_space::linear_to_oklab(target);

    auto score = [&](SRGBColor out, std::size_t pal_idx_for_set, bool is_set) -> float {
        if constexpr (M == HamMetric::srgb_mse) {
            (void)pal_idx_for_set;
            (void)is_set;
            return score_srgb_mse(target_srgb, out);
        } else {
            if (is_set) return score_oklab2(target_lab, pre.palette_lab[pal_idx_for_set]);
            return score_oklab2(target_lab, color_space::linear_to_oklab(srgb8_to_linear(out)));
        }
    };

    // Option 1: SET palette color (control = 00)
    for (std::size_t i = 0; i < base_srgb.size(); ++i) {
        float err = score(base_srgb[i], i, true);
        if (err < best.error) {
            best.error = err;
            best.value = make_ham_value(0b00, static_cast<std::uint8_t>(i), data_bits);
            best.result_color = base_srgb[i];
        }
    }

    // Option 2: MODIFY BLUE (control = 01)
    {
        auto b_data = reduce_to_bits(target_srgb.b, data_bits);
        auto b8 = pre.expand_lut[b_data];
        SRGBColor modified{prev.r, prev.g, b8};
        float err = score(modified, 0, false);
        if (err < best.error) {
            best.error = err;
            best.value = make_ham_value(0b01, b_data, data_bits);
            best.result_color = modified;
        }
    }

    // Option 3: MODIFY RED (control = 10)
    {
        auto r_data = reduce_to_bits(target_srgb.r, data_bits);
        auto r8 = pre.expand_lut[r_data];
        SRGBColor modified{r8, prev.g, prev.b};
        float err = score(modified, 0, false);
        if (err < best.error) {
            best.error = err;
            best.value = make_ham_value(0b10, r_data, data_bits);
            best.result_color = modified;
        }
    }

    // Option 4: MODIFY GREEN (control = 11)
    {
        auto g_data = reduce_to_bits(target_srgb.g, data_bits);
        auto g8 = pre.expand_lut[g_data];
        SRGBColor modified{prev.r, g8, prev.b};
        float err = score(modified, 0, false);
        if (err < best.error) {
            best.error = err;
            best.value = make_ham_value(0b11, g_data, data_bits);
            best.result_color = modified;
        }
    }

    return best;
}

// Backward-compat non-templated wrapper (defaults to sRGB-MSE).
inline HamPixelResult encode_ham_pixel_impl(SRGBColor prev,
                                            Color3f target,
                                            const HamPrecomp& pre,
                                            std::span<const SRGBColor> base_srgb,
                                            HamMetric metric = HamMetric::srgb_mse) {
    if (metric == HamMetric::oklab2)
        return encode_ham_pixel_t<HamMetric::oklab2>(prev, target, pre, base_srgb);
    return encode_ham_pixel_t<HamMetric::srgb_mse>(prev, target, pre, base_srgb);
}

// ---------------------------------------------------------------------------
// Palette-aware ordered dithering for HAM modes
//
// The opt-* / yliluoma family picks a palette index by ranking pair (or
// plan) averages against a target — they want a discrete candidate set,
// not a scalar threshold bias. HAM has no static palette but it does have
// a per-pixel reachable set: base[0..N) ∪ MODIFY-R(d)/G(d)/B(d) of the
// previous output pixel for each data value d. Building that set and
// feeding it to the existing dither::pick_* primitives is exactly what
// ham_convert (mrsebe) calls "Checks (lines-mixed, optimal)" for HAM6.
//
// Cost per pixel: |candidates|² for the O(N²) pair search. HAM6 → 64²
// ≈ 4K ops, HAM8 → 256² ≈ 65K ops. Per scanline at HAM6/320 that's ~1.3M
// ops — cheap compared with the DP beam search the non-dithered path
// runs.
// ---------------------------------------------------------------------------

// Per-thread scratch for the candidate enumerator: OKLab + parallel HAM
// code + sRGB-output arrays. Sized once to base + 3 × num_data_values
// (HAM6 → 64, HAM8 → 256) and reused across rows by each worker.
struct HamCandidateScratch {
    std::vector<OKLab> lab;
    std::vector<SRGBColor> srgb;
    std::vector<std::uint8_t> code;
    void resize(std::size_t n) {
        if (lab.size() != n) {
            lab.resize(n);
            srgb.resize(n);
            code.resize(n);
        }
    }
};

// Fill `s` with the full reachable HAM candidate set given the previous
// output pixel `prev`. SET candidates first (indices [0, base.size())),
// then MODIFY-B / MODIFY-R / MODIFY-G runs of `num_data_values` each.
// Layout is fixed so the parallel `code` array can be derived once and
// reused across pixels with only the MODIFY-* sRGB entries changing.
inline void enumerate_ham_candidates(SRGBColor prev,
                                     const HamPrecomp& pre,
                                     std::span<const SRGBColor> base_srgb,
                                     HamCandidateScratch& s) {
    const std::size_t db = pre.data_bits;
    const std::size_t nd = pre.num_data_values;
    const std::size_t n_base = base_srgb.size();
    s.resize(n_base + 3 * nd);

    for (std::size_t i = 0; i < n_base; ++i) {
        s.lab[i] = pre.palette_lab[i];
        s.srgb[i] = base_srgb[i];
        s.code[i] = make_ham_value(0b00, static_cast<std::uint8_t>(i), db);
    }
    auto fill_modify = [&](std::size_t off, std::uint8_t ctrl, auto channel) {
        for (std::size_t d = 0; d < nd; ++d) {
            auto v8 = pre.expand_lut[d];
            SRGBColor c = channel(prev, v8);
            s.srgb[off + d] = c;
            s.lab[off + d] = color_space::linear_to_oklab(srgb8_to_linear(c));
            s.code[off + d] = make_ham_value(ctrl, static_cast<std::uint8_t>(d), db);
        }
    };
    fill_modify(n_base + 0 * nd, 0b01, [](SRGBColor p, std::uint8_t v) {
        return SRGBColor{p.r, p.g, v};
    });
    fill_modify(n_base + 1 * nd, 0b10, [](SRGBColor p, std::uint8_t v) {
        return SRGBColor{v, p.g, p.b};
    });
    fill_modify(n_base + 2 * nd, 0b11, [](SRGBColor p, std::uint8_t v) {
        return SRGBColor{p.r, v, p.b};
    });
}

// Dispatch a yliluoma-family palette-aware picker on the given candidate
// span. Mirrors dither.cpp's is_yliluoma() coverage 1:1.
inline std::uint8_t dispatch_palette_aware_pick(dither::Method method,
                                                const OKLab& target,
                                                std::span<const OKLab> cand_lab,
                                                std::size_t x,
                                                std::size_t y,
                                                float strength) {
    using M = dither::Method;
    switch (method) {
    case M::opt_checker:       return dither::pick_opt_checker_index(target, cand_lab, x, y, strength);
    case M::opt_line:          return dither::pick_opt_line_index(target, cand_lab, x, y, strength);
    case M::opt_line_checker:  return dither::pick_opt_line_checker_index(target, cand_lab, x, y, strength);
    case M::opt_vline:         return dither::pick_opt_vline_index(target, cand_lab, x, y, strength);
    case M::opt_vline_checker: return dither::pick_opt_vline_checker_index(target, cand_lab, x, y, strength);
    case M::opt_rowdot:        return dither::pick_opt_rowdot_index(target, cand_lab, x, y, strength);
    case M::opt_rowdot_aligned: return dither::pick_opt_rowdot_aligned_index(target, cand_lab, x, y, strength);
    case M::opt_rowdot_checker: return dither::pick_opt_rowdot_checker_index(target, cand_lab, x, y, strength);
    case M::yliluoma:          return dither::pick_yliluoma_index(target, cand_lab, x, y, /*mode2=*/false, strength);
    case M::yliluoma2:         return dither::pick_yliluoma_index(target, cand_lab, x, y, /*mode2=*/true,  strength);
    case M::yliluoma1:         return dither::pick_yliluoma_index(target, cand_lab, x, y, /*mode2=*/false, strength);
    case M::knoll:             return dither::pick_knoll_index(target, cand_lab, x, y, strength);
    case M::tri_tone:          return dither::pick_tri_tone_index(target, cand_lab, x, y, strength);
    default:                   return 0;  // unreachable — caller gates on is_yliluoma()
    }
}

// Per-scanline HAM encoder driven by a palette-aware ordered dither.
// At each pixel: enumerate the reachable set (SET + MODIFY-{R,G,B}),
// pair-pick against it, emit the picked code, advance prev. Sequential
// within a row (HAM's prev-pixel dependency) but rows are independent —
// caller parallelizes over rows the same way the non-dithered path does.
ScanlineResult encode_scanline_ham_pal_aware(std::span<const Color3f> target_row,
                                             SRGBColor start_color,
                                             const HamPrecomp& pre,
                                             std::span<const SRGBColor> base_srgb,
                                             dither::Method method,
                                             float strength,
                                             std::size_t y) {
    thread_local HamCandidateScratch scratch;
    const std::size_t w = target_row.size();
    std::vector<std::uint8_t> values(w);
    float total_err = 0.0f;
    SRGBColor prev = start_color;
    for (std::size_t x = 0; x < w; ++x) {
        enumerate_ham_candidates(prev, pre, base_srgb, scratch);
        auto target_lab = color_space::linear_to_oklab(target_row[x]);
        std::span<const OKLab> cand_lab{scratch.lab.data(), scratch.lab.size()};
        auto idx = dispatch_palette_aware_pick(method, target_lab, cand_lab, x, y, strength);
        if (idx >= scratch.code.size()) idx = 0;  // defensive — shouldn't happen
        values[x] = scratch.code[idx];
        prev = scratch.srgb[idx];
        total_err += score_oklab2(target_lab, scratch.lab[idx]);
    }
    return {std::move(values), total_err};
}

// Per-strip variant for sliced/strips HAM. Strip lookup `strip_for_x[x]`
// selects which (pre, base_srgb) pair applies at column x; everything
// else mirrors the single-palette encoder above. HAM's prev-pixel state
// crosses strip boundaries unchanged — the chip's MODIFY ops act on the
// last output pixel regardless of which palette register was active.
ScanlineResult encode_scanline_ham_pal_aware_per_strip_impl(
    std::span<const Color3f> target_row,
    SRGBColor start_color,
    std::span<const HamPrecomp> pres,
    std::span<const std::span<const SRGBColor>> base_srgbs,
    std::span<const std::uint16_t> strip_for_x,
    dither::Method method,
    float strength,
    std::size_t y) {

    thread_local HamCandidateScratch scratch;
    const std::size_t w = target_row.size();
    std::vector<std::uint8_t> values(w);
    float total_err = 0.0f;
    SRGBColor prev = start_color;
    for (std::size_t x = 0; x < w; ++x) {
        std::size_t s = (x < strip_for_x.size()) ? strip_for_x[x] : 0;
        if (s >= pres.size()) s = 0;
        enumerate_ham_candidates(prev, pres[s], base_srgbs[s], scratch);
        auto target_lab = color_space::linear_to_oklab(target_row[x]);
        std::span<const OKLab> cand_lab{scratch.lab.data(), scratch.lab.size()};
        auto idx = dispatch_palette_aware_pick(method, target_lab, cand_lab, x, y, strength);
        if (idx >= scratch.code.size()) idx = 0;
        values[x] = scratch.code[idx];
        prev = scratch.srgb[idx];
        total_err += score_oklab2(target_lab, scratch.lab[idx]);
    }
    return {std::move(values), total_err};
}

// ---------------------------------------------------------------------------
// Choose a base palette for HAM from the image
// ---------------------------------------------------------------------------

Palette choose_ham_palette(const Image& image,
                           std::size_t num_colors,
                           amiga::Chipset chipset,
                           int palette_diversity,
                           std::string_view quantizer) {
    // Quantizer selection:
    //   - explicit "pnn": PNN agglomerative in OKLab
    //   - explicit "median-cut" / "fast": median-cut + k-means
    //   - empty / auto: PNN for AGA (HAM8), median-cut otherwise.
    //     Benchmarks showed PNN wins ~10-13% on HAM8 across fantasy/photo/
    //     space3 but regresses on HAM6 OCS, so only opt in for AGA.
    // Pick base-palette quantizer via the central resolver. HAM's
    // base is unusual: pixels are reached via SET + MODIFY ops, so
    // the base just needs well-distributed anchors, not a covering
    // palette. resolve_algorithm() returns PNN for AGA HAM and
    // median-cut for OCS HAM by default; user can override via
    // --quantizer.
    auto ham_mode = (chipset == amiga::Chipset::aga) ? amiga::Mode::ham8 : amiga::Mode::ham6;
    auto algo = quantize::resolve_algorithm(ham_mode, chipset, quantizer);
    bool is_ocs = (chipset != amiga::Chipset::aga);

    auto run_quantizer = [&](std::size_t k) -> Result<Palette> {
        Palette p;
        switch (algo) {
        case quantize::Algorithm::pnn:
            p = quantize::pnn_quantize(image.pixels(),
                                       k,
                                       /*palette_diversity=*/0);
            break;
        case quantize::Algorithm::gpu_restart: {
            auto r = quantize::gpu_restart_quantize(image,
                                                    k,
                                                    /*restarts=*/32,
                                                    /*iterations=*/20);
            if (r)
                p = std::move(*r);
            else
                p = quantize::pnn_quantize(image.pixels(),
                                           k,
                                           /*palette_diversity=*/0);
            break;
        }
        case quantize::Algorithm::ocs_bruteforce:
        case quantize::Algorithm::median_cut:
        default:
            p = quantize::median_cut(image.pixels(),
                                     k,
                                     /*palette_diversity=*/0);
            break;
        }
        if (is_ocs) {
            for (auto& c : p.colors)
                c = palette::quantize_to_ocs(c);
        }
        if (palette_diversity > 0) {
            quantize::diversify_palette(p, image.pixels(), palette_diversity, is_ocs);
        }
        return p;
    };
    auto kfirst = (num_colors > 1) ? num_colors - 1 : std::size_t{1};
    auto pal_r = palette_locks::two_pass_quantize(
        run_quantizer, kfirst, num_colors, /*lock_color0=*/true);
    Palette pal = pal_r ? std::move(*pal_r) : Palette{};
    palette_locks::finalize_palette(pal.colors,
                                    num_colors,
                                    /*lock_color0=*/true);
    return pal;
}

// ===========================================================================
// DP beam search encoder (generic)
//
// Instead of greedily picking the locally best operation at each pixel,
// we maintain a "beam" of candidate states. At each pixel position, we
// expand every beam state by all possible HAM operations, compute the
// new cumulative error, and keep only the top beam_width states.
// ===========================================================================

struct BeamState {
    SRGBColor color;           // output sRGB color after this pixel
    float cumulative_error;    // total error from scanline start up to here
    std::uint8_t ham_value;    // the HAM value chosen at the current pixel
    std::uint16_t parent_idx;  // index into previous beam's state array
};

// Per-thread scratch buffers for the HAM scanline encoders. Profiling
// (AMDuProf, MSVC build) attributed ~12.6 GCYC across vector destructor
// (`<lambda_1>` of `Color3f*`) + `_Value_init_tag` zero-init at the top of
// the profile — that was per-scanline std::vector construction in
// encode_scanline_dp_t / encode_scanline_dp_per_strip_t / refine_triple_t /
// refine_triple_per_strip_t. Reusing thread_local buffers (capacity stays
// across rows; only size shrinks/grows) eliminates the alloc churn.
//
// Each worker thread gets its own instance via thread_local; no locking
// needed. Sized lazily — first call grows to the row width, subsequent
// rows reuse without reallocation.
// (err, idx) pair for prune_beam's index-based partial_sort. 8 bytes vs
// 12-byte BeamState — partial_sort moves these instead of swapping
// BeamStates, then a final gather builds the output beam. Cuts byte
// movement during the sort by ~33% and improves L1 locality on the
// comparator's input.
struct ErrIdx {
    float err;
    std::uint32_t idx;
};

// Named comparator for nth_element / heap ops. A free struct with
// operator() is more reliably inlined by MSVC than an inline lambda
// passed by template arg — AMDuProf showed the lambda's call site
// taking 48 % of HAM6+strips CPU as `_Partition_by_pivot_unchecked
// <…lambda_1>`; named struct lets the compiler see the comparator
// is pure.
struct ErrIdxLess {
    bool operator()(const ErrIdx& a, const ErrIdx& b) const noexcept { return a.err < b.err; }
};

// Replace heap[0] with `new_val` and restore the max-heap invariant
// via a single sift-down. Replacing the prior `std::pop_heap +
// std::push_heap` pair with one sift-down halves the comparator
// calls and array writes — AMDuProf showed pop_heap alone at 21 %
// of HAM6+strips CPU after the heap-of-K switch. log2(16) = 4
// levels max, branchless inner step.
[[gnu::always_inline]]
inline void max_heap_replace_top(ErrIdx* heap, std::size_t n, ErrIdx new_val) noexcept {
    std::size_t i = 0;
    for (;;) {
        std::size_t left = 2 * i + 1;
        if (left >= n) break;
        std::size_t right = left + 1;
        std::size_t larger = (right < n && heap[right].err > heap[left].err) ? right : left;
        if (!(new_val.err < heap[larger].err)) break;
        heap[i] = heap[larger];
        i = larger;
    }
    heap[i] = new_val;
}

struct HamScratch {
    // DP encoder per-row buffers
    std::vector<OKLab> row_lab;
    std::vector<SRGBColor> row_srgb;
    std::vector<BeamState> candidates;
    std::vector<BeamState> prev_beam;  // x=0 seed only
    std::vector<std::vector<BeamState>> beam_history;
    std::vector<ErrIdx> err_idx;
    std::vector<std::uint32_t> held_color_keys;
    std::vector<std::size_t> held_color_indices;
    // refine_triple per-row buffers
    std::vector<SRGBColor> states;
    std::vector<BeamState> window_candidates;
    std::vector<BeamState> window_prev_beam;  // p=0 seed only
    std::vector<BeamState> window_hist[3];
};

inline HamScratch& thread_scratch() {
    thread_local HamScratch s;
    return s;
}

// Shared thread-local OKLab cache for HAM encoding. sRGB (24-bit) → OKLab
// memoization with closed hashing and generation-bump invalidation.
// MODIFY ops repeatedly hit the same output colors (same prev.r/prev.g +
// 64 b values over multiple beam states), so caching skips a large
// fraction of cbrt + matrix multiplies.
constexpr std::size_t kHamOklabCacheSize = 2048;
struct HamOklabCacheEntry {
    std::uint32_t key;
    std::uint32_t gen;
    OKLab lab;
};

thread_local std::vector<HamOklabCacheEntry> g_ham_oklab_cache(kHamOklabCacheSize, {0, 0, {}});
thread_local std::uint32_t g_ham_oklab_gen = 0;

inline void bump_ham_oklab_cache_gen() {
    if (++g_ham_oklab_gen == 0) {
        for (auto& e : g_ham_oklab_cache)
            e.gen = 0;
        g_ham_oklab_gen = 1;
    }
}

inline OKLab cached_srgb_to_oklab(SRGBColor c) {
    std::uint32_t key = (static_cast<std::uint32_t>(c.r) << 16) |
                        (static_cast<std::uint32_t>(c.g) << 8) | static_cast<std::uint32_t>(c.b);
    std::uint32_t slot = (key * 2654435761u) & (kHamOklabCacheSize - 1);
    auto& e = g_ham_oklab_cache[slot];
    if (e.gen == g_ham_oklab_gen && e.key == key) return e.lab;
    OKLab lab = color_space::srgb8_to_oklab(c.r, c.g, c.b);
    e.key = key;
    e.gen = g_ham_oklab_gen;
    e.lab = lab;
    return lab;
}

// Expand all reasonable HAM operations from a given previous color state.
// MODIFY ops are restricted to a window of data values around the target's
// bit-projection (±kModifyDpRadius), which is a near-lossless heuristic:
// the optimal MODIFY data for a channel is nearly always within a few
// positions of `reduce_to_bits(target.channel)`, because anything further
// would produce a color farther from target than the bit-projection itself.
// Eliminates ~70% of MODIFY evaluations for HAM8 with no measurable
// quality loss.
constexpr int kModifyDpRadius = 2;

// Compile-time-dispatched expand_ham. The HamMetric template parameter
// selects the score function via `if constexpr`, so the inner loop has
// zero metric-dispatch overhead — both specializations are fully
// inlined hot loops. Caller picks the specialization once per scanline
// (not per pixel, not per candidate).
template<HamMetric M>
void expand_ham_t(SRGBColor prev,
                  OKLab target_lab,
                  SRGBColor target_srgb,
                  float prev_error,
                  std::uint16_t parent_idx,
                  const HamPrecomp& pre,
                  std::span<const SRGBColor> base_srgb,
                  std::vector<BeamState>& candidates) {

    auto data_bits = pre.data_bits;
    auto num_data_values = pre.num_data_values;
    auto nmax = static_cast<int>(num_data_values);

    // Compute MODIFY windows up front so we can size `candidates` exactly
    // once. The previous structure had push_back inside each of the four
    // sub-loops (SET / MODIFY R / G / B); the per-iter capacity check
    // landed at the top of the CPU profile (~5.7s of 19s for HAM6 in a
    // recent run). Resize once + indexed pointer stores eliminates the
    // capacity branch and lets the compiler emit straight-line stores.
    auto tbv = reduce_to_bits(target_srgb.b, data_bits);
    auto trv = reduce_to_bits(target_srgb.r, data_bits);
    auto tgv = reduce_to_bits(target_srgb.g, data_bits);
    int lo_b = std::max(0, static_cast<int>(tbv) - kModifyDpRadius);
    int hi_b = std::min(nmax, static_cast<int>(tbv) + kModifyDpRadius + 1);
    int lo_r = std::max(0, static_cast<int>(trv) - kModifyDpRadius);
    int hi_r = std::min(nmax, static_cast<int>(trv) + kModifyDpRadius + 1);
    int lo_g = std::max(0, static_cast<int>(tgv) - kModifyDpRadius);
    int hi_g = std::min(nmax, static_cast<int>(tgv) + kModifyDpRadius + 1);

    auto n_set = pre.palette_lab.size();
    auto n_b = static_cast<std::size_t>(hi_b - lo_b);
    auto n_r = static_cast<std::size_t>(hi_r - lo_r);
    auto n_g = static_cast<std::size_t>(hi_g - lo_g);
    auto base = candidates.size();
    candidates.resize(base + n_set + n_b + n_r + n_g);
    BeamState* out = candidates.data() + base;
    std::size_t oi = 0;

    // SET palette color (control = 00)
    for (std::size_t i = 0; i < n_set; ++i) {
        float err;
        if constexpr (M == HamMetric::srgb_mse) {
            err = score_srgb_mse(target_srgb, base_srgb[i]);
        } else {
            err = score_oklab2(target_lab, pre.palette_lab[i]);
        }
        out[oi++] = BeamState{
            base_srgb[i],
            prev_error + err,
            make_ham_value(0b00, static_cast<std::uint8_t>(i), data_bits),
            parent_idx,
        };
    }

    // For OKLab² scoring we need linear-LMS partials of `prev` so we can
    // cheaply derive each modified output's OKLab. sRGB-MSE doesn't need
    // them, so guard with `if constexpr` to keep that path zero-cost.
    auto& lms_t = color_space::detail::srgb_lms_lut();
    [[maybe_unused]] color_space::f32x4 lms_prev_r;
    [[maybe_unused]] color_space::f32x4 lms_prev_g;
    [[maybe_unused]] color_space::f32x4 lms_prev_b;
    if constexpr (M == HamMetric::oklab2) {
        lms_prev_r = lms_t[0][prev.r];
        lms_prev_g = lms_t[1][prev.g];
        lms_prev_b = lms_t[2][prev.b];
    }

    // MODIFY BLUE / RED / GREEN: each loop has two channels constant
    // (the `prev.*` values that don't change in this op) and one varying
    // channel. Pre-packing the constant channels into the low 16 bits of
    // a uint32 and OR-ing the varying byte at runtime lets us memcpy a
    // single 4-byte color slot into `out[oi].color` per iteration —
    // avoiding the stack-temp + narrow-stores + 4-byte-readback that
    // produced the SLF stall on the per-iter BeamState write
    // (~3.9-4.2s/branch in profile). The pad byte is left as 0 from the
    // BeamState default construction in candidates.resize().

    // MODIFY BLUE (control = 01) — varying byte at offset 16
    {
        [[maybe_unused]] color_space::f32x4 rg_lms;
        if constexpr (M == HamMetric::oklab2) rg_lms = lms_prev_r + lms_prev_g;
        const std::uint32_t prev_rg_pack = static_cast<std::uint32_t>(prev.r) |
                                           (static_cast<std::uint32_t>(prev.g) << 8);
        const std::uint8_t ham_op = make_ham_value(
            0b01, 0, data_bits);  // op-only; data bits OR'd per iter
        // commit_one stores one candidate's result. Body shared between
        // the 4-wide batch path and the scalar tail.
        auto commit_one = [&](std::uint8_t b8, int bv, float err) {
            const std::uint32_t color_raw = prev_rg_pack | (static_cast<std::uint32_t>(b8) << 16);
            std::memcpy(static_cast<void*>(&out[oi].color), &color_raw, sizeof(color_raw));
            out[oi].cumulative_error = prev_error + err;
            out[oi].ham_value = static_cast<std::uint8_t>(ham_op | static_cast<std::uint8_t>(bv));
            out[oi].parent_idx = parent_idx;
            ++oi;
        };
        int bv = lo_b;
        if constexpr (M == HamMetric::oklab2) {
            // 4-wide batch: cbrt 4 candidates' (L, M, S) channel-wise so
            // all 4 SIMD lanes do productive work (vs lane 3 = 0 padding
            // in the per-candidate form). Three fast_cbrt4 calls cover
            // 12 channel values, saving one cbrt's worth of divides per
            // 4 candidates — the bottleneck on WASM SIMD.
            for (; bv + 4 <= hi_b; bv += 4) {
                std::uint8_t b8_0 = pre.expand_lut[static_cast<std::size_t>(bv + 0)];
                std::uint8_t b8_1 = pre.expand_lut[static_cast<std::size_t>(bv + 1)];
                std::uint8_t b8_2 = pre.expand_lut[static_cast<std::size_t>(bv + 2)];
                std::uint8_t b8_3 = pre.expand_lut[static_cast<std::size_t>(bv + 3)];
                color_space::f32x4 lms_0 = rg_lms + lms_t[2][b8_0];
                color_space::f32x4 lms_1 = rg_lms + lms_t[2][b8_1];
                color_space::f32x4 lms_2 = rg_lms + lms_t[2][b8_2];
                color_space::f32x4 lms_3 = rg_lms + lms_t[2][b8_3];
                color_space::f32x4 L4{lms_0[0], lms_1[0], lms_2[0], lms_3[0]};
                color_space::f32x4 M4{lms_0[1], lms_1[1], lms_2[1], lms_3[1]};
                color_space::f32x4 S4{lms_0[2], lms_1[2], lms_2[2], lms_3[2]};
                auto batch = color_space::lms4_to_oklab4(L4, M4, S4);
                commit_one(b8_0, bv + 0, score_oklab2(target_lab, batch.labs[0]));
                commit_one(b8_1, bv + 1, score_oklab2(target_lab, batch.labs[1]));
                commit_one(b8_2, bv + 2, score_oklab2(target_lab, batch.labs[2]));
                commit_one(b8_3, bv + 3, score_oklab2(target_lab, batch.labs[3]));
            }
        }
        for (; bv < hi_b; ++bv) {
            auto b8 = pre.expand_lut[static_cast<std::size_t>(bv)];
            float err;
            if constexpr (M == HamMetric::srgb_mse) {
                SRGBColor modified{prev.r, prev.g, b8};
                err = score_srgb_mse(target_srgb, modified);
            } else {
                auto lab = color_space::lms_cbrt_to_oklab(
                    color_space::fast_cbrt4(rg_lms + lms_t[2][b8]));
                err = score_oklab2(target_lab, lab);
            }
            commit_one(b8, bv, err);
        }
    }

    // MODIFY RED (control = 10) — varying byte at offset 0
    {
        [[maybe_unused]] color_space::f32x4 gb_lms;
        if constexpr (M == HamMetric::oklab2) gb_lms = lms_prev_g + lms_prev_b;
        const std::uint32_t prev_gb_pack = (static_cast<std::uint32_t>(prev.g) << 8) |
                                           (static_cast<std::uint32_t>(prev.b) << 16);
        const std::uint8_t ham_op = make_ham_value(0b10, 0, data_bits);
        auto commit_one = [&](std::uint8_t r8, int rv, float err) {
            const std::uint32_t color_raw = prev_gb_pack | static_cast<std::uint32_t>(r8);
            std::memcpy(static_cast<void*>(&out[oi].color), &color_raw, sizeof(color_raw));
            out[oi].cumulative_error = prev_error + err;
            out[oi].ham_value = static_cast<std::uint8_t>(ham_op | static_cast<std::uint8_t>(rv));
            out[oi].parent_idx = parent_idx;
            ++oi;
        };
        int rv = lo_r;
        if constexpr (M == HamMetric::oklab2) {
            for (; rv + 4 <= hi_r; rv += 4) {
                std::uint8_t r8_0 = pre.expand_lut[static_cast<std::size_t>(rv + 0)];
                std::uint8_t r8_1 = pre.expand_lut[static_cast<std::size_t>(rv + 1)];
                std::uint8_t r8_2 = pre.expand_lut[static_cast<std::size_t>(rv + 2)];
                std::uint8_t r8_3 = pre.expand_lut[static_cast<std::size_t>(rv + 3)];
                color_space::f32x4 lms_0 = lms_t[0][r8_0] + gb_lms;
                color_space::f32x4 lms_1 = lms_t[0][r8_1] + gb_lms;
                color_space::f32x4 lms_2 = lms_t[0][r8_2] + gb_lms;
                color_space::f32x4 lms_3 = lms_t[0][r8_3] + gb_lms;
                color_space::f32x4 L4{lms_0[0], lms_1[0], lms_2[0], lms_3[0]};
                color_space::f32x4 M4{lms_0[1], lms_1[1], lms_2[1], lms_3[1]};
                color_space::f32x4 S4{lms_0[2], lms_1[2], lms_2[2], lms_3[2]};
                auto batch = color_space::lms4_to_oklab4(L4, M4, S4);
                commit_one(r8_0, rv + 0, score_oklab2(target_lab, batch.labs[0]));
                commit_one(r8_1, rv + 1, score_oklab2(target_lab, batch.labs[1]));
                commit_one(r8_2, rv + 2, score_oklab2(target_lab, batch.labs[2]));
                commit_one(r8_3, rv + 3, score_oklab2(target_lab, batch.labs[3]));
            }
        }
        for (; rv < hi_r; ++rv) {
            auto r8 = pre.expand_lut[static_cast<std::size_t>(rv)];
            float err;
            if constexpr (M == HamMetric::srgb_mse) {
                SRGBColor modified{r8, prev.g, prev.b};
                err = score_srgb_mse(target_srgb, modified);
            } else {
                auto lab = color_space::lms_cbrt_to_oklab(
                    color_space::fast_cbrt4(lms_t[0][r8] + gb_lms));
                err = score_oklab2(target_lab, lab);
            }
            commit_one(r8, rv, err);
        }
    }

    // MODIFY GREEN (control = 11) — varying byte at offset 8
    {
        [[maybe_unused]] color_space::f32x4 rb_lms;
        if constexpr (M == HamMetric::oklab2) rb_lms = lms_prev_r + lms_prev_b;
        const std::uint32_t prev_rb_pack = static_cast<std::uint32_t>(prev.r) |
                                           (static_cast<std::uint32_t>(prev.b) << 16);
        const std::uint8_t ham_op = make_ham_value(0b11, 0, data_bits);
        auto commit_one = [&](std::uint8_t g8, int gv, float err) {
            const std::uint32_t color_raw = prev_rb_pack | (static_cast<std::uint32_t>(g8) << 8);
            std::memcpy(static_cast<void*>(&out[oi].color), &color_raw, sizeof(color_raw));
            out[oi].cumulative_error = prev_error + err;
            out[oi].ham_value = static_cast<std::uint8_t>(ham_op | static_cast<std::uint8_t>(gv));
            out[oi].parent_idx = parent_idx;
            ++oi;
        };
        int gv = lo_g;
        if constexpr (M == HamMetric::oklab2) {
            for (; gv + 4 <= hi_g; gv += 4) {
                std::uint8_t g8_0 = pre.expand_lut[static_cast<std::size_t>(gv + 0)];
                std::uint8_t g8_1 = pre.expand_lut[static_cast<std::size_t>(gv + 1)];
                std::uint8_t g8_2 = pre.expand_lut[static_cast<std::size_t>(gv + 2)];
                std::uint8_t g8_3 = pre.expand_lut[static_cast<std::size_t>(gv + 3)];
                color_space::f32x4 lms_0 = rb_lms + lms_t[1][g8_0];
                color_space::f32x4 lms_1 = rb_lms + lms_t[1][g8_1];
                color_space::f32x4 lms_2 = rb_lms + lms_t[1][g8_2];
                color_space::f32x4 lms_3 = rb_lms + lms_t[1][g8_3];
                color_space::f32x4 L4{lms_0[0], lms_1[0], lms_2[0], lms_3[0]};
                color_space::f32x4 M4{lms_0[1], lms_1[1], lms_2[1], lms_3[1]};
                color_space::f32x4 S4{lms_0[2], lms_1[2], lms_2[2], lms_3[2]};
                auto batch = color_space::lms4_to_oklab4(L4, M4, S4);
                commit_one(g8_0, gv + 0, score_oklab2(target_lab, batch.labs[0]));
                commit_one(g8_1, gv + 1, score_oklab2(target_lab, batch.labs[1]));
                commit_one(g8_2, gv + 2, score_oklab2(target_lab, batch.labs[2]));
                commit_one(g8_3, gv + 3, score_oklab2(target_lab, batch.labs[3]));
            }
        }
        for (; gv < hi_g; ++gv) {
            auto g8 = pre.expand_lut[static_cast<std::size_t>(gv)];
            float err;
            if constexpr (M == HamMetric::srgb_mse) {
                SRGBColor modified{prev.r, g8, prev.b};
                err = score_srgb_mse(target_srgb, modified);
            } else {
                auto lab = color_space::lms_cbrt_to_oklab(
                    color_space::fast_cbrt4(rb_lms + lms_t[1][g8]));
                err = score_oklab2(target_lab, lab);
            }
            commit_one(g8, gv, err);
        }
    }
}

// Non-templated trampoline preserving the legacy signature (callers that
// don't yet propagate HamMetric — e.g. the inner expand_ham invocation
// inside refine_triple's window beam — funnel through this. Inlines to a
// single template call once the caller's metric is known at compile
// time.) Default keeps the new sRGB-MSE behavior.

// Prune candidates to the top beam_width by cumulative error. Writes the
// result into `beam` (cleared first). The caller passes &beam_history[x]
// directly so the top-K gather lands in its final destination — no extra
// copy. Index-based partial_sort moves 8-byte (err, idx) pairs instead of
// 12-byte BeamStates.
void prune_beam(std::vector<BeamState>& candidates,
                std::vector<BeamState>& beam,
                std::size_t beam_width,
                std::vector<ErrIdx>& scratch) {
    if (candidates.size() <= beam_width) {
        beam = candidates;  // small copy; this branch is rare
        return;
    }

    // Top-K selection via a max-heap of size beam_width. Beam search
    // keeps top-K unordered — every downstream consumer scans the
    // beam linearly for the min, so order-within-K isn't observed.
    //
    // AMDuProf (HAM6+strips on AMD EPYC, MSVC) showed nth_element's
    // partition kernel consuming 48 % of total CPU. Heap-of-K is
    // typically O(N) in our regime: the first K candidates fill the
    // heap in O(K), each remaining candidate does one compare against
    // heap.top() and only does the O(log K) sift on a hit. With N≈500
    // candidates and K=16, most candidates fail the compare → no
    // sift, so total work is dominated by the linear scan.
    scratch.clear();
    scratch.reserve(beam_width);
    const std::size_t n = candidates.size();
    // Phase 1: seed heap with first K candidates.
    for (std::size_t i = 0; i < beam_width; ++i) {
        scratch.push_back(ErrIdx{candidates[i].cumulative_error, static_cast<std::uint32_t>(i)});
    }
    std::make_heap(scratch.begin(), scratch.end(), ErrIdxLess{});
    // Phase 2: stream remaining candidates; replace heap top when
    // smaller. One inlined sift-down replaces std::pop_heap +
    // std::push_heap (which is what AMDuProf flagged at 21 % of CPU
    // as `_Pop_heap_hole_by_index<ErrIdxLess>`). Comparing against
    // scratch.front().err inline is the hot loop — keep it tight.
    ErrIdx* heap_data = scratch.data();
    for (std::size_t i = beam_width; i < n; ++i) {
        const float ce = candidates[i].cumulative_error;
        if (ce < heap_data[0].err) {
            max_heap_replace_top(heap_data, beam_width, ErrIdx{ce, static_cast<std::uint32_t>(i)});
        }
    }

    beam.resize(beam_width);
    for (std::size_t i = 0; i < beam_width; ++i) {
        beam[i] = candidates[scratch[i].idx];
    }
}

// A HAM scanline's future depends only on the held RGB color, position,
// and upcoming palettes. Paths reaching the same color are equivalent:
// retain the cheapest one before limiting the beam, so repeated SETs do
// not crowd out distinct colors that can encode later pixels better.
// Use all 24 bits: AGA HAM6 and externally supplied palettes may contain
// colors between the OCS RGB444 grid points.
void prune_unique_ham6(HamScratch& sc, std::vector<BeamState>& beam,
                      std::size_t beam_width) {
    auto& candidates = sc.candidates;
    std::size_t table_size = 1;
    while (table_size < candidates.size() * 2) table_size *= 2;
    sc.held_color_keys.assign(table_size, 0xFFFFFFFFu);
    sc.held_color_indices.resize(table_size);
    const auto mask = table_size - 1;
    std::size_t count = 0;
    for (std::size_t i = 0; i < candidates.size(); ++i) {
        const auto candidate = candidates[i];
        const auto color = candidate.color;
        const auto key = (static_cast<std::uint32_t>(color.r) << 16) |
                         (static_cast<std::uint32_t>(color.g) << 8) | color.b;
        auto hash = key * 2654435761u;
        hash ^= hash >> 16;  // mix red into low table-index bits too
        auto slot = static_cast<std::size_t>(hash) & mask;
        while (sc.held_color_keys[slot] != 0xFFFFFFFFu && sc.held_color_keys[slot] != key)
            slot = (slot + 1) & mask;
        if (sc.held_color_keys[slot] == 0xFFFFFFFFu) {
            sc.held_color_keys[slot] = key;
            sc.held_color_indices[slot] = count;
            candidates[count++] = candidate;
        } else {
            auto index = sc.held_color_indices[slot];
            if (candidate.cumulative_error < candidates[index].cumulative_error)
                candidates[index] = candidate;
        }
    }
    candidates.resize(count);
    auto& scores = sc.err_idx;
    scores.clear();
    for (std::size_t i = 0; i < count; ++i)
        scores.push_back({candidates[i].cumulative_error, static_cast<std::uint32_t>(i)});
    const auto n = std::min(beam_width, count);
    std::partial_sort(scores.begin(), scores.begin() + static_cast<std::ptrdiff_t>(n),
                      scores.end(), ErrIdxLess{});
    beam.resize(n);
    for (std::size_t i = 0; i < n; ++i) beam[i] = candidates[scores[i].idx];
}

// DP beam search for a single scanline. ScanlineResult is declared
// in ham.hpp now so strips and other consumers can use it.
// Per-strip variant: takes parallel arrays of HamPrecomp and base_srgb
// (one entry per strip) plus a per-pixel strip-index lookup. The DP
// rolling state crosses strip boundaries unchanged — only the palette
// consulted by expand_ham swaps. Used by strips HAM6 to drive row-level
// DP beam search with mid-line palette swaps.
template<HamMetric M>
ScanlineResult encode_scanline_dp_per_strip_t(
    std::span<const Color3f> target_row,
    SRGBColor start_color,
    std::span<const HamPrecomp> pres,
    std::span<const std::span<const SRGBColor>> base_srgbs,
    std::span<const std::uint16_t> strip_for_x,
    std::size_t beam_width) {

    auto width = target_row.size();
    if (width == 0) return {{}, 0.0f};
    if (pres.empty() || base_srgbs.empty()) return {{}, 0.0f};

    auto& sc = thread_scratch();
    auto ops_per_state = pres[0].palette_lab.size() +
                         static_cast<std::size_t>(3 * (2 * kModifyDpRadius + 1));
    sc.candidates.reserve(beam_width * ops_per_state);

    if (sc.beam_history.size() < width) sc.beam_history.resize(width);
    sc.row_lab.resize(width);
    sc.row_srgb.resize(width);
    for (std::size_t x = 0; x < width; ++x) {
        sc.row_lab[x] = color_space::linear_to_oklab(target_row[x]);
        sc.row_srgb[x] = linear_to_srgb8(target_row[x]);
    }

    sc.prev_beam.clear();
    sc.prev_beam.push_back({start_color, 0.0f, 0, 0});
    for (std::size_t x = 0; x < width; ++x) {
        // Read prev beam from history slot for x>0 — eliminates the
        // current_beam vector and the per-row copy + swap.
        const auto& prev = (x == 0) ? sc.prev_beam : sc.beam_history[x - 1];
        sc.candidates.clear();
        auto si = static_cast<std::size_t>(strip_for_x[x]);
        if (si >= pres.size()) si = pres.size() - 1;
        for (std::size_t s = 0; s < prev.size(); ++s) {
            auto parent_idx = static_cast<std::uint16_t>(s);
            expand_ham_t<M>(prev[s].color,
                            sc.row_lab[x],
                            sc.row_srgb[x],
                            prev[s].cumulative_error,
                            parent_idx,
                            pres[si],
                            base_srgbs[si],
                            sc.candidates);
        }
        if (pres[si].data_bits == 4)
            prune_unique_ham6(sc, sc.beam_history[x], beam_width);
        else
            prune_beam(sc.candidates, sc.beam_history[x], beam_width, sc.err_idx);
    }

    auto& final_beam = sc.beam_history[width - 1];
    auto best_it = std::min_element(
        final_beam.begin(), final_beam.end(), [](const BeamState& a, const BeamState& b) {
            return a.cumulative_error < b.cumulative_error;
        });
    float total_error = best_it->cumulative_error;
    std::vector<std::uint8_t> values(width);
    auto state_idx = static_cast<std::size_t>(std::distance(final_beam.begin(), best_it));
    for (auto x = static_cast<std::ptrdiff_t>(width) - 1; x >= 0; --x) {
        auto ux = static_cast<std::size_t>(x);
        auto& state = sc.beam_history[ux][state_idx];
        values[ux] = state.ham_value;
        state_idx = state.parent_idx;
    }
    return {std::move(values), total_error};
}

// Forward-only form of encode_scanline_dp_per_strip_t: same expansion
// order and pruning, so the error matches a whole-row run exactly.
template<HamMetric M>
float score_scanline_dp_per_strip_from_t(std::span<const Color3f> target_row,
                                         const DpBeam& seed,
                                         std::size_t x0,
                                         std::span<const HamPrecomp> pres,
                                         std::span<const std::span<const SRGBColor>> base_srgbs,
                                         std::span<const std::uint16_t> strip_for_x,
                                         std::size_t beam_width,
                                         std::span<const std::size_t> capture_x,
                                         std::vector<DpBeam>* captures) {
    auto width = target_row.size();
    if (captures) captures->assign(capture_x.size(), {});
    if (seed.empty() || pres.empty() || base_srgbs.empty()) return 0.0f;
    auto& sc = thread_scratch();
    thread_local std::vector<BeamState> cur, nxt;
    cur.clear();
    for (const auto& e : seed)
        cur.push_back({e.color, e.cumulative_error, 0, 0});
    std::size_t ci = 0;
    auto capture = [&](std::size_t x) {
        while (captures && ci < capture_x.size() && capture_x[ci] == x) {
            auto& out = (*captures)[ci++];
            out.reserve(cur.size());
            for (const auto& s : cur)
                out.push_back({s.color, s.cumulative_error});
        }
    };
    for (std::size_t x = x0; x < width; ++x) {
        capture(x);
        sc.candidates.clear();
        auto si = static_cast<std::size_t>(strip_for_x[x]);
        if (si >= pres.size()) si = pres.size() - 1;
        const auto lab = color_space::linear_to_oklab(target_row[x]);
        const auto srgb = linear_to_srgb8(target_row[x]);
        for (std::size_t s = 0; s < cur.size(); ++s)
            expand_ham_t<M>(cur[s].color,
                            lab,
                            srgb,
                            cur[s].cumulative_error,
                            static_cast<std::uint16_t>(s),
                            pres[si],
                            base_srgbs[si],
                            sc.candidates);
        if (pres[si].data_bits == 4)
            prune_unique_ham6(sc, nxt, beam_width);
        else
            prune_beam(sc.candidates, nxt, beam_width, sc.err_idx);
        cur.swap(nxt);
    }
    capture(width);
    float best = std::numeric_limits<float>::max();
    for (const auto& s : cur)
        best = std::min(best, s.cumulative_error);
    return best;
}

template<HamMetric M>
ScanlineResult encode_scanline_dp_t(std::span<const Color3f> target_row,
                                    SRGBColor start_color,
                                    const HamPrecomp& pre,
                                    std::span<const SRGBColor> base_srgb,
                                    std::size_t beam_width) {

    auto width = target_row.size();
    if (width == 0) return {{}, 0.0f};

    auto& sc = thread_scratch();

    // Operations per state: num_base + 3 * (2*radius+1), not full 2^data_bits
    auto ops_per_state = pre.palette_lab.size() +
                         static_cast<std::size_t>(3 * (2 * kModifyDpRadius + 1));
    sc.candidates.reserve(beam_width * ops_per_state);

    if (sc.beam_history.size() < width) sc.beam_history.resize(width);

    // Precompute per-pixel target OKLab + sRGB once (previously recomputed
    // inside the beam loop).
    sc.row_lab.resize(width);
    sc.row_srgb.resize(width);
    for (std::size_t x = 0; x < width; ++x) {
        sc.row_lab[x] = color_space::linear_to_oklab(target_row[x]);
        sc.row_srgb[x] = linear_to_srgb8(target_row[x]);
    }

    sc.prev_beam.clear();
    sc.prev_beam.push_back({start_color, 0.0f, 0, 0});

    for (std::size_t x = 0; x < width; ++x) {
        const auto& prev = (x == 0) ? sc.prev_beam : sc.beam_history[x - 1];
        sc.candidates.clear();
        for (std::size_t s = 0; s < prev.size(); ++s) {
            auto parent_idx = static_cast<std::uint16_t>(s);
            expand_ham_t<M>(prev[s].color,
                            sc.row_lab[x],
                            sc.row_srgb[x],
                            prev[s].cumulative_error,
                            parent_idx,
                            pre,
                            base_srgb,
                            sc.candidates);
        }

        if (pre.data_bits == 4)
            prune_unique_ham6(sc, sc.beam_history[x], beam_width);
        else
            prune_beam(sc.candidates, sc.beam_history[x], beam_width, sc.err_idx);
    }

    // Find the best final state
    auto& final_beam = sc.beam_history[width - 1];
    auto best_it = std::min_element(
        final_beam.begin(), final_beam.end(), [](const BeamState& a, const BeamState& b) {
            return a.cumulative_error < b.cumulative_error;
        });

    float total_error = best_it->cumulative_error;

    // Trace back the path to reconstruct HAM values
    std::vector<std::uint8_t> values(width);
    auto state_idx = static_cast<std::size_t>(std::distance(final_beam.begin(), best_it));

    for (auto x = static_cast<std::ptrdiff_t>(width) - 1; x >= 0; --x) {
        auto ux = static_cast<std::size_t>(x);
        auto& state = sc.beam_history[ux][state_idx];
        values[ux] = state.ham_value;
        state_idx = state.parent_idx;
    }

    return {std::move(values), total_error};
}

// Runtime-dispatched wrappers — pick the metric specialization once
// per call and forward into the templated implementations. The hot
// inner loops have zero metric-related overhead.
ScanlineResult encode_scanline_dp(std::span<const Color3f> target_row,
                                  SRGBColor start_color,
                                  const HamPrecomp& pre,
                                  std::span<const SRGBColor> base_srgb,
                                  std::size_t beam_width,
                                  HamMetric metric = HamMetric::srgb_mse) {
    if (metric == HamMetric::oklab2)
        return encode_scanline_dp_t<HamMetric::oklab2>(
            target_row, start_color, pre, base_srgb, beam_width);
    return encode_scanline_dp_t<HamMetric::srgb_mse>(
        target_row, start_color, pre, base_srgb, beam_width);
}

ScanlineResult encode_scanline_dp_per_strip_impl(
    std::span<const Color3f> target_row,
    SRGBColor start_color,
    std::span<const HamPrecomp> pres,
    std::span<const std::span<const SRGBColor>> base_srgbs,
    std::span<const std::uint16_t> strip_for_x,
    std::size_t beam_width,
    HamMetric metric) {
    if (metric == HamMetric::oklab2)
        return encode_scanline_dp_per_strip_t<HamMetric::oklab2>(
            target_row, start_color, pres, base_srgbs, strip_for_x, beam_width);
    return encode_scanline_dp_per_strip_t<HamMetric::srgb_mse>(
        target_row, start_color, pres, base_srgbs, strip_for_x, beam_width);
}

// ---------------------------------------------------------------------------
// Triple-pixel refinement post-pass.
//
// The main DP prunes by accumulated error with `beam_width` survivors.
// This can miss a better sequence where the locally-best op at pixel i leads to a
// constrained state that gives a bad choice at pixel i+1 or i+2 — classic
// HAM fringe lag on color transitions.
//
// Post-pass: slide a 3-pixel window over the encoded scanline. Inside each
// window, run a wider beam search (beam_k) over all 3 positions, exploring
// candidates that would have been pruned by the main DP. If the window's
// joint error drops, replace the ops in that segment and continue.
//
// Windows overlap by 1 position: step = 1, so improvements at the trailing
// edge of one window can propagate to the next.
// ---------------------------------------------------------------------------

template<HamMetric M>
void refine_triple_t(std::vector<std::uint8_t>& values,
                     std::span<const Color3f> target_row,
                     SRGBColor start_color,
                     const HamPrecomp& pre,
                     std::span<const SRGBColor> base_srgb,
                     std::size_t beam_k) {

    auto width = values.size();
    if (width < 3) return;

    auto& sc = thread_scratch();

    // Reconstruct the per-pixel output color sequence from `values`.
    sc.states.resize(width + 1);
    sc.states[0] = start_color;
    for (std::size_t x = 0; x < width; ++x) {
        auto [ctrl, data] = split_ham_value(values[x], pre.data_bits);
        auto prev = sc.states[x];
        SRGBColor out = prev;
        switch (ctrl) {
        case 0b00:
            out = base_srgb[data];
            break;
        case 0b01:
            out = {prev.r, prev.g, pre.expand_lut[data]};
            break;
        case 0b10:
            out = {pre.expand_lut[data], prev.g, prev.b};
            break;
        case 0b11:
            out = {prev.r, pre.expand_lut[data], prev.b};
            break;
        }
        sc.states[x + 1] = out;
    }

    // Precompute target OKLab and sRGB once per scanline — each window
    // previously recomputed these 3 times.
    sc.row_lab.resize(width);
    sc.row_srgb.resize(width);
    for (std::size_t x = 0; x < width; ++x) {
        sc.row_lab[x] = color_space::linear_to_oklab(target_row[x]);
        sc.row_srgb[x] = linear_to_srgb8(target_row[x]);
    }

    // Use the shared thread-local OKLab cache. Bump the generation for
    // this scanline so we start fresh (entries from previous scanlines
    // are invalidated by the mismatch check; no sweep needed).
    bump_ham_oklab_cache_gen();
    auto cached_oklab = [](SRGBColor c) -> OKLab {
        return cached_srgb_to_oklab(c);
    };
    // Helper to compute the error of a single op against the target.
    // Score matches expand_ham's metric (compile-time M) so this post-pass
    // re-ranks consistently with the beam DP's choice.
    auto op_error = [&](SRGBColor prev,
                        std::uint8_t ham_value,
                        [[maybe_unused]] OKLab target_lab,
                        [[maybe_unused]] SRGBColor target_srgb) -> std::pair<float, SRGBColor> {
        auto [ctrl, data] = split_ham_value(ham_value, pre.data_bits);
        SRGBColor out = prev;
        switch (ctrl) {
        case 0b00:
            out = base_srgb[data];
            break;
        case 0b01:
            out = {prev.r, prev.g, pre.expand_lut[data]};
            break;
        case 0b10:
            out = {pre.expand_lut[data], prev.g, prev.b};
            break;
        case 0b11:
            out = {prev.r, pre.expand_lut[data], prev.b};
            break;
        }
        if constexpr (M == HamMetric::srgb_mse) {
            return {score_srgb_mse(target_srgb, out), out};
        } else {
            return {score_oklab2(target_lab, cached_oklab(out)), out};
        }
    };

    auto ops_per_state = pre.palette_lab.size() + 3 * pre.num_data_values;
    sc.window_candidates.reserve(beam_k * ops_per_state);

    // Cheap early-skip threshold: if every pixel in a window is already
    // within this squared error, the window is "tight" and triple
    // refinement is unlikely to help. Tuned from observation — below ~1e-4
    // the pixel is indistinguishable from its target (sRGB-MSE units after
    // the /65536 scaling are commensurate with OKLab²). Most flat-region
    // windows in real images clear this bar, cutting refinement work
    // roughly in half.
    constexpr float skip_threshold_per_pixel = 5e-5f;

    // Slide window with step=1. Window covers pixels [i, i+1, i+2]. We also
    // track pixel i+3's error (if present) using its existing ham_value —
    // this guards against "improvements" that shift state out of the window
    // in a way that hurts the next pixel.
    for (std::size_t i = 0; i + 3 <= width; ++i) {
        auto prev_state = sc.states[i];

        // Current window error (just the 3 pixels — we assume their states
        // continue correctly because we'll only commit if the final state
        // either matches the original or the continuation pixel's op still
        // makes sense).
        OKLab tgt0 = sc.row_lab[i];
        OKLab tgt1 = sc.row_lab[i + 1];
        OKLab tgt2 = sc.row_lab[i + 2];
        SRGBColor tgts0 = sc.row_srgb[i];
        SRGBColor tgts1 = sc.row_srgb[i + 1];
        SRGBColor tgts2 = sc.row_srgb[i + 2];

        auto [e0_cur, s0_cur] = op_error(prev_state, values[i], tgt0, tgts0);
        auto [e1_cur, s1_cur] = op_error(s0_cur, values[i + 1], tgt1, tgts1);
        auto [e2_cur, s2_cur] = op_error(s1_cur, values[i + 2], tgt2, tgts2);
        float cur_err = e0_cur + e1_cur + e2_cur;

        // Skip windows where all three pixels are already near-perfect.
        if (e0_cur < skip_threshold_per_pixel && e1_cur < skip_threshold_per_pixel &&
            e2_cur < skip_threshold_per_pixel) {
            continue;
        }

        // If there's a pixel i+3, the triple's output state affects its
        // error. Add that delta to the cost (current vs candidate).
        bool has_next = (i + 3) < width;
        float cur_next_err = 0.0f;
        if (has_next) {
            OKLab tgt3 = sc.row_lab[i + 3];
            SRGBColor tgts3 = sc.row_srgb[i + 3];
            auto [e3, _] = op_error(s2_cur, values[i + 3], tgt3, tgts3);
            cur_next_err = e3;
        }
        float cur_total = cur_err + cur_next_err;

        // Beam expansion over the 3-pixel window. p=0 reads the seed
        // from window_prev_beam; p>0 reads the previous step's hist slot
        // directly — eliminates window_beam vector and its copies.
        sc.window_prev_beam.clear();
        sc.window_prev_beam.push_back({prev_state, 0.0f, 0, 0});

        SRGBColor tgt_srgb[3] = {
            sc.row_srgb[i],
            sc.row_srgb[i + 1],
            sc.row_srgb[i + 2],
        };

        for (std::size_t p = 0; p < 3; ++p) {
            OKLab tgt = (p == 0) ? tgt0 : (p == 1) ? tgt1 : tgt2;
            const auto& prev = (p == 0) ? sc.window_prev_beam : sc.window_hist[p - 1];
            sc.window_candidates.clear();
            for (std::size_t s = 0; s < prev.size(); ++s) {
                expand_ham_t<M>(prev[s].color,
                                tgt,
                                tgt_srgb[p],
                                prev[s].cumulative_error,
                                static_cast<std::uint16_t>(s),
                                pre,
                                base_srgb,
                                sc.window_candidates);
            }
            prune_beam(sc.window_candidates, sc.window_hist[p], beam_k, sc.err_idx);
        }

        // Find the best window sequence (with the continuation penalty).
        std::size_t best_idx = 0;
        float best_total = std::numeric_limits<float>::max();
        auto& last = sc.window_hist[2];
        OKLab tgt3 = has_next ? sc.row_lab[i + 3] : OKLab{};
        SRGBColor tgts3 = has_next ? sc.row_srgb[i + 3] : SRGBColor{};
        for (std::size_t j = 0; j < last.size(); ++j) {
            float total = last[j].cumulative_error;
            if (has_next) {
                auto [e3, _] = op_error(last[j].color, values[i + 3], tgt3, tgts3);
                total += e3;
            }
            if (total < best_total) {
                best_total = total;
                best_idx = j;
            }
        }

        // Commit only if strictly better.
        if (best_total + 1e-9f < cur_total) {
            // Traceback new ops
            std::size_t idx = best_idx;
            std::uint8_t new_ops[3];
            for (auto p = static_cast<std::ptrdiff_t>(2); p >= 0; --p) {
                new_ops[p] = sc.window_hist[static_cast<std::size_t>(p)][idx].ham_value;
                idx = sc.window_hist[static_cast<std::size_t>(p)][idx].parent_idx;
            }
            for (std::size_t p = 0; p < 3; ++p)
                values[i + p] = new_ops[p];

            // Recompute states inside (and just after) the window.
            auto [_e0, ns0] = op_error(prev_state, values[i], tgt0, tgts0);
            auto [_e1, ns1] = op_error(ns0, values[i + 1], tgt1, tgts1);
            auto [_e2, ns2] = op_error(ns1, values[i + 2], tgt2, tgts2);
            sc.states[i + 1] = ns0;
            sc.states[i + 2] = ns1;
            sc.states[i + 3] = ns2;
        }
    }
}

// Runtime dispatcher for refine_triple — picks the metric template
// once per scanline, forwards into refine_triple_t.
inline void refine_triple(std::vector<std::uint8_t>& values,
                          std::span<const Color3f> target_row,
                          SRGBColor start_color,
                          const HamPrecomp& pre,
                          std::span<const SRGBColor> base_srgb,
                          std::size_t beam_k,
                          HamMetric metric = HamMetric::srgb_mse) {
    if (metric == HamMetric::oklab2)
        refine_triple_t<HamMetric::oklab2>(values, target_row, start_color, pre, base_srgb, beam_k);
    else
        refine_triple_t<HamMetric::srgb_mse>(
            values, target_row, start_color, pre, base_srgb, beam_k);
}

// Per-strip variant of refine_triple. Each pixel's HAM op is scored
// against pres[strip_for_x[i]] / base_srgbs[strip_for_x[i]]. Window
// expansion uses the strip palette of the pixel being expanded — so a
// triple straddling a strip boundary picks ops valid for each pixel's
// own palette.
template<HamMetric M>
void refine_triple_per_strip_t(std::vector<std::uint8_t>& values,
                               std::span<const Color3f> target_row,
                               SRGBColor start_color,
                               std::span<const HamPrecomp> pres,
                               std::span<const std::span<const SRGBColor>> base_srgbs,
                               std::span<const std::uint16_t> strip_for_x,
                               std::size_t beam_k) {

    auto width = values.size();
    if (width < 3) return;
    if (pres.empty() || base_srgbs.empty()) return;

    auto strip_at = [&](std::size_t x) -> std::size_t {
        auto si = static_cast<std::size_t>(strip_for_x[x]);
        if (si >= pres.size()) si = pres.size() - 1;
        return si;
    };

    auto& sc = thread_scratch();

    sc.states.resize(width + 1);
    sc.states[0] = start_color;
    for (std::size_t x = 0; x < width; ++x) {
        auto si = strip_at(x);
        auto& pre = pres[si];
        auto base_srgb = base_srgbs[si];
        auto [ctrl, data] = split_ham_value(values[x], pre.data_bits);
        auto prev = sc.states[x];
        SRGBColor out = prev;
        switch (ctrl) {
        case 0b00:
            if (data < base_srgb.size()) out = base_srgb[data];
            break;
        case 0b01:
            out = {prev.r, prev.g, pre.expand_lut[data]};
            break;
        case 0b10:
            out = {pre.expand_lut[data], prev.g, prev.b};
            break;
        case 0b11:
            out = {prev.r, pre.expand_lut[data], prev.b};
            break;
        }
        sc.states[x + 1] = out;
    }

    sc.row_lab.resize(width);
    sc.row_srgb.resize(width);
    for (std::size_t x = 0; x < width; ++x) {
        sc.row_lab[x] = color_space::linear_to_oklab(target_row[x]);
        sc.row_srgb[x] = linear_to_srgb8(target_row[x]);
    }

    bump_ham_oklab_cache_gen();
    auto cached_oklab = [](SRGBColor c) -> OKLab {
        return cached_srgb_to_oklab(c);
    };
    auto op_error = [&](SRGBColor prev,
                        std::uint8_t ham_value,
                        std::size_t pixel_x) -> std::pair<float, SRGBColor> {
        auto si = strip_at(pixel_x);
        auto& pre = pres[si];
        auto base_srgb = base_srgbs[si];
        auto [ctrl, data] = split_ham_value(ham_value, pre.data_bits);
        SRGBColor out = prev;
        switch (ctrl) {
        case 0b00:
            if (data < base_srgb.size()) out = base_srgb[data];
            break;
        case 0b01:
            out = {prev.r, prev.g, pre.expand_lut[data]};
            break;
        case 0b10:
            out = {pre.expand_lut[data], prev.g, prev.b};
            break;
        case 0b11:
            out = {prev.r, pre.expand_lut[data], prev.b};
            break;
        }
        if constexpr (M == HamMetric::srgb_mse) {
            return {score_srgb_mse(sc.row_srgb[pixel_x], out), out};
        } else {
            return {score_oklab2(sc.row_lab[pixel_x], cached_oklab(out)), out};
        }
    };

    auto ops_per_state = pres[0].palette_lab.size() + 3 * pres[0].num_data_values;
    sc.window_candidates.reserve(beam_k * ops_per_state);

    constexpr float skip_threshold_per_pixel = 5e-5f;

    for (std::size_t i = 0; i + 3 <= width; ++i) {
        auto prev_state = sc.states[i];

        OKLab tgt0 = sc.row_lab[i];
        OKLab tgt1 = sc.row_lab[i + 1];
        OKLab tgt2 = sc.row_lab[i + 2];

        auto [e0_cur, s0_cur] = op_error(prev_state, values[i], i);
        auto [e1_cur, s1_cur] = op_error(s0_cur, values[i + 1], i + 1);
        auto [e2_cur, s2_cur] = op_error(s1_cur, values[i + 2], i + 2);
        float cur_err = e0_cur + e1_cur + e2_cur;

        if (e0_cur < skip_threshold_per_pixel && e1_cur < skip_threshold_per_pixel &&
            e2_cur < skip_threshold_per_pixel) {
            continue;
        }

        bool has_next = (i + 3) < width;
        float cur_next_err = 0.0f;
        if (has_next) {
            auto [e3, _] = op_error(s2_cur, values[i + 3], i + 3);
            cur_next_err = e3;
        }
        float cur_total = cur_err + cur_next_err;

        sc.window_prev_beam.clear();
        sc.window_prev_beam.push_back({prev_state, 0.0f, 0, 0});

        SRGBColor tgt_srgb[3] = {
            sc.row_srgb[i],
            sc.row_srgb[i + 1],
            sc.row_srgb[i + 2],
        };

        for (std::size_t p = 0; p < 3; ++p) {
            OKLab tgt = (p == 0) ? tgt0 : (p == 1) ? tgt1 : tgt2;
            auto si = strip_at(i + p);
            const auto& prev = (p == 0) ? sc.window_prev_beam : sc.window_hist[p - 1];
            sc.window_candidates.clear();
            for (std::size_t s = 0; s < prev.size(); ++s) {
                expand_ham_t<M>(prev[s].color,
                                tgt,
                                tgt_srgb[p],
                                prev[s].cumulative_error,
                                static_cast<std::uint16_t>(s),
                                pres[si],
                                base_srgbs[si],
                                sc.window_candidates);
            }
            prune_beam(sc.window_candidates, sc.window_hist[p], beam_k, sc.err_idx);
        }

        std::size_t best_idx = 0;
        float best_total = std::numeric_limits<float>::max();
        auto& last = sc.window_hist[2];
        for (std::size_t j = 0; j < last.size(); ++j) {
            float total = last[j].cumulative_error;
            if (has_next) {
                auto [e3, _] = op_error(last[j].color, values[i + 3], i + 3);
                total += e3;
            }
            if (total < best_total) {
                best_total = total;
                best_idx = j;
            }
        }

        if (best_total + 1e-9f < cur_total) {
            std::size_t idx = best_idx;
            std::uint8_t new_ops[3];
            for (auto p = static_cast<std::ptrdiff_t>(2); p >= 0; --p) {
                new_ops[p] = sc.window_hist[static_cast<std::size_t>(p)][idx].ham_value;
                idx = sc.window_hist[static_cast<std::size_t>(p)][idx].parent_idx;
            }
            for (std::size_t p = 0; p < 3; ++p)
                values[i + p] = new_ops[p];

            auto [_e0, ns0] = op_error(prev_state, values[i], i);
            auto [_e1, ns1] = op_error(ns0, values[i + 1], i + 1);
            auto [_e2, ns2] = op_error(ns1, values[i + 2], i + 2);
            sc.states[i + 1] = ns0;
            sc.states[i + 2] = ns1;
            sc.states[i + 3] = ns2;
        }
    }
}

inline void refine_triple_per_strip(std::vector<std::uint8_t>& values,
                                    std::span<const Color3f> target_row,
                                    SRGBColor start_color,
                                    std::span<const HamPrecomp> pres,
                                    std::span<const std::span<const SRGBColor>> base_srgbs,
                                    std::span<const std::uint16_t> strip_for_x,
                                    std::size_t beam_k,
                                    HamMetric metric) {
    if (metric == HamMetric::oklab2)
        refine_triple_per_strip_t<HamMetric::oklab2>(
            values, target_row, start_color, pres, base_srgbs, strip_for_x, beam_k);
    else
        refine_triple_per_strip_t<HamMetric::srgb_mse>(
            values, target_row, start_color, pres, base_srgbs, strip_for_x, beam_k);
}

// ---------------------------------------------------------------------------
// Greedy scanline encoder (generic)
// ---------------------------------------------------------------------------

ScanlineResult encode_scanline_greedy(std::span<const Color3f> target_row,
                                      SRGBColor start_color,
                                      const HamPrecomp& pre,
                                      std::span<const SRGBColor> base_srgb) {

    auto width = target_row.size();
    std::vector<std::uint8_t> values(width);
    float total_error = 0.0f;
    SRGBColor prev = start_color;

    for (std::size_t x = 0; x < width; ++x) {
        HamPixelResult result = encode_ham_pixel_impl(prev, target_row[x], pre, base_srgb);

        values[x] = result.value;
        prev = result.result_color;
        total_error += result.error;
    }

    return {std::move(values), total_error};
}

// ---------------------------------------------------------------------------
// Plain HAM6 can use a different target for the beam while still diffusing
// the full quantization residual. The default retains the original bit grid.
enum class TargetGrid { high_bits, nearest, oklab };

struct DiffusionTarget {
    TargetGrid grid = TargetGrid::high_bits;
    float source_weight = 0.0f;
};

Color3f nearest_ocs_channels(Color3f adjusted) {
    auto snap = [](std::uint8_t v) {
        return static_cast<std::uint8_t>(((v + 8) / 17) * 17);
    };
    auto c = linear_to_srgb8(adjusted);
    return srgb8_to_linear({snap(c.r), snap(c.g), snap(c.b)});
}

Result<HamResult> encode_ham_generic(const Image& image,
                                     std::size_t num_base_colors,
                                     std::size_t num_bitplanes,
                                     amiga::Chipset chipset,
                                     const HamOptions& opts,
                                     DiffusionTarget target_grid = {}) {

    auto w = image.width();
    auto h = image.height();

    if (w == 0 || h == 0) {
        return std::unexpected{Error{
            ErrorCode::invalid_dimensions,
            "Image dimensions must be non-zero",
        }};
    }

    auto data_bits = num_bitplanes - 2;

    // Select base palette and refine it for HAM encoding.
    // The initial median-cut palette is optimal for nearest-color matching
    // but not for HAM, where only SET operations use the palette directly.
    // Refine: encode with greedy HAM, identify which pixels actually use SET,
    // recompute palette centroids from those pixels' TARGET colors, repeat.
    Palette base_pal;
    if (!opts.external_palette.empty()) {
        // User-supplied palette via --palette: use as-is, no refinement.
        // Trim or pad to exactly num_base_colors entries (pad with black).
        base_pal.name = "user";
        base_pal.colors = opts.external_palette;
        if (base_pal.colors.size() > num_base_colors) base_pal.colors.resize(num_base_colors);
        while (base_pal.colors.size() < num_base_colors)
            base_pal.colors.push_back(Color3f{0.0f, 0.0f, 0.0f});
    } else {
        base_pal = choose_ham_palette(
            image, num_base_colors, chipset, opts.palette_diversity, opts.quantizer);
    }

    // Refinement only helps HAM6 (many pixels use SET due to 4-bit modify
    // precision).  For HAM8, MODIFY is precise enough that SET usage
    // drops to a small biased sample, and refinement actively hurts quality.
    // Skip refinement entirely when the user supplied an external palette —
    // they explicitly told us what to use; don't second-guess.
    int ham_refine_iters = (!opts.external_palette.empty()) ? 0 : (data_bits <= 4) ? 2 : 0;
    auto data_mask = static_cast<std::uint8_t>((1u << data_bits) - 1);
    for (int ri = 0; ri < ham_refine_iters; ++ri) {
        std::vector<SRGBColor> ref_srgb(base_pal.size());
        for (std::size_t i = 0; i < base_pal.size(); ++i)
            ref_srgb[i] = linear_to_srgb8(base_pal.colors[i]);
        HamPrecomp ref_pre{std::span<const Color3f>{base_pal.colors}, data_bits};

        // Per-slot accumulators for SET targets
        struct SetAcc {
            double L{}, a{}, b{};
            double count{};
        };
        std::vector<SetAcc> acc(num_base_colors);

        for (std::size_t y = 0; y < h; ++y) {
            SRGBColor start = ref_srgb[0];
            auto row = image.row(y);
            auto scanline = encode_scanline_greedy(
                row, start, ref_pre, std::span<const SRGBColor>{ref_srgb});
            for (std::size_t x = 0; x < w; ++x) {
                auto val = scanline.values[x];
                auto ctrl = val >> data_bits;
                if (ctrl == 0) {  // SET operation
                    auto slot = static_cast<std::size_t>(val & data_mask);
                    auto lab = color_space::linear_to_oklab(row[x]);
                    acc[slot].L += static_cast<double>(lab.L);
                    acc[slot].a += static_cast<double>(lab.a);
                    acc[slot].b += static_cast<double>(lab.b);
                    acc[slot].count += 1.0;
                }
            }
        }

        bool changed = false;
        for (std::size_t k = 1; k < num_base_colors; ++k) {
            if (acc[k].count < 1.0) continue;
            auto new_lab = color_space::OKLab{static_cast<float>(acc[k].L / acc[k].count),
                                              static_cast<float>(acc[k].a / acc[k].count),
                                              static_cast<float>(acc[k].b / acc[k].count)};
            auto new_color_linear = color_space::oklab_to_linear(new_lab).clamped();
            // Match base palette precision: OCS for HAM6, AGA for HAM8
            auto new_color = (chipset != amiga::Chipset::aga)
                                 ? palette::quantize_to_ocs(new_color_linear)
                                 : new_color_linear;
            if (new_color != base_pal.colors[k]) {
                base_pal.colors[k] = new_color;
                changed = true;
            }
        }
        if (!changed) break;
    }

    // Precompute sRGB versions
    std::vector<SRGBColor> base_srgb(base_pal.size());
    for (std::size_t i = 0; i < base_pal.size(); ++i) {
        base_srgb[i] = linear_to_srgb8(base_pal.colors[i]);
    }
    std::span<const SRGBColor> srgb_span{base_srgb};

    // Precompute palette OKLab + expand LUT (used by all scanline encoders)
    HamPrecomp pre{std::span<const Color3f>{base_pal.colors}, data_bits};

    // Encode all pixels
    std::vector<std::uint8_t> ham_values(w * h);
    float total_error = 0.0f;

    // Check if dithering is requested
    bool use_error_diffusion = dither::uses_error_diffusion(opts.dither_method);
    bool use_ordered_dither = (opts.dither_method != dither::Method::none) &&
                              dither::is_ordered(opts.dither_method) &&
                              opts.dither_method != dither::Method::none;
    bool use_pal_aware_dither = dither::is_yliluoma(opts.dither_method);

    if (use_pal_aware_dither) {
        // Palette-aware ordered dither (opt-checker / opt-line / yliluoma /
        // knoll / tri-tone). Per pixel: enumerate the reachable HAM set
        // (SET ∪ MODIFY-R/G/B variants of prev) and run the picker on it.
        // Same per-scanline parallelism shape as the non-dithered DP path —
        // each row is independent.
        auto strength = opts.dither_strength;
        auto method = opts.dither_method;
        std::atomic<std::size_t> next_y{0};
        std::atomic<double> atomic_err{0.0};
        auto worker = [&]() {
            while (true) {
                auto y = next_y.fetch_add(1);
                if (y >= h) break;
                SRGBColor start = base_srgb[0];
                auto row = image.row(y);
                auto sl = encode_scanline_ham_pal_aware(
                    row, start, pre, srgb_span, method, strength, y);
                std::copy(sl.values.begin(),
                          sl.values.end(),
                          ham_values.begin() + static_cast<std::ptrdiff_t>(y * w));
                double old = atomic_err.load(std::memory_order_relaxed);
                while (!atomic_err.compare_exchange_weak(old,
                                                         old + static_cast<double>(sl.error))) {}
            }
        };
        auto n_threads = std::max<unsigned>(1, std::thread::hardware_concurrency());
        if (n_threads > h) n_threads = static_cast<unsigned>(h);
        if (n_threads == 1) {
            worker();
        } else {
            std::vector<std::jthread> threads;
            threads.reserve(n_threads);
            for (unsigned i = 0; i < n_threads; ++i)
                threads.emplace_back(worker);
            threads.clear();
        }
        total_error += static_cast<float>(atomic_err.load());
    } else if (use_ordered_dither) {
        // Ordered dithering: apply threshold bias to target colors before encoding.
        auto strength = opts.dither_strength;
        std::atomic<std::size_t> next_y{0};
        std::atomic<double> atomic_err{0.0};

        auto worker = [&]() {
            std::vector<Color3f> dithered_row(w);
            while (true) {
                auto y = next_y.fetch_add(1);
                if (y >= h) break;
                SRGBColor start = base_srgb[0];
                auto row = image.row(y);

                for (std::size_t x = 0; x < w; ++x)
                    dithered_row[x] = ordered_dither_target(row[x], opts.dither_method, x, y, strength);

                std::span<const Color3f> dithered_span{dithered_row};
                auto scanline = encode_scanline_dp(
                    dithered_span, start, pre, srgb_span, opts.beam_width, opts.metric);
                if (opts.triple_beam > 0) {
                    refine_triple(scanline.values,
                                  dithered_span,
                                  start,
                                  pre,
                                  srgb_span,
                                  opts.triple_beam,
                                  opts.metric);
                }
                std::copy(scanline.values.begin(),
                          scanline.values.end(),
                          ham_values.begin() + static_cast<std::ptrdiff_t>(y * w));
                double old = atomic_err.load(std::memory_order_relaxed);
                while (!atomic_err.compare_exchange_weak(
                    old, old + static_cast<double>(scanline.error))) {}
            }
        };

        auto n_threads = std::max<unsigned>(1, std::thread::hardware_concurrency());
        if (n_threads > h) n_threads = static_cast<unsigned>(h);
        if (n_threads == 1) {
            worker();
        } else {
            std::vector<std::jthread> threads;
            threads.reserve(n_threads);
            for (unsigned i = 0; i < n_threads; ++i)
                threads.emplace_back(worker);
            threads.clear();
        }
        total_error += static_cast<float>(atomic_err.load());
    } else {
        Image dithered_image(0, 0);
        if (use_error_diffusion) {
            // Diffuse before encoding. Diffusing the ordered HAM operations
            // themselves causes horizontal banding.
            dithered_image = Image(w, h);
            dither::Settings settings{
                .method = opts.dither_method,
                .strength = opts.dither_strength,
                .error_clamp = opts.error_clamp,
                .serpentine = true,
            };
            // Keep the baseline callback separate. Inlining the alternatives
            // into it can change floating-point contraction and the ensuing
            // diffusion pattern even when using the original grid.
            if (target_grid.grid == TargetGrid::high_bits) {
                dither::diffuse_raw_buffer(
                    image,
                    settings,
                    [&](const OKLab& target, std::size_t x, std::size_t y) -> dither::PickResult {
                        auto adjusted = color_space::oklab_to_linear(target);
                        adjusted.r = std::clamp(adjusted.r, 0.0f, 1.0f);
                        adjusted.g = std::clamp(adjusted.g, 0.0f, 1.0f);
                        adjusted.b = std::clamp(adjusted.b, 0.0f, 1.0f);

                        // Quantize to HAM MODIFY precision (4 bits for HAM6,
                        // 6 for HAM8). Snapping to the actual MODIFY grid is
                        // what gives the ditherer something to diffuse — the
                        // earlier OCS-only quantization no-op'd on AGA.
                        auto srgb_adj = linear_to_srgb8(adjusted);
                        srgb_adj.r = expand_to_8bit(reduce_to_bits(srgb_adj.r, data_bits),
                                                    data_bits);
                        srgb_adj.g = expand_to_8bit(reduce_to_bits(srgb_adj.g, data_bits),
                                                    data_bits);
                        srgb_adj.b = expand_to_8bit(reduce_to_bits(srgb_adj.b, data_bits),
                                                    data_bits);
                        auto quantized = srgb8_to_linear(srgb_adj);
                        dithered_image[x, y] = quantized;
                        return {color_space::linear_to_oklab(quantized), 0.5f};
                    });
            } else {
                dither::diffuse_raw_buffer(
                    image,
                    settings,
                    [&](const OKLab& target, std::size_t x, std::size_t y) -> dither::PickResult {
                        auto adjusted = color_space::oklab_to_linear(target).clamped();
                        auto snapped = target_grid.grid == TargetGrid::oklab
                                           ? palette::quantize_to_ocs(adjusted)
                                           : nearest_ocs_channels(adjusted);
                        float t = target_grid.source_weight;
                        dithered_image[x, y] = t == 0.0f ? snapped
                                                         : snapped * (1.0f - t) + image[x, y] * t;
                        return {color_space::linear_to_oklab(snapped), 0.5f};
                    });
            }
        }

        // A Best sweep already distributes trials across workers. Reuse
        // its nested parallelism guard and accumulate errors in row order.
        const Image& targets = use_error_diffusion ? dithered_image : image;
        std::vector<float> errors(h);
        pipeline::parallel_for(h, [&](std::size_t y) {
            auto row = targets.row(y);
            auto start = base_srgb[0];
            auto scanline = opts.greedy
                                ? encode_scanline_greedy(row, start, pre, srgb_span)
                                : encode_scanline_dp(
                                      row, start, pre, srgb_span, opts.beam_width, opts.metric);
            if (!opts.greedy && opts.triple_beam > 0) {
                refine_triple(
                    scanline.values, row, start, pre, srgb_span, opts.triple_beam, opts.metric);
            }
            std::copy(scanline.values.begin(),
                      scanline.values.end(),
                      ham_values.begin() + static_cast<std::ptrdiff_t>(y * w));
            errors[y] = scanline.error;
        });
        double sum = 0;
        for (float error : errors)
            sum += static_cast<double>(error);
        total_error = static_cast<float>(sum);
    }

    // Encode HAM values to bitplanes
    auto planes = bitplane::encode(ham_values, w, h, num_bitplanes);
    if (!planes) return std::unexpected{planes.error()};

    std::string base_pal_name = std::move(base_pal.name);
    return HamResult{
        *std::move(planes),
        std::move(base_pal.colors),
        total_error,
        {},  // no scanline_palettes
        {},  // no copper_changes
        0,   // changes_per_line
        std::move(base_pal_name),
    };
}

// ---------------------------------------------------------------------------
// Copper HAM encoder: per-scanline base palette
//
// For each scanline, generate an optimal base palette from just that row's
// pixels, then encode that scanline with HAM using its local palette.
// The copper coprocessor changes palette registers each scanline.
// ---------------------------------------------------------------------------

// For copper HAM: find the best K base palette swaps by trial encoding.
// Encode the row with current palette, track which SET operations were
// used. For each swap candidate: replace an unused/low-value slot with
// a color that would reduce the highest per-pixel errors. Verify by
// re-encoding.
struct HamSwap {
    std::size_t slot;
    Color3f new_color;
};

std::vector<HamSwap> find_ham_swaps(
    std::span<const Color3f> row,
    std::vector<Color3f>& current_pal,
    std::size_t num_base_colors,
    std::size_t data_bits,
    std::size_t changes_per_line,
    amiga::Chipset chipset,
    bool best_quality,
    // Optional neighbor rows (prev_row, next_row) and per-row weights.
    // When non-empty, measure_row_error scores each candidate palette by
    // running independent rolling HAM-state encodes on every row and
    // summing weighted errors — same idea as copper.cpp's swap planner.
    // ham_convert's DynamicHires uses 3-line context (last+current+next)
    // since 0.8.1 to reduce per-line palette flicker. Caller passes
    // {prev,curr,next} with weights {decay,1.0,decay}.
    std::span<const std::span<const Color3f>> extra_rows,
    std::span<const float> extra_weights) {

    auto w = row.size();
    std::vector<HamSwap> swaps;

    // Helper: encode the row with a given palette and return total HAM error.
    // Used to verify a candidate swap actually reduces error before committing.
    auto measure_row_error = [&](std::span<const Color3f> pal) -> float {
        std::vector<SRGBColor> ps(num_base_colors);
        for (std::size_t i = 0; i < num_base_colors; ++i)
            ps[i] = linear_to_srgb8(pal[i]);
        HamPrecomp pre{pal, data_bits};
        auto encode_one_row = [&](std::span<const Color3f> r) {
            SRGBColor p = ps.empty() ? SRGBColor{0, 0, 0} : ps[0];
            float err = 0.0f;
            for (auto x : r) {
                auto res = encode_ham_pixel_impl(p, x, pre, std::span<const SRGBColor>{ps});
                err += res.error;
                p = res.result_color;
            }
            return err;
        };
        float err = encode_one_row(row);
        // Add weighted neighbor-row contributions when provided. Each
        // neighbor row gets its own rolling HAM state (same algorithm
        // hardware would run on it), and the weighted error sums into
        // the per-trial score. This gives the planner a "what palette
        // works for this row AND its neighbors" signal — the inner-
        // loop equivalent of copper.cpp's neighbor-row weighting.
        for (std::size_t i = 0; i < extra_rows.size(); ++i) {
            auto& nr = extra_rows[i];
            if (nr.empty()) continue;
            float wgt = (i < extra_weights.size()) ? extra_weights[i] : 1.0f;
            err += wgt * encode_one_row(nr);
        }
        return err;
    };

    // Fast (default) path: original single-candidate greedy. ~5-10× cheaper
    // than the best-quality planner; sufficient for interactive web use and
    // most CLI runs. Each iteration: pick the row's worst pixel as the only
    // candidate, replace the least-used SET slot with its OCS-quantized
    // value if and only if the swap reduces total row error. Bail on the
    // first regression (further swaps from this state typically don't help).
    if (!best_quality) {
        for (std::size_t s = 0; s < changes_per_line; ++s) {
            std::vector<SRGBColor> pal_srgb(num_base_colors);
            for (std::size_t i = 0; i < num_base_colors; ++i)
                pal_srgb[i] = linear_to_srgb8(current_pal[i]);

            SRGBColor prev = pal_srgb.empty() ? SRGBColor{0, 0, 0} : pal_srgb[0];

            std::vector<std::size_t> set_count(num_base_colors, 0);
            float worst_pixel_error = 0.0f;
            Color3f worst_pixel_target{};
            float base_err = 0.0f;

            HamPrecomp swap_pre{std::span<const Color3f>{current_pal.data(), num_base_colors},
                                data_bits};

            for (std::size_t x = 0; x < w; ++x) {
                auto result = encode_ham_pixel_impl(
                    prev, row[x], swap_pre, std::span<const SRGBColor>{pal_srgb});
                auto [control, data_idx] = split_ham_value(result.value, data_bits);
                if (control == 0) set_count[data_idx]++;
                if (result.error > worst_pixel_error) {
                    worst_pixel_error = result.error;
                    worst_pixel_target = row[x];
                }
                base_err += result.error;
                prev = result.result_color;
            }

            if (worst_pixel_error < 1e-6f) break;

            std::size_t min_slot = 1;
            std::size_t min_count = std::numeric_limits<std::size_t>::max();
            for (std::size_t k = 1; k < num_base_colors; ++k) {
                if (set_count[k] < min_count) {
                    min_count = set_count[k];
                    min_slot = k;
                }
            }

            auto new_color = (chipset != amiga::Chipset::aga)
                                 ? palette::quantize_to_ocs(worst_pixel_target)
                                 : worst_pixel_target;

            auto old_color = current_pal[min_slot];
            current_pal[min_slot] = new_color;
            float trial_err = measure_row_error(
                std::span<const Color3f>{current_pal.data(), num_base_colors});
            if (trial_err > base_err) {
                current_pal[min_slot] = old_color;
                break;
            }
            swaps.push_back({min_slot, new_color});
        }
        return swaps;
    }

    // Best-quality path (--best): per iteration, build a multi-
    // candidate × multi-slot search and pick the (slot, color) pair that
    // drops row error the most. Don't bail on a single failed candidate —
    // only stop when NO candidate-slot pair improves the row. ~5-10×
    // cost of the fast path. Mirrors strips's per-strip planner shape.
    for (std::size_t s = 0; s < changes_per_line; ++s) {
        std::vector<SRGBColor> pal_srgb(num_base_colors);
        for (std::size_t i = 0; i < num_base_colors; ++i)
            pal_srgb[i] = linear_to_srgb8(current_pal[i]);

        SRGBColor prev = pal_srgb.empty() ? SRGBColor{0, 0, 0} : pal_srgb[0];

        std::vector<std::size_t> set_count(num_base_colors, 0);
        float base_err = 0.0f;

        HamPrecomp swap_pre{std::span<const Color3f>{current_pal.data(), num_base_colors},
                            data_bits};

        // Track per-pixel error for top-K worst-pixel candidate selection.
        struct PxErr {
            float err;
            std::size_t x;
        };
        std::vector<PxErr> px_errs(w);

        for (std::size_t x = 0; x < w; ++x) {
            auto result = encode_ham_pixel_impl(
                prev, row[x], swap_pre, std::span<const SRGBColor>{pal_srgb});
            auto [control, data_idx] = split_ham_value(result.value, data_bits);
            if (control == 0) set_count[data_idx]++;
            base_err += result.error;
            px_errs[x] = {result.error, x};
            prev = result.result_color;
        }

        // Build candidate target colors: top-K highest-error source pixels
        // (OCS-quantised on OCS, dedup by 12-bit key) + OKLab centroid of
        // the K worst pixels. Centroid often beats any single pixel when a
        // smooth high-error region (skin, sky band) needs a fresh anchor.
        constexpr std::size_t kTopK = 16;
        std::partial_sort(px_errs.begin(),
                          px_errs.begin() + static_cast<std::ptrdiff_t>(std::min(kTopK, w)),
                          px_errs.end(),
                          [](const PxErr& a, const PxErr& b) { return a.err > b.err; });
        if (px_errs.empty() || px_errs[0].err < 1e-6f) break;

        std::vector<Color3f> cands;
        cands.reserve(kTopK + 1);
        std::array<bool, 4096> seen{};
        auto add_cand = [&](Color3f c) {
            auto cs = (chipset != amiga::Chipset::aga) ? palette::quantize_to_ocs(c) : c;
            auto key = palette::linear_to_ocs(cs);
            if (chipset == amiga::Chipset::aga || !seen[key]) {
                if (chipset != amiga::Chipset::aga) seen[key] = true;
                cands.push_back(cs);
            }
        };
        std::size_t topk_used = std::min(kTopK, w);
        double sumL = 0.0, suma = 0.0, sumb = 0.0;
        for (std::size_t i = 0; i < topk_used; ++i) {
            auto x = px_errs[i].x;
            add_cand(row[x]);
            auto lab = color_space::linear_to_oklab(row[x]);
            sumL += static_cast<double>(lab.L);
            suma += static_cast<double>(lab.a);
            sumb += static_cast<double>(lab.b);
        }
        if (topk_used > 0) {
            OKLab centroid{static_cast<float>(sumL / static_cast<double>(topk_used)),
                           static_cast<float>(suma / static_cast<double>(topk_used)),
                           static_cast<float>(sumb / static_cast<double>(topk_used))};
            add_cand(color_space::oklab_to_linear(centroid).clamped());
        }

        // Candidate slots: every SET slot (k>=1), sorted least-used first.
        // The best-quality planner is already opt-in (--best), so
        // we don't compromise on search width here — searching every slot
        // catches popular-slot swaps that re-route many SET pixels through
        // cheaper MODIFY chains.
        std::vector<std::size_t> slot_order;
        slot_order.reserve(num_base_colors - 1);
        for (std::size_t k = 1; k < num_base_colors; ++k)
            slot_order.push_back(k);
        std::sort(slot_order.begin(), slot_order.end(), [&](std::size_t a, std::size_t b) {
            return set_count[a] < set_count[b];
        });
        std::size_t slot_trials = slot_order.size();

        // Parallelise the candidate × slot search. Each trial is
        // independent given a thread-local palette copy with the swap
        // applied; measure_row_error reads but doesn't write shared
        // state. Sequential trials are the dominant cost in --best
        // mode (16 cands × 15 slots × 7 swaps × ~213 rows × 5 passes
        // = ~1.8M row encodes), so parallelising here lifts the whole
        // HAM6+sliced+best path from single-thread to N-core.
        struct TrialResult {
            float err = std::numeric_limits<float>::max();
            Color3f color{};
            std::size_t slot = 0;
        };
        std::size_t total_trials = cands.size() * slot_trials;
        std::vector<TrialResult> trials(total_trials);
        pipeline::parallel_for(total_trials, [&](std::size_t idx) {
            std::size_t ci = idx / slot_trials;
            std::size_t si = idx % slot_trials;
            auto slot = slot_order[si];
            std::vector<Color3f> local_pal(current_pal.begin(), current_pal.end());
            local_pal[slot] = cands[ci];
            float trial = measure_row_error(
                std::span<const Color3f>{local_pal.data(), num_base_colors});
            trials[idx] = {trial, cands[ci], slot};
        });
        float best_trial = base_err;
        Color3f best_color{};
        std::size_t best_slot = 0;
        bool any_improve = false;
        for (auto& t : trials) {
            if (t.err < best_trial) {
                best_trial = t.err;
                best_color = t.color;
                best_slot = t.slot;
                any_improve = true;
            }
        }

        if (!any_improve) break;
        current_pal[best_slot] = best_color;
        swaps.push_back({best_slot, best_color});
    }

    return swaps;
}

Result<HamResult> encode_ham_copper_generic(const Image& image,
                                            std::size_t num_base_colors,
                                            std::size_t num_bitplanes,
                                            amiga::Chipset chipset,
                                            bool is_hires,
                                            const HamOptions& opts,
                                            std::size_t override_changes) {

    auto w = image.width();
    auto h = image.height();

    if (w == 0 || h == 0) {
        return std::unexpected{Error{
            ErrorCode::invalid_dimensions,
            "Image dimensions must be non-zero",
        }};
    }

    auto data_bits = num_bitplanes - 2;
    std::size_t changes_per_line;
    if (override_changes > 0) {
        changes_per_line = override_changes;
    } else {
        changes_per_line = copper::max_changes_per_line(
            num_bitplanes, true, is_hires, chipset, opts.skip_initial_swap_rows > 0);
    }

    // Global base palette. User-supplied via --palette takes precedence
    // (trimmed/padded to num_base_colors); otherwise quantize from image.
    Palette base_pal;
    if (!opts.external_palette.empty()) {
        base_pal.name = "user";
        base_pal.colors = opts.external_palette;
        if (base_pal.colors.size() > num_base_colors) base_pal.colors.resize(num_base_colors);
    } else {
        base_pal = choose_ham_palette(
            image, num_base_colors, chipset, opts.palette_diversity, opts.quantizer);
    }
    while (base_pal.colors.size() < num_base_colors) {
        base_pal.colors.push_back(Color3f{0.0f, 0.0f, 0.0f});
    }

    // For interlace, each field accumulates palette swaps independently so a
    // single per-line K-swap budget covers one row's diff (vs cumulative two
    // rows when fields share state).
    bool is_lace = opts.skip_initial_swap_rows > 0;

    // Error diffusion state
    bool use_error_diffusion = dither::uses_error_diffusion(opts.dither_method);
    bool use_ordered = (opts.dither_method != dither::Method::none) &&
                       dither::is_ordered(opts.dither_method);
    bool use_pal_aware = dither::is_yliluoma(opts.dither_method);

    // For error diffusion: pre-dither image to chipset precision (same fix
    // as non-copper path). The dithered image is used for both copper palette
    // selection and HAM encoding.
    Image dithered_image(0, 0);
    if (use_error_diffusion) {
        dithered_image = Image(w, h);
        dither::Settings d_settings{
            .method = opts.dither_method,
            .strength = opts.dither_strength,
            .error_clamp = opts.error_clamp,
            .serpentine = true,
        };
        dither::diffuse_raw_buffer(
            image,
            d_settings,
            [&](const OKLab& target, std::size_t x, std::size_t y) -> dither::PickResult {
                auto adjusted = color_space::oklab_to_linear(target);
                adjusted.r = std::clamp(adjusted.r, 0.0f, 1.0f);
                adjusted.g = std::clamp(adjusted.g, 0.0f, 1.0f);
                adjusted.b = std::clamp(adjusted.b, 0.0f, 1.0f);
                auto quantized = (chipset != amiga::Chipset::aga)
                                     ? palette::quantize_to_ocs(adjusted)
                                     : adjusted;
                dithered_image[x, y] = quantized;
                return {color_space::linear_to_oklab(quantized), 0.5f};
            });
    }

    // Use pre-dithered image for error diffusion, original for other modes
    const Image& encode_image = use_error_diffusion ? dithered_image : image;

    struct PassResult {
        std::vector<std::uint8_t> ham_values;
        std::vector<std::vector<Color3f>> scanline_palettes;
        std::vector<std::vector<copper::CopperChange>> all_changes;
        std::vector<Color3f> base_used;
        float total_error;
    };

    // Single shared global progress counter so best's many run_passes
    // calls together cover 0..100% in one monotone sweep instead of N
    // visually-distinct sub-bars. Each row processed contributes one
    // weighted "work unit":
    //   - pass 1 (sequential sliced planning) ≈ 5% of run_passes time
    //   - pass 2 (parallel DP beam search)  ≈ 95%
    // so weighting per-row bumps gives a near-linear bar in wall time.
    //
    // best does the initial encode plus kSlicedBestRefineIters extra
    // refinement passes (no early-stop — predictable progress + every
    // iteration is a chance to find a lower-error palette centroid).
    // User explicitly OK'd more compute for better quality.
    constexpr float kPass1Weight = 0.05f;
    constexpr float kPass2Weight = 0.95f;
    constexpr int kSlicedBestRefineIters = 4;
    float run_passes_count = opts.best ? static_cast<float>(1 + kSlicedBestRefineIters) : 1.0f;
    float total_units = run_passes_count * (kPass1Weight * static_cast<float>(h) +
                                            kPass2Weight * static_cast<float>(h));
    std::atomic<float> work_done{0.0f};
    auto add_work = [&](float weight) {
        // Lock-free float accumulate: load → add → CAS-with-retry.
        float old = work_done.load(std::memory_order_relaxed);
        while (!work_done.compare_exchange_weak(old, old + weight)) {}
    };
    // Pass 2 calls report_global from N parallel workers — without
    // serialisation the per-thread on_progress invocations interleave
    // on stdout (e.g. "30.0% [encoding] / 31.0% [encoding]" garbled).
    // The mutex only guards the callback dispatch, not the work.
    std::mutex progress_mu;
    auto report_global = [&](std::string_view stage) {
        if (!opts.on_progress) return;
        float p = std::clamp(work_done.load() / total_units, 0.0f, 1.0f);
        std::lock_guard<std::mutex> lock(progress_mu);
        opts.on_progress(p, stage);
    };

    // Beam width is per-call so refinement passes (best loop below)
    // can ask for a wider DP beam than the initial encode. Wider beam
    // = higher PSNR per row at proportional CPU cost — exactly the
    // tradeoff best trades on.
    auto run_passes = [&](const std::vector<Color3f>& initial_base,
                          std::string_view stage,
                          std::size_t beam_width) -> PassResult {
        PassResult out;
        out.ham_values.assign(w * h, 0);
        out.scanline_palettes.assign(h, {});
        out.all_changes.assign(h, {});
        out.base_used = initial_base;
        out.total_error = 0.0f;

        std::vector<Color3f> current_pal = initial_base;
        std::vector<Color3f> current_pal_f2 = initial_base;

        // Pass 1 (sequential): per-row sliced planning. Each row mutates
        // current_pal, so this must be serial. Cheap vs the beam search.
        report_global(stage);
        std::size_t pass1_step = std::max<std::size_t>(1, h / 20);
        // 3-line neighbor context experimentally hurt HAM6+sliced across
        // 4 hero images at both weight=0.25 and weight=0.5 (chuck31
        // -0.46/-0.50 dB, electrichues02 -0.09/-0.10, lovers -0.40,
        // fromthe +0.08). HAM op selection is sequential-state-bound
        // within a row, so scoring a palette against neighbor rows
        // (which roll their own HAM state from the same palette) adds
        // noise that doesn't represent real chip behavior. The
        // ham_convert 3-line trick applies to palette quantisation,
        // not the per-line sliced swap planner. Disabled by default;
        // structure preserved for future experimentation.
        constexpr float kHamNeighbourDecay = 0.0f;
        std::array<std::span<const Color3f>, 2> neighbour_rows;
        std::array<float, 2> neighbour_weights = {kHamNeighbourDecay, kHamNeighbourDecay};
        for (std::size_t y = 0; y < h; ++y) {
            auto row = encode_image.row(y);
            auto& pal_for_row = (is_lace && (y & 1)) ? current_pal_f2 : current_pal;
            auto row_k = (y < opts.skip_initial_swap_rows) ? std::size_t{0} : changes_per_line;
            std::size_t nb_count = 0;
            if (y > 0) {
                neighbour_rows[nb_count] = encode_image.row(y - 1);
                neighbour_weights[nb_count] = kHamNeighbourDecay;
                ++nb_count;
            }
            if (y + 1 < h) {
                neighbour_rows[nb_count] = encode_image.row(y + 1);
                neighbour_weights[nb_count] = kHamNeighbourDecay;
                ++nb_count;
            }
            std::span<const std::span<const Color3f>> rows_view(neighbour_rows.data(), nb_count);
            std::span<const float> weights_view(neighbour_weights.data(), nb_count);
            auto swaps = find_ham_swaps(row,
                                        pal_for_row,
                                        num_base_colors,
                                        data_bits,
                                        row_k,
                                        chipset,
                                        opts.best,
                                        rows_view,
                                        weights_view);
            std::vector<copper::CopperChange> line_changes;
            line_changes.reserve(swaps.size());
            for (auto& [slot, color] : swaps) {
                line_changes.push_back({static_cast<std::uint8_t>(slot), color});
            }
            out.all_changes[y] = std::move(line_changes);
            out.scanline_palettes[y] = pal_for_row;
            add_work(kPass1Weight);
            if ((y + 1) % pass1_step == 0) report_global(stage);
        }

        // Pass 2 (parallel): DP beam search per row, independent across rows.
        std::atomic<std::size_t> next_y{0};
        std::atomic<double> atomic_err{0.0};
        std::atomic<std::size_t> rows_done{0};
        auto worker = [&]() {
            while (true) {
                auto y = next_y.fetch_add(1);
                if (y >= h) break;
                auto row = encode_image.row(y);
                auto& pal_for_row = out.scanline_palettes[y];

                std::vector<SRGBColor> pal_srgb(num_base_colors);
                for (std::size_t i = 0; i < num_base_colors; ++i) {
                    pal_srgb[i] = linear_to_srgb8(pal_for_row[i]);
                }
                std::span<const SRGBColor> srgb_span{pal_srgb};
                SRGBColor start = pal_srgb.empty() ? SRGBColor{0, 0, 0} : pal_srgb[0];

                HamPrecomp line_pre{std::span<const Color3f>{pal_for_row.data(), num_base_colors},
                                    data_bits};

                float err;
                if (use_pal_aware) {
                    auto sl = encode_scanline_ham_pal_aware(
                        row, start, line_pre, srgb_span,
                        opts.dither_method, opts.dither_strength, y);
                    std::copy(sl.values.begin(),
                              sl.values.end(),
                              out.ham_values.begin() + static_cast<std::ptrdiff_t>(y * w));
                    err = sl.error;
                } else if (use_ordered) {
                    std::vector<Color3f> dithered_row(w);
                    for (std::size_t x = 0; x < w; ++x)
                        dithered_row[x] = ordered_dither_target(row[x], opts.dither_method, x, y, opts.dither_strength);
                    std::span<const Color3f> dr{dithered_row};
                    auto scanline = encode_scanline_dp(
                        dr, start, line_pre, srgb_span, beam_width, opts.metric);
                    if (opts.triple_beam > 0) {
                        refine_triple(scanline.values,
                                      dr,
                                      start,
                                      line_pre,
                                      srgb_span,
                                      opts.triple_beam,
                                      opts.metric);
                    }
                    std::copy(scanline.values.begin(),
                              scanline.values.end(),
                              out.ham_values.begin() + static_cast<std::ptrdiff_t>(y * w));
                    err = scanline.error;
                } else {
                    auto scanline = encode_scanline_dp(
                        row, start, line_pre, srgb_span, beam_width, opts.metric);
                    if (opts.triple_beam > 0) {
                        refine_triple(scanline.values,
                                      row,
                                      start,
                                      line_pre,
                                      srgb_span,
                                      opts.triple_beam,
                                      opts.metric);
                    }
                    std::copy(scanline.values.begin(),
                              scanline.values.end(),
                              out.ham_values.begin() + static_cast<std::ptrdiff_t>(y * w));
                    err = scanline.error;
                }
                double old = atomic_err.load(std::memory_order_relaxed);
                while (!atomic_err.compare_exchange_weak(old, old + static_cast<double>(err))) {}
                rows_done.fetch_add(1);
                add_work(kPass2Weight);
                report_global(stage);
            }
        };

        auto n_threads = std::max<unsigned>(1, std::thread::hardware_concurrency());
        if (n_threads > h) n_threads = static_cast<unsigned>(h);
        if (n_threads == 1) {
            worker();
        } else {
            std::vector<std::jthread> threads;
            threads.reserve(n_threads);
            for (unsigned i = 0; i < n_threads; ++i)
                threads.emplace_back(worker);
            threads.clear();  // join on destruction
        }
        out.total_error = static_cast<float>(atomic_err.load());
        report_global(stage);
        return out;
    };

    // Single-counter progress: both run_passes calls feed the same
    // global work_done/total_units accumulator above, so the bar walks
    // 0..100 monotonically across both passes (and across pass1+pass2
    // inside each).
    auto best = run_passes(base_pal.colors, "encoding", opts.beam_width);

    // Joint base-palette + sliced refinement (--best only). The
    // initial choose_ham_palette base is fixed without knowing what
    // sliced will do per row; refinement re-picks each slot as the OKLab
    // centroid of the per-row palettes the previous pass settled into,
    // then re-encodes from that better starting point. Each iteration
    // either lowers total_error (kept) or doesn't (kept anyway as the
    // basis for the next centroid — different palettes can break out
    // of local minima even when this one didn't help). Always tracks
    // `best` so we keep the lowest-error result regardless of which
    // iteration produced it.
    //
    // Fixed kSlicedBestRefineIters iterations rather than convergence-
    // based early stop: predictable progress, and the centroid update
    // is non-monotonic in error (one bad iter can be followed by a
    // good one).
    auto centroid_refine = [&](const PassResult& src) {
        std::vector<Color3f> refined = src.base_used;
        for (std::size_t k = 1; k < num_base_colors; ++k) {
            double sumL = 0.0, suma = 0.0, sumb = 0.0;
            for (std::size_t y = 0; y < h; ++y) {
                auto lab = color_space::linear_to_oklab(src.scanline_palettes[y][k]);
                sumL += static_cast<double>(lab.L);
                suma += static_cast<double>(lab.a);
                sumb += static_cast<double>(lab.b);
            }
            auto inv = 1.0 / static_cast<double>(h);
            OKLab centroid{static_cast<float>(sumL * inv),
                           static_cast<float>(suma * inv),
                           static_cast<float>(sumb * inv)};
            auto lin = color_space::oklab_to_linear(centroid);
            lin.r = std::clamp(lin.r, 0.0f, 1.0f);
            lin.g = std::clamp(lin.g, 0.0f, 1.0f);
            lin.b = std::clamp(lin.b, 0.0f, 1.0f);
            refined[k] = (chipset != amiga::Chipset::aga) ? palette::quantize_to_ocs(lin) : lin;
        }
        return refined;
    };
    if (opts.best && changes_per_line > 0 && h > 0) {
        // Pure centroid refinement is a fixed-point iteration — it
        // converges in 1–2 passes and pure looping doesn't gain past
        // that. To keep finding real improvements we alternate centroid
        // refine with JITTERED centroid refine: every odd iter we add a
        // small deterministic OKLab nudge to each slot, giving the next
        // pass a perturbed starting state that can escape the local
        // minimum the pure centroid sat in.
        //
        // Quadruple the beam for refinement passes (default 16 → 64).
        // Wider DP beam typically buys +0.3..1 dB on top of the centroid
        // refine, moving best clearly into "visibly better"
        // territory.
        auto refine_beam = std::max(opts.beam_width, std::size_t{64});
        auto jitter = [&](std::vector<Color3f>& pal, std::uint32_t seed) {
            // Low-discrepancy hash → deterministic per-slot OKLab nudge
            // of ≤0.02 (≈ ΔE 7) on every channel. Small enough to keep
            // each slot near its centroid, big enough to break ties at
            // the per-row swap-pick step.
            for (std::size_t k = 1; k < pal.size(); ++k) {
                auto h32 = seed * 2654435761u + static_cast<std::uint32_t>(k) * 0x9E3779B9u;
                auto unit = [&](unsigned shift) {
                    return (static_cast<float>((h32 >> shift) & 0xFFFFu) / 65535.0f - 0.5f) * 0.04f;
                };
                auto lab = color_space::linear_to_oklab(pal[k]);
                lab.L += unit(0);
                lab.a += unit(8);
                lab.b += unit(16);
                auto lin = color_space::oklab_to_linear(lab);
                lin.r = std::clamp(lin.r, 0.0f, 1.0f);
                lin.g = std::clamp(lin.g, 0.0f, 1.0f);
                lin.b = std::clamp(lin.b, 0.0f, 1.0f);
                pal[k] = (chipset != amiga::Chipset::aga) ? palette::quantize_to_ocs(lin) : lin;
            }
        };

        PassResult latest = best;  // copy — must not move-from best
                                   // (retry may never improve and we'd
                                   // be left with empty vectors).
        for (int iter = 0; iter < kSlicedBestRefineIters; ++iter) {
            auto refined = centroid_refine(latest);
            // Odd iters: jitter (escape fixed point). Even iters: pure
            // centroid (consolidate after the perturbation).
            if (iter & 1) jitter(refined, static_cast<std::uint32_t>(iter + 1));
            auto retry = run_passes(refined, "refining", refine_beam);
            if (retry.total_error < best.total_error) {
                best = retry;  // copy: still need retry as next `latest`
            }
            latest = std::move(retry);
        }
    }
    if (opts.on_progress) opts.on_progress(1.0f, "done");

    auto planes = bitplane::encode(best.ham_values, w, h, num_bitplanes);
    if (!planes) return std::unexpected{planes.error()};

    return HamResult{
        *std::move(planes),
        std::move(best.base_used),
        best.total_error,
        std::move(best.scanline_palettes),
        std::move(best.all_changes),
        changes_per_line,
        std::move(base_pal.name),
    };
}

}  // namespace

// Public forwarders — declared in ham.hpp.
HamPixelResult encode_ham_pixel(SRGBColor prev,
                                Color3f target,
                                const HamPrecomp& pre,
                                std::span<const SRGBColor> base_srgb) {
    return encode_ham_pixel_impl(prev, target, pre, base_srgb);
}

ScanlineResult encode_scanline_dp_per_strip(std::span<const Color3f> target_row,
                                            SRGBColor start_color,
                                            std::span<const HamPrecomp> pres,
                                            std::span<const std::span<const SRGBColor>> base_srgbs,
                                            std::span<const std::uint16_t> strip_for_x,
                                            std::size_t beam_width,
                                            HamMetric metric) {
    return encode_scanline_dp_per_strip_impl(
        target_row, start_color, pres, base_srgbs, strip_for_x, beam_width, metric);
}

float score_scanline_dp_per_strip_from(std::span<const Color3f> target_row,
                                       const DpBeam& seed,
                                       std::size_t x0,
                                       std::span<const HamPrecomp> pres,
                                       std::span<const std::span<const SRGBColor>> base_srgbs,
                                       std::span<const std::uint16_t> strip_for_x,
                                       std::size_t beam_width,
                                       HamMetric metric,
                                       std::span<const std::size_t> capture_x,
                                       std::vector<DpBeam>* captures) {
    if (metric == HamMetric::oklab2)
        return score_scanline_dp_per_strip_from_t<HamMetric::oklab2>(
            target_row, seed, x0, pres, base_srgbs, strip_for_x, beam_width, capture_x, captures);
    return score_scanline_dp_per_strip_from_t<HamMetric::srgb_mse>(
        target_row, seed, x0, pres, base_srgbs, strip_for_x, beam_width, capture_x, captures);
}

ScanlineResult encode_scanline_ham_pal_aware_per_strip(
    std::span<const Color3f> target_row,
    SRGBColor start_color,
    std::span<const HamPrecomp> pres,
    std::span<const std::span<const SRGBColor>> base_srgbs,
    std::span<const std::uint16_t> strip_for_x,
    dither::Method method,
    float strength,
    std::size_t y) {
    return encode_scanline_ham_pal_aware_per_strip_impl(
        target_row, start_color, pres, base_srgbs, strip_for_x, method, strength, y);
}

void refine_scanline_triple_per_strip(std::vector<std::uint8_t>& values,
                                      std::span<const Color3f> target_row,
                                      SRGBColor start_color,
                                      std::span<const HamPrecomp> pres,
                                      std::span<const std::span<const SRGBColor>> base_srgbs,
                                      std::span<const std::uint16_t> strip_for_x,
                                      std::size_t beam_k,
                                      HamMetric metric) {
    refine_triple_per_strip(
        values, target_row, start_color, pres, base_srgbs, strip_for_x, beam_k, metric);
}

// ===========================================================================
// Public API: Generic HAM encoding
// ===========================================================================

Result<HamResult> encode_ham(const Image& image,
                             amiga::Mode mode,
                             amiga::Chipset chipset,
                             const HamOptions& opts) {
    auto params = amiga::get_mode_params(mode);
    if (!params.is_ham) {
        return std::unexpected{Error{
            ErrorCode::unsupported_mode,
            "Mode is not a HAM mode",
        }};
    }
    auto num_base_colors = params.max_colors;
    auto num_bitplanes = params.bitplane_depth;
    return encode_ham_generic(image, num_base_colors, num_bitplanes, chipset, opts);
}

namespace {

// A SET owns each of its channels until a MODIFY replaces that channel
// or another SET replaces all three. Fit the original byte targets across
// those lifetimes, holding the emitted operations fixed. Slot zero is the
// scanline reset and border color, so it is never a fitting variable.
void fit_held_channels(const Image& image,
                       const ssimulacra2::PrecomputedSource& reference,
                       float score,
                       HamResult& result,
                       Image& preview) {
    auto ops = bitplane::decode(result.planes);
    if (!ops) return;
    struct Channel {
        std::uint64_t sum = 0;
        std::uint64_t count = 0;
        void add(std::uint8_t v) {
            sum += v;
            ++count;
        }
        std::uint8_t fit(std::uint8_t fallback) const {
            if (!count) return fallback;
            const auto step = 17 * count;
            return static_cast<std::uint8_t>(((sum + step / 2) / step) * 17);
        }
    };
    struct Slot {
        Channel r, g, b;
    };
    std::array<Slot, 16> slots{};
    for (std::size_t y = 0; y < image.height(); ++y) {
        Slot* slot = nullptr;
        bool r = false, g = false, b = false;
        for (std::size_t x = 0; x < image.width(); ++x) {
            auto [op, index] = split_ham_value((*ops)[y * image.width() + x], 4);
            switch (static_cast<HamOp>(op)) {
            case HamOp::set_palette:
                slot = index ? &slots[index] : nullptr;
                r = g = b = true;
                break;
            case HamOp::modify_red:
                r = false;
                break;
            case HamOp::modify_green:
                g = false;
                break;
            case HamOp::modify_blue:
                b = false;
                break;
            }
            if (!slot || !(r || g || b)) continue;
            const auto target = linear_to_srgb8(image[x, y]);
            if (r) slot->r.add(target.r);
            if (g) slot->g.add(target.g);
            if (b) slot->b.add(target.b);
        }
    }

    bool changed = false;
    auto consider = [&](std::size_t index, SRGBColor candidate) {
        auto& entry = result.base_palette[index];
        const auto old = entry;
        auto fit = srgb8_to_linear(candidate);
        if (fit == old) return;
        entry = fit;
        auto rendered = render_ham(result.planes, result.base_palette, 4);
        float next = rendered ? ssimulacra2::compute(reference, rendered->pixels()) : score;
        if (next > score) {
            score = next;
            preview = *std::move(rendered);
            changed = true;
        } else {
            entry = old;
        }
    };
    for (std::size_t i = 1; i < slots.size(); ++i) {
        const auto& slot = slots[i];
        if (!slot.r.count) continue;  // Every SET contributes all three channels.
        auto c = linear_to_srgb8(result.base_palette[i]);
        consider(i, {slot.r.fit(c.r), slot.g.fit(c.g), slot.b.fit(c.b)});
    }

    // A good mean for the held pixels can still introduce a visible
    // fringe. Once the joint fits are complete, try one DAC step either
    // side of each channel, keeping only gains in the decoded image.
    for (std::size_t i = 1; i < slots.size(); ++i) {
        if (!slots[i].r.count) continue;
        for (auto channel : {&SRGBColor::r, &SRGBColor::g, &SRGBColor::b}) {
            const auto center = linear_to_srgb8(result.base_palette[i]);
            for (int offset : {-17, 17}) {
                const int value = center.*channel + offset;
                if (value < 0 || value > 255) continue;
                auto neighbor = center;
                neighbor.*channel = static_cast<std::uint8_t>(value);
                consider(i, neighbor);
            }
        }
    }
    if (changed) {
        double error = 0.0;
        for (std::size_t i = 0; i < image.pixels().size(); ++i) {
            error += static_cast<double>(
                score_oklab2(color_space::linear_to_oklab(image.pixels()[i]),
                             color_space::linear_to_oklab(preview.pixels()[i])));
        }
        result.total_error = static_cast<float>(error);
    }
}

// Both streams use the same palette at every position. A SET ignores
// the incoming color, and a MODIFY can change streams when both hold
// exactly the same color. Track the cheapest legal path ending in each
// stream. This reuses the two searches, even across visible Copper MOVEs.
void mix_ham(const Image& source,
             const ssimulacra2::PrecomputedSource& reference,
             const bitplane::BitplaneData& initial,
             const Image& original,
             float floor,
             std::vector<std::uint8_t>& ops,
             Image& trial,
             float& score,
             float& error) {
    const auto first = bitplane::decode(initial);
    if (!first || first->size() != ops.size() || *first == ops) return;
    const auto w = source.width(), h = source.height();
    const auto palette_size = std::size_t{1} << (initial.depth - 2);
    Image mixed(w, h);
    std::vector<std::uint8_t> values(ops.size());
    std::vector<std::array<bool, 2>> parent(w);
    double total = 0;
    for (std::size_t y = 0; y < h; ++y) {
        std::array<float, 2> cost{};
        for (std::size_t x = 0; x < w; ++x) {
            const auto i = y * w + x;
            const auto previous = cost;
            const auto target = color_space::linear_to_oklab(source[x, y]);
            const bool same = x == 0 || original[x - 1, y] == trial[x - 1, y];
            for (std::size_t k = 0; k < 2; ++k) {
                const bool reset = (k ? ops[i] : (*first)[i]) < palette_size;
                const bool from_trial = (same || reset) ? previous[1] < previous[0] : k == 1;
                parent[x][k] = from_trial;
                const auto pixel = k ? trial[x, y] : original[x, y];
                cost[k] = previous[from_trial] +
                          score_oklab2(target, color_space::linear_to_oklab(pixel));
            }
        }
        bool second = cost[1] < cost[0];
        total += static_cast<double>(cost[second]);
        for (std::size_t x = w; x-- > 0;) {
            const auto i = y * w + x;
            values[i] = second ? ops[i] : (*first)[i];
            mixed[x, y] = second ? trial[x, y] : original[x, y];
            second = parent[x][second];
        }
    }
    if (values == *first || values == ops) return;
    const float next = ssimulacra2::compute(reference, mixed.pixels());
    if (!(next > std::max(score, floor) + 0.001f)) return;
    trial = std::move(mixed);
    ops = std::move(values);
    score = next;
    error = static_cast<float>(total);
}

}  // namespace

void refine_plain_ham6(const Image& image,
                       const HamOptions& opts,
                       HamResult& result,
                       Image& preview) {
    if (image.width() < 8 || image.height() < 8) return;
    ssimulacra2::PrecomputedSource reference;
    reference.prepare(image.pixels(), image.width(), image.height());
    float score = ssimulacra2::compute(reference, preview.pixels());
    if (score >= 100.0f) return;

    // Reuse the fitted palette. Best may have picked a jittered trial, so
    // regenerate the unperturbed normal palette once to include normal's
    // exact challenger. All further trials use that same palette.
    HamOptions trial = opts;
    if (!opts.best) trial.external_palette = result.base_palette;
    auto consider = [&](DiffusionTarget grid) {
        auto candidate = encode_ham_generic(image, 16, 6, amiga::Chipset::ocs, trial, grid);
        if (!candidate) return;
        if (trial.external_palette.empty()) trial.external_palette = candidate->base_palette;
        if (candidate->planes.data == result.planes.data &&
            candidate->base_palette == result.base_palette)
            return;
        auto rendered = pipeline::render_preview(
            candidate->planes, candidate->base_palette, true, false, amiga::Chipset::ocs, nullptr);
        if (!rendered) return;
        float next = ssimulacra2::compute(reference, rendered->pixels());
        if (candidate->base_palette == result.base_palette) {
            auto ops = bitplane::decode(candidate->planes);
            if (ops) {
                const float before = next;
                mix_ham(image,
                        reference,
                        result.planes,
                        preview,
                        score,
                        *ops,
                        *rendered,
                        next,
                        candidate->total_error);
                if (next > before) {
                    auto planes = bitplane::encode(*ops, image.width(), image.height(), 6);
                    if (!planes) return;
                    candidate->planes = *std::move(planes);
                }
            }
        }
        if (next > score) {
            score = next;
            candidate->base_palette_quantizer = result.base_palette_quantizer;
            result = *std::move(candidate);
            preview = *std::move(rendered);
        }
    };

    // Cap the extra interactive pass. Best also tests the full search
    // budget and a spread of source weights for gradients versus edges.
    trial.beam_width = std::min<std::size_t>(4, opts.beam_width);
    trial.triple_beam = 0;
    consider({TargetGrid::nearest, 0.25f});
    if (!opts.best) return;
    trial.beam_width = opts.beam_width;
    trial.triple_beam = opts.triple_beam;
    for (float weight : {0.0f, 0.25f, 0.5f, 0.75f}) {
        consider({TargetGrid::nearest, weight});
    }
    consider({TargetGrid::oklab});
    if (opts.external_palette.empty()) fit_held_channels(image, reference, score, result, preview);
}

// Re-search the operation stream once, after the palette search (including
// Best). A static palette and a sliced row are both single-strip cases.
// Neither register values nor the Copper schedule can change here.
void refine_fixed_ham(const Image& image,
                      const dither::Settings& settings,
                      std::size_t beam_width,
                      pipeline::PipelineResult& result,
                      float& error) {
    const auto w = image.width(), h = image.height();
    if (w < 8 || h < 8 || !dither::uses_error_diffusion(settings.method) ||
        settings.strength <= 0 || result.has_transparency)
        return;
    if (result.scap && result.strips_line_moves.size() != h) return;
    const auto bits = result.planes.depth - 2;
    if (bits != 4 && bits != 6) return;
    const auto count = std::size_t{1} << bits;
    const auto& lines = result.scanline_palettes;
    if (lines.empty()) {
        if (result.palette.size() < count) return;
    } else {
        if (lines.size() != h) return;
        for (const auto& pal : lines)
            if (pal.size() < count) return;
    }

    // Sliced OCS already fits palettes to perceptually snapped targets.
    // Give the undithered signal more weight here than in the strip trial,
    // which corrects a truncated high-nibble grid.
    const float source_weight = result.copper ? (bits == 4 ? 0.75f : 0.5f) : 0.25f;
    Image targets(w, h);
    dither::diffuse_raw_buffer(
        image,
        settings,
        [&](const OKLab& target, std::size_t x, std::size_t y) -> dither::PickResult {
            auto adjusted = color_space::oklab_to_linear(target).clamped();
            auto snap6 = [](std::uint8_t v) {
                return expand_to_8bit(static_cast<std::uint8_t>((v * 63 + 127) / 255), 6);
            };
            auto c = linear_to_srgb8(adjusted);
            auto snapped = bits == 4 ? nearest_ocs_channels(adjusted)
                                     : srgb8_to_linear({snap6(c.r), snap6(c.g), snap6(c.b)});
            targets[x, y] = snapped * (1.0f - source_weight) + image[x, y] * source_weight;
            return {color_space::linear_to_oklab(snapped), 0.5f};
        });

    Image preview(w, h);
    std::vector<std::uint8_t> ops(w * h);
    std::vector<float> errors(h);
    pipeline::parallel_for(h, [&](std::size_t y) {
        auto pal = lines.empty() ? result.palette : lines[y];
        pal.resize(count);
        std::vector<HamPrecomp> pres;
        std::vector<std::vector<SRGBColor>> colors;
        std::vector<std::span<const SRGBColor>> spans;
        std::vector<std::uint16_t> index(w);
        auto snapshot = [&]() {
            pres.emplace_back(std::span<const Color3f>{pal}, bits);
            auto& row = colors.emplace_back(count);
            std::transform(pal.begin(), pal.end(), row.begin(), linear_to_srgb8);
            spans.emplace_back(row);
        };
        snapshot();
        if (result.scap) {
            // The row snapshot already includes hblank. Ignore WAITs and
            // filler writes. A visible MOVE changes SET from its landing
            // pixel onward. The held color survives every boundary.
            const auto& slots = strips::kStrips6bplHam6.slots;
            for (const auto& move : result.strips_line_moves[y]) {
                if (move.kind != strips::ScapOpKind::kMove || move.reg >= count ||
                    move.slot_index < 0)
                    continue;
                auto slot = static_cast<std::size_t>(move.slot_index);
                if (slot >= slots.size()) continue;
                auto x = static_cast<std::size_t>(slots[slot].pixel_x);
                if (x >= w) continue;
                pal[move.reg] = palette::ocs_to_linear(move.rgb_ocs);
                snapshot();
                std::fill(index.begin() + static_cast<std::ptrdiff_t>(x),
                          index.end(),
                          static_cast<std::uint16_t>(pres.size() - 1));
            }
        }
        auto held = colors[0][0];
        auto row = encode_scanline_dp_per_strip(
            targets.row(y), held, pres, spans, index, beam_width, HamMetric::oklab2);
        errors[y] = row.error;
        for (std::size_t x = 0; x < w; ++x) {
            ops[y * w + x] = row.values[x];
            auto [ctrl, data] = split_ham_value(row.values[x], bits);
            if (ctrl == 0) held = colors[index[x]][data];
            if (ctrl == 1) held.b = expand_to_8bit(data, bits);
            if (ctrl == 2) held.r = expand_to_8bit(data, bits);
            if (ctrl == 3) held.g = expand_to_8bit(data, bits);
            preview[x, y] = srgb8_to_linear(held);
        }
    });
    ssimulacra2::PrecomputedSource reference;
    reference.prepare(image.pixels(), w, h);
    const float current = ssimulacra2::compute(reference, result.rendered.pixels());
    float score = ssimulacra2::compute(reference, preview.pixels());
    double total = 0;
    for (float value : errors)
        total += static_cast<double>(value);
    float trial_error = static_cast<float>(total);
    mix_ham(image,
            reference,
            result.planes,
            result.rendered,
            current,
            ops,
            preview,
            score,
            trial_error);
    if (!(score > current)) return;
    auto planes = bitplane::encode(ops, w, h, result.planes.depth);
    if (!planes) return;
    result.planes = *std::move(planes);
    result.rendered = std::move(preview);
    error = trial_error;
}

// ===========================================================================
// Public API: HAM6 encoding (convenience wrapper)
// ===========================================================================

Result<HamResult> encode_ham6(const Image& image, amiga::Chipset chipset, const HamOptions& opts) {
    return encode_ham(image, amiga::Mode::ham6, chipset, opts);
}

// ===========================================================================
// Public API: HAM8 encoding (convenience wrapper)
// ===========================================================================

Result<HamResult> encode_ham8(const Image& image, const HamOptions& opts) {
    return encode_ham(image, amiga::Mode::ham8, amiga::Chipset::aga, opts);
}

// ===========================================================================
// Public API: Copper HAM encoding (per-scanline base palettes)
// ===========================================================================

Result<HamResult> encode_ham_copper(const Image& image,
                                    amiga::Mode mode,
                                    amiga::Chipset chipset,
                                    const HamOptions& opts,
                                    bool is_hires,
                                    std::size_t override_changes) {
    auto params = amiga::get_mode_params(mode);
    if (!params.is_ham) {
        return std::unexpected{Error{
            ErrorCode::unsupported_mode,
            "Mode is not a HAM mode",
        }};
    }
    return encode_ham_copper_generic(
        image, params.max_colors, params.bitplane_depth, chipset, is_hires, opts, override_changes);
}

// ===========================================================================
// Public API: Render HAM bitplane data back to an Image
// ===========================================================================

Result<Image> render_ham(const bitplane::BitplaneData& planes,
                         std::span<const Color3f> base_palette,
                         std::size_t data_bits) {
    // Decode bitplanes to raw index values
    auto decoded = bitplane::decode(planes);
    if (!decoded) return std::unexpected{decoded.error()};

    auto w = planes.width;
    auto h = planes.height;
    // Pre-convert base palette to sRGB8
    std::vector<SRGBColor> base_srgb(base_palette.size());
    for (std::size_t i = 0; i < base_palette.size(); ++i) {
        base_srgb[i] = linear_to_srgb8(base_palette[i]);
    }

    Image image(w, h);

    for (std::size_t y = 0; y < h; ++y) {
        // Each scanline starts with palette[0]
        SRGBColor prev = base_srgb.empty() ? SRGBColor{0, 0, 0} : base_srgb[0];

        for (std::size_t x = 0; x < w; ++x) {
            auto raw = (*decoded)[y * w + x];
            auto [control, data_val] = split_ham_value(raw, data_bits);

            SRGBColor pixel{};
            switch (control) {
            case 0b00:  // SET palette color
                if (data_val < base_srgb.size()) {
                    pixel = base_srgb[data_val];
                } else {
                    pixel = SRGBColor{0, 0, 0};
                }
                break;
            case 0b01:  // MODIFY BLUE
                pixel = SRGBColor{prev.r, prev.g, expand_to_8bit(data_val, data_bits)};
                break;
            case 0b10:  // MODIFY RED
                pixel = SRGBColor{expand_to_8bit(data_val, data_bits), prev.g, prev.b};
                break;
            case 0b11:  // MODIFY GREEN
                pixel = SRGBColor{prev.r, expand_to_8bit(data_val, data_bits), prev.b};
                break;
            }

            prev = pixel;
            image[x, y] = srgb8_to_linear(pixel);
        }
    }

    return image;
}

// ===========================================================================
// Public API: Render copper HAM (per-scanline base palettes)
// ===========================================================================

Result<Image> render_ham_copper(const bitplane::BitplaneData& planes,
                                const std::vector<std::vector<Color3f>>& scanline_palettes,
                                std::size_t data_bits) {

    auto decoded = bitplane::decode(planes);
    if (!decoded) return std::unexpected{decoded.error()};

    auto w = planes.width;
    auto h = planes.height;
    Image image(w, h);

    for (std::size_t y = 0; y < h; ++y) {
        // Get this scanline's base palette
        auto& pal = (y < scanline_palettes.size()) ? scanline_palettes[y] : scanline_palettes[0];
        std::vector<SRGBColor> pal_srgb(pal.size());
        for (std::size_t i = 0; i < pal.size(); ++i) {
            pal_srgb[i] = linear_to_srgb8(pal[i]);
        }

        SRGBColor prev = pal_srgb.empty() ? SRGBColor{0, 0, 0} : pal_srgb[0];

        for (std::size_t x = 0; x < w; ++x) {
            auto raw = (*decoded)[y * w + x];
            auto [control, data_val] = split_ham_value(raw, data_bits);

            SRGBColor pixel{};
            switch (control) {
            case 0b00:
                pixel = (data_val < pal_srgb.size()) ? pal_srgb[data_val] : SRGBColor{0, 0, 0};
                break;
            case 0b01:
                pixel = {prev.r, prev.g, expand_to_8bit(data_val, data_bits)};
                break;
            case 0b10:
                pixel = {expand_to_8bit(data_val, data_bits), prev.g, prev.b};
                break;
            case 0b11:
                pixel = {prev.r, expand_to_8bit(data_val, data_bits), prev.b};
                break;
            }

            prev = pixel;
            image[x, y] = srgb8_to_linear(pixel);
        }
    }

    return image;
}

}  // namespace png2amiga::ham
