#pragma once
// maya::widget::Turn — one conversation turn.
//
// Visual identity of a single speaker turn:
//
//   ─── [↺ Restore checkpoint] ──────────────  (optional, above rail)
//   ┃ ❯ You                                        12:34  ·  turn 1
//   ┃ <body slot 0>
//   ┃
//   ┃ <body slot 1>            (Turn auto-spaces between slots)
//   ┃
//   ┃ ⚠  optional inline error
//
// Body slots are TYPED widget configs (or a pre-built Element escape
// hatch for cross-frame-cached widgets like StreamingMarkdown). Turn
// inserts a blank line between consecutive non-empty slots — callers
// don't push spacers themselves.
//
//   maya::Turn{{
//       .glyph      = "\xe2\x9c\xa6",                      // ✦
//       .label      = "Opus 4.7",
//       .rail_color = Color::slot(ThemeSlot::Accent),
//       .meta       = "12:34  \xc2\xb7  4.2s  \xc2\xb7  turn 3",
//       .body       = {
//           Turn::MarkdownText{ msg.text },                // markdown body
//           AgentTimeline::Config{ ... },                  // tool calls
//           Permission::Config{ ... },                     // pending permission
//       },
//       .error      = "stream cut off mid-tool",
//       .checkpoint_above = msg.has_checkpoint,
//       .hash_id    = CacheIdBuilder{}.add("turn"sv).add(msg.id).build(),
//   }}.build();
//
// Performance:
//   When `hash_id` is non-empty Turn wraps its output in a
//   maya::component() with that key. The renderer's hash-keyed
//   cells cache then short-circuits both layout (one node per turn)
//   and paint (one row-blit per cached turn) on every subsequent
//   frame — independent of the body's size. Settled turns in a long
//   conversation drop to O(1) per frame; only the actively-mutating
//   turn pays the build/parse cost. Leave hash_id empty on the live
//   turn (or rebuild it on each content edit) so the cache properly
//   misses and rebuilds.

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "../../dsl.hpp"
#include "../../element/builder.hpp"
#include "../../element/element.hpp"
#include "../../style/border.hpp"
#include "../../style/color.hpp"

#include "agent_timeline.hpp"
#include "checkpoint_divider.hpp"
#include "markdown.hpp"
#include "permission.hpp"
#include "look.hpp"

namespace maya {

class Turn {
public:
    // ── Body slot kinds ──────────────────────────────────────────────────
    struct PlainText {
        std::string content;
        Color       color = Color::slot(ThemeSlot::Text);
    };

    struct MarkdownText {
        std::string content;
    };

    // A pre-built element that says whether it starts and/or ends with a
    // filled panel. Filled shapes drop the blank row between a slot that
    // ends with a panel and one that starts with one: a panel's half-block
    // edges already leave half a row each, so two panels sit one row apart
    // with no spacer, where a full blank would open a two-row hole.
    // Elsewhere it is just its element.
    struct Block {
        Element el;
        bool    panel_top    = false;
        bool    panel_bottom = false;
    };

    // Discriminated body slot. Each variant maps to a specific renderer:
    //   PlainText            → plain styled text
    //   MarkdownText         → maya::markdown(content)
    //   AgentTimeline::Config → maya::AgentTimeline (the Actions panel)
    //   Permission::Config    → maya::Permission     (inline permission card)
    //   Element              → escape hatch for widgets that need
    //                          cross-frame state (e.g. cached
    //                          StreamingMarkdown). Caller passes the
    //                          built Element; Turn just slots it.
    using BodySlot = std::variant<
        PlainText,
        MarkdownText,
        AgentTimeline::Config,
        Permission::Config,
        Element,
        Block>;

    struct Config {
        std::string           glyph;
        std::string           label;
        Color                 rail_color = Color::slot(ThemeSlot::Info);
        std::string           meta;
        // Optional pre-built, right-aligned meta strip. When set (non-null),
        // it REPLACES the plain dim `meta` string in the header — letting a
        // caller paint a multi-color meta (e.g. a tinted confidence gauge +
        // bold percent) that a single-Style string can't express. The
        // element is emitted flush-right after the spacer, exactly where
        // `meta` would go, so no layout changes are needed. Ignored in
        // bare/continuation modes (no header). Kept optional so the common
        // string path stays a plain text() with zero extra allocation.
        std::optional<Element> meta_element;
        std::vector<BodySlot> body;
        std::string           error;        // empty = no error banner
        bool                  checkpoint_above = false;
        std::string           checkpoint_label = "Restore checkpoint";
        Color                 checkpoint_color = Color::slot(ThemeSlot::Warning);

        // Set to true on the 2nd+ turn within a same-speaker run. The
        // header row (glyph + label + meta) is suppressed and the
        // Conversation widget skips the inter-turn divider, so the rail
        // and body of consecutive same-speaker turns flow as one block.
        // The agent-loop case ("agent did 3 reads in 3 API rounds")
        // visually reads as one logical action without collapsing the
        // underlying per-response Message structure that the Anthropic
        // protocol requires.
        bool                  continuation = false;

        // The user wrote this turn (a prompt), as opposed to the agent or a
        // synthetic note. Filled shapes draw it as its own panel; framed
        // shapes don't use it.
        bool                  from_user = false;

        // BARE mode: emit ONLY the body vstack — no header row, no rail
        // box (border + left padding), no checkpoint divider. The body
        // rows are assembled through the EXACT same is_blank-gated
        // gap loop as a normal Turn, so a bare Turn's rows are
        // byte-identical to the same slots emitted inline into a
        // parent Turn's body. Purpose: a cacheable, row-transparent
        // sub-body container. A host can hoist a stable PREFIX of a
        // still-live Turn's body into a bare Turn stamped with a
        // content hash_id; the parent Turn emits it as one Element
        // body slot, so build_inner blits the whole settled prefix
        // O(1) while the live edge keeps rebuilding. Because a bare
        // Turn adds no chrome, the parent's rail/indent still wraps it
        // exactly as if the slots were inline. `error`, `glyph`,
        // `label`, `meta`, `checkpoint_above` are ignored in bare mode.
        bool                  bare = false;

        // Content-stable cache key (Witness Chain). When non-empty,
        // Turn wraps its output in maya::component(...).hash_id(...),
        // so the renderer reuses the previously-painted cells on every
        // subsequent frame and skips re-running the body construction
        // (markdown parse, tool-card builds, permission lookups). The
        // id MUST change whenever the rendered output would change —
        // typically derive it as `CacheIdBuilder{}.add("turn"sv)
        // .add(msg_id).add(content_gen).build()` so an edit reliably
        // invalidates. An empty CacheId keeps the legacy per-frame
        // build path; use that for the live turn whose content
        // mutates as tokens stream in.
        CacheId               hash_id;

        // A continuation that resumes a turn split into several blocks: one
        // blank row above its body, inside its rail -- the gap the body
        // would have had between these slots had they been one Turn. A host
        // leaves it off where the filled shape stacks panel on panel.
        bool                  gap_above = false;

        // Whether the turn starts / ends with a panel (see Block), so a
        // bare Turn nested as a Block can pass its edges up and a host can
        // space whole turns the same way. A prompt is one panel; an agent
        // turn with a header starts with that header, not a panel; an
        // error banner closes the turn under its body.
        [[nodiscard]] bool opens_with_panel() const noexcept {
            if (from_user) return true;
            if (!bare && !continuation) return false;
            return !body.empty() && slot_panel_top(body.front());
        }
        [[nodiscard]] bool closes_with_panel() const noexcept {
            if (from_user) return true;
            if (!error.empty()) return false;
            return !body.empty() && slot_panel_bottom(body.back());
        }
    };

    explicit Turn(Config c)
        : cfg_(std::make_shared<const Config>(std::move(c))) {}

    operator Element() const { return build(); }

    [[nodiscard]] Element build() const {
        using namespace dsl;
        if (cfg_->hash_id.empty()) {
            // No caching opted in — preserve the eager build path
            // (no ComponentElement wrapper).
            return build_inner(*cfg_);
        }
        // Memoized path: defer construction into a component() whose
        // render lambda the renderer only invokes on cache miss. The
        // lambda captures a shared_ptr<const Config> (16 B) — small
        // enough to fit the std::function SBO on every mainstream
        // C++ runtime, so the per-frame allocation count is zero
        // even though the lambda is reconstructed each frame.
        auto cfg = cfg_;
        const std::uint8_t sid = look::shape_id();
        return maya::detail::component(
            [cfg = std::move(cfg), sid](int /*w*/, int /*h*/) -> Element {
                const look::ShapeScope in_shape{sid};   // built under the shape it was made in
                return build_inner(*cfg);
            })
            .grow(1.0f)
            .hash_id(CacheIdBuilder{}.add(cfg_->hash_id.hash())
                                     .add(static_cast<std::uint64_t>(sid)).build());
    }

private:
    std::shared_ptr<const Config> cfg_;

    [[nodiscard]] static Element build_inner(const Config& cfg) {
        using namespace dsl;
        const Color muted = Color::slot(ThemeSlot::Muted);

        // ── BARE mode: body vstack only, no header / rail / divider.
        //    Used as a cacheable, row-transparent sub-body container
        //    (see Config::bare). Reuses the body-assembly loop below
        //    verbatim so the rows match an inline emit byte-for-byte.
        if (cfg.bare) {
            return (v(assemble_body(cfg.body)) | grow(1.0f)).build();
        }

        // ── Header row: glyph + bold label + spacer + dim meta.
        //    Suppressed entirely on continuation turns — the previous
        //    turn in the run already showed it.
        //
        //    Wrapped in a component(...) so the row is built with an
        //    EXPLICIT width pulled from the layout pass. The plain
        //    h(...) | grow(1.0f) form measures the row at hypothetical
        //    sizes first — the spacer's flex_grow only distributes
        //    when its container's main axis is `main_definite`, which
        //    transitively requires the row's own style.width to be
        //    fixed. Inside an auto-width chain (Conversation → Turn
        //    rail → inner vstack), that never reliably resolves on
        //    the first pass, so the spacer collapses to zero and the
        //    meta strip lands flush against the label.
        //
        //    Inside the component lambda we KNOW the width (the layout
        //    engine hands us its resolved content_w) so we set
        //    width(Dimension::fixed(w)) on the row — the row's own
        //    compute_node then reports main_definite=true and the
        //    spacer claims its share of free space deterministically.
        Color rail_c = cfg.rail_color;
        std::string glyph_s = cfg.glyph;
        std::string label_s = cfg.label;
        std::string meta_s  = cfg.meta;
        std::optional<Element> meta_el = cfg.meta_element;
        Element header = maya::detail::component(
            [rail_c, glyph_s = std::move(glyph_s),
             label_s = std::move(label_s), meta_s = std::move(meta_s),
             meta_el = std::move(meta_el), muted]
            (int /*w*/, int /*h*/) -> Element {
                using namespace dsl;
                // The renderer's slow path forces the returned sub-tree's
                // root width to the parent's content_w before laying it
                // out, so we DON'T bake a width on the hstack here.
                // Setting width(fixed(w)) would lock the row to whatever
                // the measure pass passed (typically kUnconstrained),
                // pushing the meta strip past the canvas right edge.
                //
                // meta_el (a pre-colored strip) wins over the plain dim
                // meta string when present — same flush-right slot.
                Element meta_slot = meta_el.has_value()
                    ? *meta_el
                    : text(meta_s, Style{}.with_fg(muted)).build();
                return maya::detail::hstack()
                  (text(glyph_s, Style{}.with_fg(rail_c)).build(),
                   text(" ").build(),
                   text(label_s, Style{}.with_fg(rail_c).with_bold()).build(),
                   spacer().build(),
                   std::move(meta_slot),
                   text(" ").build());
            })
            .grow(1.0f);

        // ── Body: render each slot with a one-row gap between
        //    consecutive non-blank slots. The gap matters most at the
        //    markdown→tool-panel boundary: without it the prose runs
        //    flush into the bordered actions card, fusing two distinct
        //    sections into one wall of text. Skipped slots (is_blank)
        //    don't trigger the gap so empty bodies stay zero-row.
        std::vector<Element> body_rows = assemble_body(cfg.body);
        if (cfg.gap_above && !body_rows.empty())
            body_rows.insert(body_rows.begin(), blank().build());

        // ── Optional error banner under body.
        auto error_row = h(
            text("\xe2\x9a\xa0  ", Style{}.with_fg(Color::slot(ThemeSlot::Error)).with_bold()),    // ⚠
            text(cfg.error, Style{}.with_fg(Color::slot(ThemeSlot::Error)).with_dim().with_italic())
        );

        // Optional error row (zero-row when absent). when()'s default
        // else-branch is blank() — a 1-row empty TextElement — which
        // would leave a phantom row at the bottom of every error-less
        // Turn. nothing() collapses to zero rows.
        auto error_block = [&]() -> Element {
            if (cfg.error.empty()) return nothing();
            return v(blank(), error_row).build();
        };

        // ── Filled shape (look::filled()): no rail and no indent. A user
        //    turn is its own panel (header + body on a tinted card); an
        //    agent turn is its header, then the body flush left. Rows are a
        //    pure function of the shape, so the live and frozen builds of a
        //    turn stay byte-identical within a shape.
        if (look::filled()) {
            std::vector<Element> rows;
            if (!cfg.continuation) {
                rows.push_back(header);
                if (!cfg.from_user) rows.push_back(blank().build());
            }
            for (auto& r : body_rows) rows.push_back(std::move(r));
            rows.push_back(error_block());
            Element col = cfg.from_user
                ? maya::detail::vstack()
                      .align_self(Align::Stretch)
                      .border(BorderStyle::Card, cfg.rail_color)
                      .padding(0, 1, 0, 1)(std::move(rows))
                : (v(std::move(rows)) | grow(1.0f)).build();
            if (!cfg.checkpoint_above) return col;
            return v(CheckpointDivider{{.label = cfg.checkpoint_label,
                                        .color = cfg.checkpoint_color}}.build(),
                     std::move(col)).build();
        }

        // Two DSL branches build distinct compile-time tree types, so we
        // can't ternary directly — fold each to Element separately.
        // Blank row under the header separates it from the body.
        // grow(1.0f) on the inner vstack: the rail is a Row container
        // with `inner` as its sole child. Without grow, Yoga shrink-to-
        // fits the column to its widest body row — fine for prose, but
        // tables and other ComponentElements that query avail_w at
        // render time then receive the column's NATURAL width, not the
        // rail's. On a streaming table that natural width can collapse
        // to ~one ideal column, char-chopping every cell. grow(1)
        // claims the rail's full main-axis budget so child components
        // see the actual canvas width.
        Element inner = cfg.continuation
            ? (v(
                body_rows,
                error_block()
              ) | grow(1.0f)).build()
            : (v(
                header,
                blank(),
                body_rows,
                error_block()
              ) | grow(1.0f)).build();

        Element rail = maya::detail::box()
            .direction(FlexDirection::Row)
            .border(look::shape().rail, cfg.rail_color)
            .border_sides({.top = false, .right = false,
                           .bottom = false, .left = true})
            .padding(0, 0, 0, 2)
          (std::move(inner));

        // ── Optional checkpoint divider above the rail.
        if (!cfg.checkpoint_above) return rail;
        return v(
            CheckpointDivider{{
                .label = cfg.checkpoint_label,
                .color = cfg.checkpoint_color,
            }}.build(),
            std::move(rail)
        ).build();
    }

    [[nodiscard]] static Element render_slot(const BodySlot& slot) {
        using namespace dsl;
        return std::visit([](const auto& s) -> Element {
            using T = std::decay_t<decltype(s)>;
            if constexpr (std::is_same_v<T, PlainText>) {
                if (s.content.empty()) return blank();
                return text(s.content, Style{}.with_fg(s.color)).build();
            } else if constexpr (std::is_same_v<T, MarkdownText>) {
                if (s.content.empty()) return blank();
                return maya::markdown(s.content);
            } else if constexpr (std::is_same_v<T, AgentTimeline::Config>) {
                return AgentTimeline{s}.build();
            } else if constexpr (std::is_same_v<T, Permission::Config>) {
                Permission p{s};
                return p.build();
            } else if constexpr (std::is_same_v<T, Element>) {
                return s;
            } else if constexpr (std::is_same_v<T, Block>) {
                return s.el;
            } else {
                return blank();
            }
        }, slot);
    }

    // Whether a slot starts / ends with a filled panel (see Block). A
    // tool timeline is all panels in the filled shape.
    [[nodiscard]] static bool slot_panel_top(const BodySlot& s) noexcept {
        if (const auto* b = std::get_if<Block>(&s)) return b->panel_top;
        if (const auto* t = std::get_if<AgentTimeline::Config>(&s)) return !t->events.empty();
        return false;
    }
    [[nodiscard]] static bool slot_panel_bottom(const BodySlot& s) noexcept {
        if (const auto* b = std::get_if<Block>(&s)) return b->panel_bottom;
        if (const auto* t = std::get_if<AgentTimeline::Config>(&s)) return !t->events.empty();
        return false;
    }

    // The body rows: each non-blank slot, one blank row between neighbours.
    // The filled shape drops that row between two panels -- their half-block
    // lips already leave a row's worth of space -- so stacked tool panels
    // sit one row apart instead of two.
    [[nodiscard]] static std::vector<Element> assemble_body(const std::vector<BodySlot>& body) {
        using namespace dsl;
        std::vector<Element> rows;
        rows.reserve(body.size() * 2);
        const bool filled = look::filled();
        bool any = false, prev_panel = false;
        for (const auto& slot : body) {
            Element rendered = render_slot(slot);
            if (is_blank(rendered)) continue;
            if (any && !(filled && prev_panel && slot_panel_top(slot)))
                rows.push_back(blank().build());
            rows.push_back(std::move(rendered));
            prev_panel = slot_panel_bottom(slot);
            any = true;
        }
        return rows;
    }

    // A slot rendered to a TextElement with empty content is "blank" —
    // skip it so we don't insert an extra blank line in front of nothing.
    [[nodiscard]] static bool is_blank(const Element& e) {
        if (auto* tx = maya::as_text(e); tx && tx->content.empty()) return true;
        return false;
    }
};

} // namespace maya
