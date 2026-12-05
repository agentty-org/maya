// test_tty_modes — maya::TtyModes and maya::replies: what an app on a
// shared terminal asks of the real terminal, and how it reads the answers.
//
//   TtyModes  a mode is said when it changes, never twice; a forgotten
//             terminal is told everything again; turning the mouse off
//             leaves no tracking or encoding on
//   replies   answers are told apart from typing however they're split,
//             the cursor report only when asked for (it is also modified F3),
//             and decode() reads what they say

#include <maya/terminal/replies.hpp>
#include <maya/terminal/tty_modes.hpp>

#include <cstdio>
#include <cstdlib>
#include <string>

#define CHECK(cond) do {                                                  \
    if (!(cond)) {                                                        \
        std::fprintf(stderr, "\n  HARD FAIL at %s:%d: %s\n",            \
                     __FILE__, __LINE__, #cond);                         \
        std::abort();                                                    \
    }                                                                    \
} while (0)

namespace {

using M = maya::TtyModes::Mouse;

void test_mouse() {
    maya::TtyModes t;
    CHECK(t.mouse(M::off).empty());                                     // a fresh terminal: off already
    const std::string full = t.mouse(M::full);
    CHECK(full.find("\x1b[?1003h") != std::string::npos && full.find("\x1b[?1006h") != std::string::npos);
    CHECK(t.mouse(M::full).empty());                                    // said once
    const std::string off = t.mouse(M::off);
    CHECK(off.find("\x1b[?1003l") != std::string::npos && off.find("\x1b[?1006l") != std::string::npos);
    CHECK(off.find('h') == std::string::npos);                          // nothing left on
    t.forget_mouse();
    CHECK(!t.mouse(M::off).empty());                                    // unknown: said again
    maya::TtyModes legacy;
    legacy.set_legacy_mouse(true);
    CHECK(legacy.mouse(M::full).find("1006h") == std::string::npos);    // the console: no SGR
    maya::TtyModes passive;
    passive.set_passive_capable(true);
    CHECK(passive.mouse(M::passive).find("\x1b[?2029;1003h") != std::string::npos);
    CHECK(passive.mouse(M::full).starts_with("\x1b[?2029l"));          // passive off before full on
}

void test_keyboard() {
    maya::TtyModes t;
    CHECK(t.keyboard(0, 0).empty());                                    // as a fresh terminal has it
    CHECK(t.keyboard(5, 0) == "\x1b[=5;1u");                            // set, never pushed
    CHECK(t.keyboard(5, 2) == "\x1b[>4;2m");                            // only what changed
    CHECK(t.keyboard(5, 0) == "\x1b[>4m");                              // off: the terminal's own, not 0
    t.forget_keyboard();
    CHECK(t.keyboard(5, 0) == "\x1b[=5;1u\x1b[>4m");                    // unknown: everything
}

void test_frame_and_region() {
    CHECK(maya::TtyModes::frame("X", false) == "\x1b[?2026hX\x1b[?2026l");
    CHECK(maya::TtyModes::frame("X", true) == "\x1b[?2026hX");          // the program's own frame stays open
    CHECK(maya::TtyModes::region(0, 22) == "\x1b[1;23r");
}

void test_replies() {
    namespace r = maya::replies;
    CHECK(r::reply_length("\x1b[?2029;1$yrest") == 11);
    CHECK(r::reply_length("\x1bP>|kitty(0.40)\x1b\\x") == 17);
    CHECK(r::reply_length("\x1b]11;rgb:0/0/0\a") == 15);
    CHECK(r::reply_length("\x1b[>1;4000;0c") == 12);                    // DA2
    CHECK(r::reply_length("\x1b[?62;22c") == 9);                        // DA1
    // split anywhere: the start of an answer is held, never typed
    const std::string_view a = "\x1bP>|kitty\x1b\\";
    for (std::size_t k = 2; k < a.size(); ++k) CHECK(r::reply_length(a.substr(0, k)) == 0);
    // keys are not answers
    CHECK(r::reply_length("\x1b[A") == r::kNotAReply);
    CHECK(r::reply_length("\x1b[1;5C") == r::kNotAReply);
    CHECK(r::reply_length("\x1b]") == 0);                               // (Alt+] or an OSC: wait and see)
    CHECK(r::reply_length("\x1b]x") == r::kNotAReply);                  // Alt+] then x
    CHECK(r::reply_length("\x1bx") == r::kNotAReply);
    // the cursor report is modified F3 to anyone not waiting for one
    CHECK(r::reply_length("\x1b[1;2R") == r::kNotAReply);
    CHECK(r::reply_length("\x1b[12;40R", true) == 8);
    CHECK(r::reply_length("\x1b[12;4", true) == 0);
    // what they say
    CHECK(r::decode("\x1bP>|WezTerm 2024\x1b\\").version == "WezTerm 2024");
    const auto mode = r::decode("\x1b[?1006;2$y");
    CHECK(mode.kind == r::Reply::Kind::mode && mode.mode == 1006 && mode.mode_value == 2 && r::knows_mode(mode.mode_value));
    const auto cur = r::decode("\x1b[12;40R");
    CHECK(cur.kind == r::Reply::Kind::cursor && cur.row == 12 && cur.col == 40);
    CHECK(r::ask_mode(2029) == "\x1b[?2029$p");
}

}  // namespace

int main() {
    test_mouse();
    test_keyboard();
    test_frame_and_region();
    test_replies();
    std::puts("  ok    tty modes said once, answers told from typing");
    return 0;
}
