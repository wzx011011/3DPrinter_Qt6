#pragma once

namespace CrashHandlerMac
{
// Installs crash signal handlers (SIGSEGV, SIGABRT, SIGBUS, SIGILL,
// SIGFPE). On a crash the handler writes a crash timestamp + a
// backtrace_symbols_fd stack trace to AppDataLocation/crash_logs/
// crash_<timestamp>.log (async-signal-safe primitives only) and then
// re-raises the default disposition.
void install();
}
