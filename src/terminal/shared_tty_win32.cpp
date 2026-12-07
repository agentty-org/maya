// maya::SharedTty on Windows — the console as a shared terminal.
//
// A real console (cmd, PowerShell, Windows Terminal, conhost):
//   input   ENABLE_VIRTUAL_TERMINAL_INPUT: keys, mouse and pastes arrive as
//           the same VT bytes an xterm sends, carried in KEY_EVENT records.
//           Records are read with ReadConsoleInputW, so the same read that
//           takes keys also sees WINDOW_BUFFER_SIZE_EVENT -- the console's
//           SIGWINCH -- and the reactor's wait on the input handle (signalled
//           while records are queued) wakes for both.
//           Line input, echo and Ctrl+C processing off; quick-edit off (a
//           stray click-drag would freeze our output until a key).
//   output  ENABLE_VIRTUAL_TERMINAL_PROCESSING + DISABLE_NEWLINE_AUTO_RETURN,
//           UTF-8 code page: bytes go to the terminal as written.
// mintty / MSYS2 (stdin and stdout are pipes to a pty emulator): there is
// nothing to set; the pipes already carry raw VT both ways.
//
// The crash rescue is an unhandled-exception filter: it writes the reset and
// puts the console modes back, then lets the crash go on as it would have.

#include <maya/core/target.hpp>

#if MAYA_OS_WINDOWS

#include <maya/terminal/shared_tty.hpp>

#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#  define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>

#ifndef ENABLE_VIRTUAL_TERMINAL_INPUT
#  define ENABLE_VIRTUAL_TERMINAL_INPUT 0x0200
#endif
#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#  define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#endif
#ifndef DISABLE_NEWLINE_AUTO_RETURN
#  define DISABLE_NEWLINE_AUTO_RETURN 0x0008
#endif

namespace maya {

namespace {

// ── the crash rescue ────────────────────────────────────────────────────
// Plain values a filter running on a crashed thread can use.
HANDLE g_in = nullptr, g_out = nullptr;
DWORD  g_in_mode = 0, g_out_mode = 0;
std::atomic<bool> g_armed{false};
LPTOP_LEVEL_EXCEPTION_FILTER g_prev = nullptr;

LONG WINAPI rescue(EXCEPTION_POINTERS* ep) {
    if (g_armed.exchange(false)) {
        static constexpr char kRegion[] = "\x1b[?2026l\x1b[r";
        DWORD w = 0;
        ::WriteFile(g_out, kRegion, sizeof kRegion - 1, &w, nullptr);
        ::WriteFile(g_out, detail::shared_tty::kReset, sizeof detail::shared_tty::kReset - 1, &w, nullptr);
        ::WriteFile(g_out, "\r\n", 2, &w, nullptr);
        ::SetConsoleMode(g_in, g_in_mode);
        ::SetConsoleMode(g_out, g_out_mode);
    }
    return g_prev ? g_prev(ep) : EXCEPTION_CONTINUE_SEARCH;
}

/// One UTF-16 unit to UTF-8, pairing surrogates across records.
void put_utf8(std::string& out, char32_t c) {
    if (c < 0x80) {
        out.push_back(static_cast<char>(c));
    } else if (c < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (c >> 6)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    } else if (c < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (c >> 12)));
        out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (c >> 18)));
        out.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    }
}

}  // namespace

std::string SharedTty::decode_win32_input(std::string_view in) {
    std::string src = std::exchange(pending_, {});
    src.append(in);
    std::string out;
    out.reserve(src.size());
    std::size_t i = 0;
    while (i < src.size()) {
        if (src[i] != '\x1b') { out.push_back(src[i++]); continue; }
        // ESC [ digits/semicolons... '_'
        std::size_t j = i + 1;
        if (j >= src.size()) { out.push_back(src[i++]); continue; }   // ESC alone: the Escape key
        if (src[j] != '[') { out.push_back(src[i++]); continue; }
        ++j;
        while (j < src.size() && ((src[j] >= '0' && src[j] <= '9') || src[j] == ';')) ++j;
        if (j >= src.size()) {
            if (j - i < 64) { pending_ = src.substr(i); break; }   // cut by the read: the rest comes next
            out.append(src, i, j - i);
            i = j;
            continue;
        }
        if (src[j] != '_') { out.push_back(src[i++]); continue; }   // another CSI: as it is
        // Vk ; Sc ; Uc ; Kd ; Cs ; Rc  (each optional: Kd 0, Rc 1)
        unsigned long f[6] = {0, 0, 0, 0, 0, 1};
        std::size_t k = 0, p = i + 2;
        for (; p < j && k < 6; ++k) {
            const std::size_t e = std::min(src.find(';', p), j);
            if (e > p) f[k] = std::strtoul(src.substr(p, e - p).c_str(), nullptr, 10);
            p = e + 1;
        }
        i = j + 1;
        const bool down = f[3] != 0;
        const auto c = static_cast<wchar_t>(f[2]);
        if (!down || c == 0) continue;   // key-ups, bare modifiers: nothing typed
        for (unsigned long n = 0; n < (f[5] ? f[5] : 1) && n < 256; ++n) {
            if (c >= 0xD800 && c <= 0xDBFF) { high_ = c; continue; }
            if (c >= 0xDC00 && c <= 0xDFFF) {
                if (high_) put_utf8(out, 0x10000 + ((static_cast<char32_t>(high_) - 0xD800) << 10) + (c - 0xDC00));
                high_ = 0;
                continue;
            }
            put_utf8(out, c);
        }
    }
    return out;
}

bool SharedTty::open(int, int) noexcept {
    in_ = ::GetStdHandle(STD_INPUT_HANDLE);
    out_ = ::GetStdHandle(STD_OUTPUT_HANDLE);
    if (!in_ || in_ == INVALID_HANDLE_VALUE || !out_ || out_ == INVALID_HANDLE_VALUE) return false;
    DWORD im = 0, om = 0;
    console_ = ::GetConsoleMode(in_, &im) != 0;
    if (!console_) {
        // mintty: both ends must be pipes (a pty emulator's); a file or a
        // pipe from another program is not a terminal.
        if (::GetFileType(in_) != FILE_TYPE_PIPE || ::GetFileType(out_) != FILE_TYPE_PIPE) return false;
        raw_ = true;
        last_ = size();
        return true;
    }
    if (!::GetConsoleMode(out_, &om)) {
        // stdout redirected while stdin is the console: draw on the console.
        out_ = ::CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                             OPEN_EXISTING, 0, nullptr);
        if (out_ == INVALID_HANDLE_VALUE || !::GetConsoleMode(out_, &om)) return false;
    }
    in_mode_ = im;
    out_mode_ = om;
    in_cp_ = ::GetConsoleCP();
    out_cp_ = ::GetConsoleOutputCP();

    DWORD nin = ENABLE_VIRTUAL_TERMINAL_INPUT | ENABLE_WINDOW_INPUT | ENABLE_EXTENDED_FLAGS;   // quick-edit off
    DWORD nout = ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING | DISABLE_NEWLINE_AUTO_RETURN;
    if (!::SetConsoleMode(in_, nin)) return false;
    if (!::SetConsoleMode(out_, nout) && !::SetConsoleMode(out_, nout & ~DISABLE_NEWLINE_AUTO_RETURN)) {
        ::SetConsoleMode(in_, in_mode_);
        return false;
    }
    ::SetConsoleCP(CP_UTF8);
    ::SetConsoleOutputCP(CP_UTF8);

    g_in = static_cast<HANDLE>(in_);
    g_out = static_cast<HANDLE>(out_);
    g_in_mode = in_mode_;
    g_out_mode = out_mode_;
    g_armed = true;
    g_prev = ::SetUnhandledExceptionFilter(rescue);
    raw_ = true;
    last_ = size();
    return true;
}

SharedTty::Size SharedTty::size() const noexcept {
    CONSOLE_SCREEN_BUFFER_INFO info{};
    if (out_ && ::GetConsoleScreenBufferInfo(static_cast<HANDLE>(out_), &info))
        return {info.srWindow.Right - info.srWindow.Left + 1, info.srWindow.Bottom - info.srWindow.Top + 1};
    // mintty: no console to ask; what the shell exported, else 80x24.
    auto env = [](const char* k, int d) {
        const char* v = std::getenv(k);
        const int n = v ? std::atoi(v) : 0;
        return n > 0 ? n : d;
    };
    return {env("COLUMNS", 80), env("LINES", 24)};
}

long SharedTty::read(char* buf, std::size_t cap) noexcept {
    if (!console_) {
        DWORD avail = 0;
        if (!::PeekNamedPipe(static_cast<HANDLE>(in_), nullptr, 0, nullptr, &avail, nullptr)) return -1;
        if (avail == 0) return 0;
        DWORD got = 0;
        if (!::ReadFile(static_cast<HANDLE>(in_), buf, static_cast<DWORD>(avail < cap ? avail : cap), &got, nullptr))
            return -1;
        return static_cast<long>(got);
    }
    DWORD queued = 0;
    if (!::GetNumberOfConsoleInputEvents(static_cast<HANDLE>(in_), &queued)) return -1;
    if (queued == 0) return 0;
    // Bytes out: up to 4 per UTF-16 unit, so never more records than fit.
    INPUT_RECORD recs[512];
    const DWORD want = static_cast<DWORD>(std::min<std::size_t>({std::size(recs), cap / 4, queued}));
    DWORD got = 0;
    if (want == 0 || !::ReadConsoleInputW(static_cast<HANDLE>(in_), recs, want, &got)) return -1;
    std::string raw;
    raw.reserve(got);
    for (DWORD i = 0; i < got; ++i) {
        const INPUT_RECORD& r = recs[i];
        if (r.EventType == WINDOW_BUFFER_SIZE_EVENT) {
            const Size now = size();
            if (now.cols != last_.cols || now.rows != last_.rows) {
                last_ = now;
                resized_ = true;
            }
            continue;
        }
        if (r.EventType != KEY_EVENT) continue;   // focus, menu: VT says those itself
        const KEY_EVENT_RECORD& k = r.Event.KeyEvent;
        // With VT input every byte comes as a key-down carrying it; a
        // key-up repeats it, and a bare modifier carries none.
        if (!k.bKeyDown || k.uChar.UnicodeChar == 0) continue;
        const wchar_t c = k.uChar.UnicodeChar;
        for (WORD n = 0; n < (k.wRepeatCount ? k.wRepeatCount : 1); ++n) {
            if (c >= 0xD800 && c <= 0xDBFF) { high_ = c; continue; }
            if (c >= 0xDC00 && c <= 0xDFFF) {
                if (high_) put_utf8(raw, 0x10000 + ((static_cast<char32_t>(high_) - 0xD800) << 10) + (c - 0xDC00));
                high_ = 0;
                continue;
            }
            put_utf8(raw, c);
        }
    }
    std::string out = decode_win32_input(raw);
    const std::size_t n = std::min(out.size(), cap);
    std::memcpy(buf, out.data(), n);
    return static_cast<long>(n);
}

void SharedTty::write(std::string_view bytes) noexcept {
    const HANDLE h = static_cast<HANDLE>(out_);
    std::size_t off = 0;
    while (off < bytes.size()) {
        DWORD put = 0;
        const DWORD n = static_cast<DWORD>(std::min<std::size_t>(bytes.size() - off, 1u << 20));
        if (!::WriteFile(h, bytes.data() + off, n, &put, nullptr) || put == 0) return;   // the terminal is gone
        off += put;
    }
}

void SharedTty::drain_reports() noexcept {
    // Reports a terminal answers late arrive within a frame or two: wait
    // up to 300 ms in 40 ms steps while they keep coming, then flush.
    const HANDLE h = static_cast<HANDLE>(in_);
    if (!h) return;
    for (int waited = 0; waited < 300; waited += 40) {
        if (::WaitForSingleObject(h, 40) != WAIT_OBJECT_0) break;
        if (console_) {
            INPUT_RECORD recs[128];
            DWORD got = 0;
            if (!::ReadConsoleInputW(h, recs, static_cast<DWORD>(std::size(recs)), &got) || got == 0) break;
        } else {
            char buf[512];
            DWORD avail = 0, got = 0;
            if (!::PeekNamedPipe(h, nullptr, 0, nullptr, &avail, nullptr) || avail == 0) break;
            if (!::ReadFile(h, buf, avail < sizeof buf ? avail : sizeof buf, &got, nullptr)) break;
        }
    }
    if (console_) ::FlushConsoleInputBuffer(h);
}

void SharedTty::cooked() noexcept {
    if (!raw_) return;
    raw_ = false;
    if (!console_) return;
    g_armed = false;
    ::SetUnhandledExceptionFilter(g_prev);
    ::SetConsoleMode(static_cast<HANDLE>(in_), in_mode_);
    ::SetConsoleMode(static_cast<HANDLE>(out_), out_mode_);
    if (in_cp_) ::SetConsoleCP(in_cp_);
    if (out_cp_) ::SetConsoleOutputCP(out_cp_);
}

void SharedTty::swallow_reports(int) noexcept {
    SharedTty probe;
    if (!probe.open()) return;
    probe.drain_reports();
    probe.cooked();
}

TtySnapshot TtySnapshot::save() noexcept {
    TtySnapshot m;
    DWORD i = 0, o = 0;
    m.ok_ = ::GetConsoleMode(::GetStdHandle(STD_INPUT_HANDLE), &i) && ::GetConsoleMode(::GetStdHandle(STD_OUTPUT_HANDLE), &o);
    m.in_ = i;
    m.out_ = o;
    return m;
}

void TtySnapshot::restore() const noexcept {
    if (!ok_) return;
    ::SetConsoleMode(::GetStdHandle(STD_INPUT_HANDLE), static_cast<DWORD>(in_));
    ::SetConsoleMode(::GetStdHandle(STD_OUTPUT_HANDLE), static_cast<DWORD>(out_));
}

// A console child gets CTRL_C_EVENT itself; ignoring it here keeps it from
// ending us too.
TtySnapshot::KeysToChild::KeysToChild() noexcept { ::SetConsoleCtrlHandler(nullptr, TRUE); }
TtySnapshot::KeysToChild::~KeysToChild() { ::SetConsoleCtrlHandler(nullptr, FALSE); }

}  // namespace maya

#endif  // MAYA_OS_WINDOWS
