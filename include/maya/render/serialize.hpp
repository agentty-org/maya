#pragma once
// maya::render::serialize - Canvas serialization for inline rendering
//
// Converts canvas cells into an ANSI byte stream for terminal output.
// Used by both the one-shot `serialize()` (full canvas dump) and the
// stateful `compose_inline_frame()` (differential row update for
// Claude-Code-style inline progress output).
//
// The inline renderer keeps a cached copy of the last-rendered cells
// in `InlineFrameState`. Each frame, it compares the new canvas row-by-
// row using `simd::bulk_eq` (exact 64-bit-packed cell comparison — no
// hash collisions) to find the first row that actually changed, then
// rewrites only that row and everything below it. Rows still on-screen
// are overwritten in place; rows that scrolled into history stay put.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "canvas.hpp"
#include "../platform/io.hpp"

namespace maya {

/// Find the last non-empty row in a canvas (1-based height).
/// Returns the number of rows that contain visible content.
int content_height(const Canvas& canvas) noexcept;

// ============================================================================
// ContentRows — derivation witness for the row count passed to compose
// ============================================================================
//
// Part of the Witness Chain (see docs/internals/witness-chain.md).
//
// Theorem T2 (no-corruption) requires that compose_inline_frame's
// per-row emit loop walks exactly the rows the canvas painted — no
// fewer (missed cells), no more (serialising stale cells from prior
// frames into the live frame). The runtime check
// `content_rows == canvas.max_content_row() + 1` enforces this only
// when MAYA_DEBUG_SHADOW_VERIFY is defined; otherwise the precondition
// is a comment.
//
// ContentRows lifts the precondition into the type system. It is a
// thin wrapper around `int` with a private constructor; the only
// producer is `content_rows(canvas)` below. A future overload of
// `compose_inline_frame` taking ContentRows instead of `int` will
// reject every call site that derives the row count from anywhere
// other than the canvas — layout-computed heights, hard-coded
// constants, off-by-one arithmetic on prev_rows, etc.
//
// The bound canvas pointer carries provenance for debug builds: if a
// caller computes ContentRows from canvas A and passes it to compose
// alongside canvas B, the runtime `assert` catches the mix-up. The
// pointer is intentionally not part of the type's identity (no
// templating on canvas address); doing so would force every call site
// to be templated for no real safety benefit — the *intent* of the
// type is to make "derive from the wrong source" uncompilable, and
// the single-producer rule is what delivers that.

class [[nodiscard("ContentRows is the typed witness that the row count came from the canvas about to be painted — dropping it forces another canvas walk to recompute")]] ContentRows {
public:
    [[nodiscard]] constexpr int value() const noexcept { return rows_; }

    /// Debug-only provenance check. compose_inline_frame asserts this
    /// matches the canvas it was passed; mismatch is a programming
    /// error (computed rows from a different canvas than rendered).
    [[nodiscard]] constexpr const Canvas* source_canvas() const noexcept {
        return source_;
    }

private:
    constexpr ContentRows(int r, const Canvas* src) noexcept
        : rows_(r), source_(src) {}
    friend ContentRows content_rows(const Canvas&) noexcept;

    int            rows_;
    const Canvas*  source_;
};

/// The sole producer of ContentRows. Derives the row count from the
/// canvas's painted region (canvas.max_content_row() + 1) and binds
/// the result to that canvas for downstream provenance verification.
///
/// Use this in place of the raw `content_height(canvas)` call site
/// whenever the result will be passed to compose_inline_frame, so the
/// type system witnesses that the row count came from the canvas the
/// frame will paint.
[[nodiscard]] inline ContentRows content_rows(const Canvas& canvas) noexcept {
    return ContentRows{content_height(canvas), &canvas};
}

// ============================================================================
// TermRows — derivation witness for the terminal-viewport height
// ============================================================================
//
// Part of the Witness Chain. Compose's case-(B) emit reads `term_h` to
// decide how many rows above the new frame to erase, and the per-row
// loop reads it to decide which rows will scroll off into native
// scrollback this frame. A stale `term_h` (caller cached it before a
// resize) causes the case-(B) erase to walk the wrong distance — the
// classic "ghost rows above the new frame" symptom.
//
// `TermRows` lifts the read-now-or-cache-and-pray decision into the
// type system. The sole producer is `query_term_rows(handle)` which
// goes straight to `platform::query_terminal_size` at the call site;
// you cannot construct a TermRows from a stored int, you cannot
// default-construct one, you cannot pass an old TermRows value to a
// later compose (the type is `[[nodiscard]]` and move-only-by-default
// for value semantics, but more importantly the *intent* of the type
// is that it gets re-queried per compose).
//
// The runtime is welcome to keep an `int` cache of last-known
// terminal height for layout decisions; compose just refuses to take
// it as input. The cost of querying per compose is one ioctl(2)
// (TIOCGWINSZ) — ~200ns on Linux — paid once per render tick, which
// is rounding error against the cost of even a tiny compose.
class [[nodiscard("TermRows is the typed witness for terminal viewport height — dropping it forces another platform query")]] TermRows {
public:
    [[nodiscard]] constexpr int value() const noexcept { return rows_; }

private:
    constexpr explicit TermRows(int r) noexcept : rows_(r) {}
    friend TermRows query_term_rows(platform::NativeHandle) noexcept;
    friend constexpr TermRows term_rows_for_test(int) noexcept;

    int rows_;
};

/// The sole production producer of `TermRows`. Calls
/// `platform::query_terminal_size(handle)` at the call site, returns
/// the height bound into the typed witness. Pass the result directly
/// to `compose_inline_frame` / `InlineFrame<Tag>::render` — carrying
/// it across more than one render tick defeats the purpose.
///
/// Returns a TermRows of value 24 if the platform query fails, so
/// the type can still flow through call paths that don't have a
/// real tty (e.g. when stdout is redirected to a file).
[[nodiscard]] TermRows query_term_rows(platform::NativeHandle handle) noexcept;

/// Test-only constructor for TermRows. Production code uses
/// `query_term_rows(handle)`; tests that don't have a real terminal
/// can synthesize a TermRows of any value via this constexpr factory.
/// Marked `_for_test` so the production-vs-test distinction is
/// visible at every call site.
[[nodiscard]] constexpr TermRows term_rows_for_test(int rows) noexcept {
    return TermRows{rows};
}

/// Serialize `rows` rows of the canvas starting at `start_row`
/// (or all rows if rows <= 0).
void serialize(const Canvas& canvas, const StylePool& pool,
               std::string& out, int rows = 0, int start_row = 0);

// ============================================================================
// Inline frame composition
// ============================================================================

class InlineFrameState;  // forward — defined below
struct FinalizeResult;   // forward — returned by InlineFrameState::finalize() &&

/// A resolved hardware-caret target: cell position + cosmetics read
/// from the anchor cell's interned style. `shape` is a DECSCUSR code
/// (0 = leave the terminal default); `color` is 0 (none) or packed
/// 0x01RRGGBB for OSC 12. Produced by the serializer's hint resolver;
/// consumed by the frame epilogue.
struct ResolvedCaret {
    int x = 0;
    int y = 0;
    uint8_t shape = 0;
    uint32_t color = 0;
};

/// Opaque token representing "commit this many rows of the current
/// frame's prev_cells to scrollback." Constructed only via
/// `InlineFrameState::scrollback_marker(rows)`, which clamps `rows` to
/// the state's actual `prev_rows` at the time of the call. Consuming
/// the marker via `InlineFrameState::commit(marker)` is the only way
/// to advance the state's scrollback boundary through the typed path.
///
/// ── Type-theoretic strengthening: a generation-tagged affine capability ──
///
/// The marker is not merely a "row count with provenance" — it is a
/// capability bound to the IDENTITY of the exact state that issued it.
/// Every content-advancing operation on an `InlineFrameState` (compose,
/// commit, reset-for-recovery) bumps a private monotonic generation
/// stamp; `scrollback_marker(rows)` copies that stamp into the marker,
/// and `committed(marker)` refuses any marker whose stamp does not match
/// the state's CURRENT generation.
///
/// This closes the second-accountant class BY TYPE, not by clamp: the
/// deposit-watermark family of bugs was always "a row count measured
/// against frame A applied to frame B." With the generation binding,
/// such a cross-frame apply is a DETECTED no-op (loud abort under
/// NDEBUG-off; silent no-op in release — never a silent MISAPPLY). The
/// application still cannot fabricate a count from thin air (the only
/// producer is a live state), and now it additionally cannot carry a
/// count ACROSS an intervening state advance without the mismatch
/// surfacing. The marker is affine: single-use, move-only in spirit
/// (it is a trivially-copyable value, but consuming it against a fresh
/// generation invalidates any duplicate).
class [[nodiscard("ScrollbackMarker is a single-use commit token — dropping it loses the scrollback advance for this tick")]] ScrollbackMarker {
public:
    /// Empty marker — committing it is a no-op. Useful as a default
    /// when no scrollback advance is wanted this tick. Generation 0 is
    /// the never-issued sentinel; a real state's generation starts at 1,
    /// so an empty marker's stamp can never collide with a live one.
    constexpr ScrollbackMarker() noexcept = default;

    /// Number of rows the marker will commit when consumed.
    [[nodiscard]] constexpr int rows() const noexcept { return rows_; }

    [[nodiscard]] constexpr bool empty() const noexcept { return rows_ <= 0; }

    /// The generation of the state that issued this marker (0 = empty /
    /// never issued). Opaque to callers — only `committed()` compares it.
    [[nodiscard]] constexpr std::uint64_t generation() const noexcept {
        return gen_;
    }

private:
    int           rows_ = 0;
    std::uint64_t gen_  = 0;   // 0 = empty; matched against state's gen_
    constexpr ScrollbackMarker(int r, std::uint64_t g) noexcept
        : rows_(r), gen_(g) {}
    friend class InlineFrameState;
};

// Forward declarations of the only types allowed to touch the state's
// private fields. These are the renderer internals — the byte-emitter,
// the witness-chain capsule, and the per-tag wrapper classes.
namespace inline_frame {
    struct Empty;
    struct Fresh;
    struct Synced;
    struct Stale;
    struct HardReset;
    struct Sealed;
    template <class Tag> class InlineFrame;
}
class  FrameBytes;
class  ShadowWitness;
class  ScrollbackProof;
class  StylePool;
class  Canvas;
[[nodiscard]] std::optional<ShadowWitness> verify_shadow(const InlineFrameState&) noexcept;

/// Persistent state for the inline (row-diff) renderer.
///
/// Holds a copy of the last-rendered cell buffer so successive frames
/// can be compared exactly via `simd::bulk_eq` instead of hashed (no
/// collisions). Carried inside `InlineFrame<Tag>` (the Witness Chain)
/// — never held directly by application code.
///
/// ─────────────────────────────────────────────────────────────────
/// Encapsulation (part of the Witness Chain's compile-time proof)
/// ─────────────────────────────────────────────────────────────────
///
/// All mutable fields are PRIVATE. The only code that can advance
/// them is the friend set below: the byte-emitter
/// `compose_inline_frame_impl`, the witness producer `verify_shadow`,
/// the FrameBytes capsule (commit / abandon successor handling), and
/// the six `InlineFrame<Tag>` classes (state-machine transitions).
///
/// Why: the on-wire scrollback invariant
///
///     prev_cells[0 .. prev_rows × prev_width) ≡ visible viewport
///
/// depends on prev_cells, prev_rows, prev_width, and shadow_hash all
/// advancing in lockstep with the bytes that actually shipped. An
/// outside writer that nudges any one of them desynchronises the
/// shadow from the wire — the next diff is computed against a fiction
/// and the terminal corrupts. Making the fields private moves "don't
/// touch these" from a comment into a compile error.
///
/// The state is non-copyable for the same reason: two parallel copies
/// of the same prev_cells would let two compose passes both think
/// they own the wire, which is exactly the bug class ShadowWitness
/// was invented to detect at runtime. With non-copyable + private
/// fields, the runtime detector becomes a belt over suspenders: the
/// compiler refuses to even produce the suspect program.
/// ─────────────────────────────────────────────────────────────────
/// Immutability (type-theoretic discipline)
/// ─────────────────────────────────────────────────────────────────
///
/// Logically, `InlineFrameState` is a value in an algebraic data type:
///
///     State = { prev_cells; prev_rows; prev_width; flags; shadow; … }
///
/// and every operation that "advances" the state is a pure function
/// `State → (Output, State)`. The implementation realises this with
/// move-only semantics: the only public mutators are rvalue-qualified
/// (`&&`), so they consume the current value and return a *new*
/// value. There is no `set_X(v)` method, no public assignment of any
/// field, no `void reset()` that re-uses the old name; the only way
/// to obtain a state with different invariants is to call a function
/// that returns one.
///
/// Internally (inside friends), the moved-in value is a function-
/// local owned object — the function can write into that local
/// freely before returning the result. The write is unobservable to
/// any outside code because the outside code has already given up
/// the state by value-move. From the type system's perspective the
/// operation is indistinguishable from a pure transformation.
///
/// Consequences:
///
///   1. Two parallel views of the same `prev_cells` cannot exist.
///      Move-only + private fields ensure it; the only way to obtain
///      a state is from a returning factory, and each returning
///      factory destroys its predecessor.
///
///   2. Reordering a sequence of state-advancing operations changes
///      the type of every intermediate, surfacing the wrong order as
///      a compile error. E.g. you cannot call `finalize` and then
///      try to `committed` the same state — finalize returned its
///      result by value, and the original state is gone.
///
///   3. Aliasing bugs ("someone snuck a pointer to state.shadow_hash
///      and bumped it") are impossible: there is no addressable
///      field, only accessors that return by value.
class [[nodiscard("InlineFrameState is the renderer's only handle to its shadow-of-wire — dropping the value loses the model of what the terminal is displaying")]] InlineFrameState {
public:
    /// The unique public constructor. Produces the initial empty
    /// value (prev_rows = 0, shadow_hash = sentinel, no terminal
    /// modes claimed). All further states descend from this one via
    /// the `&&`-qualified advancing operations below.
    InlineFrameState() noexcept = default;

    // Move-only. Copies would create parallel shadows of the same
    // wire region; see the type-level rationale above.
    InlineFrameState(const InlineFrameState&)            = delete;
    InlineFrameState& operator=(const InlineFrameState&) = delete;
    InlineFrameState(InlineFrameState&&) noexcept            = default;
    InlineFrameState& operator=(InlineFrameState&&) noexcept = default;

    // ── Pure read accessors ─────────────────────────────────────────
    // Return by value. The state never exposes a reference or
    // pointer to any of its fields — outsiders cannot observe
    // identity, only contents.
    [[nodiscard]] int      prev_width()       const noexcept { return prev_width_; }
    [[nodiscard]] int      prev_rows()        const noexcept { return prev_rows_; }
    [[nodiscard]] int      wire_cursor_rows() const noexcept { return wire_cursor_rows_; }
    /// A fresh state whose first paint resumes BELOW rows this frame already
    /// pushed into native scrollback (see released_to_child()).
    [[nodiscard]] bool     resumes_below_history() const noexcept { return below_history_; }
    /// Rows of the last frame physically on screen, ending at the resting
    /// row. Usually min(prev_rows, term_h); FEWER after a frame that
    /// overflowed then shrank (its top stays in scrollback, the screen below
    /// its new bottom is blank). 0 before the first paint.
    [[nodiscard]] int      screen_rows()      const noexcept { return screen_rows_; }
    /// Rows ABOVE the resting row (last wire row) where the hardware-
    /// caret epilogue left the physical cursor (0 = classic parked
    /// position). See the epilogue in compose_inline_frame_impl.
    [[nodiscard]] int      cursor_row_offset() const noexcept { return cursor_row_offset_; }
    /// Whether the last frame left the hardware cursor SHOWN (DECTCEM
    /// visible) at the caret hint, rather than parked hidden.
    [[nodiscard]] bool     cursor_shown()      const noexcept { return cursor_shown_; }
    [[nodiscard]] uint64_t shadow_hash()      const noexcept { return shadow_hash_; }
    /// Monotonic identity stamp. Bumped by every content-advancing
    /// operation (compose, commit, reset-for-recovery). A ScrollbackMarker
    /// captures this value at issue and `committed()` rejects a marker
    /// whose stamp no longer matches — see the type note on ScrollbackMarker.
    [[nodiscard]] uint64_t generation()       const noexcept { return gen_; }

    // ── Pure advancing operations ───────────────────────────────────
    // Each consumes `*this` by rvalue-move and returns the successor
    // state by value. Calling them on an lvalue is a compile error —
    // the caller has to `std::move(state).X()` and the source is
    // gone after the call.

    /// Return a fresh state with every invariant cleared. The
    /// underlying `prev_cells` buffer allocation is retained
    /// (AlignedBuffer move is a pointer swap) so the next compose
    /// can re-use the capacity, but every observable field is set
    /// to its initial value. Equivalent in observable behaviour to
    /// `InlineFrameState{}` with retained capacity.
    [[nodiscard]] InlineFrameState reset_state() && noexcept {
        InlineFrameState s{std::move(*this)};
        s.prev_width_        = 0;
        s.prev_rows_         = 0;
        s.decawm_off_        = false;
        s.cursor_hidden_     = false;
        s.shadow_hash_       = static_cast<uint64_t>(-1);
        s.ghost_rows_above_  = 0;
        s.wire_cursor_rows_  = 0;
        s.below_history_     = false;
        s.history_rows_      = 0;
        s.history_width_     = 0;
        s.screen_rows_       = 0;
        s.row_hashes_.clear();
        // cursor_row_offset_ is deliberately PRESERVED: it describes the
        // physical terminal cursor (rows above the last frame's resting
        // row where the hardware-caret epilogue left it), not this
        // state's frame bookkeeping. A reset without a HardReset wipe
        // (e.g. committed() over-commit → "everything is scrollback")
        // is followed by a Fresh render that paints DOWNWARD from the
        // cursor — if the offset were dropped, that paint would start
        // rows above the true bottom and overwrite committed scrollback.
        // The frame-open normalization (cursor_down(offset)) needs the
        // value to survive. The HardReset path zeroes it explicitly
        // when its \x1b[H re-anchors the cursor.
        ++s.gen_;   // content-advancing: invalidates any outstanding marker
        return s;
    }

    /// Emit the bytes that restore terminal-mode flags this state
    /// claims (cursor visibility, DECAWM), and return the successor
    /// in which those flags are no longer claimed. The returned
    /// state's `finalize()` is observably a no-op.
    [[nodiscard]] FinalizeResult finalize() && noexcept;

    /// Build a typed marker for committing `rows` rows of scrollback.
    /// Clamped to [0, prev_rows]; passing prev_rows means "commit
    /// everything that's currently considered prev frame." Returns
    /// an empty marker (no-op when consumed) when prev_rows == 0.
    /// This is a const read — the marker is consumed by
    /// `committed()`, not by issuing it.
    [[nodiscard]] ScrollbackMarker scrollback_marker(int rows) const noexcept {
        if (rows <= 0 || prev_rows_ <= 0) return ScrollbackMarker{};
        // Stamp the marker with THIS state's current generation. A
        // gen_ of 0 (a never-advanced initial state) still issues a
        // usable marker: committed() only rejects a MISMATCH, and an
        // unadvanced state matches its own zero stamp. But scrollback
        // can only be committed against a state that has actually
        // rendered (prev_rows_ > 0), which implies at least one
        // compose advanced gen_ past 0 — so live markers carry a
        // non-zero stamp in every real code path.
        return ScrollbackMarker{std::min(rows, prev_rows_), gen_};
    }

    /// True iff the first `rows` rows of `canvas` are byte-identical to
    /// the first `rows` rows of this state's prev_cells (same width).
    /// Used to tell a turn-finish freeze (the scrolled-off prefix stays
    /// unchanged → diff path is scrollback-safe) apart from a genuine
    /// scrollback-content shift (prefix differs → a stranded duplicate
    /// would result, recovery needed). Defined in serialize.cpp where
    /// the cell layout is known.
    [[nodiscard]] bool scrollback_prefix_matches(
        const Canvas& canvas, int rows) const noexcept;

    /// Print the first mismatching rows of that compare to stderr.
    void dump_prefix_mismatch(const Canvas& canvas, int rows) const noexcept;

    /// True iff rows [lo, hi) of `canvas` are byte-identical to the same
    /// rows of this state's prev_cells (same width). The bounded sibling
    /// of scrollback_prefix_matches: check_scrollback uses it to verify
    /// only a WINDOW just above the fold on a clean append-grow frame,
    /// which detects any committed-prefix SHIFT (a block move touches the
    /// fold-adjacent rows) at O(window) instead of O(overflow). Rows
    /// outside [lo, hi) are NOT compared — the caller is responsible for
    /// only invoking this when a prefix change above `lo` is provably
    /// impossible (monotone same-width grow). Defined in serialize.cpp.
    [[nodiscard]] bool scrollback_prefix_window_matches(
        const Canvas& canvas, int lo, int hi) const noexcept;

    /// Like scrollback_prefix_matches, but compares only the STRUCTURAL half
    /// of each cell (glyph / hyperlink / width), ignoring `style_id`.
    ///
    /// Answers the question the scrollback gate actually cares about: did any
    /// committed row MOVE? A retheme re-interns every style, so a full packed
    /// compare reports "shifted" for a prefix that is in exactly the same
    /// place with different colours — which is why picking a theme used to
    /// force a scrollback recovery on every keystroke.
    [[nodiscard]] bool scrollback_prefix_structure_matches(
        const Canvas& canvas, int rows) const noexcept;

    /// Consume the marker and return the successor state with
    /// `marker.rows()` rows shifted off the top of prev_cells. A
    /// marker that targets all rows (or more) returns a reset
    /// state. The shadow_hash is recomputed over the post-shift
    /// cells so the next compose's verify_shadow sees a consistent
    /// reference.
    [[nodiscard]] InlineFrameState committed(ScrollbackMarker marker) && noexcept;

    /// Recovery factory: return the state shape required after a
    /// soft failure (FrameBytes::abandon, Synced::demote_to_stale).
    /// `prev_rows` is zeroed, `shadow_hash` is sentinel'd, and
    /// `ghost_rows_above` is set to the prior FULL content height so
    /// the next compose's case-(B) emit walks the correct upward
    /// erase distance.
    ///
    /// Why prev_rows_ and NOT wire_cursor_rows_: case-(B) re-clamps
    /// ghost_rows_above against the CURRENT term_h
    /// (min(ghost_rows_above, term_h)). wire_cursor_rows_ was already
    /// clamped to the term_h in force at the LAST compose; carrying
    /// that pre-clamped value means a height change between the last
    /// compose and this recovery is invisible. On a height GROW the
    /// terminal anchors a tall frame to the viewport bottom and pulls
    /// rows back from scrollback, so the cursor sits at term_h_new-1 —
    /// but the stale clamp left ghost_rows_above at term_h_old, so
    /// case-(B) thought the cursor was higher, emitted bottom-edge
    /// newlines to "make room", and scrolled still-visible rows back
    /// into native scrollback as a duplicate (the height-resize
    /// duplication bug). Storing the UNCLAMPED full content height and
    /// letting case-(B) clamp to the live term_h tracks the real
    /// cursor at any height; when term_h is unchanged it reduces to
    /// exactly the old min(content, term_h).
    [[nodiscard]] InlineFrameState abandoned_for_recovery() && noexcept {
        InlineFrameState s{std::move(*this)};
        const int prior_content_rows = s.prev_rows_;
        s.ghost_rows_above_ = prior_content_rows;
        s.prev_rows_        = 0;
        s.cursor_hidden_    = false;
        s.decawm_off_       = false;
        s.shadow_hash_      = static_cast<uint64_t>(-1);
        s.row_hashes_.clear();
        ++s.gen_;   // content-advancing: invalidates any outstanding marker
        return s;
    }

    /// Hand the screen to a child process (an editor, a command run on the
    /// real tty) without losing track of what is already in scrollback.
    ///
    /// Emits: the caret-epilogue normalization, an erase of every row of
    /// this frame that is on screen (bottom-up, one EL per row: ED from the
    /// home position makes tmux's scroll-on-clear push the screen into
    /// history), and the mode restores finalize() owes. The cursor ends at
    /// column 0 of the frame's top on-screen row, so the child starts where
    /// the frame was and no stale copy of it (composer, status bar) is left
    /// for the child's output to scroll into history.
    ///
    /// The successor is a fresh state that remembers how many rows of the
    /// frame were already in native scrollback (history_rows) and keeps
    /// their cells. Its first paint (case A) resumes BELOW them: if the new
    /// canvas still starts with those rows, it emits only the rows after
    /// them. A plain fresh paint re-emitted the whole canvas, printing every
    /// row already in scrollback a second time.
    [[nodiscard]] FinalizeResult released_to_child() && noexcept;

    /// The host dropped `rows` rows off the top of its canvas (a scrollback
    /// trim) while this released state waited for its first paint: drop the
    /// same rows off the remembered history so the post-child paint still
    /// lines up. Only rows that are in history can go.
    [[nodiscard]] InlineFrameState history_trimmed(int rows) && noexcept;

private:
    // ── Friend set: the only code allowed to touch private fields ───
    //
    // The byte-emitter takes the state by &&, writes into a function-
    // local owned copy, and returns the result; friendship lets it
    // touch the storage of the local it just took ownership of.
    friend std::pair<std::string, InlineFrameState>
    compose_inline_frame_impl(const Canvas&, int, int,
                              const StylePool&,
                              InlineFrameState&&, bool,
                              std::string_view);
    friend std::optional<ShadowWitness> verify_shadow(const InlineFrameState&) noexcept;
    // Frame-epilogue cursor bookkeeping — lives in serialize.cpp beside
    // compose_inline_frame_impl; writes the hardware-caret wire-state
    // fields under the same &&-move ownership discipline (only ever
    // called on the compose-local state).
    friend void emit_caret_epilogue(std::string&,
                                    const std::optional<ResolvedCaret>&,
                                    InlineFrameState&, int, int, int) noexcept;
    friend std::optional<ScrollbackProof> check_scrollback(
        const InlineFrameState&, const Canvas&, int) noexcept;
    friend class FrameBytes;
    template <class Tag> friend class inline_frame::InlineFrame;
    // The witness-chain free function lives in frame_bytes.cpp; it
    // re-verifies the witness across the move boundary by reading
    // the moved-in state's hashable cells.
    friend FrameBytes compose_inline_frame(
        const Canvas&, ContentRows, TermRows, const StylePool&,
        InlineFrameState&&, ShadowWitness&&, bool, std::string_view);

    // ── Storage (private) ───────────────────────────────────────────
    // Logically immutable — written only by friends that took the
    // state by &&-move and own the storage they're writing to. The
    // C++ `const`-keyword would forbid move-assignment (needed for
    // the chain's `state_ = std::move(other)`); immutability is
    // therefore enforced by the public API, not by the storage
    // qualifier.
    AlignedBuffer prev_cells_;
    int           prev_width_       = 0;
    int           prev_rows_        = 0;
    bool          decawm_off_       = false;
    bool          cursor_hidden_    = false;
    // ── Hardware-caret wire state ──────────────────────────────
    // Where the physical terminal cursor is RIGHT NOW relative to the
    // resting row (frame's last wire row), and whether it is shown.
    // The classic contract was implicit — "every frame ends on the
    // resting row, hidden"; the caret epilogue makes it explicit
    // state so it can end a frame at the caret cell instead. Every
    // frame prologue normalizes back to the resting row via
    // cursor_down(cursor_row_offset_) BEFORE any delta math, so the
    // entire body of the serializer still operates under the classic
    // invariant unchanged. Both are row-RELATIVE quantities: no
    // absolute coordinates, T1-clean by construction.
    int           cursor_row_offset_ = 0;
    // Column the epilogue left the cursor at (only meaningful when
    // cursor_shown_). Lets an idle no-op frame prove "the cursor is
    // already exactly at the caret cell" and emit ZERO movement bytes —
    // moving the cursor resets the blink timer on most terminals, so an
    // idle frame that re-positioned every tick would hold the native
    // blink permanently solid, defeating the point of the hardware caret.
    int           cursor_col_        = 0;
    bool          cursor_shown_      = false;
    // DECSCUSR shape currently on the wire (0 = terminal default /
    // never set) and OSC-12 caret color (0 = never set; else packed
    // 0x01RRGGBB so "black" is distinguishable from "unset"). Both are
    // emit-on-change: the keep-still idle path never re-sends them,
    // and finalize() restores shape 0 + OSC 112 iff they were touched.
    uint8_t       cursor_shape_      = 0;
    uint32_t      cursor_color_      = 0;
    int           ghost_rows_above_ = 0;
    int           wire_cursor_rows_ = 0;
    // Set by released_to_child(): the next first-frame paint (case A)
    // resumes below history_rows_ rows already in native scrollback, whose
    // cells prev_cells_ still holds. Consumed (cleared) by that paint.
    bool          below_history_    = false;
    int           history_rows_     = 0;
    int           history_width_    = 0;   // the width history_rows_ were painted at
    // Rows of the last frame physically on screen (see screen_rows()).
    int           screen_rows_      = 0;
    uint64_t      shadow_hash_      = static_cast<uint64_t>(-1);
    // Monotonic identity stamp for ScrollbackMarker generation-binding.
    // Starts at 0 on the initial state; every content-advancing
    // operation (compose_inline_frame_impl, committed(), reset_state,
    // abandoned_for_recovery) does ++gen_. A marker captures gen_ at
    // issue; committed() rejects a marker whose stamp != the current
    // gen_ (a stale count from a superseded frame). u64 never wraps in
    // any realistic session (2^64 frames). See ScrollbackMarker's note.
    uint64_t      gen_              = 0;
    // Per-row shadow hashes (one FNV-1a fold per row of prev_cells,
    // each mixed with its row index so row reordering is detected).
    // shadow_hash_ is their position-independent XOR combine. Compose
    // updates only the rows it changed → post-frame rehash is O(changed
    // rows), and verify_shadow re-folds this u64-per-row array (O(rows)
    // of cheap XORs) instead of re-reading every cell (O(rows x width)).
    // Kept in lockstep with prev_rows_; committed()/reset clear it.
    std::vector<uint64_t> row_hashes_;
};

/// Return value of `InlineFrameState::finalize() &&`. Carries the
/// bytes the terminal needs to restore modes the state claimed, plus
/// the successor state that no longer claims them. Defined at
/// namespace scope because the nested-class variant would create a
/// member of incomplete type (the enclosing class is incomplete
/// inside its own definition).
struct FinalizeResult {
    std::string      restore_bytes;
    InlineFrameState sealed;
};

/// Compose the byte stream for one inline frame.
///
/// Public API: see `inline_frame::InlineFrame<Tag>::render(...)` and
/// the witness-chain entrypoint declared in `frame_bytes.hpp`. There
/// is no out-parameter / mutating-state form — the Witness Chain is
/// the only path. Callers without a Witness Chain state should drive
/// rendering through `maya::print` / `maya::Screen`,
/// which manage the chain internally.

// ============================================================================
// ShadowWitness — proof that a state's shadow currently matches the wire
// ============================================================================
//
// Part of the Witness Chain (see docs/internals/witness-chain.md).
//
// Theorem T2 (no-corruption) hinges on `compose_inline_frame` diffing
// against a shadow that genuinely reflects what the terminal is
// displaying. ShadowWitness lifts that precondition into the type
// system: it is a move-only token whose constructor is private, and
// the only producer is `verify_shadow(state)` below — which returns
// `std::optional<ShadowWitness>` (nullopt when the shadow is poisoned,
// populated when it provably matches the wire at the moment of the
// call). The compose entrypoint requires `ShadowWitness&&` as an
// argument, so "compose without verifying the shadow" is a compile
// error.
//
// Provenance binding
// ——————————————————
// Each witness carries a pointer to the InlineFrameState it was
// issued against and the hash value at issue time. compose's
// consumption re-hashes (closing the brief window between issuance
// and consumption — if the cells were mutated during that span, the
// re-hash will not match) and asserts the pointer matches the state
// it was passed alongside. A witness from state A passed to compose
// with state B fires the assertion in debug; in release the
// re-hash will catch the mismatch (state B's cells produce a
// different hash than state A recorded).
//
// Re-hash failure inside compose is treated as memory corruption
// (the cells changed between consecutive function calls within a
// single Runtime tick) and triggers std::terminate. This is a
// stronger response than the Divergent recovery path, because the
// scenario is fundamentally outside the application's control — a
// concurrent write to private memory implies either a thread-safety
// bug or a hardware error, and continuing to run is worse than
// stopping.
//
// Move-only is load-bearing: it prevents a stale witness from being
// reused across frames. Once consumed by compose, the witness's
// storage is moved-from; a second consumption is a use-after-move
// and produces a witness-with-null-state that fails the consumption
// assertion. Compilers warn on use-after-move under -Wmoved-from.

class [[nodiscard("ShadowWitness is single-use proof that the shadow matches the wire — dropping it forces the next render to re-verify or fall through to recovery")]] ShadowWitness {
public:
    ShadowWitness(ShadowWitness&& o) noexcept
        : state_(o.state_), hash_at_issue_(o.hash_at_issue_) {
        o.state_ = nullptr;
        o.hash_at_issue_ = 0;
    }
    ShadowWitness& operator=(ShadowWitness&& o) noexcept {
        if (this != &o) {
            state_         = o.state_;
            hash_at_issue_ = o.hash_at_issue_;
            o.state_         = nullptr;
            o.hash_at_issue_ = 0;
        }
        return *this;
    }
    ShadowWitness(const ShadowWitness&)            = delete;
    ShadowWitness& operator=(const ShadowWitness&) = delete;

    /// True for a freshly-constructed witness, false after move-from.
    /// Consumers (compose_inline_frame) assert this before use.
    [[nodiscard]] bool valid() const noexcept { return state_ != nullptr; }

    /// Pointer-identity of the state the witness was issued against.
    /// Used by compose to detect cross-state misuse.
    [[nodiscard]] const InlineFrameState* bound_to() const noexcept {
        return state_;
    }

    /// Default constructor exists only for the move-from invariant
    /// (a moved-from witness must be safely destructible). It is
    /// deliberately deleted so external callers cannot synthesize a
    /// witness — the only producer is `verify_shadow(state)` below.
    ShadowWitness() = delete;

    /// Hash value recorded at issue. compose re-hashes the state's
    /// prev_cells on consumption and compares against this value.
    [[nodiscard]] std::uint64_t hash_at_issue() const noexcept {
        return hash_at_issue_;
    }

private:
    ShadowWitness(const InlineFrameState* s, std::uint64_t h) noexcept
        : state_(s), hash_at_issue_(h) {}
    friend std::optional<ShadowWitness> verify_shadow(const InlineFrameState&) noexcept;

    const InlineFrameState* state_;
    std::uint64_t           hash_at_issue_;
};

/// The sole producer of ShadowWitness. Re-hashes `state.prev_cells`
/// over the current `prev_rows × prev_width` range and compares
/// against `state.shadow_hash`:
///
///   - Match (or fresh state with no prior hash) → returns a populated
///     optional carrying the witness. The witness binds to `state` by
///     address; passing it to compose alongside a different state is
///     a programming error (debug assertion).
///
///   - Mismatch → returns std::nullopt. The runtime must NOT call
///     `compose_inline_frame` on this state; the only safe response
///     is to demote to Divergent and re-paint from a clear viewport.
///
/// Cost: O(prev_rows × prev_width) of u64 FNV-1a folding, fully
/// vectorisable by the compiler. ~1µs on a 200×80 viewport. This is
/// the same hash compose stores at the end of the prior frame;
/// `verify_shadow` is the symmetric reader.
[[nodiscard]] std::optional<ShadowWitness> verify_shadow(const InlineFrameState& state) noexcept;

// ============================================================================
// ScrollbackProof — proof that the committed off-viewport prefix is stable
// ============================================================================
//
// Part of the Witness Chain. Sibling of ShadowWitness, discharging the
// OTHER half of the no-corruption theorem for OVERFLOWED frames.
//
// ShadowWitness proves "prev_cells matches the wire's VISIBLE viewport."
// It says nothing about the rows that already scrolled OFF the top into
// native scrollback — those are immutable at the VT level and the diff
// must never rewrite them. The gate that guards this is a memcmp of the
// canvas's top `overflow` rows against the shadow's committed prefix
// (InlineFrameState::scrollback_prefix_matches). Historically that gate
// was a bare `bool` the render path was DISCIPLINED (not FORCED) to call
// — every scrollback-corruption bug in this codebase's history was a
// frame that reached the diff with a SHIFTED committed prefix because
// some path forgot, or short-circuited, that check.
//
// ScrollbackProof lifts the obligation into the type system, exactly as
// ShadowWitness did for the shadow: it is a move-only token whose
// constructor is private, whose SOLE producer is `check_scrollback`
// below, and which `InlineFrame<Synced>::render` now CONSUMES by value.
// "Render an overflowed frame without checking the committed prefix" is
// therefore a compile error — there is no way to obtain the required
// argument except by running the check.
//
// Two discharge shapes, both carried by the SAME type so render's
// signature is uniform:
//   - VACUOUS: the frame fits the viewport (prev_rows ≤ term_h). Nothing
//     overflowed, there is no committed prefix, the obligation is
//     trivially true. check_scrollback returns a vacuous proof.
//   - WITNESSED: the frame overflowed AND the committed prefix is
//     byte-identical to what physically scrolled off. check_scrollback
//     ran the memcmp and it matched.
// When the prefix SHIFTED, check_scrollback returns std::nullopt and the
// caller MUST recover (commit + soft-repaint) instead of rendering —
// the same control flow the old bool-gate expressed, now unforgeable.
//
// Provenance binding mirrors ShadowWitness: the proof carries the
// address of the state it was issued against and the overflow row count
// it validated; render asserts (debug) the proof was minted for the
// same state it is rendering.
class [[nodiscard("ScrollbackProof is single-use proof the committed prefix is stable — dropping it forfeits the render it authorises")]] ScrollbackProof {
public:
    ScrollbackProof(ScrollbackProof&& o) noexcept
        : state_(o.state_), overflow_(o.overflow_) {
        o.state_ = nullptr;
        o.overflow_ = 0;
    }
    ScrollbackProof& operator=(ScrollbackProof&& o) noexcept {
        if (this != &o) {
            state_    = o.state_;
            overflow_ = o.overflow_;
            o.state_    = nullptr;
            o.overflow_ = 0;
        }
        return *this;
    }
    ScrollbackProof(const ScrollbackProof&)            = delete;
    ScrollbackProof& operator=(const ScrollbackProof&) = delete;

    /// True for a freshly-issued proof, false after move-from. render
    /// asserts this before use.
    [[nodiscard]] bool valid() const noexcept { return valid_; }

    /// State the proof was issued against (nullptr for a vacuous proof
    /// whose frame didn't overflow — there was no prefix to bind). Used
    /// by render to detect cross-state misuse of a WITNESSED proof.
    [[nodiscard]] const InlineFrameState* bound_to() const noexcept {
        return state_;
    }

    /// The overflow row count this proof validated (0 for vacuous).
    [[nodiscard]] int overflow_rows() const noexcept { return overflow_; }

    /// Deleted default ctor — the only producer is check_scrollback.
    ScrollbackProof() = delete;

private:
    ScrollbackProof(const InlineFrameState* s, int overflow, bool valid) noexcept
        : state_(s), overflow_(overflow), valid_(valid) {}
    friend std::optional<ScrollbackProof> check_scrollback(
        const InlineFrameState&, const Canvas&, int) noexcept;

    const InlineFrameState* state_    = nullptr;
    int                     overflow_ = 0;
    bool                    valid_    = true;
};

/// The sole producer of ScrollbackProof. Given a state, the frame's
/// canvas, and the current terminal height:
///
///   - prev_rows ≤ term_h → nothing overflowed → VACUOUS proof (state_
///     nullptr, overflow_ 0). The diff can rewrite every on-screen row.
///   - prev_rows > term_h AND the committed prefix (canvas top `overflow`
///     rows) is byte-identical to the shadow → WITNESSED proof bound to
///     `state` with the validated overflow count.
///   - prev_rows > term_h AND the prefix SHIFTED → std::nullopt. The
///     caller MUST recover (commit off-viewport + soft-repaint), never
///     render — the diff would rewrite a row already in native scrollback.
///
/// This is the exact predicate the old bool gate computed; the return
/// type change is what forces every render caller through it.
[[nodiscard]] std::optional<ScrollbackProof> check_scrollback(
    const InlineFrameState& state, const Canvas& canvas, int term_h) noexcept;

} // namespace maya
