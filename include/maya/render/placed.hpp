#pragma once
// maya/render/placed.hpp — cells drawn at a chosen place on a terminal that
// isn't all yours.
//
// The renderer (Screen) owns the whole viewport or an inline region it
// grows from the cursor. An app on a SHARED terminal (maya::shared_host: a
// multiplexer, a pager over a live stream) draws a few rows of its own --
// a bar, a menu -- at rows it picks, between another program's output. This
// is maya's encoder for that: given a grid of cells and a screen row, the
// bytes that draw it there, every row whole, or only the rows that changed.
//
// The cells are the app's own type, read through a projection, so nothing
// is copied: `pen(cell)` gives the cell's colours and attributes, `glyph`
// and `width` its character. Width 2 is a wide glyph whose right half (the
// next cell, width 0) is printed with it; a right half whose left half is
// gone comes out as a space, so a row never comes out short.
//
// Assumes origin mode off and a plain state; leaves the pen reset (SGR 0).
// No jaal: this is the view layer.

#include <charconv>
#include <concepts>
#include <cstdint>
#include <span>
#include <string>

namespace maya::placed {

/// A colour that is the terminal's own default (SGR 39 / 49), not an RGB.
inline constexpr std::uint32_t kDefault = 0x1000000;
/// `kIndexed | n`: entry n of the terminal's 256-colour palette (SGR 38;5;n),
/// for terminals that can't show 24-bit colour (macOS Terminal before 26).
inline constexpr std::uint32_t kIndexed = 0x2000000;

/// What a cell looks like: 0xRRGGBB colours (or kDefault, or kIndexed | n), attributes.
struct Pen {
    std::uint32_t fg = kDefault, bg = kDefault;
    bool bold = false, dim = false, italic = false, underline = false;
    constexpr bool operator==(const Pen&) const = default;
};

namespace detail {
inline void put_uint(std::string& out, unsigned v) {
    char b[12];
    const auto r = std::to_chars(b, b + sizeof b, v);
    out.append(b, r.ptr);
}
inline void put_utf8(std::string& out, char32_t cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}
inline void put_rgb(std::string& out, std::uint32_t c) {
    put_uint(out, c >> 16);
    out += ';';
    put_uint(out, (c >> 8) & 255);
    out += ';';
    put_uint(out, c & 255);
}
}  // namespace detail

/// `SGR` for a pen, from a reset: `CSI 0 ; ... m`.
inline void sgr(std::string& out, const Pen& p) {
    out += "\x1b[0";
    if (p.bold) out += ";1";
    if (p.dim) out += ";2";
    if (p.italic) out += ";3";
    if (p.underline) out += ";4";
    if (p.fg == kDefault) out += ";39";
    else if (p.fg & kIndexed) { out += ";38;5;"; detail::put_uint(out, p.fg & 255); }
    else { out += ";38;2;"; detail::put_rgb(out, p.fg); }
    if (p.bg == kDefault) out += ";49m";
    else if (p.bg & kIndexed) { out += ";48;5;"; detail::put_uint(out, p.bg & 255); out += 'm'; }
    else { out += ";48;2;"; detail::put_rgb(out, p.bg); out += 'm'; }
}

/// How maya reads an app's cell: its pen, its character, its width.
template <class Proj, class Cell>
concept CellView = requires(const Proj& p, const Cell& c) {
    { p.pen(c) } -> std::convertible_to<Pen>;
    { p.glyph(c) } -> std::convertible_to<char32_t>;
    { p.width(c) } -> std::convertible_to<int>;
};

/// Row `y` of `cells` (`w` wide) at screen row `screen_row` (0-based).
template <class Cell, class Proj>
    requires CellView<Proj, Cell>
void emit_row(std::string& out, std::span<const Cell> cells, int w, int y, int screen_row, const Proj& v) {
    out += "\x1b[";
    detail::put_uint(out, static_cast<unsigned>(screen_row + 1));
    out += ";1H";
    const auto at = [&](int x) -> const Cell& { return cells[static_cast<std::size_t>(y * w + x)]; };
    bool have = false;
    Pen cur;
    for (int x = 0; x < w; ++x) {
        const Cell& c = at(x);
        const int cw = v.width(c);
        if (cw == 0 && x > 0 && v.width(at(x - 1)) == 2) continue;   // printed with its left half
        const Pen p = v.pen(c);
        if (!have || !(p == cur)) {
            sgr(out, p);
            cur = p;
            have = true;
        }
        if (cw == 0) out += ' ';   // a right half whose left half is gone
        else detail::put_utf8(out, v.glyph(c));
    }
}

/// Every row of the grid (`w` x `h`), its top at screen row `row0`.
template <class Cell, class Proj>
    requires CellView<Proj, Cell>
void emit(std::string& out, std::span<const Cell> cells, int w, int h, int row0, const Proj& v) {
    if (w <= 0 || h <= 0) return;
    out.reserve(out.size() + static_cast<std::size_t>(w * h) * 6);
    for (int y = 0; y < h; ++y) emit_row(out, cells, w, y, row0 + y, v);
    out += "\x1b[0m";
}

/// Only the rows that differ from `prev` (the same grid, drawn at the same
/// place last time): what a moved selection costs, not the whole grid. A
/// grid of another shape is drawn whole. Cells compare with ==.
template <class Cell, class Proj>
    requires CellView<Proj, Cell>
void emit_changed(std::string& out, std::span<const Cell> cells, std::span<const Cell> prev, int w, int h, int row0,
                  const Proj& v) {
    if (w <= 0 || h <= 0) return;
    if (prev.size() != cells.size()) return emit(out, cells, w, h, row0, v);
    bool any = false;
    for (int y = 0; y < h; ++y) {
        const auto row = static_cast<std::size_t>(y * w);
        bool same = true;
        for (int x = 0; x < w && same; ++x) same = cells[row + static_cast<std::size_t>(x)] == prev[row + static_cast<std::size_t>(x)];
        if (same) continue;
        emit_row(out, cells, w, y, row0 + y, v);
        any = true;
    }
    if (any) out += "\x1b[0m";
}

}  // namespace maya::placed
