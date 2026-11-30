#pragma once
// maya/style/oklab.hpp — perceptual colour maths for theme derivation.
//
// Every derived colour in maya (a panel a shade off the canvas, a diff band,
// a chip tint, ink lifted until it reads) used to be computed in sRGB or HSL.
// Both are wrong for the job in the same way: they are not perceptual. An
// sRGB mix of a saturated blue and a dark background drifts toward purple and
// goes muddy in the middle; an HSL "lighter" yellow and an HSL "lighter" blue
// at the same L look nothing alike in brightness, so a contrast fix that
// walks HSL lightness lands on a different perceived weight for every hue.
//
// OKLab (Björn Ottosson, 2020; now in CSS Color 4 as oklab()/oklch()) fixes
// both: equal steps look equal, hue stays put along a mix, and lightness is
// separable from chroma. So every derivation goes through here:
//
//   mix(a, b, t)            blend in OKLab (hue-stable, even)
//   with_lightness(c, L)    same hue and chroma at another lightness,
//                           chroma reduced only as far as sRGB gamut needs
//   ensure_contrast(fg, bgs, target)
//                           the closest colour to fg (same hue) that reaches
//                           `target` WCAG contrast against EVERY surface in
//                           `bgs` — found by bisection on OKLCH lightness,
//                           not by stepping HSL until something sticks
//
// Contrast itself stays WCAG 2.1: it is what tests and users can check.
//
// Pure functions on RGB LitColors. A palette colour (Named/Indexed/Default)
// has no channels to compute with and passes through untouched: under
// theme::native the terminal owns its colours and nothing here guesses.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <initializer_list>

#include "color.hpp"

namespace maya::oklab {

struct Lab { double L, a, b; };     // L in 0..1
struct LCh { double L, C, h; };     // h in radians

namespace detail {
[[nodiscard]] inline double to_linear(double c) noexcept {
    return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}
[[nodiscard]] inline double to_srgb(double c) noexcept {
    return c <= 0.0031308 ? 12.92 * c : 1.055 * std::pow(c, 1.0 / 2.4) - 0.055;
}
}  // namespace detail

[[nodiscard]] inline Lab to_lab(LitColor c) noexcept {
    // Only an Rgb colour has channels; a palette name has none to convert.
    if (!c.has_channels()) return {0.5, 0, 0};
    const double r = detail::to_linear(c.r() / 255.0);
    const double g = detail::to_linear(c.g() / 255.0);
    const double b = detail::to_linear(c.b() / 255.0);
    const double l = std::cbrt(0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b);
    const double m = std::cbrt(0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b);
    const double s = std::cbrt(0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b);
    return {0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s,
            1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s,
            0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s};
}

// Linear sRGB of a Lab colour, unclamped (may be outside 0..1).
struct Lin { double r, g, b; };
[[nodiscard]] inline Lin to_linear_rgb(Lab c) noexcept {
    const double l_ = c.L + 0.3963377774 * c.a + 0.2158037573 * c.b;
    const double m_ = c.L - 0.1055613458 * c.a - 0.0638541728 * c.b;
    const double s_ = c.L - 0.0894841775 * c.a - 1.2914855480 * c.b;
    const double l = l_ * l_ * l_, m = m_ * m_ * m_, s = s_ * s_ * s_;
    return {+4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s,
            -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s,
            -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s};
}
[[nodiscard]] inline bool in_gamut(Lab c) noexcept {
    const Lin v = to_linear_rgb(c);
    constexpr double e = 1e-4;
    return v.r >= -e && v.r <= 1 + e && v.g >= -e && v.g <= 1 + e && v.b >= -e && v.b <= 1 + e;
}
[[nodiscard]] inline LitColor from_lab(Lab c) noexcept {
    const Lin v = to_linear_rgb(c);
    auto ch = [](double x) {
        return static_cast<std::uint8_t>(
            std::clamp(detail::to_srgb(std::clamp(x, 0.0, 1.0)), 0.0, 1.0) * 255.0 + 0.5);
    };
    return LitColor::rgb(ch(v.r), ch(v.g), ch(v.b));
}

[[nodiscard]] inline LCh to_lch(Lab c) noexcept {
    return {c.L, std::hypot(c.a, c.b), std::atan2(c.b, c.a)};
}
[[nodiscard]] inline Lab from_lch(LCh c) noexcept {
    return {c.L, c.C * std::cos(c.h), c.C * std::sin(c.h)};
}

// The colour at lightness L with this hue, keeping as much chroma as sRGB
// allows (CSS Color 4 gamut mapping: reduce chroma, keep L and h).
[[nodiscard]] inline LitColor at_lightness(LCh c, double L) noexcept {
    L = std::clamp(L, 0.0, 1.0);
    LCh t{L, c.C, c.h};
    if (in_gamut(from_lch(t))) return from_lab(from_lch(t));
    double lo = 0, hi = c.C;
    for (int i = 0; i < 18; ++i) {
        const double mid = (lo + hi) / 2;
        (in_gamut(from_lch({L, mid, c.h})) ? lo : hi) = mid;
    }
    return from_lab(from_lch({L, lo, c.h}));
}

[[nodiscard]] inline bool has_rgb(LitColor c) noexcept { return c.kind() == ColorKind::Rgb; }

// Blend a → b by t in OKLab. Palette colours can't be blended: the nearer end.
[[nodiscard]] inline LitColor mix(LitColor a, LitColor b, double t) noexcept {
    t = std::clamp(t, 0.0, 1.0);
    if (!has_rgb(a) || !has_rgb(b)) return t < 0.5 ? a : b;
    const Lab x = to_lab(a), y = to_lab(b);
    return from_lab({x.L + (y.L - x.L) * t, x.a + (y.a - x.a) * t, x.b + (y.b - x.b) * t});
}

[[nodiscard]] inline double lightness(LitColor c) noexcept {
    return has_rgb(c) ? to_lab(c).L : -1.0;
}

// ── WCAG 2.1 contrast ──────────────────────────────────────────────────────
[[nodiscard]] inline double luminance(LitColor c) noexcept {
    return 0.2126 * detail::to_linear(c.r() / 255.0)
         + 0.7152 * detail::to_linear(c.g() / 255.0)
         + 0.0722 * detail::to_linear(c.b() / 255.0);
}
[[nodiscard]] inline double contrast(LitColor a, LitColor b) noexcept {
    if (!has_rgb(a) || !has_rgb(b)) return 0;
    const double x = luminance(a), y = luminance(b);
    return (std::max(x, y) + 0.05) / (std::min(x, y) + 0.05);
}
[[nodiscard]] inline double min_contrast(LitColor fg, std::initializer_list<LitColor> bgs) noexcept {
    double m = 1e9;
    for (const LitColor& b : bgs)
        if (has_rgb(b)) m = std::min(m, contrast(fg, b));
    return m == 1e9 ? 21.0 : m;
}

// The colour nearest `fg` — same hue, as much of its chroma as fits — whose
// contrast against every surface in `bgs` reaches `target`.
//
// Lightness is the only thing moved, by bisection: first in the direction
// away from the surfaces (lighter on a dark UI, darker on a light one), and
// if that side can't reach the target (a mid-grey canvas), the other. When
// neither can, the best reachable is returned. Unchanged when it already
// reads, or when anything involved is a palette colour.
[[nodiscard]] inline LitColor ensure_contrast(LitColor fg, std::initializer_list<LitColor> bgs,
                                              double target) noexcept {
    if (!has_rgb(fg)) return fg;
    double mean = 0;
    int n = 0;
    for (const LitColor& b : bgs)
        if (has_rgb(b)) { mean += luminance(b); ++n; }
    if (n == 0 || min_contrast(fg, bgs) >= target) return fg;
    mean /= n;
    const LCh base = to_lch(to_lab(fg));
    // (Not `far` / `near`: <windef.h> defines both as macros.)
    auto search = [&](bool up) -> LitColor {
        const double end = up ? 1.0 : 0.0;
        const LitColor extreme = at_lightness(base, end);
        if (min_contrast(extreme, bgs) < target) return extreme;   // best on this side
        double from = base.L, lim = end;
        for (int i = 0; i < 24; ++i) {
            const double mid = (from + lim) / 2;
            (min_contrast(at_lightness(base, mid), bgs) >= target ? lim : from) = mid;
        }
        return at_lightness(base, lim);
    };
    const bool dark_ui = mean < 0.18;
    const LitColor first = search(dark_ui);
    if (min_contrast(first, bgs) >= target) return first;
    const LitColor second = search(!dark_ui);
    if (min_contrast(second, bgs) >= target) return second;
    return min_contrast(first, bgs) >= min_contrast(second, bgs) ? first : second;
}

// The lowest contrast any of `inks` has against `surface`.
[[nodiscard]] inline double ink_contrast(LitColor surface, std::initializer_list<LitColor> inks) noexcept {
    double m = 1e9;
    for (const LitColor& i : inks)
        if (has_rgb(i)) m = std::min(m, contrast(i, surface));
    return m == 1e9 ? 21.0 : m;
}

// A surface tinted from `base` toward `hue` by up to `t`, never so far that
// any of `inks` drops below `target` on it. The tint backs off (t shrinks)
// until the text drawn on it still reads; at worst it is `base` itself,
// which the theme already guarantees. This is how every hue-tinted panel,
// band, card and well is made, so a tint can never cost legibility.
[[nodiscard]] inline LitColor tint(LitColor base, LitColor hue, double t,
                                   std::initializer_list<LitColor> inks, double target) noexcept {
    if (!has_rgb(base) || !has_rgb(hue)) return base;
    const double floor = std::min(target, ink_contrast(base, inks));
    for (int i = 0; i < 12 && t > 0.004; ++i, t *= 0.75) {
        const LitColor c = mix(base, hue, t);
        if (ink_contrast(c, inks) >= floor) return c;
    }
    return base;
}

}  // namespace maya::oklab
