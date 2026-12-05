// test_suspend_scrollback — a frame that hands the terminal to a child
// process (Cmd::suspend: ^E opens $EDITOR, ^G runs a code block) must not
// print rows that were already in native scrollback a second time when it
// repaints afterwards, and must not leave a stale copy of itself on screen
// for the child's output to scroll into history.
//
// The bug: Device::suspend finalized the frame and re-seeded Empty, so the
// first paint after the child was a plain case-(A) paint of the WHOLE
// canvas from the cursor. Every row of the live frame that had already
// scrolled off was emitted again: with a 150-row live tail on a 30-row
// screen, about 120 rows of transcript appeared twice in the user's history,
// with a stale composer/status bar between the copies.
//
// The fix (InlineFrame<Synced|Stale>::released_to_child): erase the frame's
// on-screen rows, park the cursor at their top, and keep a Fresh frame that
// remembers which rows are in scrollback. Its first paint resumes below
// them when the canvas still starts with them; otherwise (a width change,
// a canvas that no longer matches) it paints at most one screen.
//
// Every scenario below checks the user-visible property on a terminal
// emulator with real scrollback: each canvas row label appears EXACTLY
// once across scrollback + screen, in order, and nothing of the frame is
// left above the child's output.

#include "maya/render/inline_frame.hpp"
#include "maya/render/canvas.hpp"
#include "maya/terminal/writer.hpp"
#include "check.hpp"

#include <fcntl.h>
#include <unistd.h>

#include <optional>
#include <print>
#include <string>
#include <vector>

using namespace maya;
using namespace maya::inline_frame;

namespace {

int failures = 0;
void expect(bool ok, const std::string& msg) {
    if (!ok) { ++failures; std::println(stderr, "  FAIL: {}", msg); }
    MAYA_TEST_CHECK(ok, msg.c_str());
}

std::pair<Writer, int> make_pipe_writer() {
    int fds[2];
    if (pipe(fds) != 0) std::abort();
    fcntl(fds[1], F_SETFL, fcntl(fds[1], F_GETFL, 0) | O_NONBLOCK);
    fcntl(fds[0], F_SETFL, fcntl(fds[0], F_GETFL, 0) | O_NONBLOCK);
    return {Writer{static_cast<platform::NativeHandle>(fds[1])}, fds[0]};
}

std::string read_fd(int rfd) {
    std::string s;
    char buf[8192];
    for (;;) {
        const ssize_t n = read(rfd, buf, sizeof buf);
        if (n <= 0) break;
        s.append(buf, static_cast<std::size_t>(n));
    }
    return s;
}

// Minimal VT with native scrollback: a row that scrolls off the top is
// appended to `scrollback` and never changes again.
struct TermEmu {
    int cols, rows, cx = 0, cy = 0;
    bool decawm = true;
    std::vector<std::string> screen, scrollback;

    TermEmu(int c, int r) : cols(c), rows(r) {
        screen.assign(static_cast<std::size_t>(r), std::string(static_cast<std::size_t>(c), ' '));
    }
    std::string& line(int y) { return screen[static_cast<std::size_t>(y)]; }
    void newline() {
        if (cy < rows - 1) { ++cy; return; }
        std::string top = screen.front();
        while (!top.empty() && top.back() == ' ') top.pop_back();
        scrollback.push_back(std::move(top));
        screen.erase(screen.begin());
        screen.push_back(std::string(static_cast<std::size_t>(cols), ' '));
    }
    void put(char ch) {
        if (cx >= cols) { if (decawm) { cx = 0; newline(); } else cx = cols - 1; }
        line(cy)[static_cast<std::size_t>(cx++)] = ch;
    }
    void erase_eol() { for (int x = cx; x < cols; ++x) line(cy)[static_cast<std::size_t>(x)] = ' '; }
    void feed(const std::string& b) {
        for (std::size_t i = 0; i < b.size();) {
            const unsigned char ch = static_cast<unsigned char>(b[i]);
            if (ch == '\r') { cx = 0; ++i; }
            else if (ch == '\n') { newline(); ++i; }
            else if (ch == 0x1b) i = esc(b, i);
            else { if (ch >= 0x20) put(ch < 128 ? static_cast<char>(ch) : '?'); ++i; }
        }
    }
    std::size_t esc(const std::string& b, std::size_t i) {
        if (i + 1 >= b.size()) return b.size();
        if (b[i + 1] == ']') {                       // OSC: skip to ST / BEL
            std::size_t j = i + 2;
            while (j < b.size() && b[j] != '\a' && !(b[j] == '\x1b' && j + 1 < b.size() && b[j + 1] == '\\')) ++j;
            return j < b.size() && b[j] == '\a' ? j + 1 : j + 2;
        }
        if (b[i + 1] != '[') return i + 2;
        std::size_t j = i + 2;
        bool priv = false;
        if (j < b.size() && (b[j] == '?' || b[j] == '>' || b[j] == '<' || b[j] == '=')) { priv = b[j] == '?'; ++j; }
        int p = 0; bool have = false;
        while (j < b.size() && ((b[j] >= '0' && b[j] <= '9') || b[j] == ';' || b[j] == ' ')) {
            if (b[j] >= '0' && b[j] <= '9') { p = p * 10 + (b[j] - '0'); have = true; }
            ++j;
        }
        if (j >= b.size()) return b.size();
        const int n = have ? p : 0;
        switch (b[j]) {
            case 'A': cy = std::max(0, cy - (n ? n : 1)); break;
            case 'B': for (int k = 0; k < (n ? n : 1); ++k) newline(); break;
            case 'C': cx = std::min(cols, cx + (n ? n : 1)); break;
            case 'G': cx = std::max(0, n - 1); break;
            case 'H': cx = cy = 0; break;
            case 'K':
                if (n == 2) line(cy).assign(static_cast<std::size_t>(cols), ' ');
                else erase_eol();
                break;
            case 'J':
                if (n >= 2) { if (n == 3) scrollback.clear(); for (auto& l : screen) l.assign(static_cast<std::size_t>(cols), ' '); }
                else { erase_eol(); for (int y = cy + 1; y < rows; ++y) line(y).assign(static_cast<std::size_t>(cols), ' '); }
                break;
            case 'h': if (priv && n == 7) decawm = true; break;
            case 'l': if (priv && n == 7) decawm = false; break;
            default: break;
        }
        return j + 1;
    }
    std::vector<std::string> transcript() const {
        auto t = scrollback;
        for (auto s : screen) { while (!s.empty() && s.back() == ' ') s.pop_back(); t.push_back(std::move(s)); }
        return t;
    }
};

// A canvas whose row y reads "<tag>-<y>" (labels unique per row), plus a
// two-row "chrome" footer that stands in for the composer + status bar.
Canvas frame_canvas(StylePool& pool, int W, int rows, const std::string& tag) {
    Canvas c(W, rows + 8, &pool);
    const auto sid = pool.intern(Style{});
    for (int y = 0; y < rows - 2; ++y) c.write_text(0, y, tag + "-" + std::to_string(y), sid);
    c.write_text(0, rows - 2, "CHROME-composer", sid);
    c.write_text(0, rows - 1, "CHROME-status", sid);
    return c;
}

// Every label "<tag>-<k>" for k < n appears exactly once, in order.
void expect_each_once(const TermEmu& emu, const std::string& tag, int n, const std::string& what) {
    const auto all = emu.transcript();
    int last = -1;
    for (int k = 0; k < n; ++k) {
        const std::string want = tag + "-" + std::to_string(k);
        int hits = 0, at = -1;
        for (int y = 0; y < static_cast<int>(all.size()); ++y)
            if (all[static_cast<std::size_t>(y)] == want) { ++hits; at = y; }
        if (hits != 1) {
            expect(false, what + ": '" + want + "' appears " + std::to_string(hits) + " times");
            return;
        }
        if (at < last) { expect(false, what + ": '" + want + "' out of order"); return; }
        last = at;
    }
}

int count(const TermEmu& emu, const std::string& s) {
    int n = 0;
    for (const auto& l : emu.transcript()) n += (l == s);
    return n;
}

// Paint frames until Synced, feeding the emulator.
InlineFrame<Synced> paint(InlineCoherence&& c, TermEmu& emu, StylePool& pool, Writer& w, int rfd,
                          const Canvas& cv, int term_h) {
    auto out = std::visit([&](auto&& arm) -> RenderOutcome {
        using T = std::decay_t<decltype(arm)>;
        if constexpr (std::is_same_v<T, InlineFrame<Empty>>)
            return std::move(arm).seed().render(cv, content_rows(cv), term_rows_for_test(term_h), pool, w, false);
        else if constexpr (std::is_same_v<T, InlineFrame<Fresh>>)
            return std::move(arm).render(cv, content_rows(cv), term_rows_for_test(term_h), pool, w, false);
        else if constexpr (std::is_same_v<T, InlineFrame<Synced>>) {
            auto wit = arm.verify();
            auto proof = arm.check_scrollback(cv, term_h);
            if (!wit || !proof) std::abort();
            return std::move(arm).render(cv, content_rows(cv), term_rows_for_test(term_h), pool, w,
                                         *std::move(wit), *std::move(proof), false);
        } else if constexpr (std::is_same_v<T, InlineFrame<Stale>>)
            return std::move(arm).render(cv, content_rows(cv), term_rows_for_test(term_h), pool, w, false);
        else std::abort();
    }, std::move(c));
    emu.feed(read_fd(rfd));
    auto* s = std::get_if<InlineFrame<Synced>>(&out);
    if (!s) std::abort();
    return std::move(*s);
}

// The child: prints `lines` lines at the cursor (a command's output, or an
// editor's screen in the primary buffer).
void child_prints(TermEmu& emu, const std::string& tag, int lines) {
    std::string s;
    for (int i = 0; i < lines; ++i) s += tag + "-" + std::to_string(i) + "\r\n";
    emu.feed(s);
}

// ─────────────────────────────────────────────────────────────────────────
// Scenarios
// ─────────────────────────────────────────────────────────────────────────

// The reported shape: a live frame far taller than the screen, a child that
// prints nothing that scrolls (an alt-screen editor such as vim), repaint.
void tall_frame_quiet_child(int child_lines) {
    std::println("--- tall frame, child prints {} lines ---", child_lines);
    const int W = 60, H = 20, ROWS = 75;
    StylePool pool;
    auto [w, rfd] = make_pipe_writer();
    TermEmu emu(W, H);
    Canvas c = frame_canvas(pool, W, ROWS, "T");

    InlineFrame<Synced> s = paint(InlineFrame<Empty>{}, emu, pool, w, rfd, c, H);
    expect_each_once(emu, "T", ROWS - 2, "before suspend");

    std::string bytes;
    InlineFrame<Fresh> f = std::move(s).released_to_child(bytes);
    emu.feed(bytes);
    expect(count(emu, "CHROME-composer") == 0 && count(emu, "CHROME-status") == 0,
           "the frame's on-screen rows are erased before the child runs");
    expect(f.resumes_below_history(), "the released frame remembers its scrollback");

    child_prints(emu, "CHILD", child_lines);
    InlineFrame<Synced> after = paint(std::move(f), emu, pool, w, rfd, c, H);
    (void)after;
    expect_each_once(emu, "T", ROWS - 2, "after repaint");
    expect_each_once(emu, "CHILD", child_lines, "child output");
    expect(count(emu, "CHROME-composer") == 1, "exactly one composer after the repaint");
}

// The frame changed while the child ran (the editor's text landed in the
// composer, so the bottom rows differ) but its top is the same: still no
// duplicate, and the new bottom shows.
void frame_changed_bottom() {
    std::println("--- frame bottom changed while suspended ---");
    const int W = 60, H = 20, ROWS = 70;
    StylePool pool;
    auto [w, rfd] = make_pipe_writer();
    TermEmu emu(W, H);
    Canvas c = frame_canvas(pool, W, ROWS, "T");
    InlineFrame<Synced> s = paint(InlineFrame<Empty>{}, emu, pool, w, rfd, c, H);
    std::string bytes;
    InlineFrame<Fresh> f = std::move(s).released_to_child(bytes);
    emu.feed(bytes);
    child_prints(emu, "CHILD", 3);

    Canvas c2 = frame_canvas(pool, W, ROWS + 4, "T");   // grew: a new turn below
    (void)paint(std::move(f), emu, pool, w, rfd, c2, H);
    expect_each_once(emu, "T", ROWS + 2, "after a taller repaint");
}

// A host trim (commit_inline_prefix) between the suspend and the repaint
// drops rows off the top of the canvas: the resume point must follow it.
void trimmed_while_suspended() {
    std::println("--- canvas trimmed before the repaint ---");
    const int W = 60, H = 20, ROWS = 80, TRIM = 30;
    StylePool pool;
    auto [w, rfd] = make_pipe_writer();
    TermEmu emu(W, H);
    Canvas c = frame_canvas(pool, W, ROWS, "T");
    InlineFrame<Synced> s = paint(InlineFrame<Empty>{}, emu, pool, w, rfd, c, H);
    std::string bytes;
    InlineFrame<Fresh> f = std::move(s).released_to_child(bytes);
    emu.feed(bytes);
    child_prints(emu, "CHILD", 2);
    f = std::move(f).history_trimmed(TRIM);

    // The trimmed canvas: rows [TRIM, ROWS) of the old one, at the top.
    Canvas c2(W, ROWS + 8, &pool);
    const auto sid = pool.intern(Style{});
    for (int y = TRIM; y < ROWS - 2; ++y) c2.write_text(0, y - TRIM, "T-" + std::to_string(y), sid);
    c2.write_text(0, ROWS - TRIM - 2, "CHROME-composer", sid);
    c2.write_text(0, ROWS - TRIM - 1, "CHROME-status", sid);
    (void)paint(std::move(f), emu, pool, w, rfd, c2, H);
    expect_each_once(emu, "T", ROWS - 2, "after a trim during the suspend");
}

// A canvas that no longer starts with what is in scrollback (a thread switch
// or a rewrap while suspended): never more than one screen is re-emitted, so
// at most the visible tail repeats, never the history.
void unrelated_canvas() {
    std::println("--- unrelated canvas after the child ---");
    const int W = 60, H = 20, ROWS = 70;
    StylePool pool;
    auto [w, rfd] = make_pipe_writer();
    TermEmu emu(W, H);
    Canvas c = frame_canvas(pool, W, ROWS, "T");
    InlineFrame<Synced> s = paint(InlineFrame<Empty>{}, emu, pool, w, rfd, c, H);
    const std::size_t sb_before = emu.scrollback.size();
    std::string bytes;
    InlineFrame<Fresh> f = std::move(s).released_to_child(bytes);
    emu.feed(bytes);
    Canvas other = frame_canvas(pool, W, ROWS, "U");
    (void)paint(std::move(f), emu, pool, w, rfd, other, H);
    expect(emu.scrollback.size() - sb_before <= static_cast<std::size_t>(H),
           "a mismatched canvas re-emits at most one screen");
    expect_each_once(emu, "T", ROWS - H - 2 > 0 ? ROWS - H : 0, "history untouched");
}

// A frame that fits the screen (a short session): nothing in scrollback,
// everything repaints, nothing doubled.
void short_frame() {
    std::println("--- short frame ---");
    const int W = 60, H = 20, ROWS = 12;
    StylePool pool;
    auto [w, rfd] = make_pipe_writer();
    TermEmu emu(W, H);
    Canvas c = frame_canvas(pool, W, ROWS, "T");
    InlineFrame<Synced> s = paint(InlineFrame<Empty>{}, emu, pool, w, rfd, c, H);
    std::string bytes;
    InlineFrame<Fresh> f = std::move(s).released_to_child(bytes);
    emu.feed(bytes);
    expect(!f.resumes_below_history(), "nothing in scrollback to resume below");
    child_prints(emu, "CHILD", 4);
    (void)paint(std::move(f), emu, pool, w, rfd, c, H);
    expect_each_once(emu, "T", ROWS - 2, "short frame repaint");
    expect_each_once(emu, "CHILD", 4, "child output kept");
}

// A frame that overflowed, then SHRANK (a fold collapsed): its top stays in
// scrollback and the screen below its new bottom is blank. The release must
// erase only the rows it occupies and resume below exactly what scrolled.
void shrunk_after_overflow() {
    std::println("--- frame shrank after overflowing ---");
    const int W = 60, H = 20;
    StylePool pool;
    auto [w, rfd] = make_pipe_writer();
    TermEmu emu(W, H);
    Canvas tall = frame_canvas(pool, W, 60, "T");
    InlineFrame<Synced> s = paint(InlineFrame<Empty>{}, emu, pool, w, rfd, tall, H);
    Canvas shorter = frame_canvas(pool, W, 52, "T");      // same prefix, 8 rows fewer
    s = paint(std::move(s), emu, pool, w, rfd, shorter, H);
    expect(s.screen_rows() == H - 8, "screen_rows tracks a shrink below the fold");

    std::string bytes;
    InlineFrame<Fresh> f = std::move(s).released_to_child(bytes);
    emu.feed(bytes);
    child_prints(emu, "CHILD", 2);
    (void)paint(std::move(f), emu, pool, w, rfd, shorter, H);
    expect_each_once(emu, "T", 50, "after a shrink, suspend and repaint");
}

// Two suspends in a row: the second release must start from the state the
// first repaint left, not from stale bookkeeping.
void twice() {
    std::println("--- two suspends ---");
    const int W = 60, H = 20, ROWS = 64;
    StylePool pool;
    auto [w, rfd] = make_pipe_writer();
    TermEmu emu(W, H);
    Canvas c = frame_canvas(pool, W, ROWS, "T");
    InlineFrame<Synced> s = paint(InlineFrame<Empty>{}, emu, pool, w, rfd, c, H);
    for (int round = 0; round < 2; ++round) {
        std::string bytes;
        InlineFrame<Fresh> f = std::move(s).released_to_child(bytes);
        emu.feed(bytes);
        child_prints(emu, "CHILD" + std::to_string(round), 3);
        s = paint(std::move(f), emu, pool, w, rfd, c, H);
    }
    expect_each_once(emu, "T", ROWS - 2, "after two suspends");
    expect(count(emu, "CHROME-composer") == 1, "one composer after two suspends");
}

}  // namespace

int main() {
    tall_frame_quiet_child(0);
    tall_frame_quiet_child(7);
    tall_frame_quiet_child(45);
    frame_changed_bottom();
    trimmed_while_suspended();
    unrelated_canvas();
    short_frame();
    shrunk_after_overflow();
    twice();
    if (failures) { std::println(stderr, "{} failure(s)", failures); return 1; }
    std::println("all suspend scrollback checks passed");
    return 0;
}
