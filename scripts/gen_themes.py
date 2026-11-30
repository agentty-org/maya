#!/usr/bin/env python3
"""Generate maya's built-in color schemes from iTerm2-Color-Schemes.

    scripts/gen_themes.py [--all] [-o include/maya/style/schemes.hpp]

Source of truth is mbadolato/iTerm2-Color-Schemes, whose `Xresources/`
variant is the one worth parsing: a scheme there is nineteen values in
`key: #rrggbb` form — foreground, background, cursorColor and color0..15 —
which is exactly a terminal palette and nothing else. The .itermcolors
plists carry the same data as float-triples inside XML, and the shells/
variants are scripts; neither earns its parser.

A scheme gives a PALETTE. maya's Theme wants SEMANTICS. The mapping below
is the whole design decision of this file, so it is stated once, here, and
applied uniformly — a per-scheme hand-tune is how 609 themes become 609
opinions that disagree about what `warning` means.
"""

import argparse
import re
import sys
import urllib.request
from pathlib import Path

RAW = "https://raw.githubusercontent.com/mbadolato/iTerm2-Color-Schemes/master/Xresources/"
API = ("https://api.github.com/repos/mbadolato/iTerm2-Color-Schemes/"
       "contents/Xresources?per_page=1000")

# The schemes worth compiling in by default: the ones people name when they
# name a terminal theme. --all takes the full 609 for anyone who wants them.
CURATED = [
    # The ones people name when they name a terminal theme, in the exact
    # spelling upstream uses — a near-miss here is a silent 404, so the list
    # is checked against the repo rather than written from memory.
    "Dracula", "Nord", "Zenburn", "Argonaut", "Chalk", "Cobalt2",
    "Homebrew", "Ocean", "Oceanic Next", "Seti", "Snazzy",
    "Spacedust", "Spacegray", "Spacegray Eighties",
    "Tomorrow", "Tomorrow Night", "Tomorrow Night Eighties", "Wez",

    "iTerm2 Solarized Dark", "iTerm2 Solarized Light",
    "Solarized Dark Higher Contrast", "Solarized Darcula",

    "Gruvbox Dark", "Gruvbox Dark Hard", "Gruvbox Light",
    "Gruvbox Material Dark", "Gruvbox Material Light",

    "TokyoNight", "TokyoNight Day", "TokyoNight Moon", "TokyoNight Storm",

    "Catppuccin Mocha", "Catppuccin Latte", "Catppuccin Frappe",
    "Catppuccin Macchiato",

    # nightfox family — one of the most-used modern sets, and it spans
    # polarity properly (dayfox/dawnfox are real light schemes, not a dark
    # one inverted).
    "Nightfox", "Duskfox", "Nordfox", "Terafox", "Carbonfox",
    "Dayfox", "Dawnfox",

    "Atom One Dark", "Atom One Light",
    "One Half Dark", "One Half Light",
    "Rose Pine", "Rose Pine Dawn", "Rose Pine Moon",
    "Kanagawa Wave", "Kanagawa Dragon", "Kanagawa Lotus",
    "Everforest Dark Hard", "Everforest Light Med",
    "Ayu", "Ayu Light", "Ayu Mirage",
    "GitHub", "GitHub Dark", "GitHub Dark Dimmed",
    "Material", "Material Dark", "Material Darker", "Material Ocean",
    "Monokai Classic", "Monokai Pro", "Monokai Pro Light",
    "Monokai Remastered", "Monokai Soda",
    "Xcode Dark", "Xcode Light",
    "Flexoki Dark", "Flexoki Light",
    "Zenwritten Dark", "Zenwritten Light",
    "Pencil Dark", "Pencil Light",

    # Modern single-scheme favourites.
    "Vesper", "Poimandres", "Aura", "Andromeda", "Horizon",
    "Night Owl", "Moonfly", "Firewatch", "Hopscotch", "Neutron",
    "Jellybeans", "Misterioso", "Obsidian", "Twilight", "Wombat",
    "Molokai", "Belafonte Night",

    # Light schemes are scarce upstream and the ones that exist are worth
    # carrying, because the whole point of issue #37 is that a light
    # terminal is a first-class case rather than an afterthought.
    "Novel", "Man Page", "Piatto Light", "Breeze",
]

KEY = re.compile(r"^\*(?:\.|\w*\.)?(\w+):\s*#([0-9A-Fa-f]{6})", re.M)


def fetch(url: str) -> str:
    with urllib.request.urlopen(url, timeout=30) as r:
        return r.read().decode("utf-8", "replace")


def parse(text: str) -> dict:
    """Xresources -> {foreground, background, cursorColor, color0..15}."""
    out = {}
    for m in KEY.finditer(text):
        out[m.group(1)] = int(m.group(2), 16)
    return out


def ident(name: str, taken: set[str] | None = None) -> str:
    """A scheme name as a C++ identifier: 'Tokyo Night' -> tokyo_night.

    Upstream names are display strings, and two of them can differ only in
    case: the repo ships both "Dracula" and "dracula". Lowercasing collapses
    those onto one identifier, which is a REDEFINITION — the whole header
    fails to compile, not just the offending pair. With --all that is one
    collision in 615, i.e. exactly the kind of thing that works on the
    curated set and breaks the moment someone asks for everything.

    So uniqueness is enforced rather than assumed: a taken identifier gets a
    numeric suffix. The scheme's DISPLAY name is unaffected — that comes
    from the index table, not from here — so a user still sees "dracula"
    and "Dracula" spelled the way upstream spells them.
    """
    s = re.sub(r"[^0-9A-Za-z]+", "_", name).strip("_").lower()
    if not s or s[0].isdigit():
        s = "s_" + s
    if taken is None:
        return s
    base, n = s, 2
    while s in taken:
        s = f"{base}_{n}"
        n += 1
    taken.add(s)
    return s


def _lin(v: float) -> float:
    return v / 12.92 if v <= 0.04045 else ((v + 0.055) / 1.055) ** 2.4


def _gam(v: float) -> float:
    v = min(max(v, 0.0), 1.0)
    return 12.92 * v if v <= 0.0031308 else 1.055 * v ** (1 / 2.4) - 0.055


def to_oklab(c: int):
    r, g, b = (_lin(((c >> s) & 0xFF) / 255.0) for s in (16, 8, 0))
    l = (0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b) ** (1 / 3)
    m = (0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b) ** (1 / 3)
    s = (0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b) ** (1 / 3)
    return (0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s,
            1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s,
            0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s)


def from_oklab(L: float, a: float, b: float) -> int:
    l_ = L + 0.3963377774 * a + 0.2158037573 * b
    m_ = L - 0.1055613458 * a - 0.0638541728 * b
    s_ = L - 0.0894841775 * a - 1.2914855480 * b
    l, m, s = l_ ** 3, m_ ** 3, s_ ** 3
    rgb = (+4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s,
           -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s,
           -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s)
    out = 0
    for v in rgb:
        out = (out << 8) | int(round(_gam(v) * 255))
    return out


def mix(a: int, b: int, t: float) -> int:
    """Blend two 0xRRGGBB colors in OKLab, t=0 -> a, t=1 -> b.

    OKLab (the space CSS Color 4 standardised, and what maya's runtime uses
    in style/oklab.hpp) keeps a tint on hue and moves it evenly. The old
    per-channel sRGB blend greyed a background-to-blue wash and pushed it
    toward purple halfway.
    """
    x, y = to_oklab(a), to_oklab(b)
    return from_oklab(*(p + (q - p) * t for p, q in zip(x, y)))


def luma(c: int) -> float:
    r, g, b = (c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF
    return (0.2126 * r + 0.7152 * g + 0.0722 * b) / 255.0


def rel_luminance(c: int) -> float:
    """WCAG relative luminance — gamma-correct, unlike the simple average."""
    def ch(v: int) -> float:
        s = v / 255.0
        return s / 12.92 if s <= 0.03928 else ((s + 0.055) / 1.055) ** 2.4
    r, g, b = (c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF
    return 0.2126 * ch(r) + 0.7152 * ch(g) + 0.0722 * ch(b)


def contrast(a: int, b: int) -> float:
    """WCAG contrast ratio, 1.0 (identical) to 21.0 (black on white)."""
    l1, l2 = rel_luminance(a), rel_luminance(b)
    if l1 < l2:
        l1, l2 = l2, l1
    return (l1 + 0.05) / (l2 + 0.05)


def readable(c: int, bg: int, fg: int, ratio: float = 3.0) -> int:
    """Nudge `c` toward `fg` until it clears `ratio` against `bg`.

    Upstream palettes set color8 ("bright black") for a DARK background and
    a lot of them make it nearly invisible on their own: measured across the
    57 schemes we ship, 35 had a muted tone below 3:1 — the tier agentty uses
    for timestamps, hints, and every piece of chrome that is supposed to
    recede but still be legible. Several were under 2:1, which is decorative
    rather than readable.

    Blending toward the FOREGROUND rather than picking a fixed grey keeps the
    scheme's own hue: Catppuccin's muted stays lilac, Gruvbox's stays warm.
    It also works on a light scheme unchanged, because "away from the
    background" is the invariant that survives polarity.

    3.0 is the floor deliberately, not 4.5. This text is SUPPOSED to be
    quiet — pushing every scheme to body-text contrast would erase the
    distinction between muted and text, which is the whole point of the slot.
    3:1 is the WCAG threshold for large/incidental text and is where a dim
    tone stops being guesswork.
    """
    if contrast(c, bg) >= ratio:
        return c
    best = c
    for i in range(1, 21):
        cand = mix(c, fg, i / 20.0)
        best = cand
        if contrast(cand, bg) >= ratio:
            return cand
    return best


def theme_of(p: dict) -> dict:
    """Palette -> maya's 24 semantic slots.

    The mapping, and why:

      A terminal palette already assigns meaning to six of its sixteen
      slots — red is error, green is success, yellow is warning — because
      that is what every program emitting ANSI has meant by them for forty
      years. Those go straight across.

      What a palette does NOT carry is the chrome: selection, border,
      overlay, the diff tints. Those are DERIVED by blending toward the
      background, so they sit on it rather than fighting it, and so the
      derivation holds for a light scheme and a dark one alike.
    """
    fg, bg = p["foreground"], p["background"]
    c = [p[f"color{i}"] for i in range(16)]
    dark = luma(bg) < 0.5
    # Toward the foreground on a dark scheme, toward it on a light one too:
    # "away from the background" is the invariant that survives polarity.
    def lift(base, t):
        return mix(base, fg, t)

    return {
        "primary":      c[4],   # blue
        "secondary":    c[2],   # green
        "accent":       c[5],   # magenta
        "success":      c[2],
        "error":        c[1],   # red
        "warning":      c[3],   # yellow
        "info":         c[6],   # cyan
        "text":         fg,
        "inverse_text": bg,
        "muted":        readable(c[8], bg, fg),   # bright black, floored
        "background":   bg,
        "cursor":       p.get("cursorColor", fg),
        "link":         c[6],
        **chrome_of(fg, bg, c[4], c[2], c[1], dark),
    }


SLOTS = ["primary", "secondary", "accent", "success", "error", "warning",
         "info", "text", "inverse_text", "muted", "surface", "background",
         "border", "diff_added", "diff_removed", "diff_changed", "highlight",
         "selection", "cursor", "link", "placeholder", "shadow", "overlay"]


def emit(cpp_ident: str, t: dict) -> str:
    """One `inline constexpr Theme <ident> { ... };`.

    Takes the RESOLVED identifier rather than the display name, because
    uniqueness is decided by the caller (see ident()'s `taken` set) and
    re-deriving it here would throw away the disambiguating suffix.
    """
    w = max(len(s) for s in SLOTS)
    body = "\n".join(
        f"    .{s:<{w}} = Color::hex(0x{t[s]:06X}),"
        for s in SLOTS)
    return f"inline constexpr Theme {cpp_ident} {{\n{body}\n}};\n"


def chrome_of(fg: int, bg: int, primary: int, success: int, error: int,
              dark: bool) -> dict:
    """The derived chrome slots, from the few palette colours they need.

    Split out of theme_of so --rederive can recompute them from an existing
    header, where every input is already a stated slot.
    """
    def lift(base, t):
        return mix(base, fg, t)

    # A surface derived from the canvas must stay on the canvas's side of
    # light/dark, or text meant for the canvas reads on it inverted. A mid-
    # tone canvas (Hot Dog Stand's red) can cross when washed toward a light
    # hue; back the wash off until it doesn't.
    def wash(hue, t):
        side = luma(bg) > 0.5
        c = mix(bg, hue, t)
        while t > 0.01 and (luma(c) > 0.5) != side:
            t *= 0.7
            c = mix(bg, hue, t)
        return c if (luma(c) > 0.5) == side else bg
    return {
        "surface":      lift(bg, 0.06),
        "border":       lift(bg, 0.22),
        "diff_added":   wash(success, 0.22),
        "diff_removed": wash(error, 0.22),
        "diff_changed": wash(primary, 0.18),
        "highlight":    mix(bg, primary, 0.30),
        "selection":    mix(bg, primary, 0.24),
        "placeholder":  lift(bg, 0.34),
        "shadow":       mix(bg, 0x000000, 0.45) if dark else mix(bg, 0x000000, 0.18),
        "overlay":      lift(bg, 0.10),
    }


def rederive(path: str) -> int:
    """Recompute every derived slot of an existing header in place.

    Offline: no upstream fetch, so the scheme set and the authored palette
    stay exactly as they are; only the derivation (now OKLab) changes.
    """
    src = Path(path).read_text()
    block = re.compile(r"inline constexpr Theme (\w+) \{\n(.*?)\n\};", re.S)
    slot = re.compile(r"\.(\w+)\s*=\s*Color::hex\(0x([0-9A-Fa-f]{6})\)")
    n = 0

    def redo(m):
        nonlocal n
        t = {k: int(v, 16) for k, v in slot.findall(m.group(2))}
        if set(t) != set(SLOTS):
            return m.group(0)
        t.update(chrome_of(t["text"], t["background"], t["primary"], t["success"],
                           t["error"], luma(t["background"]) < 0.5))
        n += 1
        return emit(m.group(1), t).rstrip("\n")

    out = block.sub(redo, src)
    Path(path).write_text(out)
    print(f"rederived {n} schemes in {path}", file=sys.stderr)
    return 0


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--all", action="store_true",
                    help="every scheme in the upstream repo, not the curated set")
    ap.add_argument("--rederive", action="store_true",
                    help="recompute the derived slots of the existing header, offline")
    ap.add_argument("-o", "--out", default="include/maya/style/schemes.hpp")
    args = ap.parse_args()

    if args.rederive:
        return rederive(args.out)

    if args.all:
        import json
        names = [e["name"] for e in json.loads(fetch(API))]
    else:
        names = CURATED

    out, made, failed = [], [], []
    taken: set[str] = set()
    for n in sorted(names):
        try:
            p = parse(fetch(RAW + urllib.parse.quote(n)))
            if "foreground" not in p or "color15" not in p:
                print(f"  skip {n}: incomplete", file=sys.stderr)
                failed.append((n, "incomplete palette"))
                continue
            ident_n = ident(n, taken)
            out.append(emit(ident_n, theme_of(p)))
            made.append((n, ident_n))
            print(f"  {n}", file=sys.stderr)
        except Exception as e:                       # noqa: BLE001
            print(f"  skip {n}: {e}", file=sys.stderr)
            failed.append((n, str(e)))

    # A CURATED name that did not resolve is a BUG, not a warning.
    #
    # These were warnings, and the warning scrolled past: five themes
    # (Oceanic-Next, Panda, SpaceGray, PaperColor Light, Nightfly) had
    # spellings upstream does not use, 404'd, and were silently absent from
    # the shipped header for however long. Nobody noticed because the only
    # evidence was a line in a regeneration log nobody re-reads.
    #
    # `--all` is exempt: it takes whatever the repo has, so an entry
    # disappearing upstream is news rather than an error.
    if not args.all and failed:
        print("\nERROR: curated schemes did not resolve:", file=sys.stderr)
        for n, why in failed:
            print(f"  {n}: {why}", file=sys.stderr)
        print("\nCheck the exact spelling against\n  " + API, file=sys.stderr)
        return 1

    idx = "\n".join(
        f'    {{"{n}", &{i}}},' for n, i in made)

    hdr = f"""#pragma once
// maya::theme — built-in color schemes.
//
// GENERATED by scripts/gen_themes.py from mbadolato/iTerm2-Color-Schemes.
// Do not edit by hand; re-run the script instead.
//
// {len(made)} schemes. Each is a terminal PALETTE mapped onto maya's
// semantic slots by the one rule stated in the generator: the six slots a
// palette already gives meaning to (red is error, green is success, yellow
// is warning) go straight across, and the chrome — border, selection,
// overlay, the diff tints — is derived by blending toward the background,
// so it sits on the scheme rather than fighting it and the derivation holds
// whatever the scheme's polarity.
//
// These are OPT-IN. maya's default is theme::native, which states no colors
// of its own and lets the terminal's palette through; see theme.hpp.

#include "theme.hpp"

#include <cstddef>
#include <string_view>

namespace maya::theme {{

{"".join(out)}
// Every generated scheme, by its upstream name.
struct NamedTheme {{ const char* name; const Theme* theme; }};

inline constexpr NamedTheme schemes[] = {{
{idx}
}};

// ── Invariants, checked at compile time ────────────────────────────────
//
// Emitted by the GENERATOR rather than hand-written into this file, because
// this file is overwritten on every regeneration — a previous round's
// asserts were added here by hand and silently vanished the next time
// gen_themes.py ran. An invariant that a build step can delete is not an
// invariant.

// 1. SORTED BY NAME. find_scheme() binary-searches this table; an unsorted
//    entry would make the search miss a scheme that is present, which
//    surfaces as "unknown scheme — using native" for a theme the user can
//    see in the picker.
static_assert([] {{
    for (std::size_t i = 1; i < std::size(schemes); ++i) {{
        if (!(std::string_view{{schemes[i - 1].name}}
              < std::string_view{{schemes[i].name}})) return false;
    }}
    return true;
}}(), "schemes[] must be sorted by name: find_scheme() binary-searches it.");

// 2. TOTAL. A Theme is an aggregate, so adding a slot leaves every
//    initializer below still legal — each silently value-initializing the
//    new field to Unset. Well-formed code, unreadable output, invisible to
//    every test that does not look for it.
static_assert([] {{
    for (const auto& s : schemes)
        if (!s.theme->complete()) return false;
    return true;
}}(), "a scheme leaves a theme slot unstated — every entry must give a "
     "colour for every slot in MAYA_THEME_SLOTS (regenerate with "
     "scripts/gen_themes.py).");

// 3. native is the fallback for a low colour tier and an unknown name
//    alike, so it especially cannot have a hole.
static_assert(native.complete(),
              "theme::native must state every slot.");

}}  // namespace maya::theme
"""
    Path(args.out).write_text(hdr)
    print(f"wrote {args.out}: {len(made)} schemes", file=sys.stderr)
    return 0


if __name__ == "__main__":
    import urllib.parse
    raise SystemExit(main())
