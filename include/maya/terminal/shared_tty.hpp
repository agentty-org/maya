#pragma once
// maya/terminal/shared_tty.hpp — a terminal maya SHARES with another
// program's output (a multiplexer, a pager over a live stream, an inline
// recorder): the bytes the app relays go straight through, untouched, and
// maya keeps what only it can keep -- the tty's raw mode, its rescue on a
// crash, raw input exactly as typed, the size, and a clean hand-back.
//
// The renderer-owned terminal (Screen) assumes maya draws every cell. Here
// it doesn't: most of the screen is somebody else's, so input is not
// parsed into keys (the app forwards bytes it didn't consume) and output
// is not diffed (the app's relay IS the frame). maya::shared_host
// (host/shared.hpp) runs a program on it.
//
// No jaal here: this is the device; the host is where maya meets jaal.
//
// Two implementations, one interface: the termios one below, and on Windows
// the console's (VT input and output modes, input records read through the
// reactor's console handle; its body is in src/terminal/shared_tty_win32.cpp
// so <windows.h> never reaches an app's headers).

#include "../platform/detect.hpp"

#if MAYA_OS_WINDOWS

#include <cstddef>
#include <string>
#include <string_view>

namespace maya {

namespace detail::shared_tty {
inline constexpr char kReset[] =
    "\x1b[?2026l\x1b[0m\x1b[?1049l\x1b[?25h\x1b[0 q\x1b[?2004l\x1b[?1l\x1b>"
    "\x1b[?9l\x1b[?1000l\x1b[?1002l\x1b[?1003l\x1b[?1006l\x1b[?2029l\x1b[?1004l\x1b[<99u\x1b[=0;1u\x1b[>4m";
}  // namespace detail::shared_tty

class SharedTty {
public:
    struct Size { int cols = 80, rows = 24; };

    [[nodiscard]] static constexpr std::string_view reset_modes() noexcept {
        return {detail::shared_tty::kReset, sizeof detail::shared_tty::kReset - 1};
    }

    SharedTty() = default;
    SharedTty(const SharedTty&) = delete;
    SharedTty& operator=(const SharedTty&) = delete;
    ~SharedTty() { cooked(); }

    /// Take the console (or, under mintty/MSYS2, the pty pipes): VT input
    /// and output, nothing echoed, no line editing, Ctrl+C as a byte, UTF-8.
    /// Armed so a crash gives it back. False if stdin isn't a terminal.
    /// (`in`/`out` are the standard stream numbers, for the POSIX signature.)
    [[nodiscard]] bool open(int in = 0, int out = 1) noexcept;

    [[nodiscard]] bool raw() const noexcept { return raw_; }
    /// What the reactor watches: the console input handle (signalled while
    /// records wait) or the input pipe.
    [[nodiscard]] void* input_handle() const noexcept { return in_; }
    [[nodiscard]] void* output_handle() const noexcept { return out_; }

    [[nodiscard]] Size size() const noexcept;

    /// One read of what's there: >0 bytes, 0 = nothing typed after all (a
    /// focus or resize record; see take_resize), -1 = the terminal is gone.
    [[nodiscard]] long read(char* buf, std::size_t cap) noexcept;
    /// Did a read see the window change size since the last call? (Windows
    /// has no SIGWINCH: the console says so in its input queue.)
    [[nodiscard]] bool take_resize() noexcept {
        const bool r = resized_;
        resized_ = false;
        return r;
    }

    void write(std::string_view bytes) noexcept;
    void drain_reports() noexcept;
    void release(std::string_view goodbye) noexcept {
        if (!raw_) return;
        write(goodbye);
        write(reset_modes());
        drain_reports();
        cooked();
    }
    void cooked() noexcept;
    static void swallow_reports(int in = 0) noexcept;
    /// Passing the terminal on across an exec (an upgrade in place) needs
    /// one process to become another: not here. "" (the caller gives the
    /// terminal back the usual way, and the next program takes it anew).
    [[nodiscard]] std::string pass_on() noexcept { return {}; }
    [[nodiscard]] bool open(int in, int out, std::string_view) noexcept { return open(in, out); }

private:
    void* in_ = nullptr;
    void* out_ = nullptr;
    bool console_ = false;      // false: mintty's pipes, raw already
    bool raw_ = false;
    bool resized_ = false;
    unsigned long in_mode_ = 0, out_mode_ = 0;
    unsigned in_cp_ = 0, out_cp_ = 0;
    wchar_t high_ = 0;          // a surrogate waiting for its other half
    Size last_{};
    std::string pending_;       // a win32-input-mode sequence cut by a read
    /// ConPTY and Windows Terminal hand a VT-input console app its keys as
    /// win32-input-mode (CSI Vk;Sc;Uc;Kd;Cs;Rc _, microsoft/terminal #4999)
    /// when they can: the key the user pressed, as the bytes it means.
    std::string decode_win32_input(std::string_view in);
};

/// The terminal's modes now, to put back after a program that may leave
/// them changed (an ssh session that dropped). And, while a child owns the
/// terminal, its keys: ^C goes to the child, not to us.
class TtySnapshot {
public:
    [[nodiscard]] static TtySnapshot save() noexcept;
    void restore() const noexcept;
    struct KeysToChild {
        KeysToChild() noexcept;
        ~KeysToChild();
        KeysToChild(const KeysToChild&) = delete;
        KeysToChild& operator=(const KeysToChild&) = delete;
    };
private:
    unsigned long in_ = 0, out_ = 0;
    bool ok_ = false;
};

}  // namespace maya

#else  // POSIX

#if !MAYA_PLATFORM_POSIX && !MAYA_PLATFORM_MACOS
#error "maya::SharedTty: no terminal backend for this OS"
#endif

#include <cerrno>
#include <csignal>
#include <cstddef>
#include <cstring>
#include <iterator>
#include <string>
#include <string_view>

#include <poll.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

namespace maya {

namespace detail::shared_tty {
// The crash rescue: what an app that dies abruptly owes the terminal, in a
// form a signal handler may use (a saved termios, a fixed string, write(2)).
inline int              g_in = -1, g_out = -1;
inline termios          g_saved{};
inline volatile sig_atomic_t g_armed = 0;
inline constexpr int    kFatal[] = {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT, SIGQUIT, SIGTRAP, SIGSYS};
inline struct sigaction g_old[std::size(kFatal)]{};
// Every mode an app on a shared tty may have turned on, back to the
// terminal's own: sync output, pen, alt screen, cursor (shown, default
// shape), bracketed paste, cursor keys, keypad, every mouse mode, focus
// reports, kitty keyboard flags (every level) and xterm's modifyOtherKeys
// -- left on, ⌃Q and friends would arrive as escape codes at the shell.
// (Not the scroll region: dropping it homes the cursor, and the app's
// goodbye knows where the cursor should be. A crash has no goodbye, so the
// rescue drops the region first: kRegion.)
inline constexpr char kReset[] =
    "\x1b[?2026l\x1b[0m\x1b[?1049l\x1b[?25h\x1b[0 q\x1b[?2004l\x1b[?1l\x1b>"
    "\x1b[?9l\x1b[?1000l\x1b[?1002l\x1b[?1003l\x1b[?1006l\x1b[?2029l\x1b[?1004l\x1b[<99u\x1b[=0;1u\x1b[>4m";
inline constexpr char kRegion[] = "\x1b[?2026l\x1b[r";
inline constexpr char kCrlf[] = "\r\n";

inline void rescue(int sig, siginfo_t* info, void*) {
    if (g_armed) {
        g_armed = 0;
        (void)!::write(g_out, kRegion, sizeof kRegion - 1);
        (void)!::write(g_out, kReset, sizeof kReset - 1);
        (void)!::write(g_out, kCrlf, sizeof kCrlf - 1);
        ::tcsetattr(g_in, TCSAFLUSH, &g_saved);
    }
    // ...and on to whoever had the signal before (the default: a core and
    // the right exit status; a sanitizer: its report). A real fault re-runs
    // the instruction when we return, which lands there with the details; a
    // signal that was sent (kill, abort) is sent again.
    //
    // Linux tells them apart: kill() and raise() say si_code SI_USER (<= 0).
    // macOS doesn't: `kill -SEGV` arrives with the same si_code (2) and
    // si_addr (0) as a null dereference. Returning there left the process
    // running with its terminal reset -- a window that no longer answered.
    // So on macOS it's always raised again: a real fault still dies of it
    // (only the sanitizer's fault address is lost).
    for (std::size_t i = 0; i < std::size(kFatal); ++i)
        if (kFatal[i] == sig) ::sigaction(sig, &g_old[i], nullptr);
#if MAYA_PLATFORM_MACOS
    const bool fault = false;
    (void)info;
#else
    const bool fault = (sig == SIGSEGV || sig == SIGBUS || sig == SIGFPE || sig == SIGILL) && info && info->si_code > 0;
#endif
    if (!fault) ::raise(sig);
}
}  // namespace detail::shared_tty

class SharedTty {
public:
    struct Size { int cols = 80, rows = 24; };

    /// Every mode a shared-tty app may have set, back to the terminal's own
    /// (what release() and the crash rescue send).
    [[nodiscard]] static constexpr std::string_view reset_modes() noexcept {
        return {detail::shared_tty::kReset, sizeof detail::shared_tty::kReset - 1};
    }

    SharedTty() = default;
    SharedTty(const SharedTty&) = delete;
    SharedTty& operator=(const SharedTty&) = delete;
    ~SharedTty() { cooked(); }

    /// Take the terminal on `in`/`out`: raw (every byte as typed, one at a
    /// time, nothing echoed), and armed so a crash gives it back. False if
    /// `in` isn't a terminal.
    [[nodiscard]] bool open(int in = STDIN_FILENO, int out = STDOUT_FILENO) noexcept {
        namespace d = detail::shared_tty;
        in_ = in;
        out_ = out;
        termios t{};
        if (::tcgetattr(in_, &t) != 0) return false;
        saved_ = t;
        d::g_in = in_;
        d::g_out = out_;
        d::g_saved = t;
        d::g_armed = 1;
        for (std::size_t i = 0; i < std::size(d::kFatal); ++i) {
            struct sigaction sa{};
            sa.sa_sigaction = d::rescue;
            sigemptyset(&sa.sa_mask);
            sa.sa_flags = SA_NODEFER | SA_SIGINFO;
            ::sigaction(d::kFatal[i], &sa, &d::g_old[i]);
        }
        ::cfmakeraw(&t);
        t.c_cc[VMIN] = 1;
        t.c_cc[VTIME] = 0;
        raw_ = ::tcsetattr(in_, TCSANOW, &t) == 0;
        return raw_;
    }

    [[nodiscard]] bool raw() const noexcept { return raw_; }
    [[nodiscard]] int input_handle() const noexcept { return in_; }
    [[nodiscard]] int output_handle() const noexcept { return out_; }

    [[nodiscard]] Size size() const noexcept {
        winsize ws{};
        if (::ioctl(out_, TIOCGWINSZ, &ws) != 0 || ws.ws_col == 0 || ws.ws_row == 0) return {};
        return {ws.ws_col, ws.ws_row};
    }

    /// One read of what's there (the caller saw it readable): >0 bytes,
    /// 0 = nothing after all (EINTR/EAGAIN), -1 = the terminal is gone.
    [[nodiscard]] long read(char* buf, std::size_t cap) noexcept {
        const ssize_t n = ::read(in_, buf, cap);
        if (n > 0) return n;
        if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) return 0;
        return -1;
    }

    /// All of `bytes`, in order. The terminal sets the pace: a slow one
    /// holds the writer here, which is the backpressure a relay wants (the
    /// app stops reading its source while the terminal catches up).
    void write(std::string_view bytes) noexcept {
        const char* p = bytes.data();
        std::size_t left = bytes.size();
        while (left > 0) {
            const ssize_t n = ::write(out_, p, left);
            if (n > 0) { p += n; left -= static_cast<std::size_t>(n); continue; }
            if (n < 0 && errno == EINTR) continue;
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                pollfd pf{out_, POLLOUT, 0};
                (void)::poll(&pf, 1, 100);
                continue;
            }
            return;  // the terminal is gone: nothing more to say to it
        }
    }

    /// After turning the terminal's reports off (mouse, focus): swallow what
    /// it already sent -- reports in flight would otherwise be read by the
    /// next program here (the shell) as typed junk like `[<35;12;5M`. Waits
    /// until input is quiet for 40 ms (at most 300 ms), then discards it.
    void drain_reports() noexcept {
        char buf[4096];
        for (int waited = 0; waited < 300;) {
            pollfd p{in_, POLLIN, 0};
            if (::poll(&p, 1, 40) <= 0) break;
            if (::read(in_, buf, sizeof buf) <= 0) break;
            waited += 40;
        }
        ::tcflush(in_, TCIFLUSH);
    }

    /// Give the terminal back: `goodbye` (the app's last bytes -- where the
    /// cursor goes, what's cleared), every mode reset, in-flight reports
    /// swallowed, cooked mode restored. Idempotent.
    void release(std::string_view goodbye) noexcept {
        if (!raw_) return;
        write(goodbye);
        write(reset_modes());
        drain_reports();
        cooked();
    }

    /// Back to cooked mode without saying anything (a child takes the tty
    /// next and sets it up itself).
    void cooked() noexcept {
        detail::shared_tty::g_armed = 0;
        if (!raw_) return;
        ::tcsetattr(in_, TCSAFLUSH, &saved_);
        raw_ = false;
    }

    /// Pass the terminal on to the program this one execs next (an upgrade
    /// in place), exactly as it is: still raw, no mode reset, nothing read
    /// or flushed -- keys typed meanwhile wait in the terminal for it. The
    /// rescue is disarmed (it's the next program's to arm). Returns what that
    /// program's open(in, out, token) takes: the modes to give back at the
    /// very end, which this process never got to.
    [[nodiscard]] std::string pass_on() noexcept {
        detail::shared_tty::g_armed = 0;
        if (!raw_) return {};
        raw_ = false;  // (not ours to give back any more)
        static constexpr char hex[] = "0123456789abcdef";
        std::string token = "tty1:";
        const auto* p = reinterpret_cast<const unsigned char*>(&saved_);
        for (std::size_t i = 0; i < sizeof saved_; ++i) {
            token += hex[p[i] >> 4];
            token += hex[p[i] & 15];
        }
        return token;
    }

    /// Take a terminal passed on by pass_on() (the program before this one,
    /// in this process): raw as it is, armed, and at the end the modes it
    /// had before that program took it. A token that doesn't read takes the
    /// terminal anew (open()).
    [[nodiscard]] bool open(int in, int out, std::string_view token) noexcept {
        termios saved{};
        constexpr std::string_view tag = "tty1:";
        if (!token.starts_with(tag) || token.size() != tag.size() + 2 * sizeof saved) return open(in, out);
        auto* p = reinterpret_cast<unsigned char*>(&saved);
        for (std::size_t i = 0; i < sizeof saved; ++i) {
            const auto nib = [](char c) { return c >= 'a' ? c - 'a' + 10 : c - '0'; };
            p[i] = static_cast<unsigned char>(nib(token[tag.size() + 2 * i]) << 4 | nib(token[tag.size() + 2 * i + 1]));
        }
        if (!open(in, out)) return false;  // (raw again -- it was -- and armed)
        saved_ = saved;
        detail::shared_tty::g_saved = saved;
        return true;
    }

    /// Raw for a moment, to swallow a dead session's reports (a child that
    /// owned the tty died without turning its mouse off): raw, drain, back.
    static void swallow_reports(int in = STDIN_FILENO) noexcept {
        termios saved{};
        if (::tcgetattr(in, &saved) != 0) return;
        termios t = saved;
        ::cfmakeraw(&t);
        t.c_cc[VMIN] = 1;
        t.c_cc[VTIME] = 0;
        if (::tcsetattr(in, TCSANOW, &t) != 0) return;
        SharedTty probe;
        probe.in_ = in;
        probe.drain_reports();
        ::tcsetattr(in, TCSAFLUSH, &saved);
    }

private:
    int in_ = STDIN_FILENO, out_ = STDOUT_FILENO;
    termios saved_{};
    bool raw_ = false;
};

/// The terminal's modes now, to put back after a program that may leave
/// them changed (an ssh session that dropped). And, while a child owns the
/// terminal, its keys: ^C goes to the child, not to us.
class TtySnapshot {
public:
    [[nodiscard]] static TtySnapshot save() noexcept {
        TtySnapshot m;
        m.ok_ = ::tcgetattr(STDIN_FILENO, &m.t_) == 0;
        return m;
    }
    void restore() const noexcept {
        if (ok_) ::tcsetattr(STDIN_FILENO, TCSANOW, &t_);
    }
    struct KeysToChild {
        KeysToChild() noexcept {
            struct sigaction ign{};
            ign.sa_handler = SIG_IGN;
            ::sigaction(SIGINT, &ign, &int_);
            ::sigaction(SIGQUIT, &ign, &quit_);
        }
        ~KeysToChild() {
            ::sigaction(SIGINT, &int_, nullptr);
            ::sigaction(SIGQUIT, &quit_, nullptr);
        }
        KeysToChild(const KeysToChild&) = delete;
        KeysToChild& operator=(const KeysToChild&) = delete;
    private:
        struct sigaction int_{}, quit_{};
    };
private:
    termios t_{};
    bool ok_ = false;
};

}  // namespace maya

#endif  // POSIX
