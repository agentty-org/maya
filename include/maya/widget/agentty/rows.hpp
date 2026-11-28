#pragma once
// maya::rows — every row a pane shows, named by what it IS.
//
// A pane's header, footer and body are made of a small number of kinds of
// row: a rule, a gap, a sentence of help, a "3/40" position, an empty-state
// line, a warning, a text field with a caret, a "$ command" title, a line of
// numbered output, a selectable child call, a paragraph of a report. The
// host says WHICH kind and gives the data; this file decides the layout of
// every one of them — margin, column order, separators, colour, glyph,
// clipping. Change a row kind here and every pane that shows it follows.
//
//   cfg.header.push_back(rows::Rule{});
//   cfg.footer.push_back(rows::Position{.at = i, .of = n, .noun = "settings"});
//   cfg.prebuilt.push_back(rows::Empty{"no scheme matches"});
//   cfg.header.push_back(rows::Field{.label = "rename", .text = t, .cursor = c});
//
// Each kind converts to Element, so it drops into any std::vector<Element> a
// widget Config takes. Text a row lays out (gutters, wraps) is measured in
// display columns here, never by the host.

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../../text/unicode_width.hpp"
#include "../../element/element.hpp"
#include "../../element/text.hpp"
#include "line.hpp"
#include "look.hpp"
#include "panel/caret.hpp"

namespace maya::rows {

namespace detail {
inline constexpr char kMargin[] = "  ";
inline std::string pad_left(std::string s, std::size_t w) {
    const auto cw = static_cast<std::size_t>(string_width(s));
    if (cw < w) s.insert(0, w - cw, ' ');
    return s;
}
} // namespace detail

// ── chrome ─────────────────────────────────────────────────────────────────────────
struct Rule  { operator Element() const { return Line::rule().build(); } };   // NOLINT
struct Gap   { operator Element() const { return Line::blank().build(); } };  // NOLINT
// Several one-row lines as one flush block (no gap between them): a
// provenance list, a card body slot.
struct Stack {
    std::vector<Line> lines;
    operator Element() const { return Line::stack(lines); }                    // NOLINT
};

// ── words ──────────────────────────────────────────────────────────────────

// A sentence that explains the pane. Receded, in the margin.
struct Help {
    std::string text;
    operator Element() const {                                                 // NOLINT
        return Line{detail::kMargin + text, look::tone::soft()}.build();
    }
};

// What the pane says when its list has nothing in it.
struct Empty {
    std::string text;
    std::string detail{};          // an optional second, quieter line
    operator Element() const {                                                 // NOLINT
        if (detail.empty()) return Line{detail::kMargin + text, look::tone::note()}.build();
        return Line::stack({Line{detail::kMargin + text, look::tone::note()},
                            Line{detail::kMargin + detail, look::tone::soft()}});
    }
};

// Work in progress: "⣾ loading anthropic, openai…".
struct Pending {
    std::string text;
    std::string spinner;           // the frame the host's clock is on
    operator Element() const {                                                 // NOLINT
        return Line{detail::kMargin + spinner + " " + text + look::mark::ellipsis,
                    look::tone::note()}.build();
    }
};

// A problem the user should see, with an optional fix after it.
struct Warning {
    std::string text;
    std::string fix{};             // "^L retry" — receded, after the text
    bool        with_mark = true;  // "⚠ " before the text
    operator Element() const {                                                 // NOLINT
        std::string t = detail::kMargin;
        if (with_mark) { t += look::mark::warn; t += ' '; }
        t += text;
        if (fix.empty()) return Line{std::move(t), look::tone::warning()}.build();
        return Line{{std::move(t), look::tone::warning()},
                    {"  " + fix, look::tone::soft()}}.build();
    }
};

// A fix that stands on its own line under warnings: "    ^L retry · ^P …".
struct Remedy {
    std::string text;
    operator Element() const {                                                 // NOLINT
        return Line{std::string{"    "} + text, look::tone::soft()}.build();
    }
};

// An outcome line: "  ✓ 3/5 completed", "  2 skills flagged".
struct Status {
    enum class Kind { Ok, Info, Warn, Error, Quiet };
    std::string lead;              // the emphasised part ("3/5"); may be empty
    std::string text;              // the rest (" completed")
    Kind        kind = Kind::Info;
    bool        loud = false;      // a run's verdict: an error reads bold
    operator Element() const {                                                 // NOLINT
        using K = Kind;
        const Color c = kind == K::Ok ? look::ink::status_ok
                      : kind == K::Warn ? look::ink::status_warn
                      : kind == K::Error ? look::ink::status_error
                      : kind == K::Quiet ? look::ink::muted : look::ink::status_info;
        if (lead.empty()) {
            const Style st = loud && kind == K::Error ? look::tone::strong(c) : look::tone::plain(c);
            return Line{detail::kMargin + text, st}.build();
        }
        return Line{{detail::kMargin + lead, look::tone::strong(c)},
                    {text, look::tone::soft()}}.build();
    }
};

// A two-line description at the top of a pane: a title and what it is.
struct Lede {
    std::string title;
    std::string body{};
    operator Element() const {                                                 // NOLINT
        if (body.empty()) return Line{{detail::kMargin}, {title, look::tone::strong()}}.build();
        return Line::stack({Line{{detail::kMargin}, {title, look::tone::strong()}},
                            Line{{detail::kMargin}, {body, look::tone::soft()}}});
    }
};

// A quiet description line ("subtitle"), in the margin; wraps under itself.
// `warn` / `error` raise it to the status hue (a problem worth reading).
struct Note {
    std::string text;
    bool        warn  = false;
    bool        error = false;
    operator Element() const {                                                 // NOLINT
        const Style st = error ? look::tone::error() : warn ? look::tone::warning() : look::tone::soft();
        return Line{{detail::kMargin}, {text, st}}.build();
    }
};

// A fact and its fix: "  skills dir missing  run agentty skill init".
struct Fact {
    std::string what;
    std::string fix{};
    bool        warn = false;
    operator Element() const {                                                 // NOLINT
        return Line{{detail::kMargin},
                    {what, warn ? look::tone::warning() : look::tone::plain()},
                    {fix.empty() ? std::string{} : "  " + fix, look::tone::soft()}}.build();
    }
};

// A finding with severity in a hanging layout: "   !! line 12  detail…".
// The marker is a column (NoWrap); the detail wraps under itself.
struct Finding {
    bool        critical = false;
    int         line = 0;          // 0 = no line number
    std::string detail;
    operator Element() const {                                                 // NOLINT
        std::string prefix = std::string{"   "} + (critical ? "!!" : " !");
        if (line > 0) prefix += " line " + std::to_string(line);
        return Line::hanging(std::move(prefix), detail,
                             critical ? look::tone::error() : look::tone::warning()).build();
    }
};

// A heading inside a footer: "  agentty noticed:".
struct Caption {
    std::string text;
    operator Element() const {                                                 // NOLINT
        return Line{detail::kMargin + text, look::tone::plain()}.build();
    }
};

// A list cut short: "  … 3 more sources". One row, clipped.
struct More {
    int         count = 0;
    std::string noun;              // singular: "source"
    [[nodiscard]] Line line() const {
        return Line::clipped(std::string{detail::kMargin} + look::mark::ellipsis + " " + std::to_string(count)
                                 + " more " + noun + (count == 1 ? "" : "s"),
                             {}, look::tone::plain(look::ink::muted));
    }
    operator Line() const { return line(); }                                   // NOLINT
    operator Element() const { return line().build(); }                        // NOLINT
};

// A toggle the card offers: "  ^U expand full passages". One row, clipped.
struct Affordance {
    std::string key;
    std::string action;
    operator Element() const {                                                 // NOLINT
        return Line::clipped(detail::kMargin + key + " " + action, {},
                             look::tone::plain(look::ink::status_info)).build();
    }
};

// ── position and keys ──────────────────────────────────────────────────────

// Where the selection is in a list: "  3/40 settings", "  3/12 of 40".
struct Position {
    int         at = 0;            // 0-based
    int         of = 0;
    std::string noun{};            // "commands"
    int         total = -1;        // > of: the unfiltered count ("of 40")
    operator Element() const {                                                 // NOLINT
        std::string t = detail::kMargin + std::to_string(at + 1) + "/" + std::to_string(of);
        if (!noun.empty()) t += " " + noun;
        if (total >= 0) t += " of " + std::to_string(total);
        return Line{std::move(t), look::tone::soft()}.build();
    }
};

// Which lines of a long body are on screen: "  12–40 / 300 lines".
struct Window {
    int first = 0, last = 0, total = 0;   // first 0-based, last exclusive
    operator Element() const {                                                 // NOLINT
        return Line{detail::kMargin + std::to_string(first + 1) + look::mark::range
                        + std::to_string(last) + " / " + std::to_string(total) + " lines",
                    look::tone::soft()}.build();
    }
};

// One key and what it does, alone on a line: "  ↵ apply", "Esc close".
struct KeyAction {
    std::string key;
    std::string action;
    bool        prominent = false; // the pane's main action: coloured key, full text
    bool        margin = true;
    operator Element() const {                                                 // NOLINT
        const std::string lead = margin ? std::string{detail::kMargin} : std::string{};
        if (prominent)
            return Line{{lead + key + " ", look::tone::plain(look::ink::highlight)},
                        {action, look::tone::plain()}}.build();
        return Line{{lead + key, look::tone::plain()}, {" " + action, look::tone::soft()}}.build();
    }
};

// The keys of a menu, inline: "↹ complete  ↵ run  ↑↓ pick  esc hide".
struct Keys {
    std::vector<std::pair<std::string, std::string>> keys;   // key, label
    operator Element() const { return line().build(); }      // NOLINT
    [[nodiscard]] Line line() const {
        std::vector<Span> s;
        for (const auto& [k, l] : keys) {
            s.push_back({k, look::tone::hint_key()});
            s.push_back({" " + l + "  ", look::tone::hint_label()});
        }
        if (!s.empty()) s.back().text.resize(s.back().text.size() - 2);
        return Line{std::move(s)};
    }
};

// A legend that explains marks on screen: "✓ ready  ·  Enter on a dim row adds it".
struct Legend {
    std::vector<std::pair<std::string, std::string>> items;   // mark, meaning
    std::string tail{};                                       // a trailing remark
    operator Element() const {                                                 // NOLINT
        std::vector<Span> s;
        for (const auto& [m, t] : items) {
            s.push_back({m, look::tone::ok()});
            s.push_back({" " + t + "  ", look::tone::soft()});
        }
        if (!tail.empty()) {
            s.push_back({look::mark::dot, look::tone::soft()});
            s.push_back({"  " + tail, look::tone::soft()});
        }
        return Line{std::move(s)}.build();
    }
};

// A sentence that mixes plain words with things the user typed or should
// type: {{"no provider matches ", Words::Plain}, {"“foo”", Words::Value}}.
struct Words {
    enum Kind { Plain, Value, Key, Lead };
    std::vector<std::pair<std::string, Kind>> parts;
    operator Element() const {                                                 // NOLINT
        std::vector<Span> s;
        for (const auto& [t, k] : parts)
            s.push_back({t, k == Value ? look::tone::plain()
                          : k == Key   ? look::tone::plain(look::ink::info)
                          : k == Lead  ? look::tone::plain(look::ink::info)
                                       : look::tone::soft()});
        return Line{std::move(s)}.build();
    }
};

// A choice ladder: "reasoning low ‹medium› high", the current one marked.
struct Ladder {
    std::string label;
    std::vector<std::string> steps;
    int current = -1;
    operator Element() const {                                                 // NOLINT
        Line l;
        l.add(label + " ", look::tone::soft());
        for (int i = 0; i < static_cast<int>(steps.size()); ++i) {
            if (i == current) {
                l.add(look::mark::chevron_back, look::tone::plain(look::ink::accent));
                l.add(steps[static_cast<std::size_t>(i)], look::tone::strong(look::ink::accent));
                l.add(std::string{look::mark::chevron} + " ", look::tone::plain(look::ink::accent));
            } else {
                l.add(steps[static_cast<std::size_t>(i)] + " ", look::tone::soft());
            }
        }
        return l.build();
    }
};

// ── input ──────────────────────────────────────────────────────────────────

// An editable line with the terminal's own caret: "  rename  my thread▌".
// The text windows around the cursor (‹/› markers) to fit `width`.
struct Field {
    std::string label;             // "rename"; empty = the edit mark
    std::string text;
    int         cursor = 0;        // byte offset into text
    int         width  = 60;       // columns available for the text
    Color       accent = look::ink::highlight;
    operator Element() const {                                                 // NOLINT
        std::size_t at = std::string::npos;
        const std::string shown = panel::detail::with_caret(
            text, static_cast<std::size_t>(std::max(0, cursor)), width, &at);
        const std::string lead = label.empty()
            ? std::string{detail::kMargin} + look::mark::edit + "  "
            : std::string{detail::kMargin} + label + "  ";
        return Line{{lead, look::tone::plain(accent)},
                    {shown.substr(0, at), look::tone::strong()},
                    {shown.substr(at, 3), look::tone::caret(accent)},
                    {shown.substr(at + 3), look::tone::strong()}}.build();
    }
};

// A prompt above a field: "  name the new rule".
struct Prompt {
    std::string text;
    operator Element() const {                                                 // NOLINT
        return Line{{detail::kMargin}, {text, look::tone::soft()}}.build();
    }
};

// ── output ─────────────────────────────────────────────────────────────────

// "$ command": what ran, as a shell prompt.
struct Command {
    std::string command;
    Color       accent = look::ink::brand;
    operator Element() const {                                                 // NOLINT
        return Line{{"$ ", look::tone::strong(accent)}, {command, look::tone::plain()}}.build();
    }
};

// One line of numbered output: " 12 │ text". `number` = 0 continues the
// previous line (a wrapped row: no number, dashed rail).
struct OutputLine {
    int         number = 0;
    int         gutter = 1;        // digits in the widest number
    Span        body{};            // the line, styled by the host's pass (hits, tokens)
    Color       rail = look::ink::muted;
    operator Element() const {                                                 // NOLINT
        const bool first = number > 0;
        Span num = first ? Span{" " + detail::pad_left(std::to_string(number), static_cast<std::size_t>(gutter)) + " ",
                                look::tone::soft()}
                         : Span{std::string(static_cast<std::size_t>(gutter) + 2, ' '), look::tone::soft()};
        Span pipe{std::string{first ? look::mark::rail_thin : look::mark::rail_dash} + " ", look::tone::soft(rail)};
        Span b = body;
        b.fill = true;
        return Line::row({std::move(num), std::move(pipe), std::move(b)}).build();
    }
    // Columns the decoration takes, so a host can wrap the body to the rest.
    [[nodiscard]] static int chrome_width(int gutter) { return gutter + 4; }
};

// One line of a captured run (code blocks): "  12 │ text", numbers warm.
struct CaptureLine {
    int         number = 1;
    int         gutter = 1;
    std::string text;
    bool        ok = true;         // a passing run recedes; a failure reads
    operator Element() const {                                                 // NOLINT
        Span b{text, ok ? look::tone::plain(look::ink::muted) : look::tone::plain()};
        b.fill = true;
        return Line::row({
            Span{"  " + detail::pad_left(std::to_string(number), static_cast<std::size_t>(gutter)) + " ",
                 look::tone::soft(look::ink::status_warn)},
            Span{std::string{look::mark::rail_thin} + " ",
                 look::tone::soft(ok ? look::ink::muted : look::ink::status_error)},
            std::move(b)}).build();
    }
};

// Split a line into rows of at most `w` columns. Breaks at spaces only
// (output is code, paths and flags, where a hyphen is part of the token)
// and hard-splits a token longer than a row. Always at least one row.
[[nodiscard]] inline std::vector<std::string_view> wrap(std::string_view s, int w) {
    std::vector<std::string_view> out;
    if (w < 1) w = 1;
    std::size_t start = 0;
    while (start < s.size()) {
        int cols = 0;
        std::size_t i = start, last_space = std::string_view::npos;
        while (i < s.size()) {
            std::size_t next = i;
            const char32_t cp = decode_utf8(s, next);
            const int cw = unicode::char_width(cp);
            if (cols + cw > w) break;
            cols += cw;
            if (cp == U' ') last_space = next;
            i = next;
        }
        if (i >= s.size()) { out.push_back(s.substr(start)); break; }
        std::size_t cut = (last_space != std::string_view::npos && last_space > start) ? last_space : i;
        if (cut == start) {   // a zero-room row: take one character
            std::size_t next = start;
            (void)decode_utf8(s, next);
            cut = next;
        }
        out.push_back(s.substr(start, cut - start));
        start = cut;
    }
    if (out.empty()) out.push_back(std::string_view{});
    return out;
}

// A one-row body line with nothing else on it ("  (no output)").
struct Placeholder {
    std::string text;
    operator Element() const {                                                 // NOLINT
        return Line::row({Span{detail::kMargin + text, look::tone::note()}}).build();
    }
};

// A prose row on a coloured rail: "┃ text" (a report, reasoning). `lead`
// is a bullet or number; a continuation row passes `lead` as spaces of the
// same width, so the text hangs.
struct RailText {
    Color       rail;
    Span        body{};            // styled by the host's markdown pass
    std::optional<std::string> lead{};   // present = a three-part row (a bullet, a number)
    Style       lead_style{};
    bool        blank = false;     // just the rail
    operator Element() const {                                                 // NOLINT
        if (blank) return Line::row({Span{look::mark::rail, look::tone::soft(rail)}}).build();
        Span b = body;
        b.fill = true;
        Span r{std::string{look::mark::rail} + " ", look::tone::soft(rail)};
        if (!lead) return Line::row({std::move(r), std::move(b)}).build();
        return Line::row({std::move(r), Span{*lead, lead_style}, std::move(b)}).build();
    }
    // Columns the rail takes.
    [[nodiscard]] static int chrome_width() { return 3; }
};

// The full command of a command-running tool, wrapped: "$ npm run …".
struct CommandRow {
    Span        body{};            // the command text (find hits marked)
    bool        first = true;      // "$ " on the first row, indent after
    Color       hue;
    operator Element() const {                                                 // NOLINT
        Span b = body;
        b.fill = true;
        return Line::row({Span{first ? "$ " : "  ", look::tone::strong(hue)}, std::move(b)}).build();
    }
};

// A plain one-row line in a hue (a status row), or a receded heading.
struct Plain {
    std::string text;
    Color       hue  = look::ink::text;
    bool        soft = false;
    operator Element() const {                                                 // NOLINT
        return Line::row({Span{text, soft ? look::tone::soft() : look::tone::plain(hue)}}).build();
    }
};

// One child call of an agent, selectable: "▸ ✓ Read  src/a.cpp      180ms".
struct ChildCall {
    enum class State { Done, Failed, Cancelled, Running, Other };
    State       state = State::Other;
    bool        selected = false;
    std::string name;
    Color       hue = look::ink::code_path;   // the tool's category ink
    std::string detail;
    std::string duration;                     // already formatted; "" = –
    operator Element() const {                                                 // NOLINT
        using S = State;
        const char* icon = state == S::Done ? look::mark::ok
                         : state == S::Failed ? look::mark::fail
                         : state == S::Cancelled ? look::mark::blocked : look::mark::off;
        const Color ic = state == S::Done ? look::ink::status_ok
                       : state == S::Failed ? look::ink::status_error : look::ink::muted;
        std::string dur = state == S::Running ? std::string{"   "} + look::mark::ellipsis
                        : duration.empty() ? std::string{look::mark::range} : duration;
        dur = detail::pad_left(std::move(dur), 7);
        Span what{detail, state == S::Failed ? look::tone::plain(look::ink::status_error) : look::tone::soft(look::ink::text)};
        what.fill = true;
        return Line::row({
            Span{selected ? look::mark::cursor : " ", look::tone::strong(look::ink::accent)},
            Span{std::string{icon} + " ", look::tone::strong(ic)},
            Span{name, state == S::Cancelled ? look::tone::strong(look::ink::muted) : look::tone::strong(hue)},
            Span{"  "},
            std::move(what),
            Span{"  " + dur, look::tone::soft()}}).build();
    }
};

// A child call's own output, opened under it on a dashed rail.
struct ChildOutput {
    std::string text;
    bool        failed = false;
    bool        more = false;      // "⋯ more in the full log"
    operator Element() const {                                                 // NOLINT
        const std::string rail = std::string{"   "} + look::mark::rail_dash + " ";
        if (more)
            return Line::row({Span{rail + look::mark::more + " more in the full log", look::tone::note()}}).build();
        Span b{text, failed ? look::tone::plain(look::ink::status_error) : look::tone::soft(look::ink::text)};
        b.fill = true;
        return Line::row({Span{rail, look::tone::soft(failed ? look::ink::status_error : look::ink::muted)},
                          std::move(b)}).build();
    }
};

} // namespace maya::rows
