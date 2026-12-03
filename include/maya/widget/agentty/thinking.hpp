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

// a → b by t in OKLab; the nearer end when either can't be measured.
[[nodiscard]] inline Color mix(Color a, Color b, double t) noexcept {
    t = std::clamp(t, 0.0, 1.0);
    const Theme& th = theme::live();
    const LitColor la = theme::measure(th.resolve(a));
    const LitColor lb = theme::measure(th.resolve(b));
    if (la.kind() != ColorKind::Rgb || lb.kind() != ColorKind::Rgb) return t < 0.5 ? a : b;
    const LitColor m = oklab::mix(la, lb, t);
    return Color::rgb(m.r(), m.g(), m.b());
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

// " · 3.4s" when it fits.
inline void detail_tail(Row& r, const ThinkingFrame& f) {
    if (f.detail.empty()) return;
    const int dw = string_width(f.detail);
    if (r.room() < 3 + dw) return;
    const Style d = Style{}.with_fg(kMuted).with_italic();
    r.put(" \xc2\xb7 ", d, 3);
    r.put(f.detail, d, dw);
}

// "word · 3.4s", what most styles end on.
inline void tail(Row& r, const ThinkingFrame& f, Style word_st, int lead = 2) {
    const int ww = static_cast<int>(f.word.size());
    if (ww == 0 || r.room() < lead + ww) return;
    r.gap(lead);
    r.put(f.word, word_st, ww);
    detail_tail(r, f);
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

// ── shared by the styles below ─────────────────────────────────────────

// The theme's cool hues as one loop; p wraps. For styles that want more
// colour than the accent.
[[nodiscard]] inline Color hue_at(double p) {
    static const Color kH[] = {
        Color::slot(ThemeSlot::Primary), Color::slot(ThemeSlot::Info),
        Color::slot(ThemeSlot::Accent),  Color::slot(ThemeSlot::Secondary),
    };
    constexpr int kN = 4;
    p = std::fmod(p, static_cast<double>(kN));
    if (p < 0) p += kN;
    const int a = static_cast<int>(p);
    return mix(kH[a % kN], kH[(a + 1) % kN], p - a);
}

// 0 at either end of an art strip, 1 once `ramp` columns in: art fades in
// and out of the background instead of starting on a hard edge.
[[nodiscard]] inline double edge_fade(int c, int art, double ramp = 4.0) {
    return std::clamp(std::min(c + 1.0, static_cast<double>(art - c)) / ramp, 0.0, 1.0);
}

[[nodiscard]] inline double frac(double x) noexcept { return x - std::floor(x); }

// A plasma field in the theme's hues, two pixels to a cell: each ▀ is lit
// above by its foreground and below by its background. The word takes the
// colour the field would have where it sits.
inline Element plasma(const ThinkingFrame& f) {
    Row r{f.width};
    r.gap(2);
    const int art = art_cols(f, 10, 30);
    const double t = static_cast<double>(f.now_ms) / 1000.0;
    const double cx = 7.0 + 5.0 * std::sin(t * 0.7), cy = 0.5 + 1.5 * std::cos(t * 0.9);
    auto field = [&](double x, double y) {   // [-3, 3]
        return std::sin(x * 0.31 + t * 1.6)
             + std::sin(x * 0.17 + y * 0.8 + t * 1.1)
             + std::sin(std::hypot(x - cx, (y - cy) * 2.0) * 0.45 - t * 2.2);
    };
    auto ink = [&](double v, double env) {
        const double u = (v + 3.0) / 6.0;
        return mix(kBg, hue_at(u * 3.0 + t * 0.25), env * (0.3 + 0.7 * u));
    };
    for (int c = 0; c < art; ++c) {
        const double env = edge_fade(c, art);
        r.put("▀", Style{}.with_fg(ink(field(c, 0.0), env)).with_bg(ink(field(c, 1.0), env)));
    }
    const int ww = static_cast<int>(f.word.size());
    if (ww > 0 && r.room() >= 2 + ww) {
        r.gap(2);
        for (int i = 0; i < ww; ++i) {
            const double u = (field(art + 2 + i, 0.5) + 3.0) / 6.0;
            r.put(f.word.substr(static_cast<std::size_t>(i), 1),
                  Style{}.with_fg(mix(kText, hue_at(u * 3.0 + t * 0.25), 0.55)).with_bold());
        }
        detail_tail(r, f);
    }
    return std::move(r).build();
}

// A double helix twisting in braille, two strands and their base pairs.
// Each cell takes the hue of the strand in front, so the twist reads as
// depth: the accent strand passes over, the pale one under.
inline Element helix(const ThinkingFrame& f) {
    static constexpr std::uint8_t kL[4] = {0x01, 0x02, 0x04, 0x40};
    static constexpr std::uint8_t kR[4] = {0x08, 0x10, 0x20, 0x80};
    Row r{f.width};
    r.gap(2);
    const int art = art_cols(f, 10, 30);
    const double t = static_cast<double>(f.now_ms) / 1000.0;
    const Color pale = mix(f.accent, kText, 0.6);
    for (int c = 0; c < art; ++c) {
        std::uint8_t bits = 0;
        double z = 0;   // the accent strand's depth here: + is towards us
        for (int k = 0; k < 2; ++k) {
            const int x = 2 * c + k;
            const double ph = x * 0.3 - t * 3.2;
            const double s = std::sin(ph);
            const int ya = std::clamp(static_cast<int>(std::lround(1.5 - 1.5 * s)), 0, 3);
            const int yb = 3 - ya;
            const auto* col = k ? kR : kL;
            bits = static_cast<std::uint8_t>(bits | col[ya] | col[yb]);
            if (x % 5 == 0)   // a base pair bridging the strands
                for (int y = std::min(ya, yb) + 1; y < std::max(ya, yb); ++y)
                    bits = static_cast<std::uint8_t>(bits | col[y]);
            z += std::cos(ph) / 2.0;
        }
        const Color hue = z >= 0 ? f.accent : pale;
        r.put(utf8(0x2800 + bits),
              Style{}.with_fg(mix(kBg, hue, edge_fade(c, art, 3.0) * (0.5 + 0.5 * std::abs(z))))
                     .with_bold(std::abs(z) > 0.8));
    }
    tail(r, f, word_style(f));
    return std::move(r).build();
}

// A strand of neurons: signals run along the links at their own pace, in
// either direction, and a node flares as one arrives.
inline Element neural(const ThinkingFrame& f) {
    Row r{f.width};
    r.gap(2);
    const int art = art_cols(f, 12, 32);
    if (art > 0) {
        std::vector<int> nodes;
        for (int x = 0; x < art - 3;
             x += 4 + static_cast<int>(hash(nodes.size() * 17 + 3) % 4))
            nodes.push_back(x);
        nodes.push_back(art - 1);
        std::vector<double> glow(static_cast<std::size_t>(art), 0.0);
        std::vector<double> lit(nodes.size(), 0.0);
        const double now = static_cast<double>(f.now_ms);
        for (std::size_t j = 0; j + 1 < nodes.size(); ++j) {
            const int a = nodes[j], b = nodes[j + 1], len = b - a;
            const auto h = static_cast<std::uint64_t>(j) * 7919 + 11;
            const double ms_per_cell = 45.0 + unit(h) * 45.0;
            const double cycle = len + 5.0 + unit(h + 1) * 16.0;   // cells, rest included
            const double clock = (now + unit(h + 2) * 9000.0) / ms_per_cell;
            const double s = std::fmod(clock, cycle);
            const bool rev = hash(h + 3 + static_cast<std::uint64_t>(clock / cycle)) & 1;
            if (s < len) {
                const int head = rev ? b - static_cast<int>(s) : a + static_cast<int>(s);
                for (int k = 0; k < 4; ++k) {
                    const int cell = head + (rev ? k : -k);
                    if (cell > a && cell < b) {
                        auto& g = glow[static_cast<std::size_t>(cell)];
                        g = std::max(g, 1.0 - k * 0.27);
                    }
                }
            } else if (s < len + 5.0) {
                auto& l = lit[rev ? j : j + 1];
                l = std::max(l, 1.0 - (s - len) / 5.0);
            }
        }
        const Color wire = mix(kBg, kMuted, 0.45);
        std::size_t n = 0;
        for (int c = 0; c < art; ++c) {
            if (n < nodes.size() && nodes[n] == c) {
                const double k = lit[n++];
                if (k > 0.6)      r.put("◉", Style{}.with_fg(mix(f.accent, kText, k)).with_bold());
                else if (k > 0.0) r.put("●", Style{}.with_fg(mix(kMuted, f.accent, 0.5 + k)));
                else              r.put("•", Style{}.with_fg(mix(kBg, kMuted, 0.8)));
                continue;
            }
            const double g = glow[static_cast<std::size_t>(c)];
            if (g <= 0) { r.put("─", Style{}.with_fg(wire)); continue; }
            const Color col = g > 0.9 ? mix(f.accent, kText, 0.6) : mix(wire, f.accent, g);
            r.put(g > 0.6 ? "━" : "─", Style{}.with_fg(col).with_bold(g > 0.9));
        }
    }
    tail(r, f, word_style(f));
    return std::move(r).build();
}

// Warp speed: stars burst from a core in the middle and streak outward,
// accelerating and stretching as they pass.
inline Element warp(const ThinkingFrame& f) {
    Row r{f.width};
    r.gap(2);
    int art = art_cols(f, 11, 31);
    if (art % 2 == 0) --art;
    if (art > 0) {
        const int mid = art / 2;
        std::vector<double> lum(static_cast<std::size_t>(art), 0.0);
        const int stars = std::max(4, art / 2);
        const double now = static_cast<double>(f.now_ms);
        for (int i = 0; i < stars; ++i) {
            const auto h = static_cast<std::uint64_t>(i) * 2654435761ull + 7;
            const double period = 650.0 + unit(h) * 900.0;
            const double clock = (now + unit(h + 1) * 7000.0) / period;
            const double p = frac(clock);
            const int side = (hash(h + 2 + static_cast<std::uint64_t>(clock)) & 1) ? 1 : -1;
            const double d = p * p * p * (mid + 3.0);   // accelerating away
            const double len = 0.5 + p * p * 4.5;        // stretching with speed
            for (double q = 0; q <= len; q += 0.5) {
                const int x = mid + side * static_cast<int>(std::lround(d - q));
                if (x == mid || x < 0 || x >= art) continue;
                auto& l = lum[static_cast<std::size_t>(x)];
                l = std::max(l, p * (1.0 - q / (len + 0.5)));
            }
        }
        const double beat = 0.5 + 0.5 * std::sin(now / 160.0);
        for (int c = 0; c < art; ++c) {
            if (c == mid) {
                r.put("✦", Style{}.with_fg(mix(f.accent, kText, beat)).with_bold());
                continue;
            }
            const double l = lum[static_cast<std::size_t>(c)];
            if (l < 0.08) { r.put(" ", Style{}); continue; }
            const auto g = l < 0.25 ? std::string_view{"·"} : l < 0.55 ? std::string_view{"─"}
                                                                       : std::string_view{"━"};
            const Color col = l > 0.7 ? mix(f.accent, kText, (l - 0.7) / 0.3)
                                      : mix(kBg, f.accent, std::min(1.0, l * 1.6));
            r.put(g, Style{}.with_fg(col).with_bold(l > 0.8));
        }
    }
    tail(r, f, word_style(f));
    return std::move(r).build();
}

// The word on a bad signal: mostly clean, then a burst of corruption every
// second or two, letters torn into red and cyan ghosts of their
// neighbours, static flaring beside it.
inline Element glitch(const ThinkingFrame& f) {
    static constexpr std::string_view kJunk[] = {"▓", "▒", "░", "█", "▚", "▞", "▙", "▟"};
    Row r{f.width};
    r.gap(2);
    const Color red = Color::slot(ThemeSlot::Error), cyan = Color::slot(ThemeSlot::Info);
    const std::int64_t tick = f.now_ms / 60;
    const std::int64_t epoch = f.now_ms / 1500;
    const std::int64_t burst_at = epoch * 1500 + static_cast<std::int64_t>(hash(static_cast<std::uint64_t>(epoch)) % 1000);
    const bool burst = f.now_ms >= burst_at && f.now_ms < burst_at + 260;
    const int art = art_cols(f, 6, 12);
    for (int c = 0; c < art; ++c) {
        const auto h = hash(static_cast<std::uint64_t>(tick) * 977 + static_cast<std::uint64_t>(c));
        if (unit(h) < (burst ? 0.75 : 0.12))
            r.put(kJunk[h % 8], Style{}.with_fg(mix(kBg, (h >> 9) & 1 ? red : cyan, burst ? 0.85 : 0.3)));
        else
            r.put(" ", Style{});
    }
    if (art > 0) r.gap(1);
    const int ww = static_cast<int>(f.word.size());
    for (int i = 0; i < ww; ++i) {
        const auto h = hash(static_cast<std::uint64_t>(tick) * 131 + static_cast<std::uint64_t>(i));
        const double u = unit(h);
        auto letter = [&](int k) {
            return f.word.substr(static_cast<std::size_t>(std::clamp(k, 0, ww - 1)), 1);
        };
        if (burst && u < 0.3)
            r.put(letter(i + ((h >> 7) & 1 ? 1 : -1)),
                  Style{}.with_fg((h >> 8) & 1 ? red : cyan).with_bold());
        else if (burst && u < 0.42)
            r.put(kJunk[(h >> 3) % 8], Style{}.with_fg(f.accent));
        else if (!burst && u < 0.012)
            r.put(letter(i), Style{}.with_fg(red).with_bold());
        else
            r.put(letter(i), Style{}.with_fg(kText).with_bold());
    }
    detail_tail(r, f);
    return std::move(r).build();
}

// A lava lamp: soft blobs drift, meet, merge and part, their hues blending
// where they touch and their cores running hot.
inline Element lava(const ThinkingFrame& f) {
    static constexpr std::string_view kShade[] = {" ", "░", "▒", "▓", "█"};
    struct Blob { double x, rad; Color hue; };
    Row r{f.width};
    r.gap(2);
    const int art = art_cols(f, 10, 28);
    const double t = static_cast<double>(f.now_ms) / 1000.0;
    Blob blobs[4];
    for (int i = 0; i < 4; ++i) {
        const auto h = static_cast<std::uint64_t>(i) * 313 + 9;
        blobs[i] = Blob{
            (art - 1) * (0.5 + 0.47 * std::sin(t * (0.35 + unit(h) * 0.55) + unit(h + 1) * 6.283)),
            0.85 + unit(h + 2) * 0.7 + 0.2 * std::sin(t * 1.3 + i),
            hue_at(i * 0.9 + t * 0.1)};
    }
    for (int c = 0; c < art; ++c) {
        double field = 0, w1 = 0, w2 = 0;
        Color h1 = f.accent, h2 = f.accent;
        for (const Blob& b : blobs) {
            const double w = b.rad * b.rad / ((c - b.x) * (c - b.x) + 0.6);
            field += w;
            if (w > w1)      { w2 = w1; h2 = h1; w1 = w; h1 = b.hue; }
            else if (w > w2) { w2 = w; h2 = b.hue; }
        }
        field *= edge_fade(c, art, 2.0);
        const int lvl = field < 0.35 ? 0 : field < 0.6 ? 1 : field < 0.85 ? 2 : field < 1.1 ? 3 : 4;
        if (lvl == 0) { r.put(" ", Style{}); continue; }
        Color col = mix(kBg, mix(h1, h2, w2 / (w1 + w2)), std::min(1.0, 0.4 + field * 0.45));
        if (field > 2.0) col = mix(col, kText, std::min(0.4, (field - 2.0) * 0.2));   // hot core
        r.put(kShade[lvl], Style{}.with_fg(col));
    }
    tail(r, f, word_style(f));
    return std::move(r).build();
}

// ── braille, fireworks and friends ────────────────────────────────────────

// Braille dot bits by row, for the left and right column of a cell.
inline constexpr std::uint8_t kBrL[4] = {0x01, 0x02, 0x04, 0x40};
inline constexpr std::uint8_t kBrR[4] = {0x08, 0x10, 0x20, 0x80};

[[nodiscard]] inline std::size_t at(int i) noexcept { return static_cast<std::size_t>(i); }

// The theme's full spectrum, red to violet, for styles that want a rainbow.
[[nodiscard]] inline Color spectrum_at(double u) {
    static const Color kS[] = {
        Color::slot(ThemeSlot::Error),   Color::slot(ThemeSlot::Warning),
        Color::slot(ThemeSlot::Success), Color::slot(ThemeSlot::Info),
        Color::slot(ThemeSlot::Primary), Color::slot(ThemeSlot::Secondary),
    };
    constexpr int kN = 6;
    u = std::clamp(u, 0.0, 1.0) * (kN - 1);
    const int a = std::min(kN - 2, static_cast<int>(u));
    return mix(kS[a], kS[a + 1], u - a);
}

// Shells climb as one braille dot, burst into sparks that fly apart, sag
// and fade, each in its own colour.
inline Element fireworks(const ThinkingFrame& f) {
    struct Cell { double lum = 0; Color hue; std::uint8_t bits = 0; };
    Row r{f.width};
    r.gap(2);
    const int art = art_cols(f, 12, 32);
    if (art > 0) {
        std::vector<Cell> cells(at(art));
        const double now = static_cast<double>(f.now_ms);
        auto light = [&](int x, int y, double lum, Color c) {
            if (x < 0 || x >= art || lum <= 0) return;
            Cell& cell = cells[at(x)];
            cell.bits = static_cast<std::uint8_t>(cell.bits | kBrL[std::clamp(y, 0, 3)]);
            if (lum > cell.lum) { cell.lum = lum; cell.hue = c; }
        };
        for (int s = 0; s < 3; ++s) {
            const auto h = static_cast<std::uint64_t>(s) * 9176 + 5;
            const double clock = (now + unit(h + 1) * 5000.0) / (1700.0 + unit(h) * 900.0);
            const auto shot = static_cast<std::uint64_t>(clock);
            const double p = frac(clock);
            const int cx = 3 + static_cast<int>(unit(h + shot * 31) * std::max(1, art - 6));
            const Color hue = hue_at(unit(h + shot * 31 + 1) * 4.0);
            if (p < 0.22) {   // the shell climbing
                light(cx, 3 - static_cast<int>(p / 0.22 * 4.0), 0.9, mix(f.accent, kText, 0.5));
                continue;
            }
            const double q = (p - 0.22) / 0.78;
            const double reach = 4.0 + unit(h + shot * 31 + 2) * 5.0;
            const int y = static_cast<int>(q * q * 4.0);   // sparks sag as they fall
            for (int k = 1; k <= 3; ++k) {
                const double d = reach * k / 3.0 * (1.0 - (1.0 - q) * (1.0 - q));
                const int dx = static_cast<int>(std::lround(d));
                light(cx - dx, y, 1.0 - q, hue);
                light(cx + dx, y, 1.0 - q, hue);
            }
            if (q < 0.12) light(cx, 0, 1.0, kText);   // the flash
        }
        for (const Cell& c : cells) {
            if (c.bits == 0 || c.lum < 0.05) { r.put(" ", Style{}); continue; }
            const Color col = c.lum > 0.9 ? mix(c.hue, kText, 0.5)
                                          : mix(kBg, c.hue, 0.25 + 0.75 * c.lum);
            r.put(utf8(0x2800 + c.bits), Style{}.with_fg(col).with_bold(c.lum > 0.7));
        }
    }
    tail(r, f, word_style(f));
    return std::move(r).build();
}

// A little solar system seen edge-on: planets circle a pulsing sun on
// their rings, inner ones faster, slipping behind it and coming round.
inline Element orbit(const ThinkingFrame& f) {
    Row r{f.width};
    r.gap(2);
    int art = art_cols(f, 11, 29);
    if (art % 2 == 0) --art;
    if (art > 0) {
        const int mid = art / 2;
        const double t = static_cast<double>(f.now_ms) / 1000.0;
        std::vector<std::string_view> g(at(art), " ");
        std::vector<Style> st(at(art), Style{});
        std::vector<double> depth(at(art), -9.0);
        const int rings = std::clamp(mid / 3, 1, 3);
        const Color ring = mix(kBg, kMuted, 0.35);
        for (int k = 1; k <= rings; ++k) {
            const int rad = mid * k / rings;
            g[at(mid - rad)] = "("; st[at(mid - rad)] = Style{}.with_fg(ring);
            g[at(mid + rad)] = ")"; st[at(mid + rad)] = Style{}.with_fg(ring);
        }
        g[at(mid)] = "✹";   // not ☀, which some terminals draw as a wide emoji
        st[at(mid)] = Style{}.with_fg(mix(Color::slot(ThemeSlot::Warning), kText,
                                          0.25 + 0.25 * std::sin(t * 3.0))).with_bold();
        depth[at(mid)] = 0.0;
        for (int k = 1; k <= rings; ++k) {
            const double rad = mid * k / static_cast<double>(rings);
            const double th = t * (2.6 / k) + k * 2.1;   // inner planets run faster
            const int x = mid + static_cast<int>(std::lround(rad * std::cos(th)));
            const double z = std::sin(th);                // + is in front of the sun
            if (x < 0 || x >= art || z <= depth[at(x)]) continue;
            depth[at(x)] = z;
            g[at(x)] = z > 0 ? "●" : "•";
            st[at(x)] = Style{}.with_fg(mix(kBg, hue_at(k * 1.3), 0.45 + 0.55 * (z + 1.0) / 2.0))
                               .with_bold(z > 0.5);
        }
        for (int c = 0; c < art; ++c) r.put(g[at(c)], st[at(c)]);
    }
    tail(r, f, word_style(f));
    return std::move(r).build();
}

// Rain in braille: drops streak down the four dot rows and splash on the
// bottom one.
inline Element rain(const ThinkingFrame& f) {
    Row r{f.width};
    r.gap(2);
    const int art = art_cols(f, 10, 30);
    if (art > 0) {
        const int px = 2 * art;
        std::vector<std::uint8_t> bits(at(art), 0);
        std::vector<double> lum(at(art), 0.0);
        auto dot = [&](int x, int y, double l) {
            if (x < 0 || x >= px || y < 0 || y > 3) return;
            const auto c = at(x / 2);
            bits[c] = static_cast<std::uint8_t>(bits[c] | (x % 2 ? kBrR : kBrL)[y]);
            lum[c] = std::max(lum[c], l);
        };
        const double now = static_cast<double>(f.now_ms);
        for (int x = 0; x < px; ++x) {
            const auto h = static_cast<std::uint64_t>(x) * 4441 + 3;
            if (unit(h) < 0.7) continue;   // dry columns
            // a cycle of 11: 4 falling, 3 splashing, 4 waiting for the next drop
            const double fall = frac((now + unit(h + 2) * 4000.0) / (700.0 + unit(h + 1) * 900.0)) * 11.0;
            if (fall >= 7.0) continue;
            if (fall < 4.0) {   // falling, with a short streak
                const int y = static_cast<int>(fall);
                dot(x, y, 1.0);
                dot(x, y - 1, 0.45);
            } else {            // splashing out along the ground
                const int s = static_cast<int>(fall - 3.0);
                const double l = 1.0 - (fall - 4.0) / 3.0;
                dot(x - s, 3, l);
                dot(x + s, 3, l);
                if (s == 1) { dot(x - 1, 2, l); dot(x + 1, 2, l); }
            }
        }
        const Color water = Color::slot(ThemeSlot::Info);
        for (int c = 0; c < art; ++c) {
            const auto b = bits[at(c)];
            if (b == 0) { r.put(" ", Style{}); continue; }
            const double l = lum[at(c)];
            r.put(utf8(0x2800 + b), Style{}.with_fg(l > 0.9 ? mix(water, kText, 0.35)
                                                            : mix(kBg, water, 0.35 + 0.65 * l)));
        }
    }
    tail(r, f, word_style(f));
    return std::move(r).build();
}

// A one-dimensional cellular automaton (Wolfram's rules 30, 110, 90...)
// growing down the braille rows, a fresh seed and rule every few seconds.
inline Element automaton(const ThinkingFrame& f) {
    static constexpr int kRules[] = {30, 110, 90, 150, 45, 105, 73, 54};
    Row r{f.width};
    r.gap(2);
    const int art = art_cols(f, 10, 30);
    if (art > 0) {
        const int px = 2 * art;
        const auto gen = static_cast<std::uint64_t>(f.now_ms / 110);
        const std::uint64_t epoch = gen / 48;
        const int steps = static_cast<int>(gen % 48);
        const int rule = kRules[hash(epoch) % 8];
        std::vector<std::vector<std::uint8_t>> rows(1, std::vector<std::uint8_t>(at(px)));
        for (int x = 0; x < px; ++x)
            rows[0][at(x)] = unit(epoch * 131 + static_cast<std::uint64_t>(x)) < 0.5 ? 1 : 0;
        for (int s = 0; s < steps + 3; ++s) {
            const auto& cur = rows.back();
            std::vector<std::uint8_t> nx(at(px));
            for (int x = 0; x < px; ++x) {
                const int n = cur[at((x + px - 1) % px)] * 4 + cur[at(x)] * 2 + cur[at((x + 1) % px)];
                nx[at(x)] = static_cast<std::uint8_t>((rule >> n) & 1);
            }
            rows.push_back(std::move(nx));
            if (rows.size() > 4) rows.erase(rows.begin());
        }
        const double t = static_cast<double>(f.now_ms) / 1000.0;
        for (int c = 0; c < art; ++c) {
            std::uint8_t b = 0;
            for (std::size_t y = 0; y < rows.size(); ++y) {
                if (rows[y][at(2 * c)])     b = static_cast<std::uint8_t>(b | kBrL[y]);
                if (rows[y][at(2 * c + 1)]) b = static_cast<std::uint8_t>(b | kBrR[y]);
            }
            if (b == 0) { r.put(" ", Style{}); continue; }
            const bool fresh = (b & (kBrL[3] | kBrR[3])) != 0;   // alive in the newest row
            r.put(utf8(0x2800 + b),
                  Style{}.with_fg(mix(kBg, hue_at(c * 0.12 + t * 0.3), edge_fade(c, art, 3.0) * (fresh ? 1.0 : 0.6)))
                         .with_bold(fresh));
        }
    }
    tail(r, f, word_style(f));
    return std::move(r).build();
}

// Sonar: a ping leaves the emitter and sweeps the row, and the contacts
// it passes light up, then fade until the next ping finds them.
inline Element sonar(const ThinkingFrame& f) {
    Row r{f.width};
    r.gap(2);
    const int art = art_cols(f, 10, 30);
    if (art > 0) {
        const double span = art + 6.0;
        const double clock = static_cast<double>(f.now_ms) / 1800.0;
        const auto cycle = static_cast<std::uint64_t>(clock);
        const double front = 1.0 + frac(clock) * span;   // the ping's leading edge
        const Color green = Color::slot(ThemeSlot::Success);
        auto contact = [&](int c) {   // how lit a contact here is, 0 if none
            double best = 0;
            for (std::uint64_t back = 0; back < 2 && back <= cycle; ++back) {
                const std::uint64_t k = cycle - back;
                for (std::uint64_t i = 0; i < 3; ++i) {
                    if (3 + static_cast<int>(hash(k * 7 + i) % static_cast<std::uint64_t>(std::max(1, art - 3))) != c) continue;
                    const double age = front + static_cast<double>(back) * span - c;
                    if (age >= 0) best = std::max(best, 1.0 - age / span);
                }
            }
            return best;
        };
        for (int c = 0; c < art; ++c) {
            if (c == 0) {
                r.put("◉", Style{}.with_fg(mix(green, kText, front < 3.0 ? 0.6 : 0.0)).with_bold());
                continue;
            }
            const double cl = contact(c);
            const double d = front - c;
            if (cl > 0.15)
                r.put(cl > 0.55 ? "◆" : "◇", Style{}.with_fg(mix(kBg, mix(green, kText, cl > 0.9 ? 0.5 : 0.0), 0.3 + 0.7 * cl)).with_bold(cl > 0.55));
            else if (d >= 0 && d < 5)
                r.put(")", Style{}.with_fg(mix(kBg, green, 1.0 - d / 5.0)).with_bold(d < 1));
            else if (c % 4 == 0)
                r.put("·", Style{}.with_fg(mix(kBg, kMuted, 0.3)));
            else
                r.put(" ", Style{});
        }
    }
    tail(r, f, word_style(f));
    return std::move(r).build();
}

// Fireflies drifting in the dark, each glowing up and dimming on its own
// slow beat.
inline Element fireflies(const ThinkingFrame& f) {
    static constexpr std::string_view kGlow[] = {"·", "∙", "•", "✦"};
    Row r{f.width};
    r.gap(2);
    const int art = art_cols(f, 10, 30);
    if (art > 0) {
        std::vector<double> lum(at(art), 0.0);
        const double t = static_cast<double>(f.now_ms) / 1000.0;
        const int flies = std::max(3, art / 4);
        for (int i = 0; i < flies; ++i) {
            const auto h = static_cast<std::uint64_t>(i) * 6151 + 17;
            const double x = (art - 1) * (0.5 + 0.3 * std::sin(t * (0.2 + unit(h) * 0.4) + unit(h + 1) * 6.283)
                                              + 0.18 * std::sin(t * (0.5 + unit(h + 2) * 0.7) + i));
            const double beat = std::sin(t * (1.2 + unit(h + 3) * 1.6) + unit(h + 4) * 6.283);
            const double glow = beat > 0 ? beat * beat * beat : 0.0;
            const auto c = at(std::clamp(static_cast<int>(std::lround(x)), 0, art - 1));
            lum[c] = std::max(lum[c], glow);
        }
        const Color warm = mix(Color::slot(ThemeSlot::Warning), Color::slot(ThemeSlot::Success), 0.35);
        for (int c = 0; c < art; ++c) {
            const double l = lum[at(c)];
            if (l < 0.04) { r.put(" ", Style{}); continue; }
            const int g = std::min(3, static_cast<int>(l * 4.0));
            r.put(kGlow[g], Style{}.with_fg(l > 0.85 ? mix(warm, kText, 0.4) : mix(kBg, warm, 0.3 + 0.7 * l))
                                   .with_bold(g >= 2));
        }
    }
    tail(r, f, word_style(f));
    return std::move(r).build();
}

// White light runs into a prism and leaves it as a flowing spectrum.
inline Element prism(const ThinkingFrame& f) {
    Row r{f.width};
    r.gap(2);
    const int art = art_cols(f, 12, 32);
    if (art > 0) {
        const double t = static_cast<double>(f.now_ms) / 1000.0;
        const int beam = art / 3;
        for (int c = 0; c < beam; ++c) {   // a packet of light travelling in
            const double packet = std::exp(-std::pow(frac(t * 0.9) * (beam + 4) - 2 - c, 2.0) / 3.0);
            r.put(packet > 0.5 ? "━" : "─",
                  Style{}.with_fg(mix(mix(kBg, kMuted, edge_fade(c, beam * 2, 3.0)), kText, packet)));
        }
        r.put("◢", Style{}.with_fg(mix(kText, f.accent, 0.3 + 0.3 * std::sin(t * 2.0))).with_bold());
        const int fan = art - beam - 1;
        for (int c = 0; c < fan; ++c) {
            const double u = static_cast<double>(c) / std::max(1, fan - 1);
            const double flow = 0.5 + 0.5 * std::sin(c * 0.9 - t * 7.0);
            const Color col = spectrum_at(u);   // red at the prism, violet at the far end
            r.put(flow > 0.55 ? "━" : "─",
                  Style{}.with_fg(mix(kBg, col, (0.55 + 0.45 * flow) * edge_fade(fan - 1 - c, 2 * fan, 4.0))));
        }
    }
    tail(r, f, word_style(f));
    return std::move(r).build();
}

// A dive into the Mandelbrot set, two pixels to a cell, coloured by how
// fast each point escapes, zooming toward the seahorse valley.
inline Element fractal(const ThinkingFrame& f) {
    Row r{f.width};
    r.gap(2);
    const int art = art_cols(f, 12, 32);
    if (art > 0) {
        const double t = static_cast<double>(f.now_ms) / 1000.0;
        // Zoom 2^-7 → 2^-17 over 16 s. A one-row strip through a wider view
        // runs mostly through the set's solid interior and draws as blank;
        // this range keeps it on the edge, where the detail is, and the
        // iteration cap rises with the zoom so deep points still escape.
        const double p = frac(t / 16.0);
        const double zoom = std::pow(0.5, 7.0 + p * 10.0);
        const double scale = 3.2 * zoom / art;            // one pixel, in the complex plane
        const double cre = -0.743643887037151, cim = 0.131825904205330;
        const int kMax = 250 + static_cast<int>(p * 950.0);
        auto ink = [&](double x, double y) {
            double zr = 0, zi = 0;
            int n = 0;
            for (; n < kMax && zr * zr + zi * zi < 16.0; ++n) {
                const double nz = zr * zr - zi * zi + x;
                zi = 2 * zr * zi + y;
                zr = nz;
            }
            if (n == kMax) return kBg;   // inside the set
            const double smooth = std::max(1.0, n + 1 - std::log2(std::log2(zr * zr + zi * zi) / 2.0));
            return mix(kBg, hue_at(smooth * 0.05 + t * 0.4), std::min(1.0, 0.35 + std::log2(smooth) / 8.0));
        };
        for (int c = 0; c < art; ++c) {
            const double x = cre + (c - art / 2.0) * scale;
            const double env = edge_fade(c, art, 3.0);
            r.put("▀", Style{}.with_fg(mix(kBg, ink(x, cim - scale / 2), env))
                               .with_bg(mix(kBg, ink(x, cim + scale / 2), env)));
        }
    }
    tail(r, f, word_style(f));
    return std::move(r).build();
}

// A rocket holding its course through streaming stars, exhaust flickering.
inline Element rocket(const ThinkingFrame& f) {
    static constexpr std::string_view kFlame[] = {"░", "▒", "▓", "█"};
    Row r{f.width};
    r.gap(2);
    const int art = art_cols(f, 12, 32);
    if (art > 0) {
        const double t = static_cast<double>(f.now_ms) / 1000.0;
        const int nose = art - 2 - static_cast<int>(std::lround(1.5 + 1.5 * std::sin(t * 0.8)));
        const int flame = 3 + static_cast<int>(hash(static_cast<std::uint64_t>(f.now_ms / 70)) % 3);
        const Color hot = Color::slot(ThemeSlot::Warning), fire = Color::slot(ThemeSlot::Error);
        for (int c = 0; c < art; ++c) {
            if (c == nose) { r.put("▶", Style{}.with_fg(mix(f.accent, kText, 0.2)).with_bold()); continue; }
            if (c == nose - 1) { r.put("█", Style{}.with_fg(mix(kMuted, kText, 0.5))); continue; }
            const int back = nose - 1 - c;   // cells behind the hull
            if (back > 0 && back <= flame) {
                const double heat = 1.0 - (back - 1.0) / flame;
                r.put(kFlame[std::min(3, static_cast<int>(heat * 4.0))],
                      Style{}.with_fg(mix(fire, mix(hot, kText, 0.3), heat)));
                continue;
            }
            // stars in three layers, nearer ones streaking past faster
            std::string_view g = " ";
            Color col = kBg;
            for (int layer = 0; layer < 3; ++layer) {
                const double speed = 4.0 + layer * 7.0;
                const double pos = c + t * speed;
                const auto slot = static_cast<std::uint64_t>(std::floor(pos / 3.0));
                if (unit(slot * 3 + static_cast<std::uint64_t>(layer) * 7919) < 0.65) continue;
                if (static_cast<int>(std::floor(pos)) % 3 != 0) continue;
                g = layer == 2 ? "─" : layer == 1 ? "∙" : "·";
                col = mix(kBg, kText, 0.3 + layer * 0.25);
            }
            r.put(g, Style{}.with_fg(col));
        }
    }
    tail(r, f, word_style(f));
    return std::move(r).build();
}

// Pac-Man chomping a row of dots, two ghosts on his tail, until he finds
// the power pellet and they turn and flee.
inline Element pacman(const ThinkingFrame& f) {
    Row r{f.width};
    r.gap(2);
    const int art = art_cols(f, 12, 32);
    if (art > 0) {
        const double span = art + 12.0;
        const double p = frac(static_cast<double>(f.now_ms) / (span * 120.0)) * span;
        const int pac = static_cast<int>(p) - 2;
        const bool frightened = pac >= art - 1;          // the pellet is eaten
        const int g1 = frightened ? pac - 4 - (pac - art + 1) * 2 : pac - 4;
        const int g2 = g1 - 3;
        const bool open = (f.now_ms / 130) % 2 == 0;
        const Color yellow = Color::slot(ThemeSlot::Warning);
        const Color scared = Color::slot(ThemeSlot::Info);
        for (int c = 0; c < art; ++c) {
            if (c == pac)
                r.put(open ? "ᗧ" : "●", Style{}.with_fg(yellow).with_bold());
            else if (c == g1)
                r.put("ᗣ", Style{}.with_fg(frightened ? scared : Color::slot(ThemeSlot::Error)).with_bold());
            else if (c == g2)
                r.put("ᗣ", Style{}.with_fg(frightened ? scared : Color::slot(ThemeSlot::Secondary)).with_bold());
            else if (c > pac && c == art - 1)
                r.put("●", Style{}.with_fg(mix(yellow, kText, 0.3 + 0.3 * std::sin(static_cast<double>(f.now_ms) / 120.0))));
            else if (c > pac && c % 2 == 0)
                r.put("·", Style{}.with_fg(mix(kMuted, yellow, 0.4)));
            else
                r.put(" ", Style{});
        }
    }
    tail(r, f, word_style(f));
    return std::move(r).build();
}

// Balls bouncing under gravity in braille, crossing the row and leaving a
// fading trail.
inline Element gravity(const ThinkingFrame& f) {
    Row r{f.width};
    r.gap(2);
    const int art = art_cols(f, 10, 30);
    if (art > 0) {
        const int px = 2 * art;
        std::vector<std::uint8_t> bits(at(art), 0);
        std::vector<double> lum(at(art), 0.0);
        std::vector<Color> hue(at(art), f.accent);
        for (int b = 0; b < 3; ++b) {
            const auto h = static_cast<std::uint64_t>(b) * 7727 + 1;
            const Color col = hue_at(b * 1.4 + 0.3);
            for (int k = 0; k < 5; ++k) {   // the ball, then its trail
                const double t = (static_cast<double>(f.now_ms) - k * 45.0) / 1000.0;
                const double hop = frac(t / (0.55 + unit(h) * 0.35) + unit(h + 1));
                const double height = 4.0 * hop * (1.0 - hop);   // a parabola, 0 to 1
                const double sweep = frac(t / (2.2 + unit(h + 2) * 2.0) + unit(h + 3));
                const double tri = sweep < 0.5 ? sweep * 2.0 : 2.0 - sweep * 2.0;   // wall to wall
                const int x = static_cast<int>(tri * (px - 1));
                const int y = 3 - static_cast<int>(std::lround(height * 3.0));
                const auto c = at(x / 2);
                bits[c] = static_cast<std::uint8_t>(bits[c] | (x % 2 ? kBrR : kBrL)[y]);
                const double l = 1.0 - k * 0.2;
                if (l > lum[c]) { lum[c] = l; hue[c] = col; }
            }
        }
        for (int c = 0; c < art; ++c) {
            const auto b = bits[at(c)];
            if (b == 0) { r.put(" ", Style{}); continue; }
            const double l = lum[at(c)];
            r.put(utf8(0x2800 + b), Style{}.with_fg(mix(kBg, hue[at(c)], 0.3 + 0.7 * l)).with_bold(l > 0.9));
        }
    }
    tail(r, f, word_style(f));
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
    bool simple = false;      // a plain style (a spinner, dots...): yours to pick, never random's
};

inline constexpr Thinking kThinkings[] = {
    {"random",     "a different animation each time the model thinks", 0, nullptr, true},
    {"tape",       "a live hex dump, the word cracked out of memory", 0, nullptr},
    {"shimmer",    "light sweeping along the word",              70, thinking_detail::shimmer, false, true},
    {"spinner",    "the braille spinner and the word",           80, thinking_detail::spinner, false, true},
    {"dots",       "the word and a filling ellipsis",           380, thinking_detail::dots, false, true},
    {"aurora",     "the theme's colours drifting through the word", 60, thinking_detail::aurora},
    {"wave",       "a sine of blocks rolling by",                50, thinking_detail::wave},
    {"trace",      "a sine drawn in braille dots",               50, thinking_detail::trace},
    {"bars",       "an equalizer bouncing to its own beat",      60, thinking_detail::bars},
    {"ember",      "low flames flickering in warm colours",      45, thinking_detail::ember},
    {"scanner",    "a light sweeping back and forth",            45, thinking_detail::scanner, false, true},
    {"flow",       "an indeterminate progress bar",              40, thinking_detail::flow, false, true},
    {"pulse",      "a heart monitor drawing its beat",           55, thinking_detail::pulse},
    {"comet",      "a comet crossing with a tail of dust",       38, thinking_detail::comet},
    {"pong",       "a ball bouncing between two walls",          40, thinking_detail::pong},
    {"ripple",     "rings spreading from the middle",           120, thinking_detail::ripple},
    {"stars",      "a strip of night sky, twinkling",            80, thinking_detail::stars},
    {"matrix",     "digital rain in the theme's green",          50, thinking_detail::matrix},
    {"decrypt",    "the word cracked out of noise",              55, thinking_detail::decrypt},
    {"typewriter", "typed, held, deleted, the next one typed",   35, thinking_detail::typewriter, false, true},
    {"plasma",     "a plasma field flowing in the theme's hues", 40, thinking_detail::plasma},
    {"helix",      "a double helix twisting in braille",         40, thinking_detail::helix},
    {"neural",     "signals firing along a strand of neurons",   45, thinking_detail::neural},
    {"warp",       "stars streaking past at warp speed",          35, thinking_detail::warp},
    {"glitch",     "the word torn by bursts of bad signal",       60, thinking_detail::glitch},
    {"lava",       "a lava lamp: blobs meeting and merging",      50, thinking_detail::lava},
    {"fireworks",  "shells bursting into falling sparks",         40, thinking_detail::fireworks},
    {"orbit",      "planets circling a sun, slipping behind it",  50, thinking_detail::orbit},
    {"rain",       "rain streaking down and splashing",           40, thinking_detail::rain},
    {"automaton",  "a cellular automaton growing, rule 30 and kin", 110, thinking_detail::automaton},
    {"sonar",      "a ping sweeping out and lighting contacts",   45, thinking_detail::sonar},
    {"fireflies",  "fireflies drifting and glowing in the dark",  60, thinking_detail::fireflies},
    {"prism",      "white light split into a flowing spectrum",   45, thinking_detail::prism},
    {"fractal",    "a dive into the Mandelbrot set",              60, thinking_detail::fractal},
    {"rocket",     "a rocket cruising through streaming stars",   45, thinking_detail::rocket},
    {"pacman",     "Pac-Man chomping dots, ghosts on his tail",  120, thinking_detail::pacman},
    {"gravity",    "balls bouncing under gravity, trailing",      45, thinking_detail::gravity},
    {"quiet",      "nothing moves: a muted word",                 0, thinking_detail::quiet, false, true},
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
// the next time. Random draws only from the showpiece styles, never itself
// and never a `simple` one (spinner, dots, shimmer, scanner, flow,
// typewriter, quiet): those are there to be chosen on purpose.
[[nodiscard]] inline const Thinking& thinking_for(std::uint64_t seed) noexcept {
    const Thinking& t = thinking();
    if (!t.pick_random) return t;
    std::size_t pool[kThinkingCount];
    std::size_t n = 0;
    for (std::size_t i = 0; i < kThinkingCount; ++i)
        if (!kThinkings[i].pick_random && !kThinkings[i].simple) pool[n++] = i;
    return kThinkings[pool[thinking_detail::hash(seed) % n]];
}

namespace thinking_detail {
// How many styles random can land on.
[[nodiscard]] consteval std::size_t random_pool_size() {
    std::size_t n = 0;
    for (const Thinking& t : kThinkings) n += (!t.pick_random && !t.simple) ? 1 : 0;
    return n;
}
// Every name is unique, so the setting can't mean two styles.
[[nodiscard]] consteval bool names_unique() {
    for (std::size_t i = 0; i < kThinkingCount; ++i)
        for (std::size_t j = i + 1; j < kThinkingCount; ++j)
            if (kThinkings[i].name == kThinkings[j].name) return false;
    return true;
}
} // namespace thinking_detail
static_assert(thinking_detail::random_pool_size() >= 20, "random needs a deep pool");
static_assert(thinking_detail::names_unique(), "two thinking styles share a name");
static_assert(kThinkingCount <= 255, "thinking_slot stores the index in a byte");

} // namespace maya::look
