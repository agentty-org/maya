#pragma once
// maya/terminal/replies.hpp — a terminal's answers, told apart from typing.
//
// Ask a terminal something (where's the cursor, which terminal are you, do
// you do mode N) and the answer arrives on the same input as the keys --
// sometimes late (over ssh, after the program that asked has gone), split
// across reads, or mixed with what was typed meanwhile. An app that reads
// raw input (maya::shared_host) must take the answers out before the keys
// go anywhere: typed into a shell, `[?2029;1$y` is junk on the prompt.
//
// This is the recognizer and the decoder. reply_length() says whether the
// bytes at hand are an answer (and how long), or the start of one still
// arriving, or not one at all; decode() reads what an answer says. The
// questions are here too, spelled once (ask_*), so asker and reader agree.
//
// What counts as an answer: OSC with a number (colours, clipboard), DCS
// replies (XTVERSION `DCS > | ... ST`, DECRQSS `DCS 1 $ r ... ST`), and
// CSI forms no key sends -- private `CSI ? ...` (DA1, DECRPM, kitty's flags)
// and `CSI > ... c` (DA2). The cursor report `CSI row ; col R` is NOT among
// them: it collides with modified F3 (`CSI 1 ; 2 R`), so only an app that
// is waiting for one (reply_length's `cursor_report` flag) takes it.
//
// No jaal: this is the device.

#include <charconv>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace maya::replies {

// ── the questions ─────────────────────────────────────────────────────────
/// Which terminal are you (XTVERSION): answered `DCS > | name version ST`.
inline constexpr std::string_view ask_version = "\x1b[>0q";
/// Where is the cursor (CPR): answered `CSI row ; col R`. Ask it last: the
/// terminal answers in order, so when this is in, every answer before it is.
inline constexpr std::string_view ask_cursor = "\x1b[6n";
/// Do you know DEC private mode `mode` (DECRQM): answered `CSI ? mode ; v $ y`.
[[nodiscard]] inline std::string ask_mode(int mode) {
    char b[24];
    const auto r = std::to_chars(b, b + sizeof b, mode);
    return "\x1b[?" + std::string(b, r.ptr) + "$p";
}

// ── telling answers from typing ───────────────────────────────────────────
inline constexpr std::size_t kNotAReply = std::string_view::npos;

/// The answer at s[0] (ESC), if it is one: its length; 0 when it's the
/// start of one not yet complete (hold it, read more); kNotAReply when it
/// isn't an answer -- a key, the Esc key, Alt+something. `cursor_report`:
/// also take `CSI row ; col R` (only while waiting for one).
[[nodiscard]] constexpr std::size_t reply_length(std::string_view s, bool cursor_report = false) noexcept {
    if (s.size() < 2 || s[0] != '\x1b') return kNotAReply;
    if (s[1] == ']' || s[1] == 'P') {  // OSC with a number / a DCS reply: up to BEL or ST
        if (s.size() == 2) return 0;
        if (s[1] == ']' && !(s[2] >= '0' && s[2] <= '9')) return kNotAReply;
        if (s[1] == 'P' && !(s[2] == '>' || s[2] == '!' || (s[2] >= '0' && s[2] <= '9'))) return kNotAReply;
        for (std::size_t i = 2; i < s.size(); ++i) {
            if (s[1] == ']' && s[i] == '\a') return i + 1;
            if (s[i] == '\x1b') return i + 1 < s.size() ? (s[i + 1] == '\\' ? i + 2 : kNotAReply) : 0;
        }
        return s.size() < 8192 ? 0 : kNotAReply;
    }
    if (s[1] == '[') {
        if (s.size() == 2) return 0;
        if (s[2] == '?' || s[2] == '>') {  // CSI ? ... final, CSI > ... c: no key sends these
            std::size_t j = 3;
            while (j < s.size() && ((s[j] >= '0' && s[j] <= '9') || s[j] == ';' || s[j] == ':')) ++j;
            if (j < s.size() && s[j] == '$') ++j;
            if (j >= s.size()) return j < 48 ? 0 : kNotAReply;
            const char f = s[j];
            if (s[2] == '>' && f != 'c') return kNotAReply;
            return (f >= 'a' && f <= 'z') || (f >= 'A' && f <= 'Z') ? j + 1 : kNotAReply;
        }
        if (cursor_report && s[2] >= '0' && s[2] <= '9') {  // CSI row ; col R
            std::size_t j = 2;
            bool semi = false;
            while (j < s.size() && ((s[j] >= '0' && s[j] <= '9') || (s[j] == ';' && !semi))) semi |= s[j++] == ';';
            if (j >= s.size()) return j < 16 ? 0 : kNotAReply;
            return s[j] == 'R' && semi ? j + 1 : kNotAReply;
        }
    }
    return kNotAReply;
}

// ── what an answer says ───────────────────────────────────────────────────
struct Reply {
    enum class Kind : unsigned char { other, version, mode, cursor };
    Kind kind = Kind::other;
    std::string_view version;  // version: "kitty(0.40.1)", "WezTerm 20240203"
    int mode = 0;              // mode: which DEC private mode
    int mode_value = 0;        // mode: 0 not recognised, 1 set, 2 reset, 3 always set, 4 always reset
    int row = 0, col = 0;      // cursor: 1-based
};

/// Read one whole answer (as reply_length() cut it). Views point into `r`.
[[nodiscard]] constexpr Reply decode(std::string_view r) noexcept {
    Reply out;
    const auto num = [](std::string_view s, int& v) {
        const auto res = std::from_chars(s.data(), s.data() + s.size(), v);
        return res.ec == std::errc{} ? static_cast<std::size_t>(res.ptr - s.data()) : std::size_t{0};
    };
    if (r.starts_with("\x1bP>|")) {
        out.kind = Reply::Kind::version;
        std::string_view v = r.substr(4);
        if (v.ends_with("\x1b\\")) v.remove_suffix(2);
        out.version = v;
    } else if (r.starts_with("\x1b[?") && r.ends_with("$y")) {
        std::string_view b = r.substr(3, r.size() - 5);
        const std::size_t n = num(b, out.mode);
        if (n && n < b.size() && b[n] == ';' && num(b.substr(n + 1), out.mode_value)) out.kind = Reply::Kind::mode;
    } else if (r.size() > 3 && r[1] == '[' && r.back() == 'R') {
        std::string_view b = r.substr(2, r.size() - 3);
        const std::size_t n = num(b, out.row);
        if (n && n < b.size() && b[n] == ';' && num(b.substr(n + 1), out.col)) out.kind = Reply::Kind::cursor;
    }
    return out;
}

/// A DECRPM value that means the terminal knows the mode (set or reset,
/// changeable or not).
[[nodiscard]] constexpr bool knows_mode(int mode_value) noexcept { return mode_value >= 1 && mode_value <= 4; }

}  // namespace maya::replies
