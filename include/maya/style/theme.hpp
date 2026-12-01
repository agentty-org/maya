#pragma once
// maya::theme — semantic color slots, and the terminal they land on.
//
// ── The default is NATIVE ────────────────────────────────────────────────
//
// theme::native states almost no colors of its own. Its slots resolve to
// Color::default_color() — SGR 39/49, "whatever this terminal uses" — and
// to the sixteen NAMED ansi slots, which are indices into the palette the
// user configured, not colors maya picked.
//
// That is the only theme that is correct everywhere, and the reason is
// polarity. A palette of literal RGB is authored against one background:
// pick #565F89 for muted text and it reads on black and vanishes on light
// grey. maya cannot know the background — no terminal reliably reports it
// — so the only safe move is not to state one. Emit `39` and the user's
// foreground arrives, whatever they chose; emit `31` and their red
// arrives, already contrast-checked against their own background by them.
//
// The cost is that native cannot express a shade the palette lacks. Where
// a theme would use a dim blue-grey, native uses BOLD and DIM attributes
// for hierarchy instead of a third colour — which is what a 16-colour
// terminal has always done, and what degrades cleanly to monochrome.
//
// ── The named schemes are opt-in ─────────────────────────────────────────
//
// style/schemes.hpp carries Dracula, Nord, Gruvbox, Solarized, Catppuccin,
// TokyoNight and the rest, generated from mbadolato/iTerm2-Color-Schemes.
// Those DO state literal colors, including a background, which is the
// point of choosing one: the user has said "paint it like this" and maya
// then owns the whole surface. They are never a default.

#include "../core/target.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <concepts>
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

// LSan's interface, when we are built under it. Used by immortal_snapshot()
// below to mark the deliberately-never-freed projection snapshots as reachable
// -- see the comment there for why they cannot be freed.
#if defined(__SANITIZE_ADDRESS__)
#  define MAYA_HAS_LSAN 1
#elif defined(__has_feature)
// Nested #if, not `defined(__has_feature) && __has_feature(...)`: MSVC has no
// __has_feature and errors on the call syntax even when the defined() guard is
// false, because it does not short-circuit the call form.
#  if __has_feature(address_sanitizer)
#    define MAYA_HAS_LSAN 1
#  endif
#endif
#if defined(MAYA_HAS_LSAN) && __has_include(<sanitizer/lsan_interface.h>)
#  include <sanitizer/lsan_interface.h>
#else
#  undef MAYA_HAS_LSAN
#endif

#include "color.hpp"
#include "oklab.hpp"
#include "style.hpp"   // Style + live_color_resolver(), installed at the bottom

namespace maya {

// ============================================================================
// Theme - named color slots for semantic UI coloring
// ============================================================================
// 23 named slots covering general UI chrome, status colors, and diff
// highlighting.
//
// Every field is a LitColor, and that is load-bearing rather than cosmetic.
// A slot resolving to another slot made resolve() a PARTIAL function that
// advertised itself as total: `t.primary = Color::slot(Accent)` used to make
// resolve() hand back Kind::Slot, and the slot's enum then travelled onward
// as a red channel. LitColor cannot hold a slot, so the cycle is
// unrepresentable and resolve() is total because its codomain says so.
//
// ── One list ─────────────────────────────────────────────────────────
//
// MAYA_THEME_SLOTS below is the single authored statement of what a slot
// IS. The ThemeSlot enum, the struct's fields, resolve()'s switch, the
// field-name table and the completeness check are all generated from it.
//
// A slot used to be four separate edits — enum, field, switch arm, and every
// scheme — and missing any one of them failed differently: a missing switch
// arm is a -Wswitch warning (only fatal under MAYA_WERROR, which is CI-only),
// while a missing FIELD in the 57 designated-initializer schemes was silent
// and became ColorKind::Unset. Now the first three cannot disagree because
// they are one statement, and the fourth is caught by complete() below.
//
// The struct stays a plain aggregate: `Theme{.primary = ..., ...}` is exactly
// as before, which is what keeps all 57 schemes and every derive() call site
// untouched.

#define MAYA_THEME_SLOTS(X)                                                   \
    /* --- Primary palette --- */                                             \
    X(primary,      Primary)                                                  \
    X(secondary,    Secondary)                                                \
    X(accent,       Accent)                                                   \
    /* --- Status --- */                                                      \
    X(success,      Success)                                                  \
    X(error,        Error)                                                    \
    X(warning,      Warning)                                                  \
    X(info,         Info)                                                     \
    /* --- Text --- */                                                        \
    X(text,         Text)                                                     \
    X(inverse_text, InverseText)                                              \
    X(muted,        Muted)                                                    \
    /* --- Surfaces --- */                                                    \
    X(surface,      Surface)                                                  \
    X(background,   Background)                                               \
    X(border,       Border)                                                   \
    /* --- Diff --- */                                                        \
    X(diff_added,   DiffAdded)                                                \
    X(diff_removed, DiffRemoved)                                              \
    X(diff_changed, DiffChanged)                                              \
    /* --- Extras --- */                                                      \
    X(highlight,    Highlight)                                                \
    X(selection,    Selection)                                                \
    X(cursor,       Cursor)                                                   \
    X(link,         Link)                                                     \
    X(placeholder,  Placeholder)                                              \
    X(shadow,       Shadow)                                                   \
    X(overlay,      Overlay)                                                  \
    /* --- Derived (theme::complete_theme) --- */                             \
    X(diff_added_text,    DiffAddedText)                                      \
    X(diff_removed_text,  DiffRemovedText)                                    \
    X(diff_changed_text,  DiffChangedText)                                    \
    X(diff_added_strong,  DiffAddedStrong)                                    \
    X(diff_removed_strong, DiffRemovedStrong)                                 \
    X(syn_keyword,     SynKeyword)                                            \
    X(syn_string,      SynString)                                             \
    X(syn_number,      SynNumber)                                             \
    X(syn_comment,     SynComment)                                            \
    X(syn_function,    SynFunction)                                           \
    X(syn_type,        SynType)                                               \
    X(syn_constant,    SynConstant)                                           \
    X(syn_operator,    SynOperator)                                           \
    X(syn_punctuation, SynPunctuation)                                        \
    X(raised,          Raised)                                                \
    X(sunken,          Sunken)

// The slots a scheme AUTHORS (the 23 above the derived block). The rest
// are filled by theme::complete_theme from these, so the 615 generated
// schemes and any hand-written Theme only state what they know.
#define MAYA_THEME_AUTHORED_SLOTS(X)                                          \
    X(primary) X(secondary) X(accent) X(success) X(error) X(warning) X(info) \
    X(text) X(inverse_text) X(muted) X(surface) X(background) X(border)       \
    X(diff_added) X(diff_removed) X(diff_changed) X(highlight) X(selection)   \
    X(cursor) X(link) X(placeholder) X(shadow) X(overlay)

// The slot count, from the list rather than a hand-kept number.
inline constexpr std::size_t kThemeSlotCount = [] {
    std::size_t n = 0;
#define X(f, E) ++n;
    MAYA_THEME_SLOTS(X)
#undef X
    return n;
}();

static_assert(kThemeSlotCount == static_cast<std::size_t>(ThemeSlot::Sunken) + 1,
              "MAYA_THEME_SLOTS and the ThemeSlot enum disagree: color.hpp "
              "declares the enum, this list must name every enumerator.");

/// The struct-field name of a slot, for diagnostics and settings UI.
[[nodiscard]] constexpr std::string_view slot_field_name(ThemeSlot s) noexcept {
    switch (s) {
#define X(f, E) case ThemeSlot::E: return #f;
        MAYA_THEME_SLOTS(X)
#undef X
    }
    return "?";
}

struct Theme {
#define X(f, E) LitColor f;
    MAYA_THEME_SLOTS(X)
#undef X

    // ========================================================================
    // derive - create a new theme from a base with compile-time overrides
    // ========================================================================
    // Usage:
    //   constexpr auto my_theme = Theme::derive(theme::native,
    //       [](Theme& t) { t.primary = Color::hex(0x00FF00); });
    //
    // The callable receives a mutable Theme& and patches it in place.
    // Multiple overrides compose left-to-right.

    template <typename... Fns>
        requires (std::invocable<Fns, Theme&> && ...)
    [[nodiscard]] static constexpr Theme derive(const Theme& base, Fns&&... fns) {
        Theme t = base;
        (std::forward<Fns>(fns)(t), ...);
        return t;
    }

    constexpr bool operator==(const Theme&) const = default;

    // ========================================================================
    // Completeness — every slot was actually stated
    // ========================================================================
    // A Theme is an aggregate, so a designated initializer that omits a field
    // is legal and value-initializes it. That is the trap this guards: add a
    // slot to MAYA_THEME_SLOTS and all 57 schemes below silently acquire an
    // unstated colour for it, well-formed and invisible to every test.
    //
    // Unset (ColorKind's default) is what makes the omission detectable — it
    // is a state no deliberate choice can produce, unlike the white a
    // default-constructed Color used to be.

    /// The first AUTHORED slot nobody stated, or nullopt when the theme is
    /// total. The derived block (diff ink, syntax, raised/sunken) is filled
    /// by theme::complete_theme at publish, so a scheme leaves it unstated.
    /// Returns the SLOT rather than a bool so a failing static_assert can be
    /// chased with slot_field_name(*t.first_unset()).
    [[nodiscard]] constexpr std::optional<ThemeSlot> first_unset() const noexcept {
#define X(f, E) if (!f.is_set()) return ThemeSlot::E;
        X(primary, Primary) X(secondary, Secondary) X(accent, Accent)
        X(success, Success) X(error, Error) X(warning, Warning) X(info, Info)
        X(text, Text) X(inverse_text, InverseText) X(muted, Muted)
        X(surface, Surface) X(background, Background) X(border, Border)
        X(diff_added, DiffAdded) X(diff_removed, DiffRemoved) X(diff_changed, DiffChanged)
        X(highlight, Highlight) X(selection, Selection) X(cursor, Cursor) X(link, Link)
        X(placeholder, Placeholder) X(shadow, Shadow) X(overlay, Overlay)
#undef X
        return std::nullopt;
    }

    /// Has complete_theme filled the derived block?
    [[nodiscard]] constexpr bool derived() const noexcept { return sunken.is_set(); }

    /// Did this theme state every slot?
    [[nodiscard]] constexpr bool complete() const noexcept {
        return !first_unset().has_value();
    }

    /// Substitute for a slot. Literals pass through untouched, so a host
    /// override always wins over a widget default.
    ///
    /// TOTAL: Sym in, Lit out, no case unhandled and no fallthrough that can
    /// silently ship a slot onward. The `return text` below is unreachable
    /// (every enumerator is covered) and exists only to satisfy the compiler
    /// on a value cast in from outside the enum's range.
    [[nodiscard]] constexpr LitColor resolve(Color c) const noexcept {
        if (auto lit = LitColor::try_literal(c)) return *lit;
        switch (c.theme_slot()) {
#define X(f, E) case ThemeSlot::E: return f.is_set() ? f : fallback_for(ThemeSlot::E);
            MAYA_THEME_SLOTS(X)
#undef X
        }
        return text;
    }

    /// What a derived slot means on a theme nobody completed (a Theme built
    /// by hand and resolved directly, a unit test): its nearest authored
    /// role, so the answer is never Unset.
    [[nodiscard]] constexpr LitColor fallback_for(ThemeSlot s) const noexcept {
        switch (s) {
            case ThemeSlot::DiffAddedText:   case ThemeSlot::DiffRemovedText:
            case ThemeSlot::DiffChangedText: return text;
            case ThemeSlot::DiffAddedStrong: case ThemeSlot::SynString:   return success;
            case ThemeSlot::DiffRemovedStrong: case ThemeSlot::SynOperator: return error;
            case ThemeSlot::SynKeyword:     return accent;
            case ThemeSlot::SynNumber:      case ThemeSlot::SynConstant: return warning;
            case ThemeSlot::SynComment:     case ThemeSlot::SynPunctuation: return muted;
            case ThemeSlot::SynFunction:    return primary;
            case ThemeSlot::SynType:        return info;
            case ThemeSlot::Raised:         return surface;
            case ThemeSlot::Sunken:         return background;
            default:                        return text;
        }
    }
};

namespace theme {

// The theme in force, readable from anywhere that paints.
//
// Slot-kind colours are resolved against this at SGR-emit time, which is the
// only moment a widget Config default (written at static-init, with no theme
// in scope) can become a real hue. It is a POINTER into a table of themes
// with static storage, so a read is one relaxed atomic load rather than a
// copy of 24 Colors per span.
//
// The runtime re-seats it on every theme swap; before that it is `native`,
// which resolves every slot to the terminal's own palette — the safe answer
// for a unit test or a one-shot print that never starts a runtime.
namespace detail {
inline std::atomic<const Theme*>& live_slot() noexcept;
}

[[nodiscard]] inline const Theme& live() noexcept;
inline void set_live(const Theme& t) noexcept;
[[nodiscard]] inline bool try_set_live(const Theme& t) noexcept;

// ============================================================================
// native — the default. The terminal's own colors, and nothing else.
// ============================================================================
//
// Every slot here is Default (SGR 39/49) or Named (SGR 30-37/90-97). Not one
// is an RGB literal, which is what makes it correct on a light background, a
// dark one, a 16-color tty and a monochrome one alike.
//
// Reading the slots:
//
//   text/background  Default. The user's own pair, already legible together
//                    because they chose it. Stating either is how a TUI ends
//                    up as grey-on-grey in someone's light terminal.
//
//   error/success/   The palette's red/green/yellow/cyan. Every program
//   warning/info     emitting ANSI has meant these for forty years, so the
//                    user's palette has already contrast-checked them.
//
//   muted            bright_black — the dim tier every palette carries. This
//                    is the one slot with real tension: on some light schemes
//                    bright_black is close to the background. Prefer the DIM
//                    attribute over this slot where the hierarchy matters
//                    more than the hue.
//
//   surface/overlay  Default, NOT a shade. maya cannot darken a background it
//                    has not been told, and a guessed surface is the exact
//                    bug this theme exists to avoid. A panel separates itself
//                    with a border, not a fill.
inline constexpr Theme native {
    .primary       = Color::bright_blue(),
    .secondary     = Color::bright_green(),
    .accent        = Color::bright_magenta(),

    .success       = Color::green(),
    .error         = Color::red(),
    .warning       = Color::yellow(),
    .info          = Color::cyan(),

    .text          = Color::default_color(),
    .inverse_text  = Color::default_color(),
    .muted         = Color::bright_black(),

    .surface       = Color::default_color(),
    .background    = Color::default_color(),
    .border        = Color::bright_black(),

    // A diff tint is a BACKGROUND wash, and native has no background to
    // wash. The named green/red carry it as foreground instead, which is
    // how diff has always read on a 16-color terminal.
    .diff_added    = Color::green(),
    .diff_removed  = Color::red(),
    .diff_changed  = Color::yellow(),

    .highlight     = Color::bright_blue(),
    .selection     = Color::blue(),
    .cursor        = Color::default_color(),
    .link          = Color::bright_cyan(),
    .placeholder   = Color::bright_black(),
    .shadow        = Color::default_color(),
    .overlay       = Color::default_color(),
};

// ============================================================================
// Does this theme own the canvas?
// ============================================================================
//
// The one question that separates `native` from every RGB scheme, and it is
// answered by DATA rather than by a name or a table index: a theme owns the
// canvas exactly when it states a real background.
//
// `native` sets `.background = default_color()`, meaning "whatever the user's
// terminal already is". There is nothing to paint, and painting anything
// would be a guess — the bug native exists to avoid. So the app fills
// nothing and the terminal shows through, including its own transparency
// and background image.
//
// A scheme like Dracula states `#282A36`. Half-applying it — Dracula's
// foregrounds over the user's own background — is what makes a "theme"
// feel broken: the hues were contrast-checked against THAT canvas, not
// against whatever is behind them. So a theme that names a background
// means it, and the host fills the frame with it.
//
// Hosts use this to decide whether to wrap their root element in a bgc():
//
//     Element root = build();
//     if (theme::owns_canvas(t)) root = std::move(root) | bgc(t.background);
//
[[nodiscard]] constexpr bool owns_canvas(const Theme& t) noexcept {
    return t.background.kind() != Color::Kind::Default;
}

// ── Categorical series colour ───────────────────────────────────────
//
// The hue for the i-th slice of a chart whose slices are NAMED THINGS
// rather than states — tools by call count, providers by spend, files by
// churn.
//
// This is a genuinely different question from "what colour is an error",
// and conflating the two is why hosts kept growing private RGB ramps: a
// status palette says green=good / red=bad, which is a lie when the slices
// are "read" and "write". But a private ramp is a palette the theme cannot
// see, so it stops following the user the moment they pick a scheme.
//
// Both concerns are satisfied by deriving the ramp FROM the theme's own
// role slots, in an order that alternates across the spectrum so adjacent
// slices contrast instead of walking through two neighbouring blues. The
// slots reused here (link/primary/warning/success/accent/info/error/
// secondary) are the eight the schemes keep maximally distinct, because
// they are the ones that must stay distinguishable as UI roles.
//
// `i` wraps, so a caller never has to bound it.
[[nodiscard]] constexpr Color series(const Theme& t, std::size_t i) noexcept {
    const Color ramp[] = {
        t.link, t.primary, t.warning, t.success,
        t.accent, t.info, t.error, t.secondary,
    };
    return ramp[i % (sizeof(ramp) / sizeof(ramp[0]))];
}

// The "none of the above" slice. A catch-all is the ABSENCE of a category,
// so giving it a category's colour makes it read as one more of them.
[[nodiscard]] constexpr Color series_other(const Theme& t) noexcept {
    return t.muted;
}

// ── live theme slot (declared above; defined here, now that native exists)
namespace detail {
inline std::atomic<const Theme*>& live_slot() noexcept {
    static std::atomic<const Theme*> t{&native};
    return t;
}
// Bumped by every set_live(). See live_epoch() / projected<P>().
inline std::atomic<unsigned>& epoch_slot() noexcept {
    static std::atomic<unsigned> e{0};
    return e;
}
}  // namespace detail

[[nodiscard]] inline const Theme& live() noexcept {
    return *detail::live_slot().load(std::memory_order_acquire);
}

/// How many times the live theme has been replaced.
///
/// The version a PROJECTED palette compares against to notice it is stale.
/// A counter rather than a pointer because the theme slot is assigned
/// THROUGH (`*slot = t`), so its address never moves and identity cannot
/// detect a swap — the bug that made StylePool's cache a permanent no-op.
[[nodiscard]] inline unsigned live_epoch() noexcept {
    return detail::epoch_slot().load(std::memory_order_acquire);
}

// ── Interning: the slot OWNS what it points at ──────────────────────────
//
// set_live used to store `&t` and rely on the caller to keep `t` alive
// forever. That contract was real — app_set_theme() routes through the
// Runtime's slot or a function-local static precisely to satisfy it — but
// it was unstated at the signature, so the obvious call
//
//     theme::set_live(Theme::derive(base, accent));   // temporary
//
// compiled, and left live() dereferencing a dead object on the very next
// paint. A borrow whose lifetime obligation is documented in the CALLER is
// not a contract, it is a convention; this one had exactly one honest
// implementation and any number of wrong ones.
//
// So the slot interns. A theme handed in is copied into storage that is
// never freed, and the pointer published to readers is into THAT copy. The
// caller's object is no longer load-bearing and may be a temporary, a
// stack local, or a member that outlives nothing.
//
// Never-freed is the same reasoning immortal_snapshot() states below: a
// concurrent reader may hold the previous pointer, and anything that frees
// hands the memory back to the allocator whose next write races that read.
// Dedup keeps the count at "distinct theme VALUES ever set" rather than
// "calls", which is what bounds it under a flapping auto-detect that
// oscillates between two themes forever (see app_set_theme's note on
// background detection flipping across an ssh hop).
namespace detail {

// Allocate an object that is meant to outlive the program.
//
// Two clients: the live-theme intern table just below, and the projection
// snapshots further down. The leak is the DESIGN, stated once here so
// neither has to re-argue it: a reader holding the previous pointer must
// keep reading a valid, unwritten object, and anything that frees hands the
// memory back to the allocator, whose next write into it races that reader.
// Measured -- a deque-backed version was still flagged by TSan for exactly
// this.
//
// But LSan cannot tell a deliberate immortal from a bug, and it was right to
// complain: every theme change left a snapshot unreachable at exit, so maya's
// sanitizer job reported 615 leaked allocations and had been red since the
// projection cache landed. A red CI that is red on purpose stops being read,
// which is the real cost -- it hid the MSVC break for six commits.
//
// __lsan_ignore_object() says "this one is intentional" at the allocation
// site, so a snapshot is exempt while an actual leak anywhere else still
// fails the build. Compiled out entirely when not under ASan.
template <class T, class... Args>
[[nodiscard]] T* immortal_snapshot(Args&&... args) {
    T* p = new T{std::forward<Args>(args)...};
#if defined(MAYA_HAS_LSAN)
    __lsan_ignore_object(p);
#endif
    return p;
}

inline std::mutex& intern_mu() noexcept { static std::mutex m; return m; }

// Append-only, and only ever appended to under intern_mu(). Readers never
// touch this vector — they read the atomic slot, which points into a
// stable heap object, not into the vector's buffer. That indirection is
// what lets the table grow (and reallocate) without disturbing a reader.
inline std::vector<const Theme*>& intern_table() {
    static std::vector<const Theme*> v;
    return v;
}

// The stable address for `t`'s VALUE. Returns the existing entry when this
// theme has been seen before, so N swaps between two themes allocate twice.
// Caller holds intern_mu().
[[nodiscard]] inline const Theme* intern_locked(const Theme& t) {
    auto& tab = intern_table();
    for (const Theme* p : tab)
        if (*p == t) return p;
    // native is the initial slot value and is never interned by the loop
    // above on first call; comparing against it here keeps the common
    // "reset to native" path from minting a duplicate of a static.
    if (t == native) return &native;
    const Theme* p = immortal_snapshot<Theme>(t);
    tab.push_back(p);
    return p;
}

}  // namespace detail

/// Install `t` as the live theme. Returns false — changing nothing — when
/// `t` leaves a slot unstated.
///
/// Totality is checked HERE because this is the one place a Theme that was
/// never a constant expression can enter the paint path. complete() is a
/// static_assert for the 57 built-in schemes and for anything constexpr,
/// but a theme parsed from a user config, or built field-by-field, or
/// derive()d at runtime reaches the slot without ever meeting that assert.
/// An Unset slot paints as "inherit" (ColorKind::Unset, color.hpp:492), so
/// the failure is a widget silently adopting the terminal's foreground
/// instead of its role colour — legible often enough to ship, wrong on
/// exactly the light-background terminal nobody tested.
///
/// Rejecting is better than clamping: a theme missing a slot is a caller
/// bug, and substituting native's answer for that one slot would produce a
/// half-themed surface that looks deliberate.
[[nodiscard]] inline bool try_set_live(const Theme& t) noexcept {
    if (!t.complete()) return false;
    // Theme first, THEN the epoch, with release ordering: a reader that sees
    // epoch N+1 sees the theme that produced it. That only holds if the two
    // stores of one writer can't interleave with another's (A stores its
    // theme, B stores its theme and bumps, A bumps: a reader of A's epoch may
    // read A's theme while B's is current, and cache a stale projection for
    // good). So writers take intern_mu() across the pair. Readers never lock.
    std::lock_guard lk(detail::intern_mu());
    const Theme* p = detail::intern_locked(t);
    detail::live_slot().store(p, std::memory_order_release);
    detail::epoch_slot().fetch_add(1, std::memory_order_release);
    return true;
}

/// Install `t` as the live theme, asserting totality.
///
/// The ergonomic form, for the callers that build a theme from a built-in
/// scheme or a derive() of one — where completeness is already a
/// static_assert and a runtime failure would mean the static_assert lied.
/// Hosts taking a theme from outside the program (a config file, a wire
/// message) should call try_set_live() and handle false.
inline void set_live(const Theme& t) noexcept {
    const bool ok = try_set_live(t);
    assert(ok && "theme::set_live: theme leaves a slot unstated — find it "
                 "with slot_field_name(*t.first_unset())");
    (void)ok;
}

/// Binding a temporary used to be the quiet way to get a dangling live
/// theme. Interning made it safe, so this no longer needs to be deleted —
/// `set_live(Theme::derive(base, fn))` is now correct, and the overload
/// exists only to say so where a reader would otherwise wonder.
inline void set_live(Theme&& t) noexcept { set_live(static_cast<const Theme&>(t)); }
[[nodiscard]] inline bool try_set_live(Theme&& t) noexcept {
    return try_set_live(static_cast<const Theme&>(t));
}

// ============================================================================
// Terminal colours — what the terminal itself reported at startup
// ============================================================================
// theme::native states no RGB: text and background are "the terminal's
// default" and hues are ANSI palette entries, so nothing can be mixed from
// them (tinted bands, panels, match highlights). At startup maya asks the
// terminal for its foreground, background and 16-colour palette (OSC 10,
// 11, 4) in the same round-trip it already makes. When the terminal
// answers, measure() turns those into real RGB; when it doesn't, measure()
// stays honest and returns the colour unmeasured.
struct TerminalColors {
    bool     have_fgbg = false;
    LitColor fg = LitColor::rgb(0, 0, 0), bg = LitColor::rgb(0, 0, 0);
    std::uint16_t have_palette = 0;           // bit i = palette[i] known
    LitColor palette[16]{};
    // Bumped on every change, so a theme completed against an older answer
    // (completed() memoises) is recomputed rather than served stale.
    std::uint32_t generation = 0;
};
namespace detail {
inline TerminalColors& terminal_colors_slot() noexcept {
    static TerminalColors tc;
    return tc;
}
}  // namespace detail

// Set once at startup, from the device's probe, before the first frame.
inline void set_terminal_colors(LitColor fg, LitColor bg) noexcept {
    auto& tc = detail::terminal_colors_slot();
    tc.fg = fg; tc.bg = bg; tc.have_fgbg = true; ++tc.generation;
}
inline void set_terminal_palette(int index, LitColor rgb) noexcept {
    if (index < 0 || index > 15) return;
    auto& tc = detail::terminal_colors_slot();
    tc.palette[index] = rgb;
    tc.have_palette = static_cast<std::uint16_t>(tc.have_palette | (1u << index));
    ++tc.generation;
}
// Forget everything the terminal reported (tests; a host that re-probes).
inline void clear_terminal_colors() noexcept {
    auto& tc = detail::terminal_colors_slot();
    const std::uint32_t g = tc.generation + 1;
    tc = TerminalColors{};
    tc.generation = g;
}
[[nodiscard]] inline const TerminalColors& terminal_colors() noexcept {
    return detail::terminal_colors_slot();
}

// `c` as real RGB, or `c` unchanged when that isn't known. `as_bg` picks
// which default a Default colour means (the canvas or the ink).
[[nodiscard]] inline LitColor measure(LitColor c, bool as_bg = false) noexcept {
    if (c.has_channels()) return c;
    const auto& tc = terminal_colors();
    if (c.kind() == ColorKind::Default)
        return tc.have_fgbg ? (as_bg ? tc.bg : tc.fg) : c;
    if (c.kind() == ColorKind::Named && c.index() < 16
        && (tc.have_palette & (1u << c.index())))
        return tc.palette[c.index()];
    return c;
}

// ============================================================================
// with_contrast_floor — lift a scheme's ink slots until they read
// ============================================================================
// Measured across the 615 bundled schemes: `primary`, `accent` and `error`
// fall under 4.5:1 against their own background in over a third of them,
// and `muted` under 3:1 in many. Everything coloured by those slots (links,
// headings, bullets, hints) was hard to read there, and fixing it one
// widget at a time never ends.
//
// This returns `t` with each ink slot moved in LIGHTNESS only (hue and
// saturation kept) until it reaches the floor against `background`: 4.5:1
// for the hue slots, 3.5:1 for the deliberately quiet ones (3:1 plus room
// for the tinted tool panel, which sits a shade off the background). A slot that
// already reads is untouched, and so is any slot or background that isn't
// an RGB colour (theme::native states none, so it comes back unchanged).
// Backgrounds, bands and the chip ink are not ink-on-canvas, so they are
// left alone.
namespace detail {
[[nodiscard]] inline double rel_lum(const LitColor& c) noexcept {
    if (!c.has_channels()) return 0.0;   // a slot or named colour has no RGB to weigh
    auto f = [](int v) {
        const double s = v / 255.0;
        return s <= 0.03928 ? s / 12.92 : std::pow((s + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * f(c.r()) + 0.7152 * f(c.g()) + 0.0722 * f(c.b());
}
[[nodiscard]] inline double contrast(const LitColor& a, const LitColor& b) noexcept {
    const double x = rel_lum(a), y = rel_lum(b);
    return (std::max(x, y) + 0.05) / (std::min(x, y) + 0.05);
}
// `fg` with its HSL lightness stepped away from `bg` until it reaches
// `target`, or as far as it can go.
[[nodiscard]] inline LitColor lift_to(LitColor fg, const LitColor& bg,
                                      double target) noexcept {
    if (!fg.has_channels() || !bg.has_channels()) return fg;
    if (contrast(fg, bg) >= target) return fg;
    const double r = fg.r() / 255.0, g = fg.g() / 255.0, b = fg.b() / 255.0;
    const double mx = std::max({r, g, b}), mn = std::min({r, g, b});
    double h = 0, s = 0, l = (mx + mn) / 2;
    if (mx != mn) {
        const double d = mx - mn;
        s = l > 0.5 ? d / (2 - mx - mn) : d / (mx + mn);
        if (mx == r)      h = (g - b) / d + (g < b ? 6 : 0);
        else if (mx == g) h = (b - r) / d + 2;
        else              h = (r - g) / d + 4;
        h /= 6;
    }
    auto hue = [](double p, double q, double t) {
        if (t < 0) t += 1;
        if (t > 1) t -= 1;
        if (t < 1.0 / 6) return p + (q - p) * 6 * t;
        if (t < 0.5)     return q;
        if (t < 2.0 / 3) return p + (q - p) * (2.0 / 3 - t) * 6;
        return p;
    };
    auto at = [&](double L) {
        auto byte = [](double v) {
            return static_cast<uint8_t>(std::clamp(v, 0.0, 1.0) * 255 + 0.5);
        };
        if (s == 0) return LitColor::rgb(byte(L), byte(L), byte(L));
        const double q = L < 0.5 ? L * (1 + s) : L + s - L * s;
        const double p = 2 * L - q;
        return LitColor::rgb(byte(hue(p, q, h + 1.0 / 3)), byte(hue(p, q, h)),
                             byte(hue(p, q, h - 1.0 / 3)));
    };
    // Walk both ways and keep whichever reaches the target first (or gets
    // closest). Usually that is away from the canvas, but on a mid-grey
    // canvas the far side can be the only one with room.
    auto walk = [&](bool up) {
        double L = l;
        LitColor best = fg;
        for (int i = 0; i < 50; ++i) {
            L = up ? std::min(1.0, L + 0.02) : std::max(0.0, L - 0.02);
            const LitColor c = at(L);
            if (contrast(c, bg) > contrast(best, bg)) best = c;
            if (contrast(c, bg) >= target || L <= 0.0 || L >= 1.0) break;
        }
        return best;
    };
    const LitColor away = walk(rel_lum(bg) < 0.18);
    if (contrast(away, bg) >= target) return away;
    const LitColor toward = walk(rel_lum(bg) >= 0.18);
    const LitColor best = contrast(toward, bg) > contrast(away, bg) ? toward : away;
    return contrast(best, bg) > contrast(fg, bg) ? best : fg;
}
}  // namespace detail

[[nodiscard]] inline Theme complete_theme(const Theme& in, double ink, double quiet) noexcept;

// ── native, on a terminal that answered ─────────────────────────────────
// Native names palette entries and trusts the user's palette to read on the
// user's background. Usually it does; but plenty of hand-made and imported
// palettes put bright-black (native's muted, placeholder and border) a
// hair off the background -- Neon Dusk's #383150 on #141221 is 1.5:1 -- and
// a few classic ones still ship #0000ee blue on black. Hints vanish, and
// worse, every card tint backs off to nothing (theme::tinted refuses to
// cost an ink contrast it never had), so filled panels disappear too.
//
// When the startup probe measured BOTH the background and the entry, an
// entry under its floor is replaced by an RGB ink: the entry's own hue at
// the nearest lightness that reads (oklab::ensure_contrast). Anything that
// already reads keeps its palette NAME, so a terminal that recolours live
// still recolours it; anything unmeasured stays named, because a guess is
// worse than the terminal's answer. Text and background stay Default
// (SGR 39/49): the user's own pair is never second-guessed.
//
// Floors are deliberately gentler than a scheme's, since this overrides
// the user's palette rather than completing ours:
//   hues (status, accent, link)      3.0:1  -- "large/bold UI text"
//   muted / placeholder              `quiet`, measured on the canvas AND a
//                                    tinted card, so panels can still tint
//   border                           2.0:1  -- structure, meant to be quiet
namespace detail {
inline void adapt_to_terminal(Theme& t, double ink, double quiet) noexcept {
    const TerminalColors& tc = terminal_colors();
    if (!tc.have_fgbg || !tc.bg.has_channels()) return;
    namespace ok = ::maya::oklab;
    const LitColor bg = tc.bg;
    const LitColor fg = tc.fg.has_channels() ? tc.fg : LitColor{};
    const bool have_fg = fg.has_channels();
    // A card on the fill shape is the canvas tinted ~11% toward an accent;
    // a step toward the ink stands in for it (and for the raised surface).
    const LitColor card = have_fg ? ok::mix(bg, fg, 0.12) : bg;

    // The measured RGB of a named slot, or nothing when it isn't one.
    auto measured = [&](const LitColor& c) -> std::optional<LitColor> {
        if (c.kind() != ColorKind::Named || c.index() >= 16) return std::nullopt;
        if (!(tc.have_palette & (1u << c.index()))) return std::nullopt;
        return tc.palette[c.index()];
    };
    auto lift = [&](LitColor& slot, std::initializer_list<LitColor> on, double floor) {
        const auto m = measured(slot);
        if (!m || !m->has_channels() || ok::min_contrast(*m, on) >= floor) return;
        slot = ok::ensure_contrast(*m, on, floor);
    };

    for (LitColor* c : {&t.primary, &t.secondary, &t.accent, &t.success, &t.error,
                        &t.warning, &t.info, &t.link, &t.highlight})
        lift(*c, {bg}, std::min(ink, 3.0));

    // Muted is quiet BY ROLE. An entry that is too dim is lifted, but if the
    // palette's bright-black is as loud as the text (some light schemes),
    // lifting can't make it quiet -- take a point between ink and canvas.
    for (LitColor* c : {&t.muted, &t.placeholder}) {
        const auto m = measured(*c);
        if (!m || !m->has_channels()) continue;
        const double ink_c = have_fg ? ok::contrast(fg, bg) : 21.0;
        if (ok::min_contrast(*m, {bg, card}) >= quiet && ok::contrast(*m, bg) < ink_c * 0.85)
            continue;   // reads, and stays quieter than the text
        LitColor from = *m;
        if (have_fg && ok::contrast(*m, bg) >= ink_c * 0.85) from = ok::mix(fg, bg, 0.45);
        *c = ok::ensure_contrast(from, {bg, card}, quiet);
    }
    lift(t.border, {bg}, 2.0);
}
}  // namespace detail

[[nodiscard]] inline Theme with_contrast_floor(const Theme& t,
                                               double ink   = 4.5,
                                               double quiet = 3.5) noexcept {
    return complete_theme(t, ink, quiet);
}

// ============================================================================
// complete_theme — every colour a UI draws, derived once, from the scheme
// ============================================================================
//
// A scheme states 23 colours: a palette (the terminal's 16) mapped to roles.
// Everything else the UI paints — the diff bands and the ink on them, syntax
// highlighting, raised cards and sunken wells — is DERIVED here, at publish
// time, once per theme. Widgets name a slot and never mix colours at paint.
// That is the design rule: one derivation, one place, checked.
//
// How it is derived, and why each choice:
//
//  * In OKLab (oklab.hpp), not sRGB/HSL. A mix stays on hue and moves
//    evenly; a lightness change looks the same weight for every hue.
//
//  * Contrast is GUARANTEED, not hoped for: each ink is lifted (same hue,
//    OKLCH lightness only) until it reaches its WCAG target against EVERY
//    surface it is drawn on — not just the canvas:
//
//        text, link, status hues     4.5:1 on background, surface, raised
//        muted / placeholder         3.0:1 on the same
//        diff ink                    4.5:1 on its band
//        syntax roles                4.5:1 on background and raised
//                                    (comments 3.0:1: quiet on purpose)
//
//  * Diffs keep their meaning (green added, red removed) in the theme's own
//    green and red: the band is the scheme's success / error washed onto
//    its background, the strong accent is the hue itself, the ink is the
//    theme text tinted toward the hue and lifted until it reads on the band.
//
//  * Syntax uses the whole palette like an editor theme: keyword accent,
//    function primary, type info, string success, number warning, operator
//    error, comment muted. If two roles land on the same colour (a scheme
//    with fewer distinct hues), the second is nudged in lightness so they
//    stay distinguishable.
//
// Native (no RGB anywhere) passes through untouched except for the derived
// block, which takes palette names: the terminal owns those colours.
//
// Idempotent: completing a completed theme changes nothing, so a host may
// publish the same scheme every frame and the no-op guard still holds.
[[nodiscard]] inline Theme complete_theme(const Theme& in, double ink, double quiet) noexcept {
    Theme t = in;
    const LitColor bg = t.background;
    const bool rgb = bg.has_channels() && t.text.has_channels();

    if (!rgb) {
        // The terminal's own palette: name, never compute -- unless the
        // terminal told us its colours and a named ink doesn't read on them.
        detail::adapt_to_terminal(t, ink, quiet);
        auto keep = [](LitColor& slot, LitColor v) { if (!slot.is_set()) slot = v; };
        keep(t.diff_added_text, t.text);     keep(t.diff_removed_text, t.text);
        keep(t.diff_changed_text, t.text);
        keep(t.diff_added_strong, t.success); keep(t.diff_removed_strong, t.error);
        keep(t.syn_keyword, t.accent);  keep(t.syn_string, t.success);
        keep(t.syn_number, t.warning);  keep(t.syn_comment, t.muted);
        keep(t.syn_function, t.primary); keep(t.syn_type, t.info);
        keep(t.syn_constant, t.warning); keep(t.syn_operator, t.error);
        keep(t.syn_punctuation, t.muted);
        keep(t.raised, t.surface);      keep(t.sunken, t.background);
        return t;
    }
    if (in.derived()) return in;   // already complete: idempotent

    namespace ok = ::maya::oklab;
    const bool light = ok::lightness(bg) > 0.6;
    // Surfaces: a step off the canvas each way, in perceptual lightness.
    const LitColor surface = t.surface.has_channels() ? LitColor{t.surface} : ok::mix(bg, t.text, 0.06);
    t.raised = ok::mix(bg, t.text, light ? 0.05 : 0.08);
    t.sunken = ok::mix(bg, LitColor::rgb(0, 0, 0), light ? 0.04 : 0.25);
    const auto surfaces = {bg, surface, LitColor{t.raised}};

    // Chrome ink: readable on every surface it sits on.
    for (LitColor* c : {&t.text, &t.primary, &t.secondary, &t.accent, &t.success,
                        &t.warning, &t.error, &t.info, &t.link})
        *c = ok::ensure_contrast(*c, surfaces, ink);
    // Muted is quiet BY ROLE: it must sit between the text and the canvas.
    // Some schemes map bright-black to something louder than their text
    // (Atom One Light's is pure black under #2a2c33 text); there, hints and
    // comments would shout. Take the point 45% of the way to the canvas.
    for (LitColor* c : {&t.muted, &t.placeholder})
        if (ok::contrast(*c, bg) >= ok::contrast(t.text, bg) * 0.85)
            *c = ok::mix(t.text, bg, 0.45);
    for (LitColor* c : {&t.muted, &t.placeholder})
        *c = ok::ensure_contrast(*c, surfaces, quiet);

    // Diffs: the scheme's own green/red, on its own canvas.
    const double wash = light ? 0.16 : 0.22;
    auto band = [&](LitColor authored, LitColor hue) {
        // Respect a band the scheme stated, unless it reads as no band at all.
        if (authored.has_channels() && ok::contrast(authored, bg) >= 1.08
            && ok::contrast(authored, bg) <= 2.2)
            return authored;
        return ok::mix(bg, hue, wash);
    };
    t.diff_added   = band(in.diff_added, t.success);
    t.diff_removed = band(in.diff_removed, t.error);
    t.diff_changed = band(in.diff_changed, t.info);
    t.diff_added_text   = ok::ensure_contrast(ok::mix(t.text, t.success, 0.20), {t.diff_added}, ink);
    t.diff_removed_text = ok::ensure_contrast(ok::mix(t.text, t.error, 0.20), {t.diff_removed}, ink);
    t.diff_changed_text = ok::ensure_contrast(ok::mix(t.text, t.info, 0.20), {t.diff_changed}, ink);
    // Strong accents (the +/- rail, emphasised words): the hue itself,
    // readable on its band and on the canvas.
    t.diff_added_strong   = ok::ensure_contrast(t.success, {t.diff_added, bg}, 3.0);
    t.diff_removed_strong = ok::ensure_contrast(t.error,   {t.diff_removed, bg}, 3.0);

    // Syntax: the palette, spread like an editor theme, each role readable
    // and kept apart from the roles before it.
    struct Role { LitColor* slot; LitColor from; double target; };
    Role roles[] = {
        {&t.syn_keyword,     t.accent,  ink},  {&t.syn_function, t.primary, ink},
        {&t.syn_type,        t.info,    ink},  {&t.syn_string,   t.success, ink},
        {&t.syn_number,      t.warning, ink},  {&t.syn_constant, t.warning, ink},
        {&t.syn_operator,    t.error,   ink},  {&t.syn_comment,  t.muted,   quiet},
        {&t.syn_punctuation, ok::mix(t.text, bg, 0.30), quiet},
    };
    const auto code_bgs = {bg, LitColor{t.raised}};
    std::size_t placed = 0;
    for (auto& r : roles) {
        LitColor c = ok::ensure_contrast(r.from, code_bgs, r.target);
        // Constant may share number's hue by design; everything else that
        // collides with an earlier role is nudged so the two stay apart.
        const bool may_share = r.slot == &t.syn_constant;
        for (std::size_t j = 0; j < placed && !may_share; ++j) {
            const ok::Lab a = ok::to_lab(c), b = ok::to_lab(*roles[j].slot);
            const double de = std::hypot(a.L - b.L, a.a - b.a, a.b - b.b);
            if (de < 0.04) {
                const ok::LCh l = ok::to_lch(a);
                c = ok::ensure_contrast(ok::at_lightness(l, l.L + (light ? -0.12 : 0.12)),
                                        code_bgs, r.target);
            }
        }
        *r.slot = c;
        ++placed;
    }
    return t;
}

inline constexpr double kInkContrast = 4.5, kQuietContrast = 3.0;
[[nodiscard]] inline Theme complete_theme(const Theme& in) noexcept {
    return complete_theme(in, kInkContrast, kQuietContrast);
}

// A hue-tinted surface for the live theme: `base` (a slot or colour) moved
// toward `hue` by up to `t` in OKLab, backing off so the theme's text still
// reads 4.5:1 and its muted ink 3:1 on it. nullopt when the colours can't
// be measured (native without a reported background): there is nothing to
// tint, and the caller draws its untinted fallback.
//
// Every tinted panel, band, card fill and well goes through here, so the
// contrast guarantee covers them too (tests/theme_contract_test.cpp).
[[nodiscard]] inline std::optional<Color> tinted(Color base, Color hue, double t) noexcept {
    const Theme& th = live();
    const LitColor b = measure(th.resolve(base), /*as_bg=*/true);
    const LitColor h = measure(th.resolve(hue));
    if (b.kind() != ColorKind::Rgb || h.kind() != ColorKind::Rgb) return std::nullopt;
    const LitColor tx = measure(th.resolve(Color::slot(ThemeSlot::Text)));
    const LitColor mu = measure(th.resolve(Color::slot(ThemeSlot::Muted)));
    LitColor c = oklab::tint(b, h, t, {tx}, kInkContrast);
    // Muted ink has a lower bar; only back off further if it would drop under it.
    if (mu.kind() == ColorKind::Rgb && oklab::contrast(mu, c) < std::min(kQuietContrast, oklab::contrast(mu, b)))
        c = oklab::tint(b, h, t, {mu}, kQuietContrast);
    return Color::rgb(c.r(), c.g(), c.b());
}

// complete_theme, memoised on the source theme's value. Hosts publish the
// theme every frame (that is how `auto` follows a tmux detach); completing
// is ~10k OKLab conversions, so the answer for the last source is kept.
// Guarded by the intern mutex: publishing may come from any thread. Native
// adapts to what the terminal reported, so the key includes that answer's
// generation: a probe landing after the first frame re-completes.
[[nodiscard]] inline Theme completed(const Theme& in) {
    static Theme last_in{}, last_out{};
    static std::uint32_t last_gen = 0;
    static bool have = false;
    const std::lock_guard lk{detail::intern_mu()};
    const std::uint32_t gen = terminal_colors().generation;
    if (!have || !(last_in == in) || last_gen != gen) {
        last_in = in;
        last_gen = gen;
        last_out = complete_theme(in);
        have = true;
    }
    return last_out;
}

// ============================================================================
// projected<P> — a palette DERIVED from the theme, never pushed to
// ============================================================================
// Some subsystems cannot read the Theme per-use: markdown keeps a flat
// palette because its render path is hot and its parse worker runs
// off-thread with no way to reach a Theme. Those projections have to be
// re-derived when the theme changes.
//
// The old answer was a push: on_theme_changed(fn), with each subsystem
// registering once. That works only if everyone remembers — and the one
// that forgot (markdown) was invisible until a user reported half-themed
// output, because a projection that never re-derives looks exactly like a
// projection whose theme never changed.
//
// So the dependency is inverted: deriving IS the read path. A projection
// states how to compute itself, and asking for it checks the epoch first.
// A subsystem that "forgets to subscribe" is not expressible, because there
// is no subscription — the only way to read is the way that refreshes.
//
//     struct MyPalette {
//         using type = MyColors;
//         static type project(const Theme& t) { return {...}; }
//     };
//     const MyColors& c = theme::projected<MyPalette>();
//
// Cost in the steady state is one acquire load and one integer compare.
template <class P>
concept Projection = requires (const Theme& t) {
    typename P::type;
    { P::project(t) } -> std::same_as<typename P::type>;
    requires std::equality_comparable<typename P::type>;
};

namespace detail {

// Per-projection state. Snapshots are append-only and NEVER freed: a reader
// holding the previous pointer must keep reading a valid, UNWRITTEN object,
// and any container that frees hands the memory back to the allocator, whose
// write into it races that reader. (Measured — a deque-backed version was
// still flagged by TSan for exactly this.) The cost is bounded by how many
// times a human changes theme in one session.
template <Projection P>
struct ProjectionState {
    static std::mutex& mu() { static std::mutex m; return m; }
    static std::atomic<const typename P::type*>& slot() {
        static std::atomic<const typename P::type*> s{
            immortal_snapshot<typename P::type>(P::project(live()))};
        return s;
    }
    static std::atomic<unsigned>& seen() {
        // No epoch is ever ~0u, so the first projected() re-derives. Starting
        // at live_epoch() let a theme change between this and slot()'s init
        // cache the old projection under the new epoch, for good.
        static std::atomic<unsigned> e{~0u};
        return e;
    }
};

}  // namespace detail

/// The projection of the live theme. Re-derives itself if the theme moved.
template <Projection P>
[[nodiscard]] const typename P::type& projected() {
    using S = detail::ProjectionState<P>;
    auto& slot = S::slot();          // forces init before the epoch compare
    const unsigned now = live_epoch();
    if (S::seen().load(std::memory_order_acquire) != now) {
        // Serialises re-derivers against each other. Readers in the common
        // case never reach here.
        std::lock_guard lk(S::mu());
        if (S::seen().load(std::memory_order_relaxed) != now) {
            auto next = P::project(live());
            // Only publish a new snapshot when the VALUE actually moved.
            // Hosts re-publish the same theme every frame (that is how
            // `auto` follows a tmux detach), and two different themes can
            // project to the same palette; neither should leak a snapshot.
            if (!(*slot.load(std::memory_order_relaxed) == next))
                slot.store(detail::immortal_snapshot<typename P::type>(std::move(next)),
                           std::memory_order_release);
            S::seen().store(now, std::memory_order_release);
        }
    }
    return *slot.load(std::memory_order_acquire);
}

/// Force a projection to a value the theme did not produce.
///
/// For a host that wants an explicit palette rather than a derived one. It
/// stands until the next theme change, which re-derives — the theme is the
/// source of truth, and an override is a deliberate exception to it.
template <Projection P>
void override_projection(const typename P::type& v) {
    using S = detail::ProjectionState<P>;
    auto& slot = S::slot();
    std::lock_guard lk(S::mu());
    if (!(*slot.load(std::memory_order_relaxed) == v))
        slot.store(detail::immortal_snapshot<typename P::type>(v),
                   std::memory_order_release);
    S::seen().store(live_epoch(), std::memory_order_release);
}

// ── Is this colour already the muted ink? ───────────────────────────────
//
// Several widgets dim a colour to recede it, but must NOT dim one that is
// already the muted tone — double-dimming sinks it into the background.
// Six of them had grown the same private check against literal
// bright_black, which stopped being true the moment configs carried the
// Muted slot instead. One definition, asked on the far side of the theme.
//
// The kind-by-kind comparison this used to do is gone: resolve() maps both
// sides into LitColor, where equality is just equality. That is the shape of
// the welcome-screen bug too (comparing before resolving), and it cannot be
// written here any more — Color has no channels to compare.
[[nodiscard]] inline bool is_muted(const Color& c) noexcept {
    const Theme& t = live();
    return t.resolve(c) == t.muted;
}

// ============================================================================
// Capability detection
// ============================================================================
//
// What a terminal can RENDER, decided before the first colored byte. The
// order is the one every mature TUI converges on, and each step is a signal
// the user or their terminal actually set — never a guess from TERM alone.

enum class ColorTier : std::uint8_t {
    Mono,        // no color at all
    Ansi16,      // 30-37 / 90-97
    Ansi256,     // 38;5;n
    TrueColor,   // 38;2;r;g;b
};

namespace detail {

[[nodiscard]] inline bool env_set(const char* k) {
    const char* v = std::getenv(k);
    return v != nullptr && *v != '\0';
}

[[nodiscard]] inline std::string_view env_or(const char* k, std::string_view d = {}) {
    const char* v = std::getenv(k);
    return (v && *v) ? std::string_view{v} : d;
}

[[nodiscard]] inline bool contains(std::string_view h, std::string_view n) {
    return h.find(n) != std::string_view::npos;
}

[[nodiscard]] inline bool starts_with(std::string_view h, std::string_view n) {
    return h.size() >= n.size() && h.substr(0, n.size()) == n;
}

// Terminals that ARE truecolor but only say so via COLORTERM — which ssh
// does not forward (it is not in most sshd AcceptEnv lists) while TERM is.
// Over ssh the escape bytes are interpreted by the LOCAL terminal, so when
// TERM names one of these, emitting 38;2 is always right. Without this a
// remote session silently drops to 16 colours and vivid RGB row bands
// quantise into garish solid blocks.
inline constexpr std::string_view kTrueColorTerms[] = {
    "kitty", "ghostty", "wezterm", "alacritty", "foot",
    "iterm",  "konsole", "contour", "rio",
};

// Host applications that set their own marker instead of COLORTERM.
// Checked only as a LAST resort before the TERM heuristics, because a
// program name is weaker evidence than a capability claim.
[[nodiscard]] inline bool truecolor_host() {
    // Windows Terminal and ConEmu both do 24-bit and neither reliably
    // sets COLORTERM.
    if (env_set("WT_SESSION")) return true;
    if (env_or("ConEmuANSI") == "ON") return true;
    const std::string_view tp = env_or("TERM_PROGRAM");
    // Apple Terminal is deliberately ABSENT: it is 256-colour only, and
    // claiming truecolor there produces visibly wrong hues.
    return tp == "iTerm.app" || tp == "WezTerm" || tp == "ghostty"
        || tp == "vscode"    || tp == "Hyper"   || tp == "rio";
}

}  // namespace detail

// Detect what the terminal can render.
//
//   `tty` is whether stdout is a terminal; a redirect gets Mono so a piped
//   log is plain text rather than escape soup. The caller supplies it
//   because maya's platform layer owns that question.
// ── Is this terminal incapable of ANSI at all? ─────────────────────────
//
// `TERM=dumb` is the one value with a precise, non-negotiable meaning: no
// escape sequences. Not "no colour" — no cursor addressing, no DEC private
// modes, nothing. It is what a user sets when they want plain text, and
// what a CI log or a `TERM=dumb make` invocation reports.
//
// Checked in ONE place, because it used to be checked in exactly one place
// and that place was the COLOUR tier — so agentty honoured it for colour
// and then emitted cursor hides and mode switches anyway (issue #37: "I
// found agentty doesn't respect TERM"). A capability question needs one
// answer every layer can ask, not a per-layer opinion.
[[nodiscard]] inline bool terminal_is_dumb() {
    return detail::env_or("TERM") == "dumb";
}

[[nodiscard]] inline ColorTier detect_tier(bool tty) {
    using namespace detail;

    // ── 0. Explicit override ────────────────────────────────────────
    // Above even NO_COLOR, because it is the escape hatch for the case
    // detection cannot win: truecolor passthrough inside tmux, a terminal
    // nobody has heard of, or a test that needs a fixed answer.
    const std::string_view forced_tier = env_or("MAYA_COLOR");
    if (forced_tier == "truecolor" || forced_tier == "24bit"
        || forced_tier == "3")                    return ColorTier::TrueColor;
    if (forced_tier == "256" || forced_tier == "2") return ColorTier::Ansi256;
    if (forced_tier == "16" || forced_tier == "basic"
        || forced_tier == "1")                    return ColorTier::Ansi16;
    if (forced_tier == "none" || forced_tier == "mono"
        || forced_tier == "0")                    return ColorTier::Mono;
    // "auto" or anything unrecognised falls through to detection.

    // ── 1. NO_COLOR ─────────────────────────────────────────────
    // Any non-empty value disables colour (no-color.org). An EMPTY value is
    // treated as unset, which the standard is explicit about — `NO_COLOR= cmd`
    // must still be colourful. env_set() already encodes that.
    if (env_set("NO_COLOR")) return ColorTier::Mono;

    // ── 2. CLICOLOR_FORCE / the tty test ──────────────────────────────
    // A redirect gets Mono so a piped log is text, not escape soup;
    // CLICOLOR_FORCE exists precisely to override that for CI and pagers.
    const bool forced = env_set("CLICOLOR_FORCE")
                        && env_or("CLICOLOR_FORCE") != "0";

    const std::string_view term = env_or("TERM");
    if (term == "dumb") return ColorTier::Mono;   // see terminal_is_dumb()

    // A host that NAMES ITSELF outranks the handle probe.
    //
    // `tty` is a property of a file descriptor; "I am Windows Terminal" is a
    // property of the thing drawing the pixels, and the second is what the
    // colour question is actually about. They disagree exactly where the
    // handle is a VT pipe rather than a console object -- mintty, Git Bash,
    // Cygwin, ConPTY -- and when they do, the descriptor is the one that is
    // wrong. Ordering the probe first is what made a self-identified
    // truecolor terminal answer Mono, collapsing every theme to native and
    // dropping diff bands to plain text.
    //
    // is_tty() now understands VT pipes too, so this is belt AND braces: the
    // tier survives even where the handle cannot be classified at all.
    const bool self_identified = truecolor_host();
    if (!tty && !forced && !self_identified) return ColorTier::Mono;

    // ── 3. COLORTERM ── the terminal's own capability claim ───────────────
    const std::string_view ct = env_or("COLORTERM");
    if (ct == "truecolor" || ct == "24bit") return ColorTier::TrueColor;

    // ── 4. TERM conventions, most specific first ───────────────────────
    if (contains(term, "direct")) return ColorTier::TrueColor;

    // Named truecolor terminals. This is the ssh case: COLORTERM does not
    // survive the hop, TERM does, and the bytes are drawn by the local
    // terminal either way.
    for (const std::string_view name : kTrueColorTerms)
        if (contains(term, name)) return ColorTier::TrueColor;

    // ── 5. Host-application markers ─────────────────────────────────
    // Weaker evidence than a capability CLAIM (COLORTERM/TERM name it
    // outright), so it sits below both -- but computed up at step 2,
    // because it also decides whether a non-console handle is a terminal
    // at all.
    if (self_identified) return ColorTier::TrueColor;

    if (contains(term, "256color")) return ColorTier::Ansi256;
    if (term.empty()) {
#if MAYA_OS_WINDOWS
        // A native Windows console (cmd.exe / PowerShell under conhost) leaves
        // TERM unset, yet modern conhost — Win10 1607+, which maya's Win32
        // backend already requires and switches into ENABLE_VIRTUAL_TERMINAL_
        // PROCESSING — renders 24-bit colour. Reaching here means a real
        // console: a redirect with no host marker already returned Mono at the
        // handle-probe gate above, and every self-identifying host (WT_SESSION,
        // ConEmu, TERM_PROGRAM) returned TrueColor earlier. So the correct
        // answer is TrueColor, not the POSIX "empty TERM = not a terminal"
        // Mono that left agentty monochrome in plain cmd/PowerShell.
        return ColorTier::TrueColor;
#else
        return ColorTier::Mono;
#endif
    }

    // ── 6. The xterm/screen/tmux family ───────────────────────────────
    // Real xterm has done 256 colours for two decades, and screen and tmux
    // both pass 38;5 through. Calling these Ansi16 was the harmful default:
    // indexed SGR is universally safe here, and quantising to sixteen makes
    // tuned greys and dark tints collapse into primaries.
    if (starts_with(term, "xterm") || starts_with(term, "screen")
        || starts_with(term, "tmux")  || starts_with(term, "rxvt")
        || starts_with(term, "vte")   || starts_with(term, "linux"))
        return ColorTier::Ansi256;

    // 7. Anything else that looks like a terminal gets the sixteen colours
    //    every terminal has had since the VT100's descendants.
    return ColorTier::Ansi16;
}

// ============================================================================
// Background polarity
// ============================================================================
//
// Whether the terminal is light or dark. This is ONLY needed to pick a
// default named scheme — theme::native does not care, which is the point of
// it. Detection is deliberately conservative: it reports Unknown rather than
// guess, because a wrong guess here is the bug that makes a TUI unreadable.

enum class Polarity : std::uint8_t { Unknown, Dark, Light };

// COLORFGBG is set by rxvt, urxvt, konsole and a few others: "fg;bg" or
// "fg;default;bg", where the background field is an ANSI index. 0-6 and 8
// are dark; 7 and 15 are the light greys.
//
// This is the cheap signal and it never blocks. The authoritative one is an
// OSC 11 query, which costs a round trip and raw mode — maya does not do it
// here because a library must not steal the terminal mid-render; a host that
// wants it should query at startup and pass the answer to set_polarity().
[[nodiscard]] inline Polarity detect_polarity() {
    const std::string_view v = detail::env_or("COLORFGBG");
    if (v.empty()) return Polarity::Unknown;
    const auto last = v.find_last_of(';');
    if (last == std::string_view::npos) return Polarity::Unknown;
    const std::string_view bg = v.substr(last + 1);
    if (bg.empty()) return Polarity::Unknown;
    // A single index. Anything non-numeric ("default") tells us nothing.
    int n = 0;
    for (const char c : bg) {
        if (c < '0' || c > '9') return Polarity::Unknown;
        n = n * 10 + (c - '0');
    }
    return (n == 7 || n == 15) ? Polarity::Light : Polarity::Dark;
}

}  // namespace theme

// ============================================================================
// Install the live resolver into the style layer
// ============================================================================
// style.hpp declares live_color_resolver() and cannot fill it: it sits BELOW
// this header and has never heard of a Theme. Here the live theme is
// reachable, so the hook is installed at static-init — the dependency is
// inverted rather than the layering broken, and Style::to_sgr() keeps its
// convenient zero-argument spelling without style.hpp learning about themes.
namespace detail {
inline const bool kResolverInstalled = [] {
    live_color_resolver() = [](Color c) noexcept -> LitColor {
        return theme::live().resolve(c);
    };
    return true;
}();
}  // namespace detail

// ── The diff palette ───────────────────────────────────────────────
//
// Green means added and red means removed: forty years of muscle memory,
// the same in `git diff`, GitHub and every review tool. So a diff keeps its
// meaning under every theme -- but it takes its green and red FROM the
// theme, as theme SLOTS, so it follows a theme switch the instant it
// happens, cards already on screen included (slots resolve at paint):
//
//   band       DiffAdded / DiffRemoved -- the scheme's own green / red
//              washed over its own background (gen_themes.py)
//   code ink   Text, which the scheme already made readable on that
//              background, and the band is only a light wash of it
//   emphasis   Success / Error: changed words in the scheme's green / red
//   rail       a solid Success / Error gutter with Background-coloured
//              numbers, so the side of the change reads at a glance
//   hunk       DiffChanged band, Info ink
//
// Gruvbox diffs are gruvbox green, Dracula's are Dracula green, a light
// theme gets pale bands with dark ink. Under theme::native, the terminal's
// own green and red (see native_inks below): no fixed colour of maya's is
// ever painted.
//
// Bands only when the terminal has 256+ colours (ToolBodyPreview::
// diff_bands_ok); below that a diff is green / red text.
namespace diff_palette {
namespace detail {

enum class Ink : std::uint8_t {
    add_bg, add_rail, add_fg, add_fg_hi,
    rem_bg, rem_rail, rem_fg, rem_fg_hi,
    hunk_bg, hunk_fg, hit_fg,
};

// The slot each role takes from a theme that states real colours. Every one
// is filled and contrast-checked by theme::complete_theme.
inline constexpr ThemeSlot kSlot[] = {
    ThemeSlot::DiffAdded,   ThemeSlot::DiffAddedStrong,   ThemeSlot::DiffAddedText,   ThemeSlot::DiffAddedStrong,
    ThemeSlot::DiffRemoved, ThemeSlot::DiffRemovedStrong, ThemeSlot::DiffRemovedText, ThemeSlot::DiffRemovedStrong,
    ThemeSlot::DiffChanged, ThemeSlot::DiffChangedText,   ThemeSlot::Text,
};

// Does the live theme state real colours for the slots a diff uses?
// (theme::native does not; every generated scheme does.)
[[nodiscard]] inline bool theme_has_rgb() noexcept {
    const Theme& th = theme::live();
    for (auto s : {ThemeSlot::DiffAdded, ThemeSlot::DiffRemoved, ThemeSlot::Text,
                   ThemeSlot::Success, ThemeSlot::Error, ThemeSlot::Background})
        if (!th.resolve(Color::slot(s)).has_channels()) return false;
    return true;
}

// Under native (no RGB in the theme), the terminal's OWN colours:
//
//  * If the terminal reported its palette at startup (OSC 10/11/4, which
//    most modern terminals answer), the bands are computed exactly like a
//    scheme's, from its reported background, green, red and blue, in OKLab,
//    with the ink lifted until it reads on the band.
//  * If it did not, no band at all: added and removed lines are drawn in
//    the palette's green and red (ANSI 32/31), whose real values only the
//    terminal knows and which the user's palette already made readable.
//
// Either way no colour of ours is imposed on a native user.
struct NativeInks { bool ok = false; Color c[11] = {}; };

[[nodiscard]] inline NativeInks native_inks() noexcept {
    const LitColor bg  = theme::measure(LitColor{Color::default_color()}, /*as_bg=*/true);
    const LitColor fg  = theme::measure(LitColor{Color::default_color()});
    const LitColor grn = theme::measure(LitColor{Color::green()});
    const LitColor red = theme::measure(LitColor{Color::red()});
    const LitColor blu = theme::measure(LitColor{Color::blue()});
    NativeInks n;
    for (const LitColor& c : {bg, fg, grn, red, blu})
        if (c.kind() != ColorKind::Rgb) return n;
    // Recompute only when the reported colours change.
    static LitColor key[5]{};
    static NativeInks cached;
    const std::lock_guard lk{theme::detail::intern_mu()};
    const LitColor now[5] = {bg, fg, grn, red, blu};
    if (cached.ok && std::equal(std::begin(now), std::end(now), std::begin(key))) return cached;
    std::copy(std::begin(now), std::end(now), std::begin(key));
    namespace ok = ::maya::oklab;
    const bool light = ok::lightness(bg) > 0.6;
    const double wash = light ? 0.16 : 0.22;
    auto rgb = [](LitColor l) { return Color::rgb(l.r(), l.g(), l.b()); };
    auto side = [&](LitColor hue, int at) {
        const LitColor band = ok::mix(bg, hue, wash);
        n.c[at + 0] = rgb(band);
        n.c[at + 1] = rgb(ok::ensure_contrast(hue, {band, bg}, 3.0));                // rail
        n.c[at + 2] = rgb(ok::ensure_contrast(ok::mix(fg, hue, 0.20), {band}, 4.5)); // ink
        n.c[at + 3] = rgb(ok::ensure_contrast(hue, {band, bg}, 3.0));                // strong
    };
    side(grn, 0);
    side(red, 4);
    const LitColor hb = ok::mix(bg, blu, wash);
    n.c[8]  = rgb(hb);
    n.c[9]  = rgb(ok::ensure_contrast(ok::mix(fg, blu, 0.20), {hb}, 4.5));
    n.c[10] = rgb(fg);
    n.ok = true;
    cached = n;
    return n;
}

// The palette's own names, for a terminal that reported nothing: bands
// become the terminal background (no band), ink its green / red / blue.
inline constexpr ThemeSlot kNativeSlot[] = {
    ThemeSlot::Background, ThemeSlot::Success, ThemeSlot::Success, ThemeSlot::Success,
    ThemeSlot::Background, ThemeSlot::Error,   ThemeSlot::Error,   ThemeSlot::Error,
    ThemeSlot::Background, ThemeSlot::Info,    ThemeSlot::Text,
};

[[nodiscard]] inline Color derive(Ink which) noexcept {
    const auto i = static_cast<std::size_t>(which);
    if (theme_has_rgb()) return Color::slot(kSlot[i]);
    if (const auto n = native_inks(); n.ok) return n.c[i];
    return Color::slot(kNativeSlot[i]);
}

// The rail's numbers sit on a solid Success / Error gutter: they take the
// background colour (InverseText) under a real theme. Under native with a
// reported palette, the terminal's background; without one there is no
// solid rail, so the numbers are the hue itself.
[[nodiscard]] inline Color rail_ink(bool add) noexcept {
    if (theme_has_rgb()) return Color::slot(ThemeSlot::InverseText);
    if (const auto n = native_inks(); n.ok) {
        // ok means every reported colour was Rgb; say so where it's read.
        const LitColor bg = theme::measure(LitColor{Color::default_color()}, true);
        if (bg.has_channels()) return Color::rgb(bg.r(), bg.g(), bg.b());
    }
    return Color::slot(add ? ThemeSlot::Success : ThemeSlot::Error);
}

// Reads like a Color where a Color is expected (with_fg, with_bg, a
// default argument), computed from the theme live at that moment.
struct DiffInk {
    Ink which;
    [[nodiscard]] operator Color() const noexcept { return derive(which); }
    [[nodiscard]] Color get() const noexcept { return derive(which); }
};

}  // namespace detail

inline constexpr detail::DiffInk add_bg    {detail::Ink::add_bg};
inline constexpr detail::DiffInk add_rail  {detail::Ink::add_rail};
inline constexpr detail::DiffInk add_fg    {detail::Ink::add_fg};
inline constexpr detail::DiffInk add_fg_hi {detail::Ink::add_fg_hi};

inline constexpr detail::DiffInk rem_bg    {detail::Ink::rem_bg};
inline constexpr detail::DiffInk rem_rail  {detail::Ink::rem_rail};
inline constexpr detail::DiffInk rem_fg    {detail::Ink::rem_fg};
inline constexpr detail::DiffInk rem_fg_hi {detail::Ink::rem_fg_hi};

inline constexpr detail::DiffInk hunk_bg   {detail::Ink::hunk_bg};
inline constexpr detail::DiffInk hunk_fg   {detail::Ink::hunk_fg};
// A search hit on either band: brighter than both *_fg_hi.
inline constexpr detail::DiffInk hit_fg    {detail::Ink::hit_fg};
}  // namespace diff_palette

}  // namespace maya
