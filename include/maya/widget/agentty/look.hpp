#pragma once
// maya::look — agentty's whole visual vocabulary, in one place.
//
// THE CONTRACT
// ============
// agentty's code never decides how anything looks. It names a ROLE, and
// this file says what that role is:
//
//     ink    what colour something means      ink::status_ok, ink::tool(cat)
//     tone   what weight a piece of text has   tone::chrome, tone::strong(c)
//     mark   which symbol stands for a thing  mark::ok, mark::bullet, mark::sep
//
// So the whole look of agentty -- every colour, every weight, every glyph a
// host passes in, plus everything the widgets draw themselves -- changes by
// editing files under widget/agentty/ and nothing else. Swap a hue, make
// chrome italic, turn the check mark into a "+": one line here, and every
// surface that means that thing follows. agentty never has to be touched.
//
// The rule that keeps it true is mechanical: agentty's no_ui_in_agentty
// lint rejects ThemeSlot::, Color::, Style{}, .with_*() and icon glyphs in
// agentty sources. The only way to say how something looks is to name it
// here.
//
// THE AXES (one hue = one meaning)
// ================================
//   status   ok / info / warn / error -- severity and outcome ONLY
//   code     paths and identifiers / command text
//   role     brand identity / its alternate / information, context shifts
//   text     primary prose / secondary metadata / tertiary chrome
// A tool's category, a model family, a profile, a phase are all mapped onto
// these axes below, so "green" never means both "ok" and "a category".
//
// Every ink is a theme SLOT, resolved at paint time: a stored Element keeps
// following a live theme switch.

#include <atomic>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string_view>

#include "../../style/border.hpp"
#include "../../style/color.hpp"
#include "../../style/style.hpp"
#include "../../style/theme.hpp"

namespace maya::look {

// ── ink: colour by meaning ──────────────────────────────────────────────────
namespace ink {

inline constexpr Color slot(ThemeSlot s) noexcept { return Color::slot(s); }

// text hierarchy
inline constexpr Color text      = slot(ThemeSlot::Text);        // prose, headlines
inline constexpr Color secondary = slot(ThemeSlot::Secondary);   // mid-tone metadata
inline constexpr Color muted     = slot(ThemeSlot::Muted);       // chrome, hints, blanks
inline constexpr Color inverse   = slot(ThemeSlot::InverseText); // ink ON a filled band
// status axis
inline constexpr Color status_ok    = slot(ThemeSlot::Success);
inline constexpr Color status_info  = slot(ThemeSlot::Info);
inline constexpr Color status_warn  = slot(ThemeSlot::Warning);
inline constexpr Color status_error = slot(ThemeSlot::Error);
// code axis
inline constexpr Color code_path = slot(ThemeSlot::Link);        // file paths, identifiers
inline constexpr Color code_text = slot(ThemeSlot::Info);        // command text
// role axis
inline constexpr Color brand     = slot(ThemeSlot::Accent);      // agentty identity, Write
inline constexpr Color brand_alt = slot(ThemeSlot::Primary);     // agents, flagship
inline constexpr Color role_info = slot(ThemeSlot::Info);        // context shift, vcs, Ask
inline constexpr Color highlight = slot(ThemeSlot::Primary);     // palette, mentions

// Short names agentty's view code has always used. Same slots.
inline constexpr Color fg      = text;
inline constexpr Color accent  = brand;
inline constexpr Color info    = status_info;
inline constexpr Color success = status_ok;
inline constexpr Color warn    = status_warn;
inline constexpr Color danger  = status_error;

// ── semantic maps: a domain fact -> its ink ──
// The host passes the FACT (an enum it already has); the hue is decided here.

enum class ToolCat { Inspect, Execute, Mutate, Plan, Ask, Agent, Vcs };
[[nodiscard]] constexpr Color tool(ToolCat c) noexcept {
    switch (c) {
        case ToolCat::Mutate:  return brand;       // edits are the meaningful action
        case ToolCat::Execute: return code_text;   // commands
        case ToolCat::Plan:    return status_warn;
        case ToolCat::Ask:     return role_info;
        case ToolCat::Agent:   return brand_alt;
        case ToolCat::Vcs:     return role_info;
        case ToolCat::Inspect: break;              // the calm majority
    }
    return code_path;
}

enum class Family { Flagship, Workhorse, Fast, OpenAI, Unknown };
// A family hue is an IDENTITY, so it may never borrow a status hue: green
// would mean both "Haiku" and "ok". Checked below, at compile time.
[[nodiscard]] constexpr Color family(Family f) noexcept {
    switch (f) {
        case Family::Flagship:  return brand;
        case Family::Workhorse: return brand_alt;
        case Family::Fast:      return code_path;  // NOT green: green is status_ok
        case Family::OpenAI:    return role_info;
        case Family::Unknown:   break;
    }
    return role_info;
}

namespace detail {
consteval bool family_avoids_status() {
    for (auto f : {Family::Flagship, Family::Workhorse, Family::Fast, Family::OpenAI, Family::Unknown})
        for (auto s : {status_ok, status_warn, status_error})
            if (family(f) == s) return false;
    return true;
}
}
static_assert(detail::family_avoids_status(), "a model family hue collides with a status hue");

enum class Profile { Write, Ask, Minimal };
[[nodiscard]] constexpr Color profile(Profile p) noexcept {
    switch (p) {
        case Profile::Write:   return brand;
        case Profile::Ask:     return role_info;
        case Profile::Minimal: return code_path;
    }
    return text;
}

enum class Phase { Idle, Streaming, Awaiting, Running };
[[nodiscard]] constexpr Color phase(Phase p) noexcept {
    switch (p) {
        case Phase::Idle:      return muted;
        case Phase::Streaming: return status_info;
        case Phase::Awaiting:  return status_warn;
        case Phase::Running:   return status_ok;
    }
    return muted;
}

enum class Tier { Flagship, Mid, Cheap, Weak };
[[nodiscard]] constexpr Color tier(Tier t) noexcept {
    switch (t) {
        case Tier::Flagship: return brand_alt;
        case Tier::Mid:      return role_info;
        case Tier::Cheap:    return code_path;
        case Tier::Weak:     break;
    }
    return muted;
}

// Outcome of an operation, for a host that only knows ok / failed / running.
[[nodiscard]] constexpr Color outcome(bool failed) noexcept {
    return failed ? status_error : status_ok;
}

// Reasoning prose: quieter than the answer, never a status hue, always
// readable. `secondary` is a HUE in many schemes (green in Srcery), so on a
// theme with real colours this is the theme's own text pulled back toward
// the canvas with a touch of the brand rail, as far as 40% but never below
// 4.5:1 contrast. Off RGB (native) it is the theme's secondary ink.
[[nodiscard]] inline Color reasoning() {
    const Theme& th = theme::live();
    const auto tx = th.resolve(text);
    const auto bg = th.resolve(slot(ThemeSlot::Background));
    const auto ac = th.resolve(brand);
    if (!tx.has_channels() || !bg.has_channels() || !ac.has_channels()) return secondary;
    auto lum = [](int r, int g, int b) {
        auto f = [](int v) {
            const double s = v / 255.0;
            return s <= 0.03928 ? s / 12.92 : std::pow((s + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * f(r) + 0.7152 * f(g) + 0.0722 * f(b);
    };
    const double lb = lum(bg.r(), bg.g(), bg.b());
    auto mix = [&](double t) {
        auto ch = [&](int a, int b, int c) {
            const double v = a + (b - a) * t;                        // toward bg
            return static_cast<uint8_t>(v + (c - v) * 0.12 + 0.5);  // tint
        };
        return Color::rgb(ch(tx.r(), bg.r(), ac.r()), ch(tx.g(), bg.g(), ac.g()),
                          ch(tx.b(), bg.b(), ac.b()));
    };
    for (double t = 0.40; t >= 0.0; t -= 0.05) {
        const auto c = th.resolve(mix(t));
        const double lc = lum(c.r(), c.g(), c.b());
        const double cr = lc > lb ? (lc + 0.05) / (lb + 0.05) : (lb + 0.05) / (lc + 0.05);
        if (cr >= 4.5 || t <= 0.0) return mix(t);
    }
    return secondary;
}

} // namespace ink

// ── tone: weight by meaning ─────────────────────────────────────────────────
namespace tone {

[[nodiscard]] inline Style plain(Color c = ink::text) { return Style{}.with_fg(c); }
[[nodiscard]] inline Style strong(Color c = ink::text) { return Style{}.with_fg(c).with_bold(); }
[[nodiscard]] inline Style note(Color c = ink::muted) { return Style{}.with_fg(c).with_italic(); }
// Receded. Never dims the muted ink itself: double-dimming sinks it below
// the readable floor on dark and low-contrast themes.
[[nodiscard]] inline Style soft(Color c = ink::muted) {
    return theme::is_muted(c) ? Style{}.with_fg(c) : Style{}.with_fg(c).with_dim();
}
// Attribute-only, terminal default colour.
[[nodiscard]] inline Style bold()   { return Style{}.with_bold(); }
[[nodiscard]] inline Style dim()    { return Style{}.with_dim(); }
[[nodiscard]] inline Style italic() { return Style{}.with_italic(); }
// Present but invisible (a caret column kept for alignment).
[[nodiscard]] inline Style hidden(Color c = ink::text) { return Style{}.with_fg(c).with_conceal(); }
// The terminal's own blinking block cursor, coloured `c` (via OSC 12),
// anchored on a blank cell: the caret of every editable field.
[[nodiscard]] inline Style caret(Color c) {
    return Style{}.with_fg(c).with_conceal().with_caret_anchor().with_caret_shape(1);
}
// A number or word that must be seen at once in a dense row.
[[nodiscard]] inline Style emphasis(Color c) { return strong(c); }

// The roles, by name.
// A key hint, "↵ run  ↑↓ pick": the key stands out, its word recedes.
// (The word is muted AND dim on purpose: it sits under the composer text.)
[[nodiscard]] inline Style hint_key()   { return strong(ink::text); }
[[nodiscard]] inline Style hint_label() { return Style{}.with_fg(ink::muted).with_dim(); }
[[nodiscard]] inline Style chrome()  { return soft(ink::muted); }      // rules, separators, hints
[[nodiscard]] inline Style hint()    { return note(ink::muted); }      // "(empty)", explanations
[[nodiscard]] inline Style heading() { return strong(ink::text); }
[[nodiscard]] inline Style key()     { return strong(ink::text); }     // a key in a hint
[[nodiscard]] inline Style label()   { return soft(ink::muted); }      // the word after a key
[[nodiscard]] inline Style path()    { return plain(ink::code_path); }
[[nodiscard]] inline Style ok()      { return plain(ink::status_ok); }
[[nodiscard]] inline Style warning() { return plain(ink::status_warn); }
[[nodiscard]] inline Style error()   { return plain(ink::status_error); }

// A filled chip: the theme's own text on a tint of `hue` that it reads on.
// Off an RGB theme (native, the terminal's 16 colours) there is nothing to
// measure, so the honest fallback is the hue drawn inverse.
[[nodiscard]] inline Style chip(Color hue) {
    const Theme& th = theme::live();
    const LitColor lit = th.resolve(hue);
    if (lit.kind() != ColorKind::Rgb) return Style{}.with_fg(lit).with_inverse();
    const LitColor text_ink = th.resolve(ink::text);
    const LitColor canvas   = th.resolve(Color::slot(ThemeSlot::Background));
    return Style{}.with_bg(band_for(lit, text_ink, canvas)).with_fg(ink::text);
}
// The provider chip in the model badge: a chip whose label is bold.
[[nodiscard]] inline Style badge(Color hue) { return chip(hue).with_bold(); }

// Does the live theme paint its own canvas? (native does not.)
[[nodiscard]] inline bool owns_canvas() noexcept {
    return theme::live().background.kind() != ColorKind::Default;
}

} // namespace tone

// ── mark: symbols by meaning ────────────────────────────────────────────────
// Every glyph a host passes into a widget. Change the symbol here and every
// surface that means it follows. Each is a char array -- a string literal's
// own type -- so it drops in wherever a literal did.
namespace mark {
// outcomes
inline constexpr char ok[] = "\xe2\x9c\x93";   // ✓
inline constexpr char fail[] = "\xe2\x9c\x97";   // ✗
inline constexpr char warn[] = "\xe2\x9a\xa0";   // ⚠
inline constexpr char blocked[] = "\xe2\x8a\x98";   // ⊘
inline constexpr char stop[] = "\xe2\x96\xa0";   // ■
// state
inline constexpr char on[] = "\xe2\x97\x8f";  // ●
inline constexpr char off[] = "\xe2\x97\x8b";  // ○
inline constexpr char half[] = "\xe2\x97\x90";  // ◐
inline constexpr char pending[] = "\xe2\x97\x8c";  // ◌
inline constexpr char selected[] = "\xe2\x97\x89";  // ◉
inline constexpr char star[] = "\xe2\x98\x85";  // ★
inline constexpr char sparkle[] = "\xe2\x9c\xa6";  // ✦
inline constexpr char diamond[] = "\xe2\x97\x86";  // ◆
// pointers and motion
inline constexpr char cursor[] = "\xe2\x96\xb8";   // ▸
inline constexpr char play[] = "\xe2\x96\xb6";   // ▶
inline constexpr char caret[] = "\xe2\x9d\xaf";   // ❯
inline constexpr char open[] = "\xe2\x96\xbe";   // ▾
inline constexpr char chevron[] = "\xe2\x80\xba";   // ›
inline constexpr char chevron_back[] = "\xe2\x80\xb9"; // ‹
inline constexpr char arrow[] = "\xe2\x86\x92";   // →
inline constexpr char back[] = "\xe2\x86\x90";   // ←
inline constexpr char up[] = "\xe2\x86\x91";   // ↑
inline constexpr char down[] = "\xe2\x86\x93";   // ↓
inline constexpr char updown[] = "\xe2\x86\x91\xe2\x86\x93";   // ↑↓
inline constexpr char leftright[] = "\xe2\x86\x90\xe2\x86\x92"; // ←→
inline constexpr char external[] = "\xe2\x86\x97";  // ↗
inline constexpr char upgrade[] = "\xe2\xac\x86";   // ⬆
inline constexpr char restore[] = "\xe2\x86\xba";   // ↺
inline constexpr char redo[] = "\xe2\x86\xbb";   // ↻
// keys
inline constexpr char enter[] = "\xe2\x86\xb5";   // ↵
inline constexpr char enter_alt[] = "\xe2\x8f\x8e"; // ⏎
inline constexpr char tab[] = "\xe2\x86\xb9";   // ↹
inline constexpr char cmd[] = "\xe2\x8c\x98";   // ⌘
// things
inline constexpr char edit[] = "\xe2\x9c\x8e";   // ✎
inline constexpr char fork[] = "\xe2\x91\x82";   // ⑂
inline constexpr char forked[] = "\xe2\x91\x83";   // ⑃
inline constexpr char summary[] = "\xe2\x89\xa1";   // ≡
inline constexpr char brain[] = "\xf0\x9f\xa7\xa0"; // 🧠
inline constexpr char books[] = "\xf0\x9f\x93\x9a"; // 📚
inline constexpr char search[] = "\xf0\x9f\x94\x8d"; // 🔍
inline constexpr char search_field[] = "\xf0\x9f\x94\x8d "; // the filter line prompt
// structure
inline constexpr char bullet[] = "\xe2\x80\xa2";   // •
inline constexpr char more[] = "\xe2\x8b\xaf";   // ⋯
inline constexpr char minus[] = "\xe2\x88\x92";   // −
inline constexpr char rail[] = "\xe2\x94\x83"; // ┃
inline constexpr char rail_thin[] = "\xe2\x94\x82"; // │
inline constexpr char rail_dash[] = "\xe2\x94\x8a"; // ┊
inline constexpr char rail_hair[] = "\xe2\x96\x8f"; // ▏
inline constexpr char rule[] = "\xe2\x94\x80"; // ─
inline constexpr char branch[] = "\xe2\x94\x9c\xe2\x94\x80 "; // ├─
inline constexpr char branch_end[] = "\xe2\x94\x94\xe2\x94\x80 "; // └─
inline constexpr char gauge_on[] = "\xe2\x96\xb0"; // ▰
inline constexpr char gauge_off[] = "\xe2\x96\xb1"; // ▱
// typography
inline constexpr char ellipsis[] = "\xe2\x80\xa6";  // …
inline constexpr char dot[] = "\xc2\xb7";      // ·
inline constexpr char sep[] = " \xc2\xb7 ";    // " · "  between facts
inline constexpr char gap_sep[] = "  \xc2\xb7  ";  // "  ·  " between groups
inline constexpr char dash[] = "\xe2\x80\x94";  // —
inline constexpr char range[] = "\xe2\x80\x93";  // –
inline constexpr char times[] = "\xc3\x97";      // ×
inline constexpr char lquote[] = "\xe2\x80\x9c";  // “
inline constexpr char rquote[] = "\xe2\x80\x9d";  // ”

// A domain fact -> its symbol.
[[nodiscard]] constexpr const char* phase(ink::Phase p) noexcept {
    switch (p) {
        case ink::Phase::Idle:      return on;
        case ink::Phase::Streaming: return half;
        case ink::Phase::Awaiting:  return warn;
        case ink::Phase::Running:   return play;
    }
    return on;
}
} // namespace mark

// ── shape: the frames around everything ────────────────────────────────────────────────────────
// ink/tone/mark say what colour, weight and symbol a ROLE has. A
// SHAPE says what the frames around everything have: the box a tool card,
// the composer, a panel sit in; the rail down a turn; the prompt you type
// after. Picked by the user (Appearance → Shape) and read by every widget
// at build time, so switching repaints the live screen the way a theme
// does; what is already in the terminal's scrollback keeps its frames
// (appearance settings are forward-only).
//
// Every glyph is one column, so a shape never moves a cell: geometry,
// wrapping and truncation are identical across them. Add a shape here and
// it appears in the picker; nothing outside this folder changes.
struct Shape {
    std::string_view name;         // the setting's value, "classic"
    std::string_view blurb;        // one line for the picker
    BorderStyle frame;             // cards, panels, menus, the changes strip
    BorderStyle composer;          // the input box
    BorderStyle rule;              // the hairline inside the composer (None = a blank row)
    BorderStyle rail;              // down the side of a turn / reasoning
    const char* prompt;            // "❯ "   before the first input line
    const char* more;              // "┊ "   before the lines after it
    const char* cursor;            // "❯ "   the focused option in a menu
};

inline constexpr Shape kShapes[] = {
    {"classic", "rounded frames, a heavy rail",
     BorderStyle::Round, BorderStyle::Round, BorderStyle::Dashed, BorderStyle::Bold,
     "\xe2\x9d\xaf ", "\xe2\x94\x8a ", "\xe2\x9d\xaf "},                     // ❯ ┊ ❯
    {"heavy", "bold frames everywhere, high contrast",
     BorderStyle::Bold, BorderStyle::Bold, BorderStyle::Single, BorderStyle::Bold,
     "\xe2\x96\xb6 ", "\xe2\x94\x87 ", "\xe2\x96\xb6 "},                     // ▶ ┇ ▶
    {"sharp", "square corners and thin lines, like a blueprint",
     BorderStyle::Single, BorderStyle::Single, BorderStyle::Single, BorderStyle::Single,
     "\xe2\x80\xba ", "\xe2\x94\x82 ", "\xe2\x80\xba "},                     // › │ ›
    {"retro", "double lines, a mainframe at night",
     BorderStyle::Double, BorderStyle::Double, BorderStyle::Double, BorderStyle::Double,
     "\xc2\xbb ", "\xe2\x95\x91 ", "\xc2\xbb "},                              // » ║ »
    {"gui", "filled panels and solid accent bars, no lines",
     BorderStyle::Card, BorderStyle::Card, BorderStyle::None, BorderStyle::Bar,
     "\xe2\x80\xba ", "  ", "\xe2\x96\xb8 "},                               // › (blank) ▸
    {"ascii", "plain +-| frames, for fonts without box drawing",
     BorderStyle::Classic, BorderStyle::Classic, BorderStyle::Classic, BorderStyle::Classic,
     "> ", ": ", "> "},
};
inline constexpr std::size_t kShapeCount = sizeof(kShapes) / sizeof(kShapes[0]);

namespace detail {
inline std::atomic<std::uint8_t>& shape_slot() noexcept {
    static std::atomic<std::uint8_t> s{0};
    return s;
}
} // namespace detail

// The shape in force. Classic until a host publishes another.
// A deferred build (a component painted later, possibly after the user
// switched shape) re-enters the shape it was CREATED under via ShapeScope,
// so a frozen turn keeps its geometry: appearance stays forward-only and
// no row already in scrollback changes height.
namespace detail {
inline int& shape_override() noexcept { thread_local int o = -1; return o; }
}
[[nodiscard]] inline std::uint8_t shape_id() noexcept;
[[nodiscard]] inline const Shape& shape() noexcept {
    const int o = detail::shape_override();
    const auto i = o >= 0 ? static_cast<std::uint8_t>(o)
                          : detail::shape_slot().load(std::memory_order_relaxed);
    return kShapes[i < kShapeCount ? i : 0];
}
[[nodiscard]] inline std::uint8_t shape_id() noexcept {
    const int o = detail::shape_override();
    return o >= 0 ? static_cast<std::uint8_t>(o)
                  : detail::shape_slot().load(std::memory_order_relaxed);
}
struct ShapeScope {
    int prev;
    explicit ShapeScope(std::uint8_t id) noexcept : prev(detail::shape_override()) {
        detail::shape_override() = id;
    }
    ~ShapeScope() { detail::shape_override() = prev; }
    ShapeScope(const ShapeScope&) = delete;
    ShapeScope& operator=(const ShapeScope&) = delete;
};
// Index of a shape by name; empty or unknown is classic (an older build
// reading a newer shape's name falls back instead of failing).
[[nodiscard]] constexpr std::size_t shape_index(std::string_view name) noexcept {
    for (std::size_t i = 0; i < kShapeCount; ++i)
        if (kShapes[i].name == name) return i;
    return 0;
}
inline void set_shape(std::string_view name) noexcept {
    // Forward-only by construction: every deferred build captures the shape
    // it was created under (ShapeScope) and keys its cache by it, so turns
    // already built -- and the rows they put in scrollback -- keep their
    // shape, and only what is built from now on uses the new one.
    detail::shape_slot().store(static_cast<std::uint8_t>(shape_index(name)),
                               std::memory_order_relaxed);
}
// Does this shape draw filled panels instead of lines? Widgets that have a
// line of their own (a status bar's rules, a turn separator) ask this and
// draw a surface instead, in the same rows.
[[nodiscard]] inline bool filled() noexcept { return shape().frame == BorderStyle::Card; }

// The separator between a line number and its line: " │ ", or three blank
// columns when the shape is filled (the gutter reads by its tint instead).
[[nodiscard]] inline std::string_view gutter() noexcept {
    return filled() ? std::string_view{"   "} : std::string_view{" \xe2\x94\x82 "};
}

// The next shape in the picker's order, by name (for a cycling setting).
[[nodiscard]] constexpr std::string_view next_shape(std::string_view name) noexcept {
    return kShapes[(shape_index(name) + 1) % kShapeCount].name;
}

namespace detail {
consteval bool shapes_are_one_column() {
    for (const auto& s : kShapes) {
        for (const char* g : {s.prompt, s.more, s.cursor}) {
            // ASCII char or one UTF-8 sequence, then exactly one space.
            std::size_t n = 0;
            while (g[n] != '\0') ++n;
            const unsigned char c = static_cast<unsigned char>(g[0]);
            const std::size_t lead = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
            if (n != lead + 1 || g[lead] != ' ') return false;
        }
    }
    return kShapes[0].name == "classic";
}
}
static_assert(detail::shapes_are_one_column(),
              "a shape's prompt/more/cursor must be one glyph and a space, and classic first");

} // namespace maya::look
