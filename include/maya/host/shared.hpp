#pragma once
// maya/host/shared.hpp — shared_host: a program on a terminal it SHARES with
// another program's output. A multiplexer is the case it's for: most of the
// screen is the program it relays (a shell, an editor), and the app draws
// a little of its own (a bar, a menu) between that program's bytes.
//
// maya::run<P>() is for an app that owns every cell: it parses keys, lays
// out view(), diffs frames. A shared terminal needs the opposite on both
// sides, so this host is the other half of maya:
//
//   input    the bytes exactly as typed (TtyInput), never parsed into keys:
//            the app forwards what it doesn't consume, byte for byte
//   output   relay(bytes): straight to the terminal, in order, never diffed
//            -- the relayed program's output IS the frame, and the app's own
//            drawing rides in the same write (maya::SharedTty draws nothing
//            behind its back)
//   the tty  raw mode, a crash rescue, the size (TtyResize), the terminal
//            going away (TtyGone), and handing it back clean (release)
//
// The app's own handles and effects (a socket to its server, child
// processes) come in as an EXTENSION the host inherits: the extension's
// handle() overloads are the host's, its watches share the host's loop.
//
//   struct Mine {                         // the app's part of the host
//       using events = std::variant<FromServer, ServerLost>;
//       template <class Cx> void attach(Cx& cx);            // watch its fds
//       template <class Cx> void on_ready(Cx& cx, const readiness& r);
//       void handle(Send s);                                 // its effects
//       std::string goodbye();                               // last bytes
//   };
//   maya::shared_host<Mine> host{tty, Mine{...}};
//   maya::run_on<MyClient>(host, opts, durable);
//
// The program's Msg takes TtyInput / TtyResize / TtyGone (and the
// extension's events) through on(model, event), as any maya program does.

#include <chrono>
#include <concepts>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>

#include <jaal/jaal.hpp>

#include "../terminal/shared_tty.hpp"

namespace maya {

// ── what a shared terminal reports ──────────────────────────────────────────
/// Bytes typed (or answered) at the terminal, as they came: keys, pastes,
/// mouse reports, replies to queries. `at_ms` is wall-clock milliseconds.
struct TtyInput  { std::string bytes; std::int64_t at_ms = 0; };
/// The terminal's new size (SIGWINCH), in cells.
struct TtyResize { int cols = 80, rows = 24; };
/// The terminal went away (hang-up, read error): the program should end.
struct TtyGone   {};

// ── what only the shared terminal can do ────────────────────────────────────
/// Bytes for the terminal, written as they are, in order with every other
/// relay: the relayed program's output and the app's own drawing.
struct Relay { std::string bytes; };
using relay = jaal::pure_fx<Relay, "relay">;

namespace detail::shared {
template <class V, class W> struct cat;
template <class... A, class... B> struct cat<std::variant<A...>, std::variant<B...>> {
    using type = std::variant<A..., B...>;
};
template <class E> struct ext_events { using type = std::variant<>; };
template <class E> requires requires { typename E::events; }
struct ext_events<E> { using type = typename E::events; };
struct never {};   // an effect nobody sends
}  // namespace detail::shared

/// The extension a host with nothing of the app's own takes. (An extension
/// declares at least one handle(); one with no effects of its own can take
/// this one's.)
struct no_extension {
    void handle(detail::shared::never) {}
};

template <class Ext = no_extension>
class shared_host : public Ext {
public:
    using event_type = typename detail::shared::cat<std::variant<TtyInput, TtyResize, TtyGone>,
                                                     typename detail::shared::ext_events<Ext>::type>::type;
    using Cx = jaal::host_context<shared_host>;

    /// `tty` must be open (raw). The host reads it, writes it, and gives it
    /// back (release) when the program ends; it doesn't own its lifetime.
    shared_host(SharedTty& tty, Ext ext = {}) : Ext(std::move(ext)), tty_{tty} {}

    void attach(Cx& cx) {
        auto r = cx.watch(tty_.input_handle(), jaal::interest::read, kTtyToken);
        if (!r) { cx.stop(70); return; }   // no input: nothing to drive the program
        in_reg_.emplace(std::move(*r));
        if constexpr (requires(Ext& e) { e.attach(cx); }) Ext::attach(cx);
    }

    void on_ready(Cx& cx, const jaal::readiness& r) {
        if (r.token == kTtyToken) {
            const long n = tty_.read(buf_.get(), kBuf);
#if MAYA_OS_WINDOWS
            // No SIGWINCH: the console reports a resize in its input queue.
            if (tty_.take_resize()) {
                const auto sz = tty_.size();
                cx.emit(TtyResize{sz.cols, sz.rows});
            }
#endif
            if (n > 0) {
                cx.emit(TtyInput{std::string(buf_.get(), static_cast<std::size_t>(n)), now_ms()});
            } else if (n < 0 || r.hangup) {
                cx.emit(TtyGone{});
                cx.stop(0);
            }
            return;
        }
        if constexpr (requires(Ext& e) { e.on_ready(cx, r); }) Ext::on_ready(cx, r);
    }

    // SIGWINCH is the host's: the program can't ask the terminal itself.
    void on_signal(Cx& cx, jaal::sig s) {
        if (s == jaal::sig::resize) {
            const auto sz = tty_.size();
            cx.emit(TtyResize{sz.cols, sz.rows});
        }
        if constexpr (requires(Ext& e) { e.on_signal(cx, s); }) Ext::on_signal(cx, s);
    }

    void handle(Relay r) { tty_.write(r.bytes); }
    using Ext::handle;   // the app's own effects

    /// The program ended (quit, a signal, the terminal gone): the app's last
    /// bytes, then every mode back to the terminal's own, cooked mode --
    /// unless the app is passing the terminal on as it is (an upgrade in
    /// place: keeps_terminal(), then tty().pass_on() and exec).
    void release() {
        if constexpr (requires(Ext& e) { { e.keeps_terminal() } -> std::convertible_to<bool>; })
            if (Ext::keeps_terminal()) return;
        std::string bye;
        if constexpr (requires(Ext& e) { e.goodbye(); }) bye = Ext::goodbye();
        tty_.release(bye);
        if constexpr (requires(Ext& e) { e.after_release(); }) Ext::after_release();
    }

    [[nodiscard]] SharedTty& tty() noexcept { return tty_; }

    /// Tokens below this are the host's; an extension watches with its own
    /// starting here.
    static constexpr std::uint64_t kFirstExtToken = 16;

private:
    static constexpr std::uint64_t kTtyToken = 1;
    // Read scratch, allocated once and never zero-filled: as a local array,
    // C++26's erroneous behaviour would memset it on every keystroke.
    static constexpr std::size_t kBuf = 64 * 1024;

    static std::int64_t now_ms() {
        using namespace std::chrono;
        return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
    }

    SharedTty& tty_;
    std::unique_ptr<char[]> buf_ = std::make_unique_for_overwrite<char[]>(kBuf);
    std::optional<jaal::platform::native_reactor::registration> in_reg_;
};

}  // namespace maya
