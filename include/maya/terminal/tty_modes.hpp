#pragma once
// maya/terminal/tty_modes.hpp — what an app on a shared terminal asks of the
// REAL terminal, said once, and only when it changes.
//
// An app sharing a terminal with a program it relays (maya::shared_host)
// can't just write mode sequences as it goes: the program it relays writes
// them too, a terminal keeps the last one set, and some keep them per
// screen. So the app keeps the terminal's modes itself, and this is the
// record: what the terminal has been told, and the bytes that move it to
// what's wanted now -- nothing when it's there already. A terminal whose
// state is unknown (it just switched screens, a reset went by) is
// forget()-ten, and the next request says everything.
//
// The modes here are the ones that change what the terminal SENDS the app
// (mouse reports, key encodings) and how it scrolls -- the ones a leftover
// would break the shell with. Cell drawing is maya::placed; restoring a
// program's cursor and pen is toe's (toe::term::paint_cursor_state).
//
// No jaal: this is the device.

#include <charconv>
#include <cstdint>
#include <string>

namespace maya {

class TtyModes {
public:
    /// How the app takes the mouse.
    enum class Mouse : std::uint8_t {
        off,      // the terminal's own: wheel scrolls its scrollback, drag selects
        passive,  // clicks and motion reported, the wheel and selection stay the
                  // terminal's (DECSET 2029, where the terminal has it)
        full,     // everything reported: press, release, drag, motion, the wheel
    };

    /// The terminal can't do SGR mouse reports (the Linux console): full
    /// grabs leave the legacy encoding on.
    void set_legacy_mouse(bool legacy) noexcept { legacy_mouse_ = legacy; }
    /// The terminal knows passive tracking: turning the mouse off also says
    /// 2029 off (a terminal that doesn't would print nothing, but there's
    /// no need to send it).
    void set_passive_capable(bool capable) noexcept { passive_capable_ = capable; }

    /// Bytes that take the mouse as `m` asks.
    [[nodiscard]] std::string mouse(Mouse m) {
        if (m == mouse_ && mouse_known_) return {};
        mouse_ = m;
        mouse_known_ = true;
        // everything off first: terminals keep the last mode set, and a
        // stale encoding would garble the reports the app parses
        std::string out = passive_capable_ ? "\x1b[?2029l" : "";
        out += "\x1b[?1003l\x1b[?1002l\x1b[?1000l\x1b[?9l\x1b[?1005l\x1b[?1015l\x1b[?1016l";
        switch (m) {
            case Mouse::off: out += "\x1b[?1006l"; break;
            case Mouse::passive: out += "\x1b[?2029;1003h"; break;
            case Mouse::full:
                // 1000, 1002, 1003 in turn: each replaces the last, so a
                // terminal that doesn't know any-motion still keeps drags, and
                // one that knows neither still sends clicks
                out += "\x1b[?1000h\x1b[?1002h\x1b[?1003h";
                if (!legacy_mouse_) out += "\x1b[?1006h";
                break;
        }
        return out;
    }
    [[nodiscard]] Mouse mouse() const noexcept { return mouse_; }

    /// Bytes that set the keyboard as the relayed program wants it: kitty
    /// keyboard `flags` (said as the whole set, CSI = flags u, never a push:
    /// a program that dies can't leave one behind) and xterm's
    /// modifyOtherKeys level (0: the terminal's own setting, not a forced 0).
    [[nodiscard]] std::string keyboard(int kitty_flags, int modify_other_keys) {
        std::string out;
        if (kitty_flags != kitty_) {
            out += "\x1b[=";
            put(out, kitty_flags);
            out += ";1u";
        }
        if (modify_other_keys != mok_) {
            if (modify_other_keys) {
                out += "\x1b[>4;";
                put(out, modify_other_keys);
                out += 'm';
            } else {
                out += "\x1b[>4m";
            }
        }
        kitty_ = kitty_flags;
        mok_ = modify_other_keys;
        return out;
    }

    /// Bytes for a scroll region of rows [top, bottom] (0-based, inclusive).
    /// DECSTBM homes the cursor: put it where it belongs after.
    [[nodiscard]] static std::string region(int top, int bottom) {
        std::string out = "\x1b[";
        put(out, top + 1);
        out += ';';
        put(out, bottom + 1);
        out += 'r';
        return out;
    }
    /// The whole screen scrolls again (and the cursor is homed).
    [[nodiscard]] static std::string_view no_region() noexcept { return "\x1b[r"; }

    /// Onto the terminal's alternate screen, cleared; and back to the main
    /// screen as it was. The terminal keeps some modes per screen: forget()
    /// after either.
    [[nodiscard]] static std::string_view enter_alt_screen() noexcept { return "\x1b[?1049h\x1b[H\x1b[2J"; }
    [[nodiscard]] static std::string_view leave_alt_screen() noexcept { return "\x1b[?1049l"; }

    /// `body` as one frame: the terminal holds its picture still until all
    /// of it has landed (DEC 2026), so a redraw never shows half-done. When
    /// the relayed program has a frame of its own open, it's left open for
    /// the program to close.
    [[nodiscard]] static std::string frame(std::string_view body, bool program_frame_open) {
        std::string out = "\x1b[?2026h";
        out += body;
        if (!program_frame_open) out += "\x1b[?2026l";
        return out;
    }

    /// The terminal's state is unknown (a screen switch, a reset): the next
    /// request says everything.
    void forget_keyboard() noexcept { kitty_ = mok_ = -1; }
    void forget_mouse() noexcept { mouse_known_ = false; }
    void forget() noexcept {
        forget_keyboard();
        forget_mouse();
    }

private:
    static void put(std::string& out, int v) {
        char b[12];
        const auto r = std::to_chars(b, b + sizeof b, v);
        out.append(b, r.ptr);
    }
    Mouse mouse_ = Mouse::off;
    bool mouse_known_ = true;
    int kitty_ = 0, mok_ = 0;  // a fresh terminal: no kitty flags, its own modifyOtherKeys
    bool legacy_mouse_ = false, passive_capable_ = false;
};

}  // namespace maya
