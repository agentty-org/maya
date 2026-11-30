#pragma once
// maya/widget/agentty/thinking.hpp — the styles of the "thinking" row.
//
// While the model works and nothing has arrived yet, one row above the
// composer says so (ActivityIndicator). This is the menu of what that row
// looks like. The user picks one in Appearance → Thinking animation; the
// classic hex tape is the default and is drawn by ActivityIndicator itself,
// every other style is one draw function here.
//
// Every style is ONE row, never wider than it is given (it sheds its art,
// then its detail, before its word), and a pure function of the shared
// animation clock: every instance moves in lockstep and a frozen test
// clock pins the frame. Each declares the cadence of its next visible
// change so the loop sleeps between frames instead of spinning.
//
// Colours come from the theme: the model's accent (the row's own hue),
// Muted and Text, plus the theme's palette for the few that want more.
// Gradients mix measured RGB; where the theme can't be measured (native,
// no reported background) a gradient falls back to its nearer end, so a
// style still reads on a 16-colour terminal.
//
// Add a style: write a draw function, add a row to kThinkings. The picker
// lists it, the setting stores its name.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "../../element/element.hpp"
#include "../../element/text.hpp"
#include "../../style/color.hpp"
#include "../../style/style.hpp"
#include "../../style/theme.hpp"

namespace maya::look {

// What a style is drawn from.
struct ThinkingFrame {
    std::int64_t     now_ms   = 0;   // the shared animation clock
    int              width    = 0;   // columns the row may use
    Color            accent   = Color::slot(ThemeSlot::Info);   // the model's hue
    std::string_view word;           // the current word ("pondering")
    std::int64_t     word_ms  = 0;   // ms since this word came up
    std::int64_t     word_span = 0;  // ms each word stays
    std::string_view detail;         // "3.4s", or empty
};

namespace thinking_detail {

[[nodiscard]] inline std::uint64_t hash(std::uint64_t x) noexcept {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}
[[nodiscard]] inline double unit(std::uint64_t x) noexcept {   // [0, 1)
    return static_cast<double>(hash(x) >> 11) * (1.0 / 9007199254740992.0);
}

// a → b by t in measured RGB; the nearer end when either can't be measured.
[[nodiscard]] inline Color mix(Color a, Color b, double t) noexcept {
    t = std::clamp(t, 0.0, 1.0);
    const Theme& th = theme::live();
    const LitColor la = theme::measure(th.resolve(a));
    const LitColor lb = theme::measure(th.resolve(b));
    if (!la.has_channels() || !lb.has_channels()) return t < 0.5 ? a : b;
    auto m = [t](int x, int y) {
        return static_cast<std::uint8_t>(std::lround(x + (y - x) * t));
    };
    return Color::rgb(m(la.r(), lb.r()), m(la.g(), lb.g()), m(la.b(), lb.b()));
}

inline const Color kMuted = Color::slot(ThemeSlot::Muted);
inline const Color kText  = Color::slot(ThemeSlot::Text);
inline const Color kBg    = Color::slot(ThemeSlot::Background);

[[nodiscard]] inline std::string utf8(char32_t c) {
    std::string s;
    if (c < 0x80) s += static_cast<char>(c);
    else if (c < 0x800) {
        s += static_cast<char>(0xC0 | (c >> 6));
        s += static_cast<char>(0x80 | (c & 0x3F));
    } else {
        s += static_cast<char>(0xE0 | (c >> 12));
        s += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        s += static_cast<char>(0x80 | (c & 0x3F));
    }
    return s;
}

// A row of one-column glyphs, each with its own style, that refuses to
// grow past its width.
struct Row {
    int cap = 0;
    int w   = 0;
    std::string content;
    std::vector<StyledRun> runs;

    explicit Row(int c) : cap(std::max(0, c)) {}
    [[nodiscard]] int room() const noexcept { return cap - w; }
    bool put(std::string_view g, Style st, int gw = 1) {
        if (gw > room()) return false;
        runs.push_back(StyledRun{content.size(), g.size(), st});
        content.append(g);
        w += gw;
        return true;
    }
    void gap(int n) { for (int i = 0; i < n; ++i) put(" ", Style{}); }
    [[nodiscard]] Element build() && {
        if (content.empty()) { content = " "; runs = {StyledRun{0, 1, Style{}}}; }
        return Element{TextElement{.content = std::move(content), .style = Style{},
                                   .wrap = TextWrap::NoWrap, .runs = std::move(runs)}};
    }
};

// Columns of art a style may spend, after the indent, the word and a gap.
// 0 when the row is too narrow for any: the word wins.
[[nodiscard]] inline int art_cols(const ThinkingFrame& f, int lo, int hi) {
    const int left = f.width - 2 - static_cast<int>(f.word.size()) - 2;
    if (left < lo) return 0;
    return std::min(hi, left);
}

// "word · 3.4s", what most styles end on.
inline void tail(Row& r, const ThinkingFrame& f, Style word_st, int lead = 2) {
    const int ww = static_cast<int>(f.word.size());
    if (ww == 0 || r.room() < lead + ww) return;
    r.gap(lead);
    r.put(f.word, word_st, ww);
    if (f.detail.empty()) return;
    const int dw = string_width(f.detail);
    if (r.room() < 3 + dw) return;
    const Style d = Style{}.with_fg(kMuted).with_italic();
    r.put(" \xc2\xb7 ", d, 3);
    r.put(f.detail, d, dw);
}

[[nodiscard]] inline Style word_style(const ThinkingFrame&) {
    return Style{}.with_fg(kText);
}

constexpr std::string_view kBlocks[8] = {"▁", "▂", "▃", "▄", "▅", "▆", "▇", "█"};

// ── the styles ─────────────────────────────────────────────────────────

// A bright band sweeps through the word, like light along a label.
inline Element shimmer(const ThinkingFrame& f) {
    Row r{f.width};
    r.gap(2);
    const int ww = static_cast<int>(f.word.size());
    const double band = std::fmod(static_cast<double>(f.now_ms) / 70.0, ww + 10.0) - 5.0;
    for (int i = 0; i < ww; ++i) {
        const double k = std::max(0.0, 1.0 - std::abs(i - band) / 3.0);
        const Color c = k > 0 ? mix(mix(kMuted, f.accent, 0.55), kText, k) : mix(kMuted, f.accent, 0.55);
        r.put(f.word.substr(static_cast<std::size_t>(i), 1), Style{}.with_fg(c).with_bold(k > 0.6));
    }
    r.put("\xe2\x80\xa6", Style{}.with_fg(kMuted));   // …
    if (!f.detail.empty()) {
        const int dw = string_width(f.detail);
        if (r.room() >= 3 + dw) {
            const Style d = Style{}.with_fg(kMuted).with_italic();
            r.put(" \xc2\xb7 ", d, 3);
            r.put(f.detail, d, dw);
        }
    }
    return std::move(r).build();
}

// The classic braille spinner and the word.
inline Element spinner(const ThinkingFrame& f) {
    static constexpr std::string_view kF[] = {"⠋", "⠙", "⠹", "⠸", "⠼", "⠴", "⠦", "⠧", "⠇", "⠏"};
    Row r{f.width};
    r.gap(2);
    r.put(kF[(f.now_ms / 80) % 10], Style{}.with_fg(f.accent).with_bold());
    tail(r, f, word_style(f), 1);
    return std::move(r).build();
}

// Quiet: the word and an ellipsis that fills and empties.
inline Element dots(const ThinkingFrame& f) {
    Row r{f.width};
    r.gap(2);
    r.put(f.word, Style{}.with_fg(kText), static_cast<int>(f.word.size()));
    const int n = static_cast<int>((f.now_ms / 380) % 4);
    for (int i = 0; i < 3; ++i)
        r.put(i < n ? "." : " ", Style{}.with_fg(f.accent).with_bold());
    if (!f.detail.empty()) {
        const int dw = string_width(f.detail);
        if (r.room() >= 3 + dw) {
            const Style d = Style{}.with_fg(kMuted).with_italic();
            r.put(" \xc2\xb7 ", d, 3);
            r.put(f.detail, d, dw);
        }
    }
    return std::move(r).build();
}

// The word in the theme's own palette, the colours drifting through it.
inline Element aurora(const ThinkingFrame& f) {
    static const Color kPal[] = {
        Color::slot(ThemeSlot::Primary), Color::slot(ThemeSlot::Info),
        Color::slot(ThemeSlot::Success), Color::slot(ThemeSlot::Warning),
        Color::slot(ThemeSlot::Accent),  Color::slot(ThemeSlot::Secondary),
    };
    constexpr int kN = 6;
    Row r{f.width};
    r.gap(2);
    const int ww = static_cast<int>(f.word.size());
    const double t = static_cast<double>(f.now_ms) / 900.0;
    auto at = [&](double p) {
        p = std::fmod(p, static_cast<double>(kN));
        if (p < 0) p += kN;
        const int a = static_cast<int>(p);
        return mix(kPal[a], kPal[(a + 1) % kN], p - a);
    };
    const int art = art_cols(f, 6, 14);
    for (int i = 0; i < art; ++i)
        r.put("━", Style{}.with_fg(mix(kBg, at(t + i * 0.25), 0.35 + 0.65 * i / std::max(1, art - 1))));
    if (art > 0) r.gap(1);
    for (int i = 0; i < ww; ++i)
        r.put(f.word.substr(static_cast<std::size_t>(i), 1),
              Style{}.with_fg(at(t + (art + i) * 0.25)).with_bold());
    for (int i = 0; i < art && r.room() > 0; ++i) {
        if (i == 0) r.gap(1);
        r.put("━", Style{}.with_fg(mix(kBg, at(t + (art + ww + i) * 0.25), 1.0 - 0.65 * i / std::max(1, art - 1))));
    }
    return std::move(r).build();
}

// A sine of block heights rolling to the left.
inline Element wave(const ThinkingFrame& f) {
    Row r{f.width};
    r.gap(2);
    const int art = art_cols(f, 8, 28);
    const double t = static_cast<double>(f.now_ms) * 0.0055;
    for (int c = 0; c < art; ++c) {
        const double v = (std::sin(c * 0.42 - t) + std::sin(c * 0.17 - t * 0.6) * 0.5 + 1.5) / 3.0;
        const int lvl = std::clamp(static_cast<int>(v * 8.0), 0, 7);
        r.put(kBlocks[lvl], Style{}.with_fg(mix(kMuted, f.accent, lvl / 7.0)));
    }
    tail(r, f, word_style(f));
    return std::move(r).build();
}

// A sine traced in braille dots, two to a column, four high.
inline Element trace(const ThinkingFrame& f) {
    Row r{f.width};
    r.gap(2);
    const int art = art_cols(f, 8, 28);
    const double t = static_cast<double>(f.now_ms) * 0.007;
    static constexpr std::uint8_t kL[4] = {0x01, 0x02, 0x04, 0x40};
    static constexpr std::uint8_t kR[4] = {0x08, 0x10, 0x20, 0x80};
    auto row_of = [t](int x) {
        const double v = (std::sin(x * 0.33 - t) + 1.0) / 2.0;
        return std::clamp(static_cast<int>(std::lround((1.0 - v) * 3.0)), 0, 3);
    };
    for (int c = 0; c < art; ++c) {
        const std::uint8_t bits = static_cast<std::uint8_t>(kL[row_of(2 * c)] | kR[row_of(2 * c + 1)]);
        const double fade = 0.25 + 0.75 * c / std::max(1, art - 1);
        r.put(utf8(0x2800 + bits), Style{}.with_fg(mix(kMuted, f.accent, fade)));
    }
    tail(r, f, word_style(f));
    return std::move(r).build();
}

// An equalizer: bars bouncing to their own beat.
inline Element bars(const ThinkingFrame& f) {
    Row r{f.width};
    r.gap(2);
    const int n = (art_cols(f, 9, 23) + 1) / 2;   // bars, each "▅ "
    const double t = static_cast<double>(f.now_ms) / 1000.0;
    for (int i = 0; i < n; ++i) {
        const double s1 = 2.1 + unit(static_cast<std::uint64_t>(i) * 7 + 1) * 3.0;
        const double s2 = 3.7 + unit(static_cast<std::uint64_t>(i) * 7 + 2) * 4.0;
        const double p  = unit(static_cast<std::uint64_t>(i) * 7 + 3) * 6.283;
        const double v = (std::sin(t * s1 + p) * 0.6 + std::sin(t * s2 + p * 1.7) * 0.4 + 1.0) / 2.0;
        const int lvl = std::clamp(static_cast<int>(v * 8.0), 0, 7);
        r.put(kBlocks[lvl], Style{}.with_fg(mix(kMuted, f.accent, 0.3 + 0.7 * lvl / 7.0)));
        if (i + 1 < n) r.gap(1);
    }
    tail(r, f, word_style(f));
    return std::move(r).build();
}

// Embers: low flickering flames in the theme's warm colours.
inline Element ember(const ThinkingFrame& f) {
    Row r{f.width};
    r.gap(2);
    const int art = art_cols(f, 8, 24);
    const std::int64_t tick = f.now_ms / 90;
    const Color warm = Color::slot(ThemeSlot::Warning), hot = Color::slot(ThemeSlot::Error);
    for (int c = 0; c < art; ++c) {
        // Each flame eases toward a new random height every tick.
        const auto key = [c](std::int64_t k) { return static_cast<std::uint64_t>(k) * 131 + static_cast<std::uint64_t>(c); };
        const double a = unit(key(tick)), b = unit(key(tick + 1));
        const double k = static_cast<double>(f.now_ms % 90) / 90.0;
        const double centre = 1.0 - std::abs(c - (art - 1) / 2.0) / std::max(1.0, art / 2.0);
        const double v = (a + (b - a) * k) * (0.35 + 0.65 * centre);
        const int lvl = std::clamp(static_cast<int>(v * 8.0), 0, 7);
        r.put(kBlocks[lvl], Style{}.with_fg(mix(hot, warm, lvl / 7.0)));
    }
    tail(r, f, word_style(f));
    return std::move(r).build();
}

// A scanner light sweeping back and forth with a fading trail.
inline Element scanner(const ThinkingFrame& f) {
    Row r{f.width};
    r.gap(2);
    const int art = art_cols(f, 10, 22);
    if (art > 0) {
        const int period = 2 * (art - 1);
        const int t = static_cast<int>((f.now_ms / 45) % std::max(1, period));
        const int pos = t < art ? t : period - t;
        const int dir = t < art ? 1 : -1;
        for (int c = 0; c < art; ++c) {
            const int behind = (pos - c) * dir;   // > 0: the trail
            double k = 0;
            if (c == pos) k = 1;
            else if (behind > 0 && behind < 6) k = 0.75 - behind * 0.13;
            const Color col = k > 0 ? mix(mix(kBg, kMuted, 0.6), f.accent, k) : mix(kBg, kMuted, 0.6);
            r.put(c == pos ? "■" : "━", Style{}.with_fg(col).with_bold(c == pos));
        }
    }
    tail(r, f, word_style(f));
    return std::move(r).build();
}

// An indeterminate progress bar: a lit segment gliding along its track.
inline Element flow(const ThinkingFrame& f) {
    Row r{f.width};
    r.gap(2);
    const int art = art_cols(f, 12, 26);
    if (art > 0) {
        const double seg = std::max(3.0, art / 3.0);
        const double span = art + seg;
        double p = std::fmod(static_cast<double>(f.now_ms) / 1500.0, 1.0);
        p = p < 0.5 ? 2 * p * p : 1 - std::pow(-2 * p + 2, 2) / 2;   // ease in-out
        const double head = p * span;
        for (int c = 0; c < art; ++c) {
            const double d = head - c;   // 0..seg inside
            const double k = (d >= 0 && d <= seg) ? std::sin(d / seg * 3.14159) : 0.0;
            r.put(k > 0.05 ? "━" : "─", Style{}.with_fg(k > 0.05 ? mix(kMuted, f.accent, k) : mix(kBg, kMuted, 0.5)));
        }
    }
    tail(r, f, word_style(f));
    return std::move(r).build();
}

// A heart monitor: the beat drawn left to right, older ink fading.
inline Element pulse(const ThinkingFrame& f) {
    static constexpr std::string_view kBeat[] = {
        "─", "─", "─", "─", "─", "⎻", "⎺", "⎽", "─", "⎼", "─", "─", "─", "─", "─", "─"};
    Row r{f.width};
    r.gap(2);
    const int art = art_cols(f, 12, 32);
    if (art > 0) {
        const int head = static_cast<int>((f.now_ms / 55) % art);
        for (int c = 0; c < art; ++c) {
            const int age = (head - c + art) % art;   // 0 = just drawn
            const double k = 1.0 - static_cast<double>(age) / art;
            const auto g = c == head ? std::string_view{"●"} : kBeat[c % 16];
            r.put(g, Style{}.with_fg(age == 0 ? kText : mix(kBg, f.accent, k * k)).with_bold(c == head));
        }
    }
    tail(r, f, word_style(f));
    return std::move(r).build();
}

// A comet crossing the row, a tail of fading dust behind it.
inline Element comet(const ThinkingFrame& f) {
    static constexpr std::string_view kTail[] = {"•", "∙", "∙", "·", "·", "·"};
    Row r{f.width};
    r.gap(2);
    const int art = art_cols(f, 12, 30);
    if (art > 0) {
        const int head = static_cast<int>((f.now_ms / 38) % (art + 10)) - 2;
        for (int c = 0; c < art; ++c) {
            const int behind = head - c;
            if (behind == 0) r.put("✦", Style{}.with_fg(kText).with_bold());
            else if (behind > 0 && behind <= 6)
                r.put(kTail[behind - 1], Style{}.with_fg(mix(kBg, f.accent, 1.0 - behind / 7.0)));
            else r.put(" ", Style{});
        }
    }
    tail(r, f, word_style(f));
    return std::move(r).build();
}

// A ball bouncing between two walls, easing at each.
inline Element pong(const ThinkingFrame& f) {
    Row r{f.width};
    r.gap(2);
    const int art = art_cols(f, 8, 16);
    if (art > 0) {
        const int inner = art - 2;
        double p = std::fmod(static_cast<double>(f.now_ms) / 1800.0, 1.0);
        p = p < 0.5 ? p * 2 : 2 - p * 2;               // there and back
        p = 0.5 - std::cos(p * 3.14159) / 2;           // ease at the walls
        const int pos = static_cast<int>(std::lround(p * (inner - 1)));
        const Style wall = Style{}.with_fg(kMuted);
        r.put("▕", wall);
        for (int c = 0; c < inner; ++c) {
            if (c == pos) r.put("●", Style{}.with_fg(f.accent).with_bold());
            else r.put("·", Style{}.with_fg(mix(kBg, kMuted, 0.45)));
        }
        r.put("▏", wall);
    }
    tail(r, f, word_style(f));
    return std::move(r).build();
}

// Rings spreading out from the middle, like a drop in still water.
inline Element ripple(const ThinkingFrame& f) {
    static constexpr std::string_view kRing[] = {"○", "∘", "·"};
    Row r{f.width};
    r.gap(2);
    int art = art_cols(f, 9, 25);
    if (art % 2 == 0) --art;
    if (art > 0) {
        const int mid = art / 2;
        const int t = static_cast<int>(f.now_ms / 120);
        for (int c = 0; c < art; ++c) {
            const int d = std::abs(c - mid);
            const int k = ((t - d) % 6 + 6) % 6;     // 0: the ring is here now
            if (k < 3) {
                const double fade = 1.0 - static_cast<double>(d) / (mid + 1);
                r.put(kRing[k], Style{}.with_fg(mix(kBg, f.accent, fade * (1.0 - k * 0.25))));
            } else r.put(" ", Style{});
        }
    }
    tail(r, f, word_style(f));
    return std::move(r).build();
}

// A strip of night sky, its stars slowly twinkling.
inline Element stars(const ThinkingFrame& f) {
    static constexpr std::string_view kStar[] = {"·", "✦", "⋆", "·", "✧", "·", "˚"};
    Row r{f.width};
    r.gap(2);
    const int art = art_cols(f, 10, 28);
    const double t = static_cast<double>(f.now_ms) / 1000.0;
    for (int c = 0; c < art; ++c) {
        const auto h = static_cast<std::uint64_t>(c) * 977 + 5;
        if (unit(h) > 0.42) { r.put(" ", Style{}); continue; }
        const double tw = (std::sin(t * (1.3 + unit(h + 1) * 2.0) + unit(h + 2) * 6.283) + 1.0) / 2.0;
        const auto g = kStar[hash(h + 3) % 7];
        const Color col = tw > 0.85 ? mix(f.accent, kText, (tw - 0.85) / 0.15) : mix(kBg, f.accent, tw);
        r.put(g, Style{}.with_fg(col).with_bold(tw > 0.9));
    }
    tail(r, f, word_style(f));
    return std::move(r).build();
}

// Digital rain: glyphs flickering in the theme's green, brightest at the
// head of each falling drop.
inline Element matrix(const ThinkingFrame& f) {
    static constexpr std::string_view kG[] = {
        "ｱ", "ｲ", "ｳ", "ｴ", "ｵ", "ｶ", "ｷ", "ｸ", "ｹ", "ｺ", "ｻ", "ｼ", "ｽ", "ｾ",
        "ｿ", "ﾀ", "ﾁ", "ﾂ", "ﾃ", "ﾄ", "ﾅ", "ﾆ", "ﾇ", "ﾈ", "ﾉ", "0", "1", "7", "9", "Z"};
    constexpr std::size_t kN = sizeof(kG) / sizeof(kG[0]);
    Row r{f.width};
    r.gap(2);
    const int art = art_cols(f, 10, 28);
    const Color green = Color::slot(ThemeSlot::Success);
    for (int c = 0; c < art; ++c) {
        const auto h = static_cast<std::uint64_t>(c) * 104729;
        const std::int64_t period = 900 + static_cast<std::int64_t>(unit(h) * 1400);
        const double phase = static_cast<double>((f.now_ms + static_cast<std::int64_t>(unit(h + 1) * 5000)) % period) / period;
        const auto glyph = kG[hash(h + static_cast<std::uint64_t>(f.now_ms / (70 + static_cast<std::int64_t>(unit(h + 2) * 90)))) % kN];
        const Color col = phase < 0.08 ? kText : mix(kBg, green, std::pow(1.0 - phase, 1.6));
        r.put(glyph, Style{}.with_fg(col).with_bold(phase < 0.08));
    }
    tail(r, f, Style{}.with_fg(green).with_bold());
    return std::move(r).build();
}

// The word cracked out of noise, letter by letter, then scrambled away.
inline Element decrypt(const ThinkingFrame& f) {
    static constexpr std::string_view kNoise = "!<>-_\\/[]{}=+*^?#%&@$~";
    Row r{f.width};
    r.gap(2);
    const int ww = static_cast<int>(f.word.size());
    const std::int64_t out_at = f.word_span - 650;   // when it starts to scramble away
    for (int i = 0; i < ww; ++i) {
        const std::int64_t in  = 180 + i * 75;
        const std::int64_t out = out_at + (ww - 1 - i) * 45;
        const bool clear = f.word_ms >= in && f.word_ms < out;
        if (clear) {
            const bool fresh = f.word_ms < in + 140;
            r.put(f.word.substr(static_cast<std::size_t>(i), 1),
                  Style{}.with_fg(fresh ? kText : f.accent).with_bold());
        } else {
            const auto h = hash(static_cast<std::uint64_t>(f.now_ms / 55) * 31 + static_cast<std::uint64_t>(i));
            r.put(kNoise.substr(h % kNoise.size(), 1), Style{}.with_fg(mix(kBg, kMuted, 0.8)));
        }
    }
    if (!f.detail.empty()) {
        const int dw = string_width(f.detail);
        if (r.room() >= 3 + dw) {
            const Style d = Style{}.with_fg(kMuted).with_italic();
            r.put(" \xc2\xb7 ", d, 3);
            r.put(f.detail, d, dw);
        }
    }
    return std::move(r).build();
}

// Typed out, a beat, deleted, the next one typed.
inline Element typewriter(const ThinkingFrame& f) {
    Row r{f.width};
    r.gap(2);
    const int ww = static_cast<int>(f.word.size());
    constexpr std::int64_t kType = 85, kDel = 35;
    const std::int64_t del_at = f.word_span - ww * kDel - 150;
    int shown;
    if (f.word_ms < del_at) shown = static_cast<int>(std::min<std::int64_t>(ww, f.word_ms / kType));
    else shown = std::max(0, ww - static_cast<int>((f.word_ms - del_at) / kDel));
    r.put(f.word.substr(0, static_cast<std::size_t>(shown)), Style{}.with_fg(kText), shown);
    const bool typing = f.word_ms < static_cast<std::int64_t>(ww) * kType || f.word_ms >= del_at;
    const bool on = typing || (f.now_ms / 450) % 2 == 0;
    r.put(on ? "▌" : " ", Style{}.with_fg(f.accent));
    // Hold the row's width while the word grows and shrinks.
    for (int i = shown; i < ww; ++i) r.put(" ", Style{});
    if (!f.detail.empty()) {
        const int dw = string_width(f.detail);
        if (r.room() >= 3 + dw) {
            const Style d = Style{}.with_fg(kMuted).with_italic();
            r.put(" \xc2\xb7 ", d, 3);
            r.put(f.detail, d, dw);
        }
    }
    return std::move(r).build();
}

// Nothing moves: a muted word, for anyone who'd rather not watch.
inline Element quiet(const ThinkingFrame& f) {
    Row r{f.width};
    r.gap(2);
    const Style st = Style{}.with_fg(kMuted).with_italic();
    r.put("thinking\xe2\x80\xa6", st, 9);
    if (!f.detail.empty()) {
        const int dw = string_width(f.detail);
        if (r.room() >= 3 + dw) { r.put(" \xc2\xb7 ", st, 3); r.put(f.detail, st, dw); }
    }
    return std::move(r).build();
}

} // namespace thinking_detail

struct Thinking {
    std::string_view name;    // the setting's value
    std::string_view blurb;   // one line for the picker
    int step_ms;              // cadence of its next visible change; 0 = still
    Element (*draw)(const ThinkingFrame&);   // nullptr = the hex tape (ActivityIndicator)
    bool pick_random = false; // not a style: picks one of the others per episode
};

inline constexpr Thinking kThinkings[] = {
    {"random",     "a different animation each time the model thinks", 0, nullptr, true},
    {"tape",       "a live hex dump, the word cracked out of memory", 0, nullptr},
    {"shimmer",    "light sweeping along the word",              70, thinking_detail::shimmer},
    {"spinner",    "the braille spinner and the word",           80, thinking_detail::spinner},
    {"dots",       "the word and a filling ellipsis",           380, thinking_detail::dots},
    {"aurora",     "the theme's colours drifting through the word", 60, thinking_detail::aurora},
    {"wave",       "a sine of blocks rolling by",                50, thinking_detail::wave},
    {"trace",      "a sine drawn in braille dots",               50, thinking_detail::trace},
    {"bars",       "an equalizer bouncing to its own beat",      60, thinking_detail::bars},
    {"ember",      "low flames flickering in warm colours",      45, thinking_detail::ember},
    {"scanner",    "a light sweeping back and forth",            45, thinking_detail::scanner},
    {"flow",       "an indeterminate progress bar",              40, thinking_detail::flow},
    {"pulse",      "a heart monitor drawing its beat",           55, thinking_detail::pulse},
    {"comet",      "a comet crossing with a tail of dust",       38, thinking_detail::comet},
    {"pong",       "a ball bouncing between two walls",          40, thinking_detail::pong},
    {"ripple",     "rings spreading from the middle",           120, thinking_detail::ripple},
    {"stars",      "a strip of night sky, twinkling",            80, thinking_detail::stars},
    {"matrix",     "digital rain in the theme's green",          50, thinking_detail::matrix},
    {"decrypt",    "the word cracked out of noise",              55, thinking_detail::decrypt},
    {"typewriter", "typed, held, deleted, the next one typed",   35, thinking_detail::typewriter},
    {"quiet",      "nothing moves: a muted word",                 0, thinking_detail::quiet},
};
inline constexpr std::size_t kThinkingCount = sizeof(kThinkings) / sizeof(kThinkings[0]);

// Index by name; empty or unknown is the first row, random (the default).
[[nodiscard]] constexpr std::size_t thinking_index(std::string_view name) noexcept {
    for (std::size_t i = 0; i < kThinkingCount; ++i)
        if (kThinkings[i].name == name) return i;
    return 0;
}

namespace detail {
inline std::atomic<std::uint8_t>& thinking_slot() noexcept {
    static std::atomic<std::uint8_t> s{0};
    return s;
}
}

// The style in force; the host publishes the user's choice.
[[nodiscard]] inline const Thinking& thinking() noexcept {
    const auto i = detail::thinking_slot().load(std::memory_order_relaxed);
    return kThinkings[i < kThinkingCount ? i : 0];
}
inline void set_thinking(std::string_view name) noexcept {
    detail::thinking_slot().store(static_cast<std::uint8_t>(thinking_index(name)),
                                  std::memory_order_relaxed);
}

// The style to draw for one thinking episode. `seed` names the episode (the
// host passes when the model started working), so random picks once per
// episode and holds it for every frame of that episode, then picks again
// the next time. Random draws from every animated style: never itself, and
// never `quiet`, which is the opt-out from motion rather than a look.
[[nodiscard]] inline const Thinking& thinking_for(std::uint64_t seed) noexcept {
    const Thinking& t = thinking();
    if (!t.pick_random) return t;
    std::size_t pool[kThinkingCount];
    std::size_t n = 0;
    for (std::size_t i = 0; i < kThinkingCount; ++i)
        if (!kThinkings[i].pick_random && kThinkings[i].name != "quiet") pool[n++] = i;
    return kThinkings[pool[thinking_detail::hash(seed) % n]];
}

} // namespace maya::look
