#pragma once

// Fault guard for calls into the game's engine.
//
// Every call the mod makes into Unity goes through function pointers that were resolved at runtime, so a
// game/Unity version we have never seen can turn a call into a SIGSEGV. Without a guard that kills the whole
// game; with it, the faulting *mod* call is abandoned, the fault is reported, and the game keeps running.
//
//   if (!umod::debug::guard::run([] { doStuffWithUnity(); }))
//       /* a fault happened inside: the mod should disable itself */;
//
// How it works: sigsetjmp() before the call, a SIGSEGV/SIGBUS/SIGILL/SIGFPE handler that siglongjmp()s back if the
// faulting thread is currently inside run(), and otherwise forwards the signal to whichever handler was installed
// before ours (debuggerd / Unity / crash_handler), so crashes unrelated to the mod behave exactly as before.
//
// Notes:
//  * Frames between run() and the fault are skipped without running destructors (they leak). That only happens on
//    the fault path, which is the alternative to dying.
//  * The handler is re-installed on demand: engines like Unity install their own handlers during start-up, which
//    would silently replace ours.

#if defined(_WIN32)
namespace umod::debug::guard
{
    template <typename F>
    inline bool run(F &&fn)
    {
        fn();
        return true;
    }
    inline int lastSignal() { return 0; }
}
#else

#include <atomic>
#include <csetjmp>
#include <csignal>
#include <cstddef>
#include <utility>

namespace umod::debug::guard
{
    namespace detail
    {
        constexpr int kSignals[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE};
        constexpr std::size_t kSignalCount = sizeof(kSignals) / sizeof(kSignals[0]);

        // volatile: read from the signal handler, which the optimizer cannot see (otherwise the store could be dropped).
        inline thread_local sigjmp_buf *volatile tlJump = nullptr;
        inline thread_local int tlLastSignal = 0;
        inline struct sigaction gPrevious[kSignalCount];

        inline int indexOf(const int sig)
        {
            for (std::size_t i = 0; i < kSignalCount; ++i)
                if (kSignals[i] == sig) return static_cast<int>(i);
            return -1;
        }

        // Hand the signal to the handler that was installed before ours.
        inline void forward(const int sig, siginfo_t *info, void *ctx)
        {
            const int idx = indexOf(sig);
            if (idx < 0) return;
            const struct sigaction prev = gPrevious[idx];
            if (prev.sa_flags & SA_SIGINFO)
            {
                if (prev.sa_sigaction) prev.sa_sigaction(sig, info, ctx);
                return;
            }
            if (prev.sa_handler == SIG_IGN) return;
            if (prev.sa_handler == SIG_DFL || prev.sa_handler == nullptr)
            {
                // Default action: restore it and return, so that the faulting instruction runs again and kills us.
                struct sigaction dfl{};
                dfl.sa_handler = SIG_DFL;
                sigemptyset(&dfl.sa_mask);
                sigaction(sig, &dfl, nullptr);
                return;
            }
            prev.sa_handler(sig);
        }

        inline void handler(const int sig, siginfo_t *info, void *ctx)
        {
            if (sigjmp_buf *jump = tlJump)
            {
                tlJump = nullptr;
                tlLastSignal = sig;
                siglongjmp(*jump, 1);
            }
            forward(sig, info, ctx);
        }

        // Make sure our handler is the active one for every signal we care about.
        inline void ensureInstalled()
        {
            for (std::size_t i = 0; i < kSignalCount; ++i)
            {
                struct sigaction cur{};
                if (sigaction(kSignals[i], nullptr, &cur) != 0) continue;
                if ((cur.sa_flags & SA_SIGINFO) && cur.sa_sigaction == &handler) continue; // already ours

                gPrevious[i] = cur;
                struct sigaction mine{};
                mine.sa_sigaction = &handler;
                mine.sa_flags = SA_SIGINFO | SA_ONSTACK;
                sigemptyset(&mine.sa_mask);
                sigaction(kSignals[i], &mine, nullptr);
            }
        }
    }

    // Signal number of the last fault caught on the calling thread (0 if none, -1 for a C++/managed exception).
    inline int lastSignal() { return detail::tlLastSignal; }

    // Runs fn(). Returns false if it was aborted by a hardware fault (SIGSEGV, SIGBUS, SIGILL, SIGFPE) or an exception.
    template <typename F>
    inline bool run(F &&fn)
    {
        if (detail::tlJump) // nested guard: the outer one already protects us
        {
            fn();
            return true;
        }
        detail::ensureInstalled();
        detail::tlLastSignal = 0;

        sigjmp_buf jump;
        if (sigsetjmp(jump, 1) == 0)
        {
            detail::tlJump = &jump;
            std::atomic_signal_fence(std::memory_order_seq_cst);
            try
            {
                fn();
            }
            catch (...) // e.g. a managed exception raised by the engine ("Input System only" projects, ...)
            {
                detail::tlJump = nullptr;
                detail::tlLastSignal = -1;
                return false;
            }
            std::atomic_signal_fence(std::memory_order_seq_cst);
            detail::tlJump = nullptr;
            return true;
        }
        detail::tlJump = nullptr;
        return false;
    }
}
#endif
