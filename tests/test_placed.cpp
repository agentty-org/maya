// test_placed — maya::placed: cells drawn at a chosen row of a shared
// terminal. The rules: rows land where asked, a wide glyph's right half is
// printed with it (or as a space if its left half is gone, so a row never
// comes out short), default colours are SGR 39/49, and emit_changed draws
// only the rows that differ.

#include <maya/render/placed.hpp>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#define CHECK(cond) do {                                                  \
    if (!(cond)) {                                                        \
        std::fprintf(stderr, "\n  HARD FAIL at %s:%d: %s\n",            \
                     __FILE__, __LINE__, #cond);                         \
        std::abort();                                                    \
    }                                                                    \
} while (0)

namespace {

struct C {
    char32_t cp = U' ';
    int w = 1;
    maya::placed::Pen pen{};
    bool operator==(const C&) const = default;
};
struct V {
    static maya::placed::Pen pen(const C& c) { return c.pen; }
    static char32_t glyph(const C& c) { return c.cp; }
    static int width(const C& c) { return c.w; }
};

std::vector<C> row(std::u32string s) {
    std::vector<C> v;
    for (char32_t c : s) v.push_back({c, 1, {}});
    return v;
}

void test_place_and_colours() {
    std::vector<C> g = row(U"ab");
    g[1].pen = {0x102030, maya::placed::kDefault, true, false, false, false};
    std::string out;
    maya::placed::emit(out, std::span<const C>(g), 2, 1, 4, V{});
    CHECK(out.starts_with("\x1b[5;1H"));                                  // row 4 (0-based) is CUP 5
    CHECK(out.find("\x1b[0;39;49ma") != std::string::npos);               // defaults: 39 / 49
    CHECK(out.find("\x1b[0;1;38;2;16;32;48;49mb") != std::string::npos);  // bold, RGB fg
    CHECK(out.ends_with("\x1b[0m"));
    // a 256-colour terminal: palette entries, 38;5 / 48;5
    g[1].pen = {maya::placed::kIndexed | 183, maya::placed::kIndexed | 235, false, false, false, false};
    out.clear();
    maya::placed::emit(out, std::span<const C>(g), 2, 1, 0, V{});
    CHECK(out.find("\x1b[0;38;5;183;48;5;235mb") != std::string::npos);
}

void test_wide_glyphs() {
    // a wide glyph and its right half; then an orphaned right half
    std::vector<C> g = {{U'界', 2, {}}, {U' ', 0, {}}, {U' ', 0, {}}, {U'x', 1, {}}};
    std::string out;
    maya::placed::emit(out, std::span<const C>(g), 4, 1, 0, V{});
    // 界 once, then the orphan as a space: 2 + 1 + 1 = 4 columns, never short
    CHECK(out.find("界 x") != std::string::npos);
}

void test_only_changed_rows() {
    std::vector<C> a = row(U"aaabbbccc"), b = a;
    b[4].cp = U'B';  // row 1 of a 3x3 grid
    std::string out;
    maya::placed::emit_changed(out, std::span<const C>(b), std::span<const C>(a), 3, 3, 10, V{});
    CHECK(out.find("\x1b[12;1H") != std::string::npos);   // row 1 at screen row 11
    CHECK(out.find("\x1b[11;1H") == std::string::npos);   // the others untouched
    CHECK(out.find("\x1b[13;1H") == std::string::npos);
    std::string none;
    maya::placed::emit_changed(none, std::span<const C>(a), std::span<const C>(a), 3, 3, 10, V{});
    CHECK(none.empty());                                   // nothing changed: nothing sent
}

}  // namespace

int main() {
    test_place_and_colours();
    test_wide_glyphs();
    test_only_changed_rows();
    std::puts("  ok    placed: rows where asked, wide glyphs whole, defaults as 39/49, only what changed");
    return 0;
}
