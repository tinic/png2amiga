#include "palette_pairs.hpp"
#include "cell_scan.hpp"
#include "quantize.hpp"
#include "palette_locks.hpp"
#include <cstdint>
#include <limits>
#include <optional>
#include <unordered_map>

namespace png2amiga::palette_pairs {
namespace {
using color_space::OKLab;
using color_space::linear_to_oklab;
using color_space::fma_dist_sq;
using color_space::linear_to_srgb;

float luma_of(Color3f c) {
    return 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b;
}

struct Sample {
    OKLab lab;
    std::size_t bin;
    std::size_t slot;
    float best;
    float second;
};

struct Bin {
    float weight{};
    OKLab sum{};
};

enum class Target { indexed, ehb_base, ehb_half };

// A replacement adds a center and removes one, simultaneously. Find the
// nearest two *registers* at each sample. For EHB either member of a
// base/half-brite pair can win, but the pair leaves as one register.
bool exchange(std::vector<Sample>& points,
              std::vector<Color3f>& pal,
              const std::vector<bool>& locked,
              const Grid& grid,
              Target target) {
    const bool ehb = target != Target::indexed;
    const auto n = ehb ? 32u : pal.size();
    std::array<OKLab, 64> labs;
    for (std::size_t i = 0; i < pal.size(); ++i)
        labs[i] = linear_to_oklab(pal[i]);
    const bool ega = grid.code == kEga.code;
    std::vector<Bin> bins(ega ? 0 : 4096);
    for (auto& p : points) {
        p.best = p.second = 10;
        for (std::size_t i = 0; i < n; ++i) {
            float loss = fma_dist_sq(labs[i], p.lab);
            if (ehb) loss = std::min(loss, fma_dist_sq(labs[i + n], p.lab));
            if (loss < p.best) {
                p.second = p.best;
                p.best = loss;
                p.slot = i;
            } else if (loss < p.second) {
                p.second = loss;
            }
        }
        if (ega) continue;
        auto& bin = bins[p.bin];
        bin.weight += p.best;
        bin.sum.L += p.lab.L * p.best;
        bin.sum.a += p.lab.a * p.best;
        bin.sum.b += p.lab.b * p.best;
    }
    float best_gain = 0;
    std::size_t replace = 0;
    Color3f chosen{};
    auto evaluate = [&](Color3f proposal) {
        const auto lab = linear_to_oklab(proposal);
        const auto half = ehb ? linear_to_oklab(palette::half_brite(proposal)) : OKLab{};
        float gain = 0;
        // gain counts all samples helped by adding the proposal. Removing a register
        // only hurts its own samples and only up to the cheaper fallback
        // (the runner-up or proposal). This scores every removal in one walk.
        std::array<float, 32> cost{};
        for (const auto& p : points) {
            float dist = fma_dist_sq(lab, p.lab);
            if (ehb) dist = std::min(dist, fma_dist_sq(half, p.lab));
            gain += std::max(0.0f, p.best - dist);
            cost[p.slot] += std::max(0.0f, std::min(p.second, dist) - p.best);
        }
        for (std::size_t i = 0; i < n; ++i) {
            if (i < locked.size() && locked[i]) continue;
            if (gain - cost[i] > best_gain) {
                replace = i;
                chosen = proposal;
                best_gain = gain - cost[i];
            }
        }
    };
    // EGA's whole gamut is small enough to evaluate every addition
    // against every unlocked removal. Larger grids use residual centroids.
    if (ega) {
        for (std::uint8_t code = 0; code < 64; ++code)
            evaluate(palette::ega_to_linear(code));
    }
    for (int t = 0; t < 12 && !ega; ++t) {
        auto& bin = *std::max_element(bins.begin(), bins.end(), [](const Bin& a, const Bin& b) {
            return a.weight < b.weight;
        });
        if (bin.weight <= 1e-8f) break;
        const auto& s = bin.sum;
        auto c = grid.snap(
            color_space::oklab_to_linear({s.L / bin.weight, s.a / bin.weight, s.b / bin.weight})
                .clamped());
        bin.weight = 0;
        if (target != Target::ehb_half) {
            evaluate(c);
        } else {
            // Invert the OCS half-brite shift. A target with any nibble
            // above seven is unreachable. Otherwise all eight choices
            // of the lost low bits give the same dark color.
            auto code = palette::linear_to_ocs(c);
            if (code & 0x888) continue;
            for (int bits : {0, 0x001, 0x010, 0x011, 0x100, 0x101, 0x110, 0x111})
                evaluate(palette::ocs_to_linear(static_cast<std::uint16_t>(2 * code + bits)));
        }
    }
    if (best_gain <= 0) return false;
    pal[replace] = chosen;
    if (ehb) pal[replace + n] = palette::half_brite(chosen);
    return true;
}

// Rank missing hardware colors by the error of pixels snapping to each
// one. A second ranking also rewards fixing steps in the residual image.
std::vector<std::vector<Color3f>> refill_palettes(const Image& source,
                                                  const dither::PrecomputedImage& image,
                                                  const dither::DitherResult& frame,
                                                  const std::vector<bool>& locked,
                                                  const Grid& grid,
                                                  const std::vector<Color3f>& pal) {
    std::array<bool, 256> used{};
    for (auto k : frame.indices) used[k] = true;
    std::vector<std::size_t> free_slots;
    std::array<Color3f, 256> rgb;
    for (std::size_t k = 0; k < pal.size(); ++k) {
        if (!used[k] && !(k < locked.size() && locked[k])) free_slots.push_back(k);
        rgb[k] = linear_to_srgb(pal[k]);
    }
    if (free_slots.empty()) return {};

    struct Loss {
        float color{}, detail{};
        std::size_t sample{};
    };
    const bool steps = grid.code != kVga.code;
    std::unordered_map<int, Loss> loss;
    auto residual = [&](std::size_t i) {
        return image.image_s[i] - rgb[frame.indices[i]];
    };
    for (std::size_t i = 0; i < frame.indices.size(); ++i) {
        auto& bin = loss[grid.code(source.pixels()[i])];
        bin.sample = i;
        const auto delta = residual(i);
        const float cost = fma_dist_sq(delta.r, delta.g, delta.b);
        bin.color += cost;
        if (steps) {
            float detail = cost;
            auto compare = [&](std::size_t j) {
                const float diff = luma_of(delta) - luma_of(residual(j));
                detail += 6 * diff * diff;
            };
            if (i % image.width) compare(i - 1);
            if (i >= image.width) compare(i - image.width);
            bin.detail += detail;
        }
    }
    for (auto c : pal)
        loss.erase(grid.code(c));
    if (loss.empty()) return {};
    const auto count = std::min(loss.size(), free_slots.size());
    std::vector<std::vector<Color3f>> result;
    std::vector<std::pair<float, int>> ranked;
    ranked.reserve(loss.size());
    for (bool detail : {false, true}) {
        if (detail && (!steps || count == loss.size())) break;
        ranked.clear();
        for (const auto& [code, bin] : loss)
            ranked.emplace_back(-(detail ? bin.detail : bin.color), code);
        // Break ties by hardware code, independently of hash iteration order.
        std::partial_sort(
            ranked.begin(), ranked.begin() + static_cast<std::ptrdiff_t>(count), ranked.end());
        auto filled = pal;
        for (std::size_t i = 0; i < count; ++i) {
            const auto sample = loss.at(ranked[i].second).sample;
            filled[free_slots[i]] = grid.snap(source.pixels()[sample]);
        }
        if (result.empty() || filled != result.front()) result.push_back(std::move(filled));
    }
    return result;
}

// Split the register with the largest accumulated luma error into two
// sRGB centroids. Pay for it by merging the least costly unlocked pair.
// Use the actual dithered assignments, including any unused registers.
bool split_register(const dither::PrecomputedImage& image,
                    const dither::DitherResult& frame,
                    std::vector<Color3f>& pal,
                    const std::vector<bool>& locked,
                    const Grid& grid) {
    struct Side {
        Color3f sum{};
        float weight{};
    };
    struct Cluster {
        Color3f rgb;
        OKLab lab;
        Side darker{}, lighter{};
        float loss{};
        float count() const { return darker.weight + lighter.weight; }
    };
    std::vector<Cluster> clusters(pal.size());
    for (std::size_t k = 0; k < pal.size(); ++k) {
        clusters[k].rgb = linear_to_srgb(pal[k]);
        clusters[k].lab = linear_to_oklab(pal[k]);
    }
    for (std::size_t i = 0; i < frame.indices.size(); ++i) {
        auto& c = clusters[frame.indices[i]];
        const auto px = image.image_s[i];
        const float delta = luma_of(px - c.rgb);
        c.loss += delta * delta;
        auto& side = delta < 0 ? c.darker : c.lighter;
        side.weight += 1;
        side.sum += px;
    }
    auto fixed = [&](std::size_t k) { return k < locked.size() && locked[k]; };
    std::size_t split = pal.size();
    float largest = 0;
    for (std::size_t k = 0; k < pal.size(); ++k) {
        const auto& c = clusters[k];
        if (!fixed(k) && c.darker.weight > 0 && c.lighter.weight > 0 && c.loss > largest) {
            largest = c.loss;
            split = k;
        }
    }
    if (split == pal.size()) return false;

    // Ward's merge cost in lightness-weighted OKLab. Empty slots are
    // free and can be reused without changing a third register.
    float cheapest = std::numeric_limits<float>::infinity();
    std::size_t a = pal.size(), b = pal.size();
    for (std::size_t k = 0; k < pal.size(); ++k) {
        if (k == split || fixed(k)) continue;
        const auto& x = clusters[k];
        if (x.count() == 0) {
            a = b = k;
            break;
        }
        for (std::size_t j = 0; j < k; ++j) {
            if (j == split || fixed(j)) continue;
            const auto& y = clusters[j];
            const float dl = x.lab.L - y.lab.L;
            const float cost = x.count() * y.count() / (x.count() + y.count()) *
                               (fma_dist_sq(x.lab, y.lab) + 2 * dl * dl);
            if (cost < cheapest) {
                cheapest = cost;
                a = k;
                b = j;
            }
        }
    }
    if (a == pal.size()) return false;
    if (a != b) {
        const float u = clusters[a].count(), v = clusters[b].count();
        pal[a] = grid.snap((pal[a] * u + pal[b] * v) * (1 / (u + v)));
    }
    auto centroid = [&](const Side& side) {
        return grid.snap(color_space::srgb_to_linear(side.sum * (1 / side.weight)));
    };
    pal[b] = centroid(clusters[split].darker);
    pal[split] = centroid(clusters[split].lighter);
    return true;
}

// Optional directional attenuation is separate from the decision gains.
struct Decision {
    float lightness = 1;
    float feedback = 1;
    float luma_edge = 0;
    float lightness_feedback = 0;  // zero uses the common feedback above
    bool opsin = false;
    float mono_detail = 0;
    float mono_phase = 0;
    bool damp_shadows = false;
    float midpoint = 0.5f;
    bool bright_first = false;
};

// Approximate XYB brightness with one cube root of the mean L/M
// response. The constant shadow offset is the one used in ssimulacra2.
// The final subtraction cancels in the difference between two colors.
float opsin_lightness(Color3f linear) {
    return std::cbrt(0.265f * linear.r + 0.657f * linear.g + 0.078f * linear.b + 0.003793f);
}

// Give the luma and chroma components of the sRGB residual separate
// gains. Attenuate a kernel tap across a source edge to avoid leaking
// error into a different region. Do not renormalize the other taps as kernels
// such as Atkinson intentionally distribute less than the entire residual.
dither::DitherResult diffuse(const dither::PrecomputedImage& image,
                             const std::vector<Color3f>& colors,
                             const dither::Settings& d,
                             float edge,
                             float chroma,
                             bool reverse,
                             float luma = 1,
                             bool use_luma = false,
                             Decision pick = {}) {
    const auto w = image.width, h = image.height;
    std::array<OKLab, 256> labs;
    std::array<Color3f, 256> rgb;
    for (std::size_t i = 0; i < colors.size(); ++i) {
        labs[i] = linear_to_oklab(colors[i]);
        if (pick.opsin) labs[i].L = opsin_lightness(colors[i]);
        rgb[i] = linear_to_srgb(colors[i]);
    }
    dither::DitherResult r;
    r.indices.resize(w * h);
    const auto kernel = dither::error_diffusion_kernel(d.method);
    const auto& src = image.image_s;
    // All supported kernels reach at most two rows ahead.
    std::vector<Color3f> errors(w * 3);
    for (std::size_t y = 0; y < h; ++y) {
        bool backwards = d.serpentine && (((y & 1) != 0) != reverse);
        for (std::size_t step = 0; step < w; ++step) {
            auto x = backwards ? w - step - 1 : step;
            auto i = y * w + x;
            auto& e = errors[i % errors.size()];
            float ec = d.error_clamp;
            auto target = src[i] + Color3f{std::clamp(e.r, -ec, ec),
                                           std::clamp(e.g, -ec, ec),
                                           std::clamp(e.b, -ec, ec)};
            e = {};
            // The picker can anticipate or damp the incoming error. Diffuse
            // from the unmodified target below so this adjustment does not
            // accumulate or change the requested kernel strength.
            auto decision = pick.feedback == 1 ? target
                                               : src[i] + (target - src[i]) * pick.feedback;
            auto lab = color_space::srgb_to_oklab_simd(decision);
            if (pick.lightness_feedback > 0) {
                // Follow chroma drift without making a light/dark pair
                // oscillate as strongly on either side of a fine stroke.
                float feedback = pick.lightness_feedback;
                if (pick.damp_shadows) {
                    // At black, halve the decision offset. Restore it by
                    // the midpoint of the first EGA channel step (1/6).
                    feedback *= 0.5f + std::min(0.5f, 3 * luma_of(src[i]));
                }
                auto light = src[i] + (target - src[i]) * feedback;
                lab.L = pick.opsin
                            ? opsin_lightness(color_space::srgb_to_linear_simd(light.clamped()))
                            : color_space::srgb_to_oklab_simd(light.clamped()).L;
            }
            std::size_t which = 0;
            if (!use_luma) {
                float best = 100;
                for (std::size_t k = 0; k < colors.size(); ++k) {
                    float dl = lab.L - labs[k].L;
                    float v = fma_dist_sq(lab, labs[k]) + (pick.lightness - 1) * dl * dl;
                    if (v < best) {
                        best = v;
                        which = k;
                    }
                }
            } else {
                float level = luma_of(decision);
                if (pick.mono_detail > 0) {
                    // Favor ink on the bright side of a fine stroke. A small
                    // alternating threshold breaks ties in uniform midtones.
                    // Neither term enters the propagated residual.
                    const float near = (luma_of(src[x ? i - 1 : i]) +
                                        luma_of(src[x + 1 < w ? i + 1 : i]) +
                                        luma_of(src[y ? i - w : i]) +
                                        luma_of(src[y + 1 < h ? i + w : i])) *
                                       0.25f;
                    const float detail = pick.mono_detail * (luma_of(src[i]) - near);
                    const float phase = ((x + y) & 1) ? pick.mono_phase : -pick.mono_phase;
                    level += std::clamp((detail + phase) * d.strength, -ec, ec);
                }
                which = (level >= pick.midpoint) != pick.bright_first ? 1 : 0;
            }
            r.indices[i] = static_cast<std::uint8_t>(which);
            r.total_error += fma_dist_sq(lab, labs[which]);
            auto delta = (target - rgb[which]) * d.strength;
            float l = luma_of(delta);
            delta = delta * chroma + Color3f{l, l, l} * (luma - chroma);
            for (auto [dx, dy, weight] : kernel) {
                auto nx = x + static_cast<std::size_t>(backwards ? -dx : dx);
                auto ny = y + static_cast<std::size_t>(dy);
                if (nx >= w || ny >= h) continue;
                auto j = ny * w + nx;
                auto diff = src[i] - src[j];
                float gain = weight / (1 + edge * fma_dist_sq(diff.r, diff.g, diff.b));
                // The luma change along this tap is small on the same
                // side of a contour, even when the normal gradient is high.
                if (pick.luma_edge > 0) {
                    const float change = luma_of(diff);
                    gain /= 1 + pick.luma_edge * change * change;
                }
                auto& next = errors[j % errors.size()];
                next = next + delta * gain;
            }
        }
    }
    return r;
}

int byte_luma(Color3f s) {
    auto byte = [](float v) {
        return static_cast<int>(v * 255 + 0.5f);
    };
    return 2126 * byte(s.r) + 7152 * byte(s.g) + 722 * byte(s.b);
}

// Measure the color cast in aligned 4x4 blocks of nearly gray pixels.
// A single nonzero TO8 channel starts at 96, even on a dark background.
int neutral_cast(const dither::PrecomputedImage& image,
                 const std::vector<Color3f>& colors,
                 const dither::DitherResult& frame) {
    auto bytes = [](Color3f s) {
        return std::array<int, 3>{static_cast<int>(s.r * 255 + 0.5f),
                                  static_cast<int>(s.g * 255 + 0.5f),
                                  static_cast<int>(s.b * 255 + 0.5f)};
    };
    auto range = [](const auto& rgb) {
        auto [lo, hi] = std::minmax_element(rgb.begin(), rgb.end());
        return *hi - *lo;
    };
    std::vector<std::array<int, 3>> inks;
    for (auto c : colors) inks.push_back(bytes(linear_to_srgb(c)));
    auto block = [&](std::size_t start) {
        std::array<int, 3> residual{};
        for (std::size_t y = 0; y < 4; ++y) {
            for (std::size_t x = 0; x < 4; ++x) {
                const auto i = start + y * image.width + x;
                const auto src = bytes(image.image_s[i]);
                if (range(src) > 4) return 0;
                const auto& ink = inks[frame.indices[i]];
                for (std::size_t c = 0; c < 3; ++c) residual[c] += ink[c] - src[c];
            }
        }
        return range(residual);
    };
    int total = 0;
    for (std::size_t y = 0; y + 4 <= image.height; y += 4)
        for (std::size_t x = 0; x + 4 <= image.width; x += 4)
            total += block(y * image.width + x);
    return total;
}

enum class DotAxis { horizontal, vertical, both };
enum class DotGuard { none, blocks, strokes, windows };

struct DotSearch {
    DotAxis axis = DotAxis::both;
    std::size_t side = 4;
    std::size_t distance = 1;  // Zero takes a single dot from phase.
    int min_contrast = -255;
    const dither::DitherResult* phase = nullptr;
};

// Reuse rounded byte luma across all phases of a small indexed image.
struct DotImage {
    const dither::PrecomputedImage& image;
    std::vector<int> source;
    std::vector<int> inks;
    std::vector<Color3f> rgb;

    DotImage(const dither::PrecomputedImage& input, const std::vector<Color3f>& palette)
        : image(input) {
        source.reserve(input.image_s.size());
        for (const auto& pixel : input.image_s)
            source.push_back(byte_luma(pixel));
        for (const auto& color : palette) {
            rgb.push_back(linear_to_srgb(color));
            inks.push_back(byte_luma(rgb.back()));
        }
    }
};

// Exchange dots within an 8x8 tile, or take one dot from another
// diffusion phase at distance zero. Only the latter can shift tile tone.
bool exchange_dots(const DotImage& input, dither::DitherResult& frame, const DotSearch& search,
                   DotGuard guard) {
    const auto [axis, side, distance, min_contrast, phase] = search;
    const auto& [image, source, inks, rgb] = input;
    auto& dots = frame.indices;
    const auto w = image.width, h = image.height;
    const bool single = distance == 0;
    const bool windows = guard == DotGuard::windows;
    const bool protect_strokes = guard == DotGuard::strokes || windows;
    std::vector<int> tiles;
    auto tone = [&](std::size_t i) -> int& {
        return tiles[i / w / 8 * ((w + 7) / 8) + i % w / 8];
    };
    if (single) {
        if (!phase) return false;
        tiles.resize(((w + 7) / 8) * ((h + 7) / 8));
        for (std::size_t i = 0; i < dots.size(); ++i)
            tone(i) += inks[dots[i]] - source[i];
    }
    // The sum of residuals over every side x side box containing this
    // dot is a separable tent filter. Only consider complete neighborhoods.
    const auto radius = side - 1;
    // With side at most four the weight sum is at most 4^4, so
    // even the difference of two filtered residuals fits in an int.
    auto weight = [side](std::size_t x) {
        return static_cast<int>(std::min(x + 1, 2 * side - x - 1));
    };
    auto residual = [&](std::size_t i) {
        int sum = 0;
        const auto start = i - radius * (w + 1);
        for (std::size_t y = 0; y <= 2 * radius; ++y) {
            int row = 0;
            for (std::size_t x = 0; x <= 2 * radius; ++x) {
                const auto j = start + y * w + x;
                row += weight(x) * (inks[dots[j]] - source[j]);
            }
            sum += weight(y) * row;
        }
        return sum;
    };
    bool changed = false;
    auto move_dots = [&](std::size_t i, std::size_t j) {
        if (!single) {
            if (dots[i] == dots[j]) return;
            if (phase && (dots[i] == phase->indices[i] || dots[j] == phase->indices[j])) return;
            if (inks[dots[i]] < inks[dots[j]]) std::swap(i, j);
            if (source[j] - source[i] < min_contrast * 10000) return;
        }
        const auto next = single ? phase->indices[i] : dots[j];
        const int gap = inks[dots[i]] - inks[next];
        if (!gap) return;
        auto error = [&](std::size_t pixel, std::size_t index) {
            const auto e = rgb[index] - image.image_s[pixel];
            return std::abs(e.r) + std::abs(e.g) + std::abs(e.b);
        };
        if (single) {
            if (std::abs(tone(i) - gap) > std::abs(tone(i))) return;
            if (error(i, next) > error(i, dots[i])) return;
        } else if (protect_strokes &&
                   error(i, next) + error(j, dots[i]) > error(i, dots[i]) + error(j, next)) {
            return;
        }

        int steps = 0, edges = 0;
        auto check = [&](std::size_t a, std::size_t b, int level) {
            for (auto k : {a - 1, a + 1, a - w, a + w}) {
                const int step = source[a] - source[k];
                if (k == b && a == j) continue;  // Shared step counted at i.
                const int before = inks[dots[a]] - inks[dots[k]];
                const int after = level - inks[k == b ? dots[a] : dots[k]];
                // Keep correct strokes and never reverse a flat one.
                if (std::abs(step) >= 4 * 10000) {
                    const int sign = step > 0 ? 1 : -1;
                    // An apparently recovered shadow stroke can instead
                    // be a bright speck. Limit signed contrast on dark pairs.
                    if (inks.size() > 2 && std::max(source[a], source[k]) < 32 * 10000 &&
                        sign * after > std::max(std::abs(step), sign * before))
                        return false;
                    if ((sign * before > 0 && sign * after <= 0) ||
                        (before == 0 && sign * after < 0))
                        return false;
                }
                const int delta = std::abs(after - step) - std::abs(before - step);
                // A gain on one flank can hide a damaged hairline on the other.
                if (protect_strokes && std::abs(step) >= 4 * 10000 && delta > 0)
                    return false;
                steps += delta;
                if (std::abs(step) >= 20 * 10000) edges += delta;
            }
            return true;
        };
        if (!check(i, j, inks[next]) || (!single && !check(j, i, inks[dots[i]])) || edges > 0 ||
            steps > 0)
            return;
        if (guard != DotGuard::none) {
            // An improvement over overlapping windows can still spoil a
            // repeated 2x2 pattern. Compare the affected aligned boxes too.
            // The one-pixel margin guarantees both boxes are complete.
            auto box = [w](std::size_t p) { return p - (p % w) % 2 - ((p / w) % 2) * w; };
            auto sum = [&](std::size_t p) {
                int total = 0;
                for (auto t : {p, p + 1, p + w, p + w + 1})
                    total += inks[dots[t]] - source[t];
                return total;
            };
            // A swap inside one box leaves its mean unchanged.
            if (single || box(i) != box(j)) {
                const int a = sum(box(i)), b = single ? 0 : sum(box(j));
                if (std::abs(a - gap) + (single ? 0 : std::abs(b + gap)) >
                    std::abs(a) + std::abs(b))
                    return;
            }
            if (windows) {
                // Shared windows keep both dots. Sum the absolute tone
                // error changes in the other overlapping 2x2 windows.
                auto change = [&](std::size_t a, std::size_t b, int shift) {
                    int delta = 0;
                    for (auto p : {a, a - 1, a - w, a - w - 1}) {
                        if (!single && (b == p || b == p + 1 || b == p + w || b == p + w + 1))
                            continue;
                        const int before = sum(p);
                        delta += std::abs(before + shift) - std::abs(before);
                    }
                    return delta;
                };
                if (change(i, j, -gap) + (single ? 0 : change(j, i, gap)) > 0) return;
            }
        }
        if (!single) {
            if (windows) {
                // Within a tile require a strict drop in incident step error.
                if (steps >= 0) return;
            } else {
                // Shared boxes cancel. Each dot belongs to side * distance
                // unshared boxes. Divide the squared error change by 2 * gap.
                if (residual(i) - residual(j) <= gap * static_cast<int>(side * distance)) return;
            }
            std::swap(dots[i], dots[j]);
        } else {
            // Each of the side * side boxes changes by -gap. Here the gap
            // can have either sign, so retain its sign after division.
            const int delta = gap * static_cast<int>(side * side) - 2 * residual(i);
            if ((gap > 0 ? delta : -delta) >= 0) return;
            tone(i) -= gap;
            dots[i] = next;
        }
        changed = true;
    };
    for (auto y = radius; y + radius < h; ++y) {
        for (auto x = radius; x + radius < w; ++x) {
            const auto i = y * w + x;
            if (single) {
                move_dots(i, i);
                continue;
            }
            if (windows) {
                // Try each unordered pair within the same aligned 4x4
                // tile. Keep a one-pixel margin even on partial tiles.
                const auto left = std::max(x - x % 4, radius);
                const auto right = std::min(w - radius, x - x % 4 + 4);
                const auto bottom = std::min(h - radius, y - y % 4 + 4);
                for (auto row = y; row < bottom; ++row) {
                    if (axis == DotAxis::horizontal && row != y) break;
                    for (auto col = row == y ? x + 1 : left; col < right; ++col) {
                        if (axis == DotAxis::vertical && col != x) continue;
                        move_dots(i, row * w + col);
                    }
                }
                continue;
            }
            if (axis != DotAxis::vertical && x % 8 + distance < 8 && x + distance + radius < w)
                move_dots(i, i + distance);
            if (axis != DotAxis::horizontal && y % 8 + distance < 8 && y + distance + radius < h)
                move_dots(i, i + distance * w);
        }
    }
    return changed;
}

enum class StrokeGuard { none, direction, shadow_contrast, strict, edges };

// Compare two complete diffusion patterns on the same hardware palette.
// Keep small groups of dots together, since their mean can reproduce a
// shade that no individual dot can. Never increase a patch's tone error.
// Specialize the color trial separately. Folding it into the original
// cost loop changed floating-point ties in the existing luma search.
template<bool match_color>
bool select_patches(const dither::PrecomputedImage& image,
                    const std::vector<Color3f>& palette,
                    dither::DitherResult& frame,
                    const dither::DitherResult& other,
                    std::size_t side,
                    bool favor_steps,
                    StrokeGuard guard = StrokeGuard::none) {
    const bool protect_strokes = guard != StrokeGuard::none;
    std::array<float, 256> levels;
    std::array<int, 256> lumas;
    std::array<Color3f, 256> rgb;
    for (std::size_t k = 0; k < palette.size(); ++k) {
        const auto color = linear_to_srgb(palette[k]);
        levels[k] = luma_of(color);
        if constexpr (match_color) rgb[k] = color;
        if (protect_strokes) lumas[k] = byte_luma(color);
    }
    const auto w = image.width, h = image.height;
    // The first large-palette pass guards shadow direction. With few
    // inks or the stricter contrast guard protect all tones, including
    // flat steps that could become reversed.
    const bool guard_shadows = guard == StrokeGuard::shadow_contrast || guard == StrokeGuard::edges;
    const bool all_tones = palette.size() <= 16 || guard_shadows;
    // A neighbor outside this patch keeps its current index.
    auto loses_stroke = [&](std::size_t x, std::size_t y, std::size_t right, std::size_t bottom) {
        auto loses_step = [&](std::size_t i, std::size_t j, bool inside) {
            const auto a = byte_luma(image.image_s[i]);
            const auto b = byte_luma(image.image_s[j]);
            if (!all_tones && std::max(a, b) >= 32 * 10000) return false;
            if (std::abs(a - b) < 4 * 10000) return false;
            const int sign = a > b ? 1 : -1;
            const auto neighbor = inside ? other.indices[j] : frame.indices[j];
            const int before = sign * (lumas[frame.indices[i]] - lumas[frame.indices[j]]);
            const int after = sign * (lumas[other.indices[i]] - lumas[neighbor]);
            // On a strong step only move contrast toward its source value.
            // Crossing it can exchange lost contrast for a halo or vice versa.
            if (guard == StrokeGuard::edges && std::abs(a - b) >= 20 * 10000)
                return after < std::min(before, std::abs(a - b)) ||
                       after > std::max(before, std::abs(a - b));
            // A coarse ink can turn a faint stroke into a bright dot
            // even when the direction is right.
            if ((guard == StrokeGuard::strict || (guard_shadows && std::max(a, b) < 32 * 10000)) &&
                after > std::max(before, std::abs(a - b)))
                return true;
            return (before > 0 && after <= 0) || (all_tones && before == 0 && after < 0);
        };
        for (auto row = y; row < bottom; ++row) {
            for (auto col = x; col < right; ++col) {
                const auto i = row * w + col;
                if (other.indices[i] == frame.indices[i]) continue;
                // Matching a patch mean can hide a wrong individual ink.
                if (match_color && guard == StrokeGuard::strict) {
                    auto distance = [&](std::uint8_t ink) {
                        const auto diff = rgb[ink] - image.image_s[i];
                        return std::abs(diff.r) + std::abs(diff.g) + std::abs(diff.b);
                    };
                    if (distance(other.indices[i]) > distance(frame.indices[i])) return true;
                }
                if ((col && loses_step(i, i - 1, col > x)) ||
                    (row && loses_step(i, i - w, row > y)) ||
                    (col + 1 < w && loses_step(i, i + 1, col + 1 < right)) ||
                    (row + 1 < h && loses_step(i, i + w, row + 1 < bottom)))
                    return true;
            }
        }
        return false;
    };
    bool changed = false;
    for (std::size_t y = 0; y < h; y += side) {
        for (std::size_t x = 0; x < w; x += side) {
            const auto bottom = std::min(h, y + side), right = std::min(w, x + side);
            auto cost = [&](const dither::DitherResult& pattern) {
                auto error = [&](std::size_t i) {
                    return levels[pattern.indices[i]] - luma_of(image.image_s[i]);
                };
                Color3f drift{};
                float sum = 0, pixels = 0, boxes = 0, steps = 0;
                for (auto row = y; row < bottom; ++row) {
                    for (auto col = x; col < right; ++col) {
                        const auto i = row * w + col;
                        const float e = error(i);
                        sum += e;
                        pixels += e * e;
                        if (col > x) steps += std::abs(e - error(i - 1));
                        if (row > y) steps += std::abs(e - error(i - w));
                        if constexpr (match_color) {
                            drift += rgb[pattern.indices[i]] - image.image_s[i];
                            // The neighboring patch may already have changed. Use
                            // the current frame on both sides of the comparison.
                            auto border = [&](std::size_t j) {
                                const float outside = levels[frame.indices[j]] -
                                                      luma_of(image.image_s[j]);
                                steps += std::abs(e - outside);
                            };
                            if (col == x && x) border(i - 1);
                            if (row == y && y) border(i - w);
                            if (col + 1 == right && right < w) border(i + 1);
                            if (row + 1 == bottom && bottom < h) border(i + w);
                        } else if (row > y && col > x) {
                            const float box = e + error(i - 1) + error(i - w) + error(i - w - 1);
                            boxes += box * box;
                        }
                    }
                }
                if constexpr (match_color) {
                    // A patch can keep its mean luma yet lose the local mix of inks.
                    const float color = fma_dist_sq(drift.r, drift.g, drift.b);
                    return std::pair{pixels + 0.25f * steps + color, std::abs(sum)};
                }
                return std::pair{pixels + (favor_steps ? 0.25f * steps : boxes + 0.1f * steps),
                                 std::abs(sum)};
            };
            const auto [old_cost, old_tone] = cost(frame);
            const auto [new_cost, new_tone] = cost(other);
            if (new_cost >= old_cost || new_tone > old_tone) continue;
            // A single changed dot contributes to up to four overlapping
            // 2x2 windows. Account for the current mix of all their inks.
            if (match_color && protect_strokes && all_tones && side == 1) {
                const auto i = y * w + x;
                const auto change = rgb[other.indices[i]] - rgb[frame.indices[i]];
                auto residual = [&](std::size_t j) {
                    return rgb[frame.indices[j]] - image.image_s[j];
                };
                float delta = 0;
                for (auto row = y ? y - 1 : y; row <= y && row + 1 < h; ++row) {
                    for (auto col = x ? x - 1 : x; col <= x && col + 1 < w; ++col) {
                        const auto j = row * w + col;
                        const auto sum = residual(j) + residual(j + 1) +
                                         residual(j + w) + residual(j + w + 1);
                        const auto after = sum + change;
                        delta += fma_dist_sq(after.r, after.g, after.b) -
                                 fma_dist_sq(sum.r, sum.g, sum.b);
                    }
                }
                if (delta >= 0) continue;
            }
            if (protect_strokes && loses_stroke(x, y, right, bottom)) continue;
            for (auto row = y; row < bottom; ++row)
                std::copy_n(other.indices.data() + row * w + x,
                            right - x,
                            frame.indices.data() + row * w + x);
            changed = true;
        }
    }
    return changed;
}

// Check individual dots and small groups, then their combined effect on
// the surrounding tile. The next trial starts from the latest accepted frame.
template<class Consider>
void compare_patches(const dither::PrecomputedImage& image,
                     const std::vector<Color3f>& colors,
                     const dither::DitherResult& current,
                     const dither::DitherResult& phase,
                     StrokeGuard guard,
                     Consider&& consider) {
    for (std::size_t side : {1u, 2u, 4u}) {
        auto local = current;
        if (!select_patches<true>(image, colors, local, phase, side, true, guard)) continue;
        auto trial = current;
        if (select_patches<true>(image, colors, trial, local, 8, true, guard))
            consider(std::move(trial));
    }
}

// On the flat side of a strong step, measure how much the next pixel
// swings back toward the opposite side beyond the source slope. The
// number of such triples is constant for every trial of this source.
std::int64_t edge_returns(const dither::PrecomputedImage& image,
                          const std::vector<Color3f>& palette,
                          const dither::DitherResult& frame) {
    std::array<int, 256> levels;
    for (std::size_t k = 0; k < palette.size(); ++k)
        levels[k] = byte_luma(linear_to_srgb(palette[k]));
    std::int64_t total = 0;
    const auto w = image.width;
    for (std::size_t i = 0; i < frame.indices.size(); ++i) {
        const int middle = byte_luma(image.image_s[i]);
        auto triple = [&](std::size_t a, std::size_t b) {
            auto side = [&](int step, int flat, std::size_t outside) {
                if (std::abs(step) < 20 * 10000 || std::abs(flat) > 2 * 10000) return;
                const int residual = levels[frame.indices[outside]] - levels[frame.indices[i]] -
                                     flat;
                total += std::max(0, step > 0 ? -residual : residual);
            };
            const int left = byte_luma(image.image_s[a]) - middle;
            const int right = byte_luma(image.image_s[b]) - middle;
            side(-left, right, b);
            side(-right, left, a);
        };
        if (i % w && i % w + 1 < w) triple(i - 1, i + 1);
        if (i >= w && i + w < frame.indices.size()) triple(i - w, i + w);
    }
    return total;
}

}  // namespace

// Match details.py's byte rounding and thresholds for horizontal and
// vertical steps. Also accumulate signed tone error within each 8x8 tile.
DetailError detail_error(const dither::PrecomputedImage& image,
                         const std::vector<Color3f>& palette,
                         const dither::DitherResult& frame) {
    std::array<int, 256> levels;
    for (std::size_t k = 0; k < palette.size(); ++k)
        levels[k] = byte_luma(linear_to_srgb(palette[k]));
    std::int64_t sum = 0, loss = 0;
    std::size_t count = 0;
    const auto w = image.width;
    DetailError error;
    std::vector<int> blocks((w + 7) / 8);
    for (std::size_t i = 0; i < frame.indices.size(); ++i) {
        const int src = byte_luma(image.image_s[i]);
        const int decoded = levels[frame.indices[i]];
        blocks[(i % w) / 8] += decoded - src;
        // Include partial tiles at the right and bottom, weighted by area.
        if ((i + 1) % (8 * w) == 0 || i + 1 == frame.indices.size()) {
            for (auto& block : blocks) {
                error.blocks += std::abs(block);
                block = 0;
            }
        }
        auto compare = [&](std::size_t j) {
            const int neighbor = byte_luma(image.image_s[j]);
            const int step = src - neighbor;
            const int residual = decoded - levels[frame.indices[j]] - step;
            const int delta = std::abs(residual);
            error.steps += delta;
            if (std::max(src, neighbor) < 32 * 10000) error.dark += delta;
            if (std::abs(step) < 20 * 10000) return;
            sum += delta;
            loss += std::max(0, step > 0 ? -residual : residual);
            ++count;
        };
        if (i % w) compare(i - 1);
        if (i >= w) compare(i - w);
    }
    if (count) {
        const float scale = 10000 * static_cast<float>(count);
        error.edge_mae = static_cast<float>(sum) / scale;
        error.edge_loss = static_cast<float>(loss) / scale;
    }
    return error;
}

double color_error(const dither::PrecomputedImage& image,
                   const std::vector<Color3f>& palette,
                   const dither::DitherResult& frame) {
    std::vector<Color3f> rgb(palette.size());
    for (std::size_t k = 0; k < rgb.size(); ++k)
        rgb[k] = linear_to_srgb(palette[k]);
    double total = 0;
    for (std::size_t i = 0; i < frame.indices.size(); ++i) {
        const auto delta = image.image_s[i] - rgb[frame.indices[i]];
        total += static_cast<double>(std::abs(delta.r) + std::abs(delta.g) + std::abs(delta.b));
    }
    return total;
}

// The blur descent can hide a one-pixel stroke. Test nearby hardware
// colors against unblurred horizontal and vertical differences. A byte
// is shared by every occurrence of its tile, even at a different seam.
void refine_mode7(const Image& source,
                  const std::vector<Color3f>& colors,
                  const std::vector<std::vector<std::uint8_t>>& alts,
                  std::vector<std::uint8_t>& map,
                  std::vector<std::uint8_t>& tiles) {
    const auto w = source.width(), h = source.height();
    if (w % 8 || h % 8) return;
    dither::PrecomputedImage image;
    image.build(source);
    std::vector<int> level, target;
    target.reserve(w * h);
    std::vector<Color3f> rgb;
    for (auto c : colors) {
        rgb.push_back(linear_to_srgb(c));
        level.push_back(byte_luma(rgb.back()));
    }
    for (auto c : image.image_s)
        target.push_back(byte_luma(c));

    dither::DitherResult frame;
    auto& pixels = frame.indices;
    pixels.resize(w * h);
    std::vector<int> initial_tone(w * h / 64);
    for (std::size_t y = 0; y < h; y += 8) {
        for (std::size_t x = 0; x < w; x += 8) {
            const auto tile = map[y / 8 * 128 + x / 8];
            const auto cell = y / 8 * (w / 8) + x / 8;
            for (std::size_t p = 0; p < 64; ++p) {
                const auto i = y * w + x + p / 8 * w + p % 8;
                pixels[i] = tiles[tile * 64 + p];
                initial_tone[cell] += level[pixels[i]] - target[i];
            }
        }
    }

    ssimulacra2::PrecomputedSource ref;
    ref.prepare(source.pixels(), w, h);
    float best = score_indexed(ref, colors, pixels);
    if (!(best < 100)) return;
    const auto limit = detail_error(image, colors, frame);
    const auto returns = edge_returns(image, colors, frame);
    const auto rgb_limit = color_error(image, colors, frame);
    // The final neighbor search can leave slots unused. Duplicate
    // high-error cells into them before refining, without changing a
    // single displayed pixel. Count the entire map, including backdrop.
    auto original = tiles;
    auto layout = map;
    std::vector<std::size_t> counts(tiles.size() / 64);
    for (auto tile : map)
        ++counts[tile];
    const auto cols = w / 8;
    auto address = [cols](std::size_t cell) {
        return cell / cols * 128 + cell % cols;
    };
    auto free = std::find(counts.begin(), counts.end(), 0);
    if (free != counts.end()) {
        std::vector<int> residual(pixels.size());
        for (std::size_t i = 0; i < pixels.size(); ++i)
            residual[i] = level[pixels[i]] - target[i];
        // Rank by absolute luma and incident step errors, seams included.
        std::vector<std::pair<std::int64_t, std::size_t>> order(initial_tone.size());
        for (std::size_t i = 0; i < pixels.size(); ++i) {
            const auto cell = i / w / 8 * cols + i % w / 8;
            auto& [cost, index] = order[cell];
            index = cell;
            const int a = residual[i];
            cost -= std::abs(a);
            if (i % w) cost -= std::abs(a - residual[i - 1]);
            if (i % w + 1 < w) cost -= std::abs(a - residual[i + 1]);
            if (i >= w) cost -= std::abs(a - residual[i - w]);
            if (i + w < pixels.size()) cost -= std::abs(a - residual[i + w]);
        }
        std::sort(order.begin(), order.end());
        for (auto [cost, cell] : order) {
            if (free == counts.end() || cost == 0) break;
            auto& tile = layout[address(cell)];
            if (counts[tile] < 2) continue;
            --counts[tile];
            const auto slot = static_cast<std::uint8_t>(free - counts.begin());
            std::copy_n(tiles.data() + tile * 64, 64, original.data() + slot * 64);
            tile = slot;
            free = std::find(free + 1, counts.end(), 0);
        }
    }
    std::vector<std::vector<std::size_t>> users(counts.size());
    for (std::size_t cell = 0; cell < initial_tone.size(); ++cell)
        users[layout[address(cell)]].push_back(cell);

    const auto initial = pixels;
    // Compare a joint fit with two more conservative searches. Start
    // each from the same post-merge tiles, never from a rejected sweep.
    enum class Guard { shadows, local, strict };
    for (auto guard : {Guard::shadows, Guard::local, Guard::strict}) {
        auto trial = original;
        pixels = initial;
        auto tone = initial_tone;
        // Light tone penalty for the joint fit, local 2x2 protection
        // alone, or both 2x2 protection and a stronger tile penalty.
        const int weight = guard == Guard::strict ? 8 : guard == Guard::local ? 0 : 2;
        auto consider = [&] {
            const auto error = detail_error(image, colors, frame);
            if (!error.preserves(limit) || error.steps > limit.steps ||
                error.edge_loss > limit.edge_loss ||
                error.edge_mae - error.edge_loss > limit.edge_mae - limit.edge_loss ||
                edge_returns(image, colors, frame) > returns ||
                color_error(image, colors, frame) > rgb_limit)
                return;
            const auto score = score_indexed(ref, colors, pixels);
            if (score > best + 0.001f) {
                best = score;
                tiles = trial;
                map = layout;
            }
        };
        auto origin = [w](std::size_t cell) {
            return cell / (w / 8) * 8 * w + cell % (w / 8) * 8;
        };
        // Sum changes in incident step error, RGB and tile tone in
        // 1/10000 byte units. A single lost stroke vetoes a change.
        auto delta = [&](const auto& cells,
                         std::size_t offset,
                         std::uint8_t cur,
                         std::uint8_t next) -> std::int64_t {
            const auto shift = level[next] - level[cur];
            std::int64_t cost = 0;
            for (auto cell : cells) {
                const auto i = origin(cell) + offset;
                auto step = [&](std::size_t j) {
                    const int s = target[i] - target[j];
                    const int a = level[cur] - level[pixels[j]];
                    const int b = a + shift;
                    if (std::abs(s) >= 4 * 10000) {
                        const int old = s > 0 ? a : -a, now = s > 0 ? b : -b;
                        if ((old > 0 && now <= 0) || (old == 0 && now < 0)) return false;
                        if (now > std::max(old, std::abs(s)) &&
                            (guard == Guard::strict || std::max(target[i], target[j]) < 32 * 10000))
                            return false;
                    }
                    cost += std::abs(b - s) - std::abs(a - s);
                    return true;
                };
                if ((i % w && !step(i - 1)) || (i % w + 1 < w && !step(i + 1)) ||
                    (i >= w && !step(i - w)) || (i + w < pixels.size() && !step(i + w))) {
                    return 0;
                }
                auto error = [&](std::uint8_t k) {
                    const auto d = image.image_s[i] - rgb[k];
                    return std::abs(d.r) + std::abs(d.g) + std::abs(d.b);
                };
                const float rgb_delta = error(next) - error(cur);
                if (guard != Guard::shadows) {
                    // Positions within a tile are eight pixels apart.
                    // No two occurrences can share a 2x2 box.
                    const auto box = i - i % 2 - (i / w % 2) * w;
                    int sum = 0;
                    for (auto j : {box, box + 1, box + w, box + w + 1})
                        sum += level[pixels[j]] - target[j];
                    if (rgb_delta > 0 || std::abs(sum + shift) > std::abs(sum)) {
                        return 0;
                    }
                }
                cost += static_cast<int>(255 * 10000 * rgb_delta);
                cost += weight * (std::abs(tone[cell] + shift) - std::abs(tone[cell]));
            }
            return cost;
        };
        // Same tile, same position. Apply a change everywhere or nowhere.
        for (int sweep = 0; sweep < 2; ++sweep) {
            bool changed = false;
            for (std::size_t slot = 0; slot < trial.size(); ++slot) {
                const auto& cells = users[slot / 64];
                if (cells.empty()) continue;
                const auto offset = slot % 64 / 8 * w + slot % 8;
                const auto cur = trial[slot];
                auto chosen = cur;
                std::int64_t least = 0;
                for (auto next : alts[cur]) {
                    const auto cost = delta(cells, offset, cur, next);
                    if (cost < least) {
                        least = cost;
                        chosen = next;
                    }
                }
                if (chosen == cur) continue;
                changed = true;
                trial[slot] = chosen;
                for (auto cell : cells) {
                    pixels[origin(cell) + offset] = chosen;
                    tone[cell] += level[chosen] - level[cur];
                }
            }
            if (!changed) break;
            consider();
        }
    }
}

palette::CgaPalette nearest_cga(const Image& source, std::uint8_t background) {
    using P = palette::CgaPalette;
    auto best = P::p1_high;
    float least = std::numeric_limits<float>::infinity();
    for (auto variant : {P::p0_low, P::p0_high, P::p1_low, P::p1_high}) {
        const auto inks = palette::cga_build_palette(variant, background);
        std::array<OKLab, 4> labs;
        for (std::size_t k = 0; k < inks.size(); ++k)
            labs[k] = linear_to_oklab(inks[k]);
        float error = 0;
        for (auto pixel : source.pixels()) {
            const auto lab = linear_to_oklab(pixel);
            float distance = std::numeric_limits<float>::infinity();
            for (auto ink : labs)
                distance = std::min(distance, fma_dist_sq(lab, ink));
            error += distance;
        }
        if (error < least) {
            least = error;
            best = variant;
        }
    }
    return best;
}

palette::CgaPalette refine_cga(const Image& source,
                               std::vector<Color3f>& colors,
                               dither::DitherResult& output,
                               const dither::Settings& settings,
                               palette::CgaPalette initial,
                               std::uint8_t background) {
    if (!regular_diffusion(settings) || colors.size() != 4) return initial;
    ssimulacra2::PrecomputedSource ref;
    ref.prepare(source.pixels(), source.width(), source.height());
    float best = score_indexed(ref, colors, output.indices);
    if (!(best < 100)) return initial;
    const float start = best;
    dither::PrecomputedImage image;
    image.build(source);
    const auto limit = detail_error(image, colors, output);
    const auto returns = edge_returns(image, colors, output);
    const auto rgb_limit = color_error(image, colors, output);
    using P = palette::CgaPalette;
    // All candidates must preserve detail against the same original frame.
    // In particular a different set of inks can reduce loss by introducing
    // excess contrast or replace a neutral gradient with a color cast.
    auto chosen = initial;
    for (auto variant : {P::p0_low, P::p0_high, P::p1_low, P::p1_high}) {
        const auto inks = palette::cga_build_palette(variant, background);
        const std::vector<Color3f> pal(inks.begin(), inks.end());
        auto consider = [&](const dither::DitherResult& trial) {
            const auto e = detail_error(image, pal, trial);
            if (!e.preserves_contrast(limit) ||
                edge_returns(image, pal, trial) > returns || color_error(image, pal, trial) > rgb_limit)
                return;
            const float score = score_indexed(ref, pal, trial.indices);
            if (!(score > best + 0.001f)) return;
            best = score;
            chosen = variant;
            output = trial;
            // Both callers retain a span over the four hardware slots.
            std::copy(inks.begin(), inks.end(), colors.begin());
        };
        if (variant != initial) consider(dither::apply(source, pal, settings, &image));
        for (float chroma : {0.25f, 1.f}) {
            for (float gain : {1.f, 1.3f}) {
                auto compare = [&](Decision pick) {
                    const auto phase =
                        diffuse(image, pal, settings, 0, chroma, false, gain, false, pick);
                    consider(phase);
                    // Mix patterns only within one palette.
                    if (chosen != variant) return;
                    compare_patches(image, pal, output, phase, StrokeGuard::direction, consider);
                };
                compare({3, 1});
                for (float feedback : {0.5f, 1.f})
                    compare({3, 1.4f, 0, feedback, true});
            }
        }
    }
    if (best > start) {
        output.total_error = 0;
        for (std::size_t i = 0; i < output.indices.size(); ++i)
            output.total_error += color_space::perceptual_distance_sq(source.pixels()[i],
                                                                      colors[output.indices[i]]);
    }
    return chosen;
}

// Signed luma residuals in units of 1/10000 of one sRGB byte. A
// difference of residuals is the error in a signed edge. Update them
// immediately so adjacent replacements cannot both spend the same gain.
class StrokeErrors {
    std::size_t w, h, stride;
    std::vector<int> target, error, blocks;

public:
    StrokeErrors(std::size_t width, std::size_t height, std::span<const Color3f> srgb)
        : w(width),
          h(height),
          stride((w + 7) / 8),
          target(w * h),
          error(w * h),
          blocks(stride * ((h + 7) / 8)) {
        for (std::size_t i = 0; i < target.size(); ++i)
            target[i] = byte_luma(srgb[i]);
    }

    void record(std::size_t x, std::size_t y, int level) {
        const auto i = y * w + x;
        const int next = level - target[i];
        blocks[y / 8 * stride + x / 8] += next - error[i];
        error[i] = next;
    }

    bool improves(std::size_t x, std::size_t y, int level, std::size_t side) const {
        const auto i = y * w + x;
        const int after = level - target[i], delta = after - error[i];
        const int block = blocks[y / 8 * stride + x / 8];
        if (std::abs(after) > std::abs(error[i]) || std::abs(block + delta) > std::abs(block))
            return false;
        if (side < 8) {
            int sum = 0;
            const auto x0 = x - x % side, y0 = y - y % side;
            for (auto yy = y0; yy < std::min(y0 + side, h); ++yy)
                for (auto xx = x0; xx < std::min(x0 + side, w); ++xx)
                    sum += error[yy * w + xx];
            if (std::abs(sum + delta) > std::abs(sum)) return false;
        }
        int gain = 0;
        auto protects = [&](std::size_t j) {
            const int step = target[i] - target[j];
            const int a = error[i] - error[j], b = after - error[j];
            // Don't flatten a correct stroke or worsen an inverted one.
            if (std::abs(step) >= 4 * 10000) {
                const auto sign = step > 0 ? 1 : -1;
                if (sign * (step + b) < std::min(sign * (step + a), 1)) return false;
            }
            if ((std::abs(step) >= 20 * 10000 || std::max(target[i], target[j]) < 32 * 10000) &&
                std::abs(b) > std::abs(a))
                return false;
            gain += std::abs(a) - std::abs(b);
            return true;
        };
        return (!x || protects(i - 1)) && (x + 1 == w || protects(i + 1)) &&
               (!y || protects(i - w)) && (y + 1 == h || protects(i + w)) && gain > 0;
    }
};

static float rgb_distance(Color3f d) {
    return std::abs(d.r) + std::abs(d.g) + std::abs(d.b);
}

// An alternate diffusion can recover a missed line but also brighten the
// pixels beside it. Take only changes that reduce local step error without
// flattening a correctly drawn stroke or worsening local tone.
static void recover_strokes(const Image& source,
                            const std::vector<Color3f>& colors,
                            dither::DitherResult& output,
                            const dither::Settings& settings,
                            const dither::PrecomputedImage& image,
                            const ssimulacra2::PrecomputedSource& ref) {
    const auto w = image.width, h = image.height;
    std::array<int, 256> levels;
    std::array<Color3f, 256> rgb;
    for (std::size_t k = 0; k < colors.size(); ++k) {
        rgb[k] = linear_to_srgb(colors[k]);
        levels[k] = byte_luma(rgb[k]);
    }
    auto trial = output;
    bool changed = false;
    auto& idx = trial.indices;
    StrokeErrors strokes(w, h, image.image_s);
    for (std::size_t y = 0; y < h; ++y)
        for (std::size_t x = 0; x < w; ++x)
            strokes.record(x, y, levels[idx[y * w + x]]);
    const std::size_t side = colors.size() == 4 ? 4 : 2;
    for (bool reverse : {false, true}) {
        const auto other = diffuse(image,
                                   colors,
                                   settings,
                                   0,
                                   1,
                                   reverse,
                                   1,
                                   false,
                                   {3, 1.4f, reverse ? 64.f : 0.f, 0.5f, true});
        for (std::size_t y = 0; y < h; ++y) {
            for (std::size_t x = 0; x < w; ++x) {
                const auto i = y * w + x;
                const auto ink = other.indices[i];
                if (ink == idx[i] || !strokes.improves(x, y, levels[ink], side)) continue;
                const auto pixel = image.image_s[i];
                if (rgb_distance(rgb[ink] - pixel) > rgb_distance(rgb[idx[i]] - pixel)) continue;
                if (std::max({pixel.r, pixel.g, pixel.b}) - std::min({pixel.r, pixel.g, pixel.b}) <
                    5.f / 255) {
                    const auto shift = rgb[ink] - rgb[idx[i]];
                    if (std::abs(shift.r - shift.g) > 1e-5f || std::abs(shift.b - shift.g) > 1e-5f)
                        continue;
                }
                if (colors.size() >= 8) {
                    // SSIMULACRA2 downsamples in linear light. Check
                    // the color of the dot and its local mixture.
                    const auto change = colors[ink] - colors[idx[i]];
                    auto gain_in_tone = [&](Color3f e) {
                        auto energy = [](Color3f d) {
                            const auto l = luma_of(d);
                            return 4 * l * l + d.r * d.r + d.g * d.g + d.b * d.b;
                        };
                        return energy(e) - energy(e + change);
                    };
                    const auto error = [&](std::size_t j) {
                        return colors[idx[j]] - source.pixels()[j];
                    };
                    auto box = [&](std::size_t size) {
                        Color3f e{};
                        const auto x0 = x - x % size, y0 = y - y % size;
                        for (auto yy = y0; yy < std::min(y0 + size, h); ++yy)
                            for (auto xx = x0; xx < std::min(x0 + size, w); ++xx)
                                e += error(yy * w + xx);
                        return gain_in_tone(e);
                    };
                    if (gain_in_tone(error(i)) < 0 || box(2) < 0 || box(4) < 0) continue;
                }
                idx[i] = ink;
                strokes.record(x, y, levels[ink]);
                changed = true;
            }
        }
    }
    if (!changed) return;
    const auto limit = detail_error(image, colors, output);
    const auto error = detail_error(image, colors, trial);
    if (!error.preserves_contrast(limit) ||
        edge_returns(image, colors, trial) > edge_returns(image, colors, output) ||
        neutral_cast(image, colors, trial) > neutral_cast(image, colors, output) ||
        !(score_indexed(ref, colors, idx) > score_indexed(ref, colors, output.indices) + 0.001f))
        return;
    trial.total_error = 0;
    for (std::size_t i = 0; i < idx.size(); ++i)
        trial.total_error += color_space::perceptual_distance_sq(source.pixels()[i],
                                                                 colors[idx[i]]);
    output = std::move(trial);
}

void refine_strokes(const Image& source,
                    const std::vector<Color3f>& colors,
                    dither::DitherResult& output,
                    const dither::Settings& settings) {
    if (!regular_diffusion(settings) || colors.size() < 2 || colors.size() > 256 ||
        source.width() < 8 || source.height() < 8 ||
        output.indices.size() != source.pixels().size())
        return;
    dither::PrecomputedImage image;
    image.build(source);
    ssimulacra2::PrecomputedSource ref;
    ref.prepare(source.pixels(), source.width(), source.height());
    recover_strokes(source, colors, output, settings, image, ref);
}

// Keep the hardware palette and only mix patterns made with the requested
// kernel. On RGBI, one extra dot can turn a faint stroke into a bright speck.
void refine_tandy(const Image& source,
                  const std::vector<Color3f>& colors,
                  dither::DitherResult& output,
                  const dither::Settings& settings) {
    if (!regular_diffusion(settings)) return;
    ssimulacra2::PrecomputedSource ref;
    ref.prepare(source.pixels(), source.width(), source.height());
    const float start = score_indexed(ref, colors, output.indices);
    if (!(start < 100)) return;
    float best = start;
    dither::PrecomputedImage image;
    image.build(source);
    const auto limit = detail_error(image, colors, output);
    const auto returns = edge_returns(image, colors, output);
    const auto cast = neutral_cast(image, colors, output);
    const auto rgb_limit = color_error(image, colors, output);
    auto consider = [&](dither::DitherResult trial) {
        const auto error = detail_error(image, colors, trial);
        // Check both halves of the strong-edge error against the original.
        if (!error.preserves(limit) || error.steps > limit.steps ||
            error.edge_loss > limit.edge_loss ||
            error.edge_mae - error.edge_loss > limit.edge_mae - limit.edge_loss ||
            edge_returns(image, colors, trial) > returns ||
            neutral_cast(image, colors, trial) > cast ||
            color_error(image, colors, trial) > rgb_limit)
            return;
        const float score = score_indexed(ref, colors, trial.indices);
        if (!(score > best + 0.001f)) return;
        best = score;
        output = std::move(trial);
    };

    for (bool reverse : {false, true}) {
        for (bool opsin : {false, true}) {
            for (float edge : {0.f, 128.f, 512.f}) {
                const auto phase = diffuse(image, colors, settings, 0, 1, reverse, 1, false,
                                           {3, 1.4f, edge, 0.5f, opsin});
                // Check direction at both scales. If a group of changes
                // spoils color or contrast, try its stricter subset too.
                for (auto guard : {StrokeGuard::shadow_contrast, StrokeGuard::strict})
                    compare_patches(image, colors, output, phase, guard, consider);
            }
        }
    }
    if (best > start) {
        output.total_error = 0;
        for (std::size_t i = 0; i < output.indices.size(); ++i)
            output.total_error += color_space::perceptual_distance_sq(source.pixels()[i],
                                                                      colors[output.indices[i]]);
    }
    recover_strokes(source, colors, output, settings, image, ref);
}

void refine_two_inks(const Image& source,
                     std::vector<Color3f>& colors,
                     dither::DitherResult& output,
                     const dither::Settings& settings) {
    if (colors.size() != 2 || !regular_diffusion(settings) ||
        output.indices.size() != source.pixels().size() || colors[0] == colors[1])
        return;

    ssimulacra2::PrecomputedSource ref;
    ref.prepare(source.pixels(), source.width(), source.height());
    const float start = score_indexed(ref, colors, output.indices);
    if (!(start < 100)) return;
    float best = start;
    dither::PrecomputedImage image;
    image.build(source);

    // Hold the original fit fixed as the reference for every trial. A
    // smaller absolute error can mask more overshoot or flatter strokes.
    const auto limit = detail_error(image, colors, output);
    const auto returns = edge_returns(image, colors, output);
    auto accept = [&](const std::vector<Color3f>& pal, const dither::DitherResult& frame) {
        const auto error = detail_error(image, pal, frame);
        if (!error.preserves_contrast(limit) ||
            edge_returns(image, pal, frame) > returns)
            return false;
        const float score = score_indexed(ref, pal, frame.indices);
        if (!(score > best + 0.001f)) return false;
        best = score;
        return true;
    };

    // Diffuse at the actual ink midpoint in sRGB. The brighter ink
    // need not be pen 1. Keep the original pen numbering for packing.
    const float a = luma_of(linear_to_srgb(colors[0]));
    const float b = luma_of(linear_to_srgb(colors[1]));
    for (float gain : {0.85f, 1.f}) {
        for (bool mono : {true, false}) {
            if (mono && a == b) continue;
            for (float edge : {0.f, 64.f, 512.f}) {
                Decision pick{.lightness = 3,
                              .luma_edge = edge,
                              .midpoint = (a + b) * 0.5f,
                              .bright_first = a > b};
                auto other = diffuse(
                    image, colors, settings, 0, mono ? 0.f : 1.f, false, gain, mono, pick);
                if (accept(colors, other)) {
                    output = std::move(other);
                    continue;
                }
                for (std::size_t side : {2u, 4u, 8u}) {
                    auto trial = output;
                    if (select_patches<true>(image, colors, trial, other, side, true) &&
                        accept(colors, trial))
                        output = std::move(trial);
                }
            }
        }
    }

    // Adjust one RGB444 channel at a time with the winning dots held
    // fixed. Do not let a hue shift buy a higher structural score.
    const auto color_limit = color_error(image, colors, output);
    for (std::size_t k = 0; k < 2; ++k) {
        for (int step : {1, 16, 256}) {
            const auto code = palette::linear_to_ocs(colors[k]);
            for (int sign : {-1, 1}) {
                const int channel = ((code / step) & 15) + sign;
                if (channel < 0 || channel > 15) continue;
                const auto ink = palette::ocs_to_linear(
                    static_cast<std::uint16_t>(code + sign * step));
                if (ink == colors[1 - k]) continue;
                auto pal = colors;
                pal[k] = ink;
                if (color_error(image, pal, output) <= color_limit && accept(pal, output))
                    colors[k] = ink;
            }
        }
    }
    if (best > start) {
        output.total_error = 0;
        for (std::size_t i = 0; i < output.indices.size(); ++i)
            output.total_error += color_space::perceptual_distance_sq(source.pixels()[i],
                                                                      colors[output.indices[i]]);
    }
}

// Reassign dots on a fixed hardware palette. Compare full RGB differences
// to protect edges that have little luma contrast. Keep running errors for
// aligned 2x2 and 4x4 mixtures in linear light and for 8x8 tone in byte luma.
static float refine_color_steps(const Image& source,
                                const dither::PrecomputedImage& image,
                                const ssimulacra2::PrecomputedSource& ref,
                                const std::vector<Color3f>& colors,
                                dither::DitherResult& output,
                                float best) {
    const auto w = image.width, h = image.height;
    const DotImage input(image, colors);
    const auto& rgb = input.rgb;
    const auto& levels = input.inks;
    const auto pitch = (w + 7) / 8;
    std::vector<int> balance(pitch * ((h + 7) / 8));
    for (std::size_t i = 0; i < output.indices.size(); ++i)
        balance[(i / w / 8) * pitch + i % w / 8] += levels[output.indices[i]] - input.source[i];

    auto squared = [](Color3f c) {
        return c.r * c.r + c.g * c.g + c.b * c.b;
    };
    auto dot = [](Color3f a, Color3f b) {
        return a.r * b.r + a.g * b.g + a.b * b.b + 8 * luma_of(a) * luma_of(b);
    };
    auto fit_block = [&](std::vector<std::uint8_t>& pixels,
                         std::size_t x,
                         std::size_t y,
                         int& tone,
                         int budget,
                         bool protect_edges) {
        auto position = [&](std::size_t p) {
            return (y + p / 4) * w + x + p % 4;
        };
        auto quadrant = [](std::size_t p) {
            return (p / 8) * 2 + (p % 4) / 2;
        };
        Color3f total{};
        std::array<Color3f, 4> parts{};
        for (std::size_t p = 0; p < 16; ++p) {
            const auto i = position(p);
            const auto d = colors[pixels[i]] - source.pixels()[i];
            total += d;
            parts[quadrant(p)] += d;
        }
        for (std::size_t p = 0; p < 16; ++p) {
            const auto i = position(p);
            if (i < w || i + w >= pixels.size() || i % w == 0 || i % w == w - 1) continue;
            const auto old = pixels[i];
            auto& part = parts[quadrant(p)];
            const auto local = rgb[old] - image.image_s[i];
            const std::array neighbors{i - w, i + w, i - 1, i + 1};
            // Leave the previous stroke fit intact on faint shadow lines.
            // Their signed contrast can fall even as mean edge error improves.
            if (input.source[i] < 32 * 10000 &&
                std::any_of(
                    neighbors.begin(),
                    neighbors.end(),
                    [&](std::size_t q) {
                        return input.source[q] < 32 * 10000 &&
                               std::abs(input.source[i] - input.source[q]) >= 4 * 10000;
                    }))
                continue;
            Color3f gradient = local * 4;
            for (auto q : neighbors)
                gradient -= rgb[pixels[q]] - image.image_s[q];
            auto choice = old;
            float cost = 0;
            // Retain small changes of tone in the shadows.
            const float weight = 0.5f / (0.1f + luma_of(source.pixels()[i]));
            for (std::size_t j = 0; j < colors.size(); ++j) {
                const int change = levels[j] - levels[old];
                if (j == old || std::abs(tone + change) > budget) continue;
                const auto d = rgb[j] - rgb[old];
                if (squared(local + d) > squared(local) ||
                    squared(gradient + d * 4) > squared(gradient))
                    continue;
                // Changing one dot by d adds d to all four signed
                // step errors. Their squared error changes by
                // 2*dot(sum,d) + 4*dot(d,d), including cross terms.
                const float edges = 2 * dot(gradient, d) + 4 * dot(d, d);
                if (edges > 0) continue;
                const auto e = colors[j] - colors[old];
                const float small = 2 * dot(part, e) + dot(e, e);
                const float large = 2 * dot(total, e) + dot(e, e);
                if (small > 0 || large > 0) continue;
                // A 4x4 region has four times the area of a 2x2 region.
                const float delta = edges + weight * (small + 0.25f * large);
                if (delta >= cost) continue;
                if (protect_edges &&
                    std::any_of(neighbors.begin(), neighbors.end(), [&](std::size_t q) {
                        const auto step = input.source[i] - input.source[q];
                        const auto residual = levels[old] - levels[pixels[q]] - step;
                        return std::abs(step) >= 20 * 10000 &&
                               std::abs(residual + change) > std::abs(residual);
                    }))
                    continue;
                choice = static_cast<std::uint8_t>(j);
                cost = delta;
            }
            if (choice == old) continue;
            const auto e = colors[choice] - colors[old];
            tone += levels[choice] - levels[old];
            pixels[i] = choice;
            total += e;
            part += e;
        }
    };
    const auto limit = detail_error(image, colors, output);
    const auto returns = edge_returns(image, colors, output);
    const auto rgb_limit = color_error(image, colors, output);
    std::vector<std::uint8_t> winner;
    for (bool protect_edges : {false, true}) {
        auto trial = output;
        auto& pixels = trial.indices;
        auto tone = balance;
        // The first pass allows a quarter of one luma level per tile
        // pixel. The second also protects each strong step individually.
        for (std::size_t y = 0; y + 4 <= h; y += 4) {
            for (std::size_t x = 0; x + 4 <= w; x += 4) {
                const auto tile = y / 8 * pitch + x / 8;
                const auto tile_width = std::min<std::size_t>(8, w - (x / 8) * 8);
                const auto tile_height = std::min<std::size_t>(8, h - (y / 8) * 8);
                const int area = static_cast<int>(tile_width * tile_height);
                const int budget = std::abs(balance[tile]) + (protect_edges ? 0 : area * 2500);
                fit_block(pixels, x, y, tone[tile], budget, protect_edges);
            }
        }
        if (pixels == output.indices || pixels == winner) continue;
        const auto error = detail_error(image, colors, trial);
        if (!error.preserves_contrast(limit) || edge_returns(image, colors, trial) > returns ||
            color_error(image, colors, trial) > rgb_limit)
            continue;
        const auto score = score_indexed(ref, colors, pixels);
        if (score > best + 0.001f) {
            best = score;
            winner = std::move(pixels);
        }
    }
    if (winner.empty()) return best;
    output.indices = std::move(winner);
    output.total_error = 0;
    for (std::size_t i = 0; i < output.indices.size(); ++i)
        output.total_error += color_space::perceptual_distance_sq(source.pixels()[i],
                                                                  colors[output.indices[i]]);
    return best;
}

namespace {
// Track the error in each dot's three surrounding mixtures. Linear light
// models the displayed mix. The sRGB sums anchor it to the original
// diffusion pattern's local tone, especially in dark parts of the image.
void rebalance_dots(const Image& source,
                    const dither::PrecomputedImage& image,
                    const std::vector<Color3f>& colors,
                    std::vector<std::uint8_t>& pixels,
                    bool favor_tone) {
    const auto w = image.width, h = image.height;
    struct Box {
        Color3f linear{}, srgb{};
        float weight{}, area{}, limit{};
    };
    std::array<std::vector<Box>, 3> boxes;
    for (std::size_t level = 0; level < boxes.size(); ++level) {
        const auto side = 2u << level;
        boxes[level].resize(((w + side - 1) / side) * ((h + side - 1) / side));
    }
    auto box = [&](std::size_t i, std::size_t level) -> Box& {
        const auto side = 2u << level;
        return boxes[level][(i / w / side) * ((w + side - 1) / side) + (i % w) / side];
    };
    std::vector<Color3f> rgb;
    for (auto c : colors)
        rgb.push_back(linear_to_srgb(c));
    auto residual = [&](std::size_t i) {
        return rgb[pixels[i]] - image.image_s[i];
    };
    for (std::size_t i = 0; i < pixels.size(); ++i) {
        const auto src = source.pixels()[i];
        for (std::size_t level = 0; level < boxes.size(); ++level) {
            auto& b = box(i, level);
            b.linear += colors[pixels[i]] - src;
            b.srgb += residual(i);
            b.weight += luma_of(src) + 0.04f;
            b.area += 1;
        }
    }
    for (auto& layer : boxes)
        for (auto& b : layer) {
            b.weight = 1 / b.weight;
            b.limit = std::abs(luma_of(b.srgb)) + b.area * (0.08f / 64);
        }

    // For a change d to a residual r, the squared error changes by
    // <2r + d, d>. Sum r and its coefficients once per pixel. The two
    // searches emphasize either single-pixel detail or the blended tone.
    const float emphasis = favor_tone ? 24.f : 8.f;
    const float detail = favor_tone ? 0.1f : 0.7f;
    auto product = [&](Color3f a, Color3f b) {
        return a.r * b.r + a.g * b.g + a.b * b.b + emphasis * luma_of(a) * luma_of(b);
    };
    for (std::size_t y = 1; y + 1 < h; ++y) {
        for (std::size_t x = 1; x + 1 < w; ++x) {
            const auto i = y * w + x;
            const auto old = pixels[i];
            const auto error = residual(i);
            auto gradient = error * 4;
            for (auto j : {i - 1, i + 1, i - w, i + w})
                gradient -= residual(j);
            Color3f linear{}, srgb{};
            float weight = 0, mix = 0;
            for (std::size_t level = 0; level < boxes.size(); ++level) {
                const auto& b = box(i, level);
                linear += b.linear * b.weight;
                weight += b.weight;
                if (!favor_tone) {
                    srgb += b.srgb * (2 / b.area);
                    mix += 2 / b.area;
                }
            }
            const auto& tile = box(i, 2);
            float best = 0;
            auto chosen = old;
            for (std::size_t a = 0; a < colors.size(); ++a) {
                if (a == old) continue;
                const auto d = rgb[a] - rgb[old];
                // Limit drift in the 8x8 mean, signed luma steps to
                // neighbors, and the unfiltered color at this pixel.
                if (std::abs(luma_of(tile.srgb + d)) > tile.limit ||
                    std::abs(luma_of(gradient + d * 2)) > std::abs(luma_of(gradient)) + 0.01f ||
                    dot(error + d, error + d) > dot(error, error) * 1.15 + 0.002)
                    continue;
                const auto delta = colors[a] - colors[old];
                const auto cost = product(linear * 2 + delta * weight, delta) +
                                  detail * product(error * 2 + gradient * 0.5f + d * 2, d) +
                                  product(srgb * 2 + d * mix, d);
                if (cost < best) {
                    best = cost;
                    chosen = static_cast<std::uint8_t>(a);
                }
            }
            if (chosen == old) continue;
            pixels[i] = chosen;
            for (std::size_t level = 0; level < boxes.size(); ++level) {
                auto& b = box(i, level);
                b.linear += colors[chosen] - colors[old];
                b.srgb += rgb[chosen] - rgb[old];
            }
        }
    }
}

// Alternate hardware register moves with local reassignments. Measure
// every candidate against the original detail limits so small losses
// cannot accumulate over a sequence of individually favorable moves.
void fit_small_palette(const Image& source,
                       const dither::PrecomputedImage& image,
                       const ssimulacra2::PrecomputedSource& ref,
                       const std::vector<bool>& locked,
                       const Grid& grid,
                       std::vector<Color3f> colors,
                       std::vector<Color3f>& palette,
                       dither::DitherResult& output,
                       float start) {
    if (!(start < 99.8f)) return;
    const auto base = detail_error(image, colors, output);
    const auto returns = edge_returns(image, colors, output);
    const auto rgb = color_error(image, colors, output);
    const auto cast = neutral_cast(image, colors, output);
    // A good 8x8 average can hide a shift in a much smaller mixture.
    // Check the displayed 2x2 means before publishing a new best frame.
    auto tone_error = [&](const std::vector<Color3f>& pal, const dither::DitherResult& dots) {
        const DotImage data(image, pal);
        const auto w = image.width;
        auto residual = [&](std::size_t i) {
            return data.inks[dots.indices[i]] - data.source[i];
        };
        std::int64_t total = 0;
        for (std::size_t y = 0; y + 1 < image.height; y += 2)
            for (std::size_t x = 0; x + 1 < w; x += 2) {
                const auto i = y * w + x;
                total += std::abs(residual(i) + residual(i + 1) + residual(i + w) +
                                  residual(i + w + 1));
            }
        return total;
    };
    const auto tone_limit = tone_error(colors, output);
    // A shared register change can shift a whole region's hue while
    // improving structural similarity. Average in linear light first,
    // then measure the distance between the two mixtures in OKLab.
    auto mix_error =
        [&](const std::vector<Color3f>& pal, const dither::DitherResult& dots, std::size_t side) {
            double total = 0;
            const auto w = image.width;
            const auto scale = 1.f / static_cast<float>(side * side);
            for (std::size_t y = 0; y + side <= image.height; y += side) {
                for (std::size_t x = 0; x + side <= w; x += side) {
                    Color3f src{}, out{};
                    for (auto row = y; row < y + side; ++row) {
                        for (auto i = row * w + x; i < row * w + x + side; ++i) {
                            src += source.pixels()[i];
                            out += pal[dots.indices[i]];
                        }
                    }
                    total += static_cast<double>(std::sqrt(
                        fma_dist_sq(linear_to_oklab(src * scale), linear_to_oklab(out * scale))));
                }
            }
            return total;
        };
    const double small = mix_error(colors, output, 2) * 1.01;
    const double large = mix_error(colors, output, 4) * 1.01;
    auto frame = output;
    float best = start;
    float kept = start;
    auto improves = [&](const std::vector<Color3f>& pal, const dither::DitherResult& dots) {
        const auto e = detail_error(image, pal, dots);
        if (e.edge_mae > base.edge_mae + 0.25f || e.edge_loss > base.edge_loss + 0.15f ||
            e.steps > base.steps + base.steps * 3 / 100 || e.dark > base.dark + base.dark / 20 ||
            e.blocks > base.blocks + base.blocks / 20 ||
            edge_returns(image, pal, dots) > returns + returns / 20 ||
            color_error(image, pal, dots) > rgb * 1.01 || neutral_cast(image, pal, dots) > cast)
            return false;
        const float score = score_indexed(ref, pal, dots.indices);
        if (!(score > kept) || mix_error(pal, dots, 2) > small || mix_error(pal, dots, 4) > large)
            return false;
        // An intermediate frame can sacrifice 2x2 tone. Retain the best
        // eligible result even when it is off the current search path.
        if (score >= start + 0.2f && tone_error(pal, dots) <= tone_limit) {
            palette = pal;
            output = dots;
            kept = score;
        }
        if (!(score > best + .01f)) return false;
        best = score;
        return true;
    };
    auto rebalance = [&](bool tone) {
        auto dots = frame;
        rebalance_dots(source, image, colors, dots.indices, tone);
        if (dots.indices != frame.indices && improves(colors, dots)) frame = std::move(dots);
    };
    rebalance(false);
    rebalance(true);
    const float tick = grid.channel_step;
    for (int pass = 0; pass < 2; ++pass) {
        const float before = best;
        for (std::size_t k = 0; k < colors.size(); ++k) {
            if (k < locked.size() && locked[k]) continue;
            for (auto step : {Color3f{tick, 0, 0}, Color3f{0, tick, 0}, Color3f{0, 0, tick}}) {
                const auto current = linear_to_srgb(colors[k]);
                for (float sign : {-1.f, 1.f}) {
                    const auto next = grid.snap(
                        color_space::srgb_to_linear((current + step * sign).clamped()));
                    if (std::find(colors.begin(), colors.end(), next) != colors.end()) continue;
                    auto trial = colors;
                    trial[k] = next;
                    if (!improves(trial, frame)) continue;
                    colors = std::move(trial);
                    rebalance(false);
                }
            }
        }
        if (best == before || colors.size() > 8) break;
    }
    rebalance(true);
    rebalance(false);
    if (kept == start) return;
    output.total_error = 0;
    for (std::size_t i = 0; i < output.indices.size(); ++i)
        output.total_error += color_space::perceptual_distance_sq(source.pixels()[i],
                                                                  palette[output.indices[i]]);
}
}  // namespace

// Keep the ordinary fit as a fallback. Screen alternative starting palettes
// with one actual dither, then pay for joint spatial fitting only once more,
// and only for a promising seed.
void fit_plain(const Image& source,
               Palette& palette,
               dither::DitherResult& output,
               const dither::Settings& settings,
               const std::vector<bool>& locked,
               amiga::Chipset chipset,
               amiga::Mode mode,
               int diversity,
               int iterations) {
    const auto grid = grid_for(chipset, mode);
    auto finish = [&](std::vector<Color3f>& colors, dither::DitherResult& frame) {
        joint_refit(
            source,
            colors,
            frame,
            locked,
            grid,
            false,
            [&](const std::vector<Color3f>& p) { return dither::apply(source, p, settings); },
            true);
        refine(source, colors, frame, settings, locked, grid);
        finish_plain(source, colors, frame, settings, locked, chipset, mode);
    };
    const auto n = palette.size();
    const auto fixed = static_cast<std::size_t>(std::count(locked.begin(), locked.end(), true));
    if (iterations <= 0 || !regular_diffusion(settings) || n < 4 || n > 64 || fixed + 1 >= n ||
        !amiga::is_amiga(mode) || source.width() < 8 || source.height() < 8) {
        finish(palette.colors, output);
        return;
    }

    // OCS rounds centroids to 12 bits in the preview. Score that result
    // without modifying the fallback palette or any locked entries.
    auto displayed = [&](std::vector<Color3f> colors) {
        if (chipset != amiga::Chipset::aga)
            for (std::size_t i = 0; i < colors.size(); ++i)
                if (i >= locked.size() || !locked[i]) colors[i] = grid.snap(colors[i]);
        return colors;
    };
    ssimulacra2::PrecomputedSource ref;
    ref.prepare(source.pixels(), source.width(), source.height());
    const auto initial = score_indexed(ref, displayed(palette.colors), output.indices);
    finish(palette.colors, output);
    auto original = displayed(palette.colors);
    auto baseline = score_indexed(ref, original, output.indices);
    // Compare seeds before spatial fitting. Allow close challengers when
    // the ordinary fit gains little, but cap the deficit on difficult images.
    auto rank = std::clamp(initial, baseline - 6.f, baseline - 2.f);
    Palette contender;
    dither::DitherResult frame;
    const auto primary = quantize::resolve_algorithm(mode, chipset, "");
    const bool black = !locked.empty() && locked[0] && palette.colors[0] == Color3f{};
    for (auto algo : {quantize::Algorithm::median_cut, quantize::Algorithm::pnn}) {
        if (algo == primary) continue;
        const auto name = quantize::name_of(algo);
        auto seed = palette_locks::two_pass_quantize(
            [&](std::size_t k) {
                return quantize::plain_palette(
                    source, k, mode, chipset, name, diversity, quantize::kPnnBins);
            },
            n - fixed,
            n - fixed + (black ? 1u : 0u),
            black);
        if (!seed) continue;
        Palette pal{std::string(name), palette.colors};
        palette_locks::fill_unlocked_slots(pal.colors, locked, seed->colors);
        auto revised = quantize::refine_with_dither(
            source, pal, settings, chipset, mode, static_cast<std::size_t>(iterations), locked);
        if (!revised) continue;
        auto colors = displayed(std::move(revised->colors));
        if (colors == original) continue;
        auto dots = dither::apply(source, colors, settings);
        const auto score = score_indexed(ref, colors, dots.indices);
        if (score > rank + 0.001f) {
            rank = score;
            contender = {std::move(pal.name), std::move(colors)};
            frame = std::move(dots);
        }
    }
    dither::PrecomputedImage image;
    image.build(source);
    auto try_contender = [&] {
        if (contender.colors.empty()) return;
        finish(contender.colors, frame);
        auto candidate = displayed(contender.colors);
        const auto score = score_indexed(ref, candidate, frame.indices);
        if (!(score > baseline + 0.001f)) return;

        // Large palette changes can gain S2 by smoothing out strokes. Limit
        // lost contrast and edge error in byte luma, plus the change in local
        // differences across the full image and within shadows.
        const auto before = detail_error(image, original, output);
        const auto after = detail_error(image, candidate, frame);
        if (after.edge_mae > before.edge_mae + 0.5f || after.edge_loss > before.edge_loss + 0.25f ||
            after.steps > before.steps + before.steps / 10 ||
            after.dark > before.dark + before.dark / 5)
            return;
        // Also limit false edges beside a sharp transition.
        const auto returns = edge_returns(image, original, output);
        if (edge_returns(image, candidate, frame) > returns + returns / 10) return;
        palette.name = std::move(contender.name);
        palette.colors = std::move(contender.colors);
        output = std::move(frame);
        original = std::move(candidate);
        baseline = score;
    };
    try_contender();
    baseline = refine_color_steps(source, image, ref, original, output, baseline);
    if (n <= 16)
        fit_small_palette(source,
                          image,
                          ref,
                          locked,
                          grid,
                          std::move(original),
                          palette.colors,
                          output,
                          baseline);
}

void refine_regular(const Image& source,
                    std::vector<Color3f>& colors,
                    dither::DitherResult& output,
                    const dither::Settings& settings,
                    const std::vector<bool>& locked,
                    const Grid& grid,
                    RegularSearch search) {
    const bool ehb = search == RegularSearch::ehb;
    const bool to8 = search == RegularSearch::to8;
    const bool guarded_dots = search == RegularSearch::msx2 || to8;
    const bool guard_all = search == RegularSearch::guarded || guarded_dots;
    const bool fixed = search == RegularSearch::fixed_pattern;
    if (source.width() < 8 || source.height() < 8 || colors.size() < 2 ||
        (ehb ? colors.size() != 64 : colors.size() > 256) ||
        output.indices.size() != source.pixels().size())
        return;
    using M = dither::Method;
    const auto method = settings.method;
    const bool no_diffusion = method == M::none;
    const bool large = !ehb && colors.size() > 32;
    if (no_diffusion && (colors.size() == 2 || large || guard_all || fixed)) return;
    if (!no_diffusion && !regular_diffusion(settings)) return;

    ssimulacra2::PrecomputedSource ref;
    ref.prepare(source.pixels(), source.width(), source.height());
    float best = score_indexed(ref, colors, output.indices);
    if (!(best < 100)) return;
    dither::PrecomputedImage precomputed;
    if (!no_diffusion) precomputed.build(source);
    float edge_limit = -1;
    std::optional<DetailError> detail_limit;
    if (guard_all) detail_limit = detail_error(precomputed, colors, output);
    const auto returns = to8 ? edge_returns(precomputed, colors, output) : 0;
    const int cast = to8 ? neutral_cast(precomputed, colors, output) : 0;
    const auto rgb_error = to8 ? color_error(precomputed, colors, output) : 0;
    auto test = [&](const std::vector<Color3f>& pal, dither::DitherResult r, bool guard = false) {
        // Reject ineligible TO8 register steps before scoring a full frame.
        if (to8 && (!detail_error(precomputed, pal, r).preserves_contrast(*detail_limit) ||
                    edge_returns(precomputed, pal, r) > returns ||
                    neutral_cast(precomputed, pal, r) > cast ||
                    color_error(precomputed, pal, r) > rgb_error))
            return;
        auto score = score_indexed(ref, pal, r.indices);
        if (score > best + 0.001f) {
            // Guarded searches compare against the original fit throughout.
            // On Amiga, anchor each additional search to the prior result.
            if (guard_all) {
                if (!to8 && !detail_error(precomputed, pal, r).preserves(*detail_limit)) return;
            } else if (guard) {
                if (edge_limit < 0)
                    edge_limit = detail_error(precomputed, colors, output).edge_mae + 0.05f;
                const auto error = detail_error(precomputed, pal, r);
                if (error.edge_mae > edge_limit) return;
                if (detail_limit && !error.preserves(*detail_limit)) return;
            }
            best = score;
            if (&colors != &pal) colors = pal;
            output = std::move(r);
        }
    };

    auto update_error = [&] {
        output.total_error = 0;
        for (std::size_t i = 0; i < output.indices.size(); ++i)
            output.total_error += color_space::perceptual_distance_sq(source.pixels()[i],
                                                                      colors[output.indices[i]]);
    };
    // A reduction in overshoot can conceal flattened edges. Limit the
    // increase in mean contrast loss to 0.1 byte through the final refit.
    std::optional<DetailError> patch_limit;
    auto preserves_steps = [&](const DetailError& error) {
        return !patch_limit || (error.steps <= patch_limit->steps &&
                                error.edge_loss <= patch_limit->edge_loss + 0.1f);
    };
    std::optional<std::int64_t> return_limit;
    auto preserves_returns = [&](const dither::DitherResult& frame) {
        return !return_limit || edge_returns(precomputed, colors, frame) <= *return_limit;
    };
    enum class Patches { luma, color, nested, directional };
    auto refine_patches = [&](Patches kind) {
        const bool match_color = kind != Patches::luma;
        const bool directional = kind == Patches::directional;
        const bool nested = kind == Patches::nested || directional;
        if (search != RegularSearch::indexed && !(guarded_dots && nested)) return;
        const bool protect_edges = directional && colors.size() == 32;
        const auto guard = protect_edges                 ? StrokeGuard::edges
                           : guarded_dots || directional ? StrokeGuard::shadow_contrast
                           : nested                      ? StrokeGuard::direction
                                                         : StrokeGuard::none;
        const auto start = best;
        patch_limit = detail_error(precomputed, colors, output);
        if (match_color) return_limit = edge_returns(precomputed, colors, output);
        auto consider = [&](dither::DitherResult trial) {
            // Include steps crossing patch boundaries and partial tiles.
            const auto error = detail_error(precomputed, colors, trial);
            // With few inks, recovering a stroke can cause a bright halo.
            // Bound both loss and excess against the completed dot search.
            const bool keep_detail = directional && !large
                                         ? error.preserves_contrast(*patch_limit)
                                         : error.preserves(*patch_limit) && preserves_steps(error);
            if (keep_detail && preserves_returns(trial) &&
                (!directional || color_error(precomputed, colors, trial) <=
                                     color_error(precomputed, colors, output)))
                test(colors, std::move(trial));
        };
        auto compare_size = [&](const dither::DitherResult& other, std::size_t side) {
            for (bool favor_steps : {false, true}) {
                if (match_color && !favor_steps) continue;
                auto trial = output;
                bool changed = match_color
                                   ? select_patches<true>(
                                         precomputed, colors, trial, other, side, true, guard)
                                   : select_patches<false>(
                                         precomputed, colors, trial, other, side, favor_steps);
                if (changed) consider(std::move(trial));
            }
        };
        const bool mono = colors.size() == 2;
        std::optional<DotImage> dots;
        // The dot exchange and strict patch trials do not check both
        // contrast limits on each step. Use only guarded patches at 32 colors.
        if (directional && !large && !mono && !protect_edges) dots.emplace(precomputed, colors);
        auto compare = [&](float gain, Decision pick, bool reverse = false) {
            const auto other = diffuse(
                precomputed, colors, settings, 0, mono ? 0.f : 1.f, reverse, gain, mono, pick);
            // On small palettes try individual dots from this scan before
            // taking patches. Test the same decoded limits on both.
            if (dots) {
                for (auto side : {2u, 4u}) {
                    auto trial = output;
                    const DotSearch one{.side = side, .distance = 0, .phase = &other};
                    if (exchange_dots(*dots, trial, one, DotGuard::windows))
                        consider(std::move(trial));
                }
            }
            if (nested) {
                if (dots)
                    compare_patches(precomputed, colors, output, other, StrokeGuard::strict, consider);
                compare_patches(precomputed, colors, output, other, guard, consider);
                return;
            }
            if (match_color && !large) compare_size(other, 2);
            compare_size(other, 4);
            if (match_color || large) compare_size(other, 8);
        };
        if (directional && mono) {
            // Vary midpoint feedback independently of the propagated error.
            for (bool reverse : {true, false}) {
                for (float gain : {0.85f, 1.f}) {
                    for (float feedback : {0.25f, 0.75f, 1.4f})
                        compare(gain, {.feedback = feedback, .luma_edge = 512,
                                       .mono_detail = 1.5f, .mono_phase = 0.15f}, reverse);
                }
            }
        } else if (directional) {
            // Reduce transfer across a luma step while allowing diffusion
            // along it. Dampen lightness feedback at the receiving pixel
            // independently of the color residual carried by the kernel.
            for (bool reverse : {true, false}) {
                for (bool opsin : {true, false}) {
                    compare(1.f, {3, 1.4f, 512, 0.1f, opsin}, reverse);
                    compare(1.f, {8, 0.8f, 128, 0.25f, opsin}, reverse);
                    compare(1.f, {3, 1.4f, 512, 0.5f, opsin}, reverse);
                }
            }
        } else if (mono) {
            for (float gain : {0.85f, 1.f}) {
                for (float edge : {0.f, 64.f, 512.f})
                    compare(gain, {.luma_edge = edge});
                compare(gain, {.mono_detail = 1.5f, .mono_phase = 0.15f}, true);
            }
        } else {
            for (bool opsin : {false, true})
                for (float gain : {1.f, 1.25f})
                    for (float feedback : {0.5f, 1.f})
                        compare(gain, {3, 1.4f, 0, feedback, opsin});
        }
        if (best > start) update_error();
    };

    auto refine_dots = [&](DotGuard guard) {
        if (search != RegularSearch::indexed && !guarded_dots) return;
        const auto start = best;
        const bool mono = colors.size() == 2;
        const DotImage input(precomputed, colors);
        const auto rgb_limit = mono ? 0 : color_error(precomputed, colors, output);
        patch_limit = detail_error(precomputed, colors, output);
        return_limit = edge_returns(precomputed, colors, output);
        // Preserve the monochrome search's independent starting frame.
        // Color trials can build on the best pattern found so far.
        const auto original = mono ? output : dither::DitherResult{};
        auto attempt = [&](DotSearch options, int passes = 1) {
            auto trial = mono ? original : output;
            for (int pass = 0; pass < passes; ++pass) {
                if (!exchange_dots(input, trial, options, guard)) break;
                const auto error = detail_error(precomputed, colors, trial);
                if (error.preserves(*patch_limit) && preserves_steps(error) &&
                    preserves_returns(trial) &&
                    (mono || color_error(precomputed, colors, trial) <= rgb_limit))
                    test(colors, trial);
            }
        };
        if (guard == DotGuard::windows) {
            // Try all pairs together and each axial direction separately.
            for (auto axis : {DotAxis::both, DotAxis::horizontal, DotAxis::vertical})
                attempt({.axis = axis, .side = 2}, 2);
        } else if (mono) {
            attempt({}, 2);
            attempt({.side = 2, .min_contrast = 4});
            const auto phase = diffuse(precomputed, colors, settings, 0, 0, true, 1, true);
            for (auto axis : {DotAxis::horizontal, DotAxis::vertical}) {
                attempt({.axis = axis, .min_contrast = 4});
                attempt({.axis = axis, .distance = 3, .min_contrast = 20});
                attempt({.axis = axis, .phase = &phase});
                attempt({.axis = axis, .distance = 3, .phase = &phase});
            }
        } else {
            // Keep the requested diffusion kernel. Compare single dots
            // from alternate scans before moving pairs of existing inks.
            for (bool reverse : {false, true}) {
                for (bool opsin : {false, true}) {
                    for (float gain : {1.f, 1.3f}) {
                        const auto phase = diffuse(precomputed,
                                                   colors,
                                                   settings,
                                                   0,
                                                   1,
                                                   reverse,
                                                   gain,
                                                   false,
                                                   {3, 1.4f, 0, 1, opsin});
                        for (auto side : {2u, 4u})
                            attempt({.side = side, .distance = 0, .phase = &phase});
                    }
                }
            }
            for (auto axis : {DotAxis::horizontal, DotAxis::vertical, DotAxis::both}) {
                attempt({.axis = axis}, 2);
                attempt({.axis = axis, .side = 2, .min_contrast = 4});
                attempt({.axis = axis, .distance = 3, .min_contrast = 4});
                attempt({.axis = axis, .side = 2});
                attempt({.axis = axis, .distance = 2});
            }
        }
        if (best > start) update_error();
    };

    // Keep the finished palette and the original search winner eligible.
    auto refine_detail = [&] {
        if (search != RegularSearch::indexed) return;
        refine_dots(DotGuard::windows);
        refine_patches(Patches::directional);
    };

    if (colors.size() == 2 && !fixed) {
        // Fixed black and white. Color error cannot be represented at any
        // future pixel. Try carrying only luma with either the usual OKLab
        // picker or a midpoint threshold in the same space as the residual.
        for (float gain : {0.85f, 1.0f}) {
            test(colors, diffuse(precomputed, colors, settings, 0, 0, true, gain));
            test(colors, diffuse(precomputed, colors, settings, 0, 0, true, gain, true));
        }
        // With only two levels, a residual crossing a step can flip
        // a whole pixel. Try damping it at the sender in the forward phase.
        auto midpoint = [&](float gain, float feedback, float edge) {
            auto r = diffuse(
                precomputed, colors, settings, 0, 0, false, gain, true, {1, feedback, edge});
            test(colors, std::move(r), true);
        };
        midpoint(0.85f, 1, 64);
        midpoint(1, 1, 64);
        midpoint(0.85f, 1, 512);
        midpoint(0.85f, 0.5f, 64);
        midpoint(0.85f, 1.5f, 64);
        // Protect the old winner's shadows and local brightness even
        // when a regular dot pattern scores well on the full image.
        detail_limit = detail_error(precomputed, colors, output);
        auto stroke = [&](float gain, float edge, float detail, float phase) {
            Decision pick{.luma_edge = edge, .mono_detail = detail, .mono_phase = phase};
            test(colors,
                 diffuse(precomputed, colors, settings, 0, 0, false, gain, true, pick),
                 true);
        };
        for (float gain : {0.85f, 1.f}) {
            stroke(gain, 0, 0.5f, 0.08f);
            stroke(gain, 0, 1.5f, 0.15f);
        }
        stroke(0.85f, 512, 1.5f, 0.08f);
        stroke(0.85f, 512, 1.5f, 0.15f);
        refine_patches(Patches::luma);
        refine_patches(Patches::color);
        refine_patches(Patches::nested);
        refine_dots(DotGuard::none);
        refine_detail();
        recover_strokes(source, colors, output, settings, precomputed, ref);
        return;
    }

    auto refine_decisions = [&] {
        // Rank lightness-sensitive pickers on the same palette. Preserve
        // the strongest trial even if the original frame still leads:
        // changing the picker also changes the best palette for it.
        struct Trial {
            Decision pick;
            bool reverse = false;
            float score = -std::numeric_limits<float>::infinity();
            dither::DitherResult frame;
        };
        Trial winner, runner, directional;
        const auto initial = colors;
        auto encode = [&](const std::vector<Color3f>& palette, const Trial& t) {
            return diffuse(precomputed,
                           palette,
                           settings,
                           0,
                           t.reverse ? 0.9f : 1.0f,
                           t.reverse,
                           t.reverse ? 1.15f : 1.0f,
                           false,
                           t.pick);
        };
        auto evaluate = [&](Decision pick, bool reverse) {
            Trial t;
            t.pick = pick;
            t.reverse = reverse;
            t.frame = encode(initial, t);
            t.score = score_indexed(ref, initial, t.frame.indices);
            return t;
        };
        auto attempt = [&](float lightness, float feedback, bool reverse = false, float edge = 0) {
            auto t = evaluate({lightness, feedback, edge}, reverse);
            if (edge > 0) {
                if (t.score > directional.score) directional = std::move(t);
            } else if (t.score > winner.score) {
                runner = std::move(winner);
                winner = std::move(t);
            } else if (t.score > runner.score && t.frame.indices != winner.frame.indices) {
                runner = std::move(t);
            }
        };
        attempt(3, 1);
        attempt(6, 1);
        attempt(3, 1.3f);
        attempt(3, 0.8f);
        if (large) {
            attempt(2, 1);
            attempt(3, 1.1f);
        } else {
            attempt(3, 1.3f, true);
            attempt(1, 1.3f);
            attempt(1, 1.1f);
            attempt(3, 1.1f, true);
        }
        // Half the error crosses a luma step of roughly 32 or 11
        // byte levels, respectively. Keep along-edge taps at full gain.
        attempt(3, 1, false, 64);
        attempt(3, 1.3f, false, 64);
        attempt(3, 0.8f, false, 512);
        attempt(3, 1.3f, false, 512);

        // Keep the original winner eligible. Fit every challenger
        // from the same palette that produced its index pattern.
        const auto blurred = refit_target(source);
        auto fit = [&](Trial& t, bool guard) {
            if (t.frame.indices.empty()) return;
            auto fitted = initial;
            joint_refit(
                ref,
                blurred,
                fitted,
                t.frame,
                locked,
                grid,
                ehb,
                [&](const std::vector<Color3f>& p) { return encode(p, t); },
                /*concurrent=*/true);
            test(fitted, std::move(t.frame), guard);
        };
        fit(winner, false);
        // The second pattern can overtake the first after grid snapping.
        if (winner.score - runner.score <= 0.5f) fit(runner, true);
        fit(directional, true);
        if (!large && initial.size() != 16) return;

        // Protect the previous result even if it improved on the first
        // fit's edge error. Never move the ceiling up between searches.
        if (!large && !guard_all) {
            // At 16 colors a remapped dark register can introduce a
            // bright speck even when the average edge error decreases.
            // Protect shadow contrast, allowing shifts in block means.
            detail_limit = detail_error(precomputed, colors, output);
            detail_limit->blocks = std::numeric_limits<std::int64_t>::max();
        } else if (large) {
            if (edge_limit >= 0) {
                const auto error = detail_error(precomputed, colors, output);
                edge_limit = std::min(edge_limit, error.edge_mae + 0.05f);
            }
            auto split = colors;
            if (split_register(precomputed, output, split, locked, grid))
                test(split, encode(split, winner), true);
        }

        // Keep the original palette for both lightness models. Rank
        // independently so one cannot crowd out the other before fitting.
        for (bool opsin : {false, true}) {
            Trial separate;
            for (float weight : {3.f, 6.f}) {
                for (float gain : {0.5f, 0.8f}) {
                    auto t = evaluate({weight, 1.4f, 0, gain, opsin}, false);
                    if (t.score > separate.score) separate = std::move(t);
                }
            }
            fit(separate, true);
        }
    };
    // Once diffusion has placed the dots, a small change to an ink can
    // improve a stroke without disturbing the error stream downstream.
    // Keep the winning index map, including the requested kernel's pattern.
    auto fit_channels = [&] {
        const float tick = grid.channel_step;
        if (ehb || (tick <= 0 && !to8)) return;
        const auto limit = detail_error(precomputed, colors, output);
        const auto start = best;
        std::array<bool, 256> used{};
        for (auto k : output.indices) used[k] = true;
        for (std::size_t k = 0; k < colors.size(); ++k) {
            if (!used[k] || (k < locked.size() && locked[k])) continue;
            if (to8) {
                // The EF9369 ramp is nonuniform. Move by one DAC code,
                // starting with blue, which has the least luma impact.
                for (int step : {1, 256, 16}) {
                    const int code = thomson_code(colors[k]);
                    for (int sign : {-1, 1}) {
                        const int next = ((code / step) & 15) + sign;
                        if (next < 0 || next > 15) continue;
                        const int value = code + sign * step;
                        const auto c = color_space::srgb_hex_to_linear(
                            palette::thomson_rgb_hex(value >> 8, (value >> 4) & 15, value & 15));
                        if (std::find(colors.begin(), colors.end(), c) != colors.end()) continue;
                        auto trial = colors;
                        trial[k] = c;
                        test(trial, output);
                    }
                }
                continue;
            }
            for (auto step : {Color3f{tick, 0, 0}, Color3f{0, tick, 0}, Color3f{0, 0, tick}}) {
                const auto rgb = linear_to_srgb(colors[k]);
                auto chosen = colors[k];
                for (float sign : {-1.f, 1.f}) {
                    auto next = grid.snap(color_space::srgb_to_linear((rgb + step * sign).clamped()));
                    if (std::find(colors.begin(), colors.end(), next) != colors.end()) continue;
                    colors[k] = next;
                    const auto error = detail_error(precomputed, colors, output);
                    if (error.preserves(limit) && preserves_steps(error)) {
                        const auto score = score_indexed(ref, colors, output.indices);
                        if (score > best + 0.001f && preserves_returns(output)) {
                            best = score;
                            chosen = next;
                        }
                    }
                    colors[k] = chosen;
                }
            }
        }
        if (best > start) update_error();
    };
    if (fixed) {
        fit_channels();
        return;
    }
    if (large) {
        // AGA already has a channel fit. Preserve that finished frame
        // and its detail limits before trying to spend any spare slots.
        // On VGA and GBA, start from the original dither assignments and
        // let the channel fit see the strongest eligible pattern.
        if (!guard_all) {
            refine_decisions();
            fit_channels();
        }
        const auto refills = refill_palettes(source, precomputed, output, locked, grid, colors);
        if (guard_all) {
            refine_decisions();
        } else if (!refills.empty()) {
            detail_limit = detail_error(precomputed, colors, output);
            edge_limit = detail_limit->edge_mae;
        }
        for (const auto& filled : refills) {
            auto try_pick = [&](Decision pick) {
                test(filled,
                     diffuse(precomputed, filled, settings, 0, 1, false, 1, false, pick),
                     true);
            };
            try_pick({3, 1});
            try_pick({3, 1.4f, 0, 1, true});
            try_pick({3, 1.4f, 0, 0.5f, true});
            // On the coarser BGR555 grid the midpoint can retain both
            // shadow contrast and block brightness on thin strokes.
            if (grid.code == kBgr555.code) try_pick({3, 1.4f, 0, 0.75f, true});
        }
        if (guard_all) fit_channels();
        refine_patches(Patches::luma);
        refine_patches(Patches::color);
        refine_patches(Patches::nested);
        refine_patches(Patches::directional);
        recover_strokes(source, colors, output, settings, precomputed, ref);
        return;
    }

    // Take one deterministic sample per interval. Vary the offset so a
    // regular stride cannot systematically miss stripes or small glyphs.
    auto pal = colors;
    std::vector<Sample> points;
    auto bin = [](float f) {
        return static_cast<std::size_t>(std::clamp(static_cast<int>(f * 16), 0, 15));
    };
    const auto pixels = source.pixels();
    const auto count = std::min<std::size_t>(8192, pixels.size());
    points.reserve(count);
    // Split the product before dividing so the interval start also fits
    // 32-bit size_t. Both i and the remainder are less than 8192.
    const auto stride = pixels.size() / count;
    const auto remainder = pixels.size() % count;
    for (std::size_t i = 0; i < count; ++i) {
        const auto start = i * stride + i * remainder / count;
        auto offset = (static_cast<std::uint32_t>(i) * 2654435769u >> 7) % stride;
        auto c = linear_to_oklab(pixels[start + offset]);
        auto index = bin(c.L) * 256 + bin(c.a * 2 + 0.5f) * 16 + bin(c.b * 2 + 0.5f);
        points.push_back({c, index, 0, 0, 0});
    }

    if (guard_all && grid.code == kEga.code) {
        // On the coarse 2-bit grid, an intermediate exchange can supply
        // a useful dither pair even when the final nearest-color fit loses
        // it. Test every step, including the initial palette. A stronger
        // luma residual can keep block means stable with the opsin picker.
        float rank = best;
        auto try_ega = [&](dither::DitherResult frame) {
            const auto error = detail_error(precomputed, pal, frame);
            if (!error.preserves(*detail_limit)) return;
            const float score = score_indexed(ref, pal, frame.indices);
            if (!(score > best + 0.001f)) return;
            // Only rank improvements over the original. Prefer the
            // quieter shadows in a close race (one point for halving
            // the original dark-pair error).
            const float bonus = detail_limit->dark
                                    ? 2.f * static_cast<float>(detail_limit->dark - error.dark) /
                                          static_cast<float>(detail_limit->dark)
                                    : 0;
            if (score + bonus > rank) {
                rank = score + bonus;
                colors = pal;
                output = std::move(frame);
            }
        };
        for (int k = 0; k <= 6; ++k) {
            if (k > 0) {
                if (!exchange(points, pal, locked, grid, Target::indexed)) break;
                try_ega(dither::apply(source, pal, settings, &precomputed));
            }
            auto pick = [&](float gain, Decision decision) {
                try_ega(diffuse(precomputed, pal, settings, 0, 1, false, gain, false, decision));
            };
            pick(1, {3, 1});
            pick(1.3f, {3, 1.4f, 0, 0.5f, true});
            for (float gain : {1.15f, 1.3f}) {
                Decision opsin{3, 1.4f, 0, 1, true};
                pick(gain, opsin);
                if (detail_limit->dark) {
                    opsin.damp_shadows = true;
                    pick(gain, opsin);
                }
            }
        }
        recover_strokes(source, colors, output, settings, precomputed, ref);
        return;
    }

    // The ranking above ignores dithering. Re-encode and score the real
    // frame at checkpoints, including the last successful exchange.
    const int limit = ehb ? 12 : 6;
    int scored = 0;
    for (int k = 1; k <= limit; ++k) {
        bool changed = exchange(
            points, pal, locked, grid, ehb ? Target::ehb_base : Target::indexed);
        if (!changed && k - 1 == scored) break;
        if (!changed || k == 1 || k == 3 || k == limit) {
            test(pal, dither::apply(source, pal, settings, &precomputed));
            scored = k;
        }
        if (!changed) break;
    }
    if (ehb) {
        // Match residual dark colors using the half-brite member. Start
        // from the best complete frame, which may precede the final swap.
        pal = colors;
        for (int k = 1; k <= 6; ++k) {
            if (!exchange(points, pal, locked, grid, Target::ehb_half)) break;
            test(pal, dither::apply(source, pal, settings, &precomputed));
        }
    }
    if (no_diffusion) return;
    // Very small palettes produce large, often complementary color
    // errors. Damping chroma more strongly here reduces colored speckle.
    const auto n = colors.size();
    auto transport = [&](float edge, float chroma, bool reverse, float luma = 1) {
        test(colors, diffuse(precomputed, colors, settings, edge, chroma, reverse, luma));
    };
    transport(0, n <= 4 ? 0.25f : 0.9f, false);
    transport(3, n <= 4 ? 0.25f : 0.75f, true);

    // Try to recover brightness detail lost when accumulated error clips.
    // Keep the same kernel, user strength multiplier and receiving clamp.
    // EHB also benefits from a gentler alternative in the shadows.
    if (n <= 4) {
        transport(0, 0, true, 1.15f);
        transport(0, 0.55f, true, 1.15f);
        transport(3, 0, false, 1.3f);
    } else {
        transport(0, 0.75f, true, 1.15f);
        transport(0, 1, true, 1.15f);
        if (n <= 16) {
            transport(0, 0.9f, true, 1.15f);
            transport(3, 0.9f, false, 1.3f);
        }
        if (ehb) transport(3, 0.9f, false, 0.75f);
    }
    if (n >= 8) refine_decisions();
    fit_channels();
    // Finish the original search and its channel fit before judging
    // color-aware patches against that same decoded result.
    for (auto kind : {Patches::luma, Patches::color}) {
        const auto before = best;
        refine_patches(kind);
        if (n <= 16 && best > before) fit_channels();
    }
    // Leave the inks fixed after checking stroke direction. Another
    // channel fit could reverse the ordering of two nearby levels.
    if (n <= 16) {
        refine_patches(Patches::nested);
        refine_dots(guarded_dots ? DotGuard::blocks : DotGuard::none);
        // Start from the finished pattern. Recheck aligned 2x2
        // tone, individual strokes and the colors of both dots locally.
        if (search == RegularSearch::indexed || to8) refine_dots(DotGuard::strokes);
        refine_detail();
    } else if (n == 32 && search == RegularSearch::indexed) {
        refine_patches(Patches::directional);
    }
    recover_strokes(source, colors, output, settings, precomputed, ref);
    if (ehb)
        refine_color_steps(
            source, precomputed, ref, colors, output, score_indexed(ref, colors, output.indices));
}
}  // namespace png2amiga::palette_pairs

namespace png2amiga::cell_scan {

void refine(const Image& source,
            const dither::Settings& settings,
            std::vector<std::uint8_t>& indices,
            const dither::PixelPicker& pick,
            const Decode& decode) {
    if (!palette_pairs::regular_diffusion(settings)) return;
    const auto w = source.width(), h = source.height();
    Image frame(w, h);
    const auto src = dither::diffuse_source(source);
    const dither::DiffuseRows rows(source, settings, &src);
    palette_pairs::StrokeErrors strokes(w, h, src.srgb);
    for (std::size_t y = 0; y < h; ++y) {
        for (std::size_t x = 0; x < w; ++x) {
            const auto i = y * w + x;
            frame[x, y] = decode(x, y, indices[i]);
            strokes.record(
                x, y, palette_pairs::byte_luma(color_space::linear_to_srgb(frame[x, y])));
        }
    }
    // Only damp the feedback used to choose an ink. Propagate the
    // original residual with the requested kernel, strength and clamp.
    auto original = indices;
    auto kept = indices;
    Image trial = frame;
    dither::PixelPicker choose = [&](const color_space::OKLab& t, std::size_t x, std::size_t y) {
        const auto light = src.lab[y * w + x].L;
        return pick({light + 0.6f * (t.L - light), t.a, t.b}, x, y);
    };
    for (bool reverse : {false, true}) {
        if (reverse && !settings.serpentine) break;
        auto state = rows.start();
        for (std::size_t y = 0; y < h; ++y)
            rows.row(state, y, choose, reverse);
        for (std::size_t y = 0; y < h; ++y) {
            for (std::size_t x = 0; x < w; ++x) {
                const auto i = y * w + x;
                if (indices[i] == kept[i]) continue;
                const auto color = decode(x, y, indices[i]);
                const auto rgb = color_space::linear_to_srgb(color);
                const int level = palette_pairs::byte_luma(rgb);
                if (!strokes.improves(x, y, level, 8)) continue;
                const auto old = color_space::linear_to_srgb(trial[x, y]);
                if (palette_pairs::rgb_distance(rgb - src.srgb[i]) >
                    palette_pairs::rgb_distance(old - src.srgb[i]))
                    continue;
                kept[i] = indices[i];
                trial[x, y] = color;
                strokes.record(x, y, level);
            }
        }
    }
    indices = std::move(original);
    if (kept == indices) return;
    ssimulacra2::PrecomputedSource ref;
    ref.prepare(source.pixels(), w, h);
    if (ssimulacra2::compute(ref, trial.pixels()) >
        ssimulacra2::compute(ref, frame.pixels()) + 0.001f)
        indices = std::move(kept);
}

}  // namespace png2amiga::cell_scan
