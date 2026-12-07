// test_shared_host — maya::shared_host in a real pty: a program on a terminal
// it shares (a multiplexer's shape). It must:
//   * get every typed byte exactly as typed (TtyInput), never parsed
//   * write what it relays (Relay) straight through, in order
//   * report the size (TtyResize on SIGWINCH)
//   * give the terminal back on quit: the app's goodbye, every mode reset,
//     cooked termios
//   * give it back on a crash too (a sent SIGSEGV): modes reset, cooked,
//     and the process still dies of the signal
//   * carry an extension's own handle (here: a pipe it watches) in the same loop
//
// POSIX-only (pty + termios); elsewhere a no-op pass.

#include <maya/core/target.hpp>
#include <cstdio>
#include <cstdlib>
#define CHECK(cond) do {                                                  \
    if (!(cond)) {                                                        \
        std::fprintf(stderr, "\n  HARD FAIL at %s:%d: %s\n",            \
                     __FILE__, __LINE__, #cond);                         \
        std::abort();                                                    \
    }                                                                    \
} while (0)

// Built with a sanitizer that owns SIGSEGV (ASan, TSan, MSan)?
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
inline constexpr bool kSanitized = true;
#elif defined(__has_feature)
#  if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) \
      || __has_feature(memory_sanitizer)
inline constexpr bool kSanitized = true;
#  else
inline constexpr bool kSanitized = false;
#  endif
#else
inline constexpr bool kSanitized = false;
#endif

#if MAYA_OS_POSIX

#include <maya/runtime.hpp>

#include <chrono>
#include <csignal>
#include <cstring>
#include <optional>
#include <string>
#include <variant>

#include <fcntl.h>
#if MAYA_OS_APPLE
#include <util.h>  // forkpty
#else
#include <pty.h>
#endif
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

namespace {

// ── the program under test ──────────────────────────────────────────────────
struct Piped { std::string bytes; };   // the extension's own event

// The app's part of the host: a pipe it watches, an effect of its own.
struct Ext {
    using events = std::variant<Piped>;
    int fd = -1;
    std::optional<maya::platform::native_reactor::registration> reg;
    template <class Cx> void attach(Cx& cx) {
        auto r = cx.watch(fd, maya::platform::interest::read, maya::shared_host<>::kFirstExtToken);
        CHECK(r.has_value());
        reg.emplace(std::move(*r));
    }
    template <class Cx> void on_ready(Cx& cx, const maya::readiness& r) {
        if (r.token != maya::shared_host<>::kFirstExtToken) return;
        char b[256];
        const ssize_t n = ::read(fd, b, sizeof b);
        if (n > 0) cx.emit(Piped{std::string(b, static_cast<std::size_t>(n))});
    }
    struct Note { std::string s; };
    void handle(Note n) { (void)!::write(2, n.s.data(), n.s.size()); }
    std::string goodbye() { return "\r\nGOODBYE\r\n"; }
};
using note = maya::pure_fx<Ext::Note, "note">;

struct Echo {
    struct Model { int got = 0; };
    using Msg = std::variant<maya::TtyInput, maya::TtyResize, Piped>;
    using Cmd = maya::Cmd<Msg, note, maya::relay>;   // (sorted by name)
    static Cmd init(Model&) { return Cmd(maya::Relay{"READY\r\n"}); }
    static Cmd update(Model& m, maya::TtyInput in) {
        ++m.got;
        if (in.bytes.find('q') != std::string::npos) return Cmd::quit(0);
        if (in.bytes.find('!') != std::string::npos) ::raise(SIGSEGV);  // a crash (a sent one)
        std::string hex;
        for (unsigned char c : in.bytes) {
            char h[4];
            std::snprintf(h, sizeof h, "%02x", c);
            hex += h;
        }
        return Cmd(maya::Relay{"IN[" + hex + "]\r\n"});
    }
    static Cmd update(Model&, maya::TtyResize r) {
        return Cmd(maya::Relay{"SIZE[" + std::to_string(r.cols) + "x" + std::to_string(r.rows) + "]\r\n"});
    }
    static Cmd update(Model&, Piped p) { return Cmd(maya::Relay{"PIPE[" + p.bytes + "]\r\n"}); }
    template <class E> requires std::constructible_from<Msg, E>
    static std::optional<Msg> on(const Model&, const E& e) { return Msg{e}; }
    static std::optional<Msg> on(const Model&, const maya::TtyGone&) { return std::nullopt; }
    static std::optional<Msg> on(const Model&, maya::sig) { return std::nullopt; }
};

[[noreturn]] void child(int pipe_rd) {
    maya::SharedTty tty;
    if (!tty.open()) std::_Exit(98);
    // the app turns modes on, as a multiplexer does: mouse, paste, kitty keys
    tty.write("\x1b[?1000h\x1b[?1006h\x1b[?2004h\x1b[>1u");
    maya::shared_host<Ext> host{tty, Ext{pipe_rd, {}}};
    maya::run_options ro;
    ro.default_signal_exit = true;
    const int rc = maya::run_on<Echo>(host, std::move(ro), maya::durable<Echo>{});
    std::_Exit(rc);
}

// ── the terminal side ───────────────────────────────────────────────────────
struct Pty {
    int master = -1;
    pid_t pid = -1;
    std::string got;
    bool pump_until(const std::string& want, int ms = 3000) {
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        while (got.find(want) == std::string::npos) {
            if (std::chrono::steady_clock::now() > end) return false;
            fd_set rs;
            FD_ZERO(&rs);
            FD_SET(master, &rs);
            timeval tv{0, 20000};
            if (::select(master + 1, &rs, nullptr, nullptr, &tv) > 0) {
                char b[4096];
                const ssize_t n = ::read(master, b, sizeof b);
                if (n <= 0) return got.find(want) != std::string::npos;
                got.append(b, static_cast<std::size_t>(n));
            }
        }
        return true;
    }
    void send(std::string_view s) { (void)!::write(master, s.data(), s.size()); }
    int wait_exit() {
        int st = 0;
        for (int i = 0; i < 300; ++i) {
            pump_until("\x01never", 10);
            if (::waitpid(pid, &st, WNOHANG) == pid) return st;
        }
        ::kill(pid, SIGKILL);
        ::waitpid(pid, &st, 0);
        return st;
    }
    [[nodiscard]] bool cooked() const {
        termios t{};
        ::tcgetattr(master, &t);
        return (t.c_lflag & ECHO) && (t.c_lflag & ICANON);
    }
};

Pty spawn(int& pipe_wr) {
    int p[2];
    CHECK(::pipe(p) == 0);
    winsize ws{24, 80, 0, 0};
    Pty t;
    t.pid = ::forkpty(&t.master, nullptr, nullptr, &ws);
    CHECK(t.pid >= 0);
    if (t.pid == 0) {
        ::close(p[1]);
        child(p[0]);
    }
    ::close(p[0]);
    pipe_wr = p[1];
    return t;
}

bool modes_reset(const std::string& s, std::size_t from) {
    const std::string tail = s.substr(from);
    return tail.find("\x1b[?1000l") != std::string::npos && tail.find("\x1b[?1006l") != std::string::npos &&
           tail.find("\x1b[?2004l") != std::string::npos && tail.find("\x1b[<99u") != std::string::npos;
}

void test_runs_and_gives_back() {
    int wr = -1;
    Pty t = spawn(wr);
    CHECK(t.pump_until("READY"));
    // typed bytes arrive exactly as typed: an escape sequence, a UTF-8
    // character, a control byte -- nothing parsed, nothing dropped
    t.send("\x1b[A\xc3\xa9\x02");
    CHECK(t.pump_until("IN[1b5b41c3a902]"));
    // the extension's own handle, in the same loop
    (void)!::write(wr, "hi", 2);
    CHECK(t.pump_until("PIPE[hi]"));
    // a resize
    winsize ws{40, 100, 0, 0};
    ::ioctl(t.master, TIOCSWINSZ, &ws);
    ::kill(t.pid, SIGWINCH);
    CHECK(t.pump_until("SIZE[100x40]"));
    const std::size_t before = t.got.size();
    t.send("q");
    const int st = t.wait_exit();
    CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0);
    CHECK(t.got.find("GOODBYE", before) != std::string::npos);    // the app's goodbye
    CHECK(modes_reset(t.got, before));                             // every mode back
    CHECK(t.got.find("GOODBYE", before) < t.got.find("\x1b[<99u", before));  // goodbye first
    CHECK(t.cooked());                                             // cooked termios
    ::close(wr);
    ::close(t.master);
    std::puts("  ok    shared_host: raw bytes in, relayed bytes out, an extension's fd, a resize, a clean hand-back");
}

void test_crash_gives_back() {
    int wr = -1;
    Pty t = spawn(wr);
    CHECK(t.pump_until("READY"));
    const std::size_t before = t.got.size();
    t.send("!");
    const int st = t.wait_exit();
    // The rescue chains to the previous SIGSEGV handler. Under ASan/TSan
    // that is the sanitizer's, which prints its report and ends the process
    // its own way: exit 1, or SIGABRT with abort_on_error=1 (maya's CI) --
    // not death by SIGSEGV (shared_tty.hpp: "a sanitizer: its report").
    // Either way the process must not carry on, and the hand-back below
    // must have happened.
    if (kSanitized)
        CHECK((WIFSIGNALED(st) && (WTERMSIG(st) == SIGSEGV || WTERMSIG(st) == SIGABRT))
              || (WIFEXITED(st) && WEXITSTATUS(st) != 0));
    else
        CHECK(WIFSIGNALED(st) && WTERMSIG(st) == SIGSEGV);   // it still dies of the crash
    CHECK(modes_reset(t.got, before));                    // ...having reset the modes
    CHECK(t.got.find("\x1b[r", before) != std::string::npos);  // and dropped any scroll region
    CHECK(t.cooked());
    ::close(wr);
    ::close(t.master);
    std::puts("  ok    shared_host: a crash still gives the terminal back, and still crashes");
}

}  // namespace

int main() {
    std::signal(SIGPIPE, SIG_IGN);
    test_runs_and_gives_back();
    test_crash_gives_back();
    return 0;
}

#else
int main() { std::puts("  skip  shared_host: POSIX (Linux) only"); return 0; }
#endif
