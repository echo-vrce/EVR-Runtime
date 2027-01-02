// The crash log for the Quest runtime (the counterpart of the PC's InstallCrashLog, runtime/src/core/crashlog_pc.cpp).
//
// A handler for SIGSEGV, SIGBUS, SIGILL, SIGFPE and SIGABRT writes ONE line per process before it dies:
//   [EVR] [EVR.CRASH] SIGSEGV (11) code 1 addr 0x0000000000000010 pc libr15+0x1a2b4c lr evr-runtime+0x4f10 tid 4321
// to evr-runtime.log in the EVR folder (an fd opened at Install) and to the Android log (tag EVR, through our own logd socket),
// then hands the signal to the handler that was there before ours (the game's, Ducky's runtime's, debuggerd's: its
// tombstone is still written) exactly as if we were not there: SA_SIGINFO or plain, SIG_DFL (the default action
// happens: a fault re-executes, a sent signal is sent again), SIG_IGN (a hardware fault still kills, as the kernel
// does for an ignored synchronous signal; a sent one stays ignored).
// pc / lr: `<module>+0x<offset>` where module is the library's file name without ".so" (libr15, evr-runtime, libc)
// and offset = address - load bias (for libr15 that is the vaddr the pins and the disassembly use), or `?`.
// The handler allocates nothing and takes no lock: the module table is built outside it (Install, RefreshModules) in
// two buffers swapped atomically; it formats with its own hex writer and calls write/writev/clock_gettime/sigaction/
// sigprocmask/syscall only. It runs on the thread's alternate signal stack (SA_ONSTACK), so a stack overflow is
// still logged: bionic gives every thread one; EnsureAltStack() adds ours to a thread that has none.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace evr::quest::crash {

// The runtime's start (runtime_quest.cpp, after the kill switch): reads evr-off-crashlog, evr-off-guard and
// evr-guard-faults in root, configures the guard, installs the crash log, and logs ONE line:
//   crash log on, guard on          (or "crash log off (evr-off-crashlog)", "guard off (evr-off-guard)", a failure)
// With BOTH switch files present: nothing installed, the guard is a plain read, and no line at all (fd32378's bytes).
void StartSafety(const std::string& root, const std::string& logPath);

// Installs the handler. logPath may be empty (Android log only). False with *why when already installed (installing
// twice is refused, nothing changes) or when sigaction failed.
bool Install(const char* logPath, std::string* why);
bool Installed();

// Called from the frame hook (every 600 CR15Game::Update calls). The game's breakpad (libr15's
// google_breakpad::ExceptionHandler::SignalHandler, MEASURED by lane B16) installs its handler AFTER ours and, having
// written its minidump, kills the process by SIG_DFL without chaining to ours: our line never appeared. Once per
// process, if SIGSEGV is no longer ours: put ours back in front, chaining to the handler that took over, and log ONE
// line naming it. A second entry into our handler then goes to the Install-time handler (no loop if breakpad declines
// and restores ours).
void Reassert();

// Rebuilds the module table (dl_iterate_phdr for named ELF modules, then /proc/self/maps for any other executable
// file mapping). Never from a signal handler. Install calls it; call it again after a library of interest loads.
void RefreshModules();
int ModuleCount();

// "<module>+0x<hex>" or "?" into out (NUL-terminated, truncated to n). Async-signal-safe. Returns the length.
std::size_t Where(std::uint64_t addr, char* out, std::size_t n);

// Gives the calling thread an alternate signal stack of ours (64 KiB) when it has none. True when one is in place.
bool EnsureAltStack();

// TEST-ONLY: when BOTH <root>/evr-test-crash and <root>/evr-test-ok exist, a thread waits delayMs, does one guarded
// read of a bad address (shows the guard line), logs that it faults now, and faults (SIGSEGV in evr-runtime).
// Returns true when the thread was started.
bool MaybeTestCrash(const std::string& root, int delayMs);

}  // namespace evr::quest::crash
