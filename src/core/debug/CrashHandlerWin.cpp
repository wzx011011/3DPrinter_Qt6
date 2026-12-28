#include "CrashHandlerWin.h"

#include <QDir>

#ifdef Q_OS_WIN
#include "CrashHandlerWin_p.h"
#include <windows.h>
#include <dbghelp.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <mutex>

#pragma comment(lib, "dbghelp.lib")

namespace
{
  constexpr size_t kPathBufLen = 1024;
  wchar_t g_dumpDir[kPathBufLen] = {};
  wchar_t g_logPath[kPathBufLen] = {};
  std::once_flag g_once;
  using CrashHandlerWin::detail::DbgHelpGuard;

  void appendCrashLogRaw(const char *line)
  {
    if (g_logPath[0] == L'\0' || !line)
      return;

    HANDLE hFile = CreateFileW(g_logPath,
                               FILE_APPEND_DATA,
                               FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr,
                               OPEN_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL,
                               nullptr);
    if (hFile == INVALID_HANDLE_VALUE)
      return;

    SYSTEMTIME st = {};
    GetLocalTime(&st);

    char outBuf[2048];
    int n = _snprintf_s(outBuf, sizeof(outBuf), _TRUNCATE,
                        "%04u-%02u-%02uT%02u:%02u:%02u.%03u %s\n",
                        static_cast<unsigned>(st.wYear),
                        static_cast<unsigned>(st.wMonth),
                        static_cast<unsigned>(st.wDay),
                        static_cast<unsigned>(st.wHour),
                        static_cast<unsigned>(st.wMinute),
                        static_cast<unsigned>(st.wSecond),
                        static_cast<unsigned>(st.wMilliseconds),
                        line);
    if (n > 0)
    {
      DWORD written = 0;
      WriteFile(hFile, outBuf, static_cast<DWORD>(n), &written, nullptr);
    }
    CloseHandle(hFile);
  }

  void dumpStackTrace(const CONTEXT *ctx)
  {
    if (!ctx)
      return;

    // Copy the exception CONTEXT before calling StackWalk64: StackWalk64
    // mutates its CONTEXT argument in place on every frame, which would
    // corrupt ep->ContextRecord before MiniDumpWriteDump records it.
    CONTEXT ctxCopy = *ctx;

    HANDLE process = GetCurrentProcess();
    HANDLE thread = GetCurrentThread();

    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
    if (!SymInitialize(process, nullptr, TRUE))
    {
      appendCrashLogRaw("SymInitialize failed");
      return;
    }

    STACKFRAME64 frame = {};
#if defined(_M_X64)
    DWORD machineType = IMAGE_FILE_MACHINE_AMD64;
    frame.AddrPC.Offset = ctxCopy.Rip;
    frame.AddrFrame.Offset = ctxCopy.Rbp;
    frame.AddrStack.Offset = ctxCopy.Rsp;
#elif defined(_M_IX86)
    DWORD machineType = IMAGE_FILE_MACHINE_I386;
    frame.AddrPC.Offset = ctxCopy.Eip;
    frame.AddrFrame.Offset = ctxCopy.Ebp;
    frame.AddrStack.Offset = ctxCopy.Esp;
#else
    DWORD machineType = 0;
#endif

    frame.AddrPC.Mode = AddrModeFlat;
    frame.AddrFrame.Mode = AddrModeFlat;
    frame.AddrStack.Mode = AddrModeFlat;

    appendCrashLogRaw("=== stack begin ===");
    for (int i = 0; i < 80; ++i)
    {
      if (!StackWalk64(machineType,
                       process,
                       thread,
                       &frame,
                       &ctxCopy,
                       nullptr,
                       SymFunctionTableAccess64,
                       SymGetModuleBase64,
                       nullptr))
        break;

      if (frame.AddrPC.Offset == 0)
        break;

      constexpr DWORD kNameMax = 1024;
      BYTE symbolBuffer[sizeof(SYMBOL_INFO) + kNameMax] = {};
      auto *symbol = reinterpret_cast<SYMBOL_INFO *>(symbolBuffer);
      symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
      symbol->MaxNameLen = kNameMax - 1;

      DWORD64 displacement = 0;
      IMAGEHLP_LINE64 line = {};
      line.SizeOfStruct = sizeof(IMAGEHLP_LINE64);
      DWORD lineDisplacement = 0;

      // WIN-CRASH-DIAG: export-only symbols (deployed Qt6 DLLs) resolve to
      // generic names; the module file name is what makes a frame
      // attributable, so print it on every branch.
      IMAGEHLP_MODULE64 mi = {};
      mi.SizeOfStruct = sizeof(mi);
      char moduleName[kNameMax] = {};
      if (SymGetModuleInfo64(process, frame.AddrPC.Offset, &mi))
      {
        const char *sep = strrchr(mi.ImageName, '\\');
        strncpy_s(moduleName, sizeof(moduleName), sep ? sep + 1 : mi.ImageName, _TRUNCATE);
      }

      const bool hasSymbol = SymFromAddr(process, frame.AddrPC.Offset, &displacement, symbol) == TRUE;
      const bool hasLine = SymGetLineFromAddr64(process, frame.AddrPC.Offset, &lineDisplacement, &line) == TRUE;

      char msg[1536];
      if (hasSymbol && hasLine)
      {
        _snprintf_s(msg, sizeof(msg), _TRUNCATE, "#%d 0x%llx %s!%s +0x%llx (%s:%lu)",
                    i,
                    static_cast<unsigned long long>(frame.AddrPC.Offset),
                    moduleName,
                    symbol->Name,
                    static_cast<unsigned long long>(displacement),
                    line.FileName,
                    static_cast<unsigned long>(line.LineNumber));
      }
      else if (hasSymbol)
      {
        _snprintf_s(msg, sizeof(msg), _TRUNCATE, "#%d 0x%llx %s!%s +0x%llx",
                    i,
                    static_cast<unsigned long long>(frame.AddrPC.Offset),
                    moduleName,
                    symbol->Name,
                    static_cast<unsigned long long>(displacement));
      }
      else
      {
        _snprintf_s(msg, sizeof(msg), _TRUNCATE, "#%d 0x%llx %s",
                    i,
                    static_cast<unsigned long long>(frame.AddrPC.Offset),
                    moduleName);
      }
      appendCrashLogRaw(msg);
    }
    appendCrashLogRaw("=== stack end ===");
    SymCleanup(process);
  }

  LONG WINAPI topLevelFilter(EXCEPTION_POINTERS *ep)
  {
    DbgHelpGuard guard;
    if (guard.nested())
      return EXCEPTION_EXECUTE_HANDLER;

    SYSTEMTIME st = {};
    GetLocalTime(&st);
    const DWORD pid = GetCurrentProcessId();

    wchar_t dumpPath[kPathBufLen] = {};
    _snwprintf_s(dumpPath, _countof(dumpPath), _TRUNCATE,
                 L"%s\\FramelessDialogDemo_%04u%02u%02u_%02u%02u%02u_%03u_pid%lu.dmp",
                 g_dumpDir,
                 static_cast<unsigned>(st.wYear),
                 static_cast<unsigned>(st.wMonth),
                 static_cast<unsigned>(st.wDay),
                 static_cast<unsigned>(st.wHour),
                 static_cast<unsigned>(st.wMinute),
                 static_cast<unsigned>(st.wSecond),
                 static_cast<unsigned>(st.wMilliseconds),
                 static_cast<unsigned long>(pid));

    char header[256];
    if (ep && ep->ExceptionRecord)
    {
      _snprintf_s(header, sizeof(header), _TRUNCATE,
                  "Unhandled exception code=0x%lx at=0x%llx",
                  static_cast<unsigned long>(ep->ExceptionRecord->ExceptionCode),
                  static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(ep->ExceptionRecord->ExceptionAddress)));
    }
    else
    {
      _snprintf_s(header, sizeof(header), _TRUNCATE,
                  "Unhandled exception code=unknown at=unknown");
    }
    appendCrashLogRaw(header);

    if (!guard.acquired())
      return EXCEPTION_EXECUTE_HANDLER;

    if (ep && ep->ContextRecord)
      dumpStackTrace(ep->ContextRecord);

    HANDLE hFile = CreateFileW(dumpPath,
                               GENERIC_WRITE,
                               0,
                               nullptr,
                               CREATE_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL,
                               nullptr);

    if (hFile != INVALID_HANDLE_VALUE)
    {
      MINIDUMP_EXCEPTION_INFORMATION mei = {};
      mei.ThreadId = GetCurrentThreadId();
      mei.ExceptionPointers = ep;
      mei.ClientPointers = FALSE;

      // WIN-CRASH-DIAG (2026-09-15): MiniDumpWithUnloadedModules records
      // DLLs that unmounted before the crash -- frames landing in unmapped
      // memory (observed in the AI-sidecar startup race: worker thread RIPs
      // pointing outside any module) become attributable. ThreadInfo keeps
      // per-thread teardown state for thread-exit crashes.
      const auto dumpType = static_cast<MINIDUMP_TYPE>(MiniDumpWithDataSegs | MiniDumpWithHandleData | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules);
      const BOOL ok = MiniDumpWriteDump(GetCurrentProcess(),
                                        pid,
                                        hFile,
                                        dumpType,
                                        ep ? &mei : nullptr,
                                        nullptr,
                                        nullptr);
      CloseHandle(hFile);
      char statusBuf[1280];
      if (ok)
      {
        char utf8DumpPath[1024] = {};
        WideCharToMultiByte(CP_UTF8, 0, dumpPath, -1, utf8DumpPath, sizeof(utf8DumpPath), nullptr, nullptr);
        _snprintf_s(statusBuf, sizeof(statusBuf), _TRUNCATE, "Minidump written: %s", utf8DumpPath);
      }
      else
      {
        _snprintf_s(statusBuf, sizeof(statusBuf), _TRUNCATE, "MiniDumpWriteDump failed: %lu",
                    static_cast<unsigned long>(GetLastError()));
      }
      appendCrashLogRaw(statusBuf);
    }
    else
    {
      char errBuf[128];
      _snprintf_s(errBuf, sizeof(errBuf), _TRUNCATE, "CreateFile dump failed: %lu",
                  static_cast<unsigned long>(GetLastError()));
      appendCrashLogRaw(errBuf);
    }

    return EXCEPTION_EXECUTE_HANDLER;
  }

  // WIN-CRASH-DIAG: fail-fast terminations (__fastfail / stack cookie,
  // 0xC0000409; invalid parameter, 0xC0000417) bypass
  // SetUnhandledExceptionFilter entirely -- the process dies with no log
  // and no dump. That silent-exit variant was observed in the AI sidecar
  // startup race (AI-SIDECAR-STARTUP-RACE ledger entry). A first-chance
  // vectored handler sees them before death: log the faulting context,
  // then always continue so the normal termination proceeds.
  LONG WINAPI failFastVectoredHandler(EXCEPTION_POINTERS *ep)
  {
    if (!ep || !ep->ExceptionRecord)
      return EXCEPTION_CONTINUE_SEARCH;
    const DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (code != 0xC0000409u && code != 0xC0000417u)
      return EXCEPTION_CONTINUE_SEARCH;
    DbgHelpGuard guard;
    if (guard.nested())
      return EXCEPTION_CONTINUE_SEARCH;
    char header[256];
    if (ep->ExceptionRecord->ExceptionAddress)
    {
      _snprintf_s(header, sizeof(header), _TRUNCATE,
                  "Fail-fast exception code=0x%lx at=0x%llx",
                  static_cast<unsigned long>(code),
                  static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(ep->ExceptionRecord->ExceptionAddress)));
    }
    else
    {
      _snprintf_s(header, sizeof(header), _TRUNCATE,
                  "Fail-fast exception code=0x%lx at=unknown",
                  static_cast<unsigned long>(code));
    }
    appendCrashLogRaw(header);
    if (guard.acquired() && ep->ContextRecord)
      dumpStackTrace(ep->ContextRecord);
    return EXCEPTION_CONTINUE_SEARCH;
  }
} // namespace
#endif

namespace CrashHandlerWin
{
  void install(const QString &dumpDir)
  {
#ifdef Q_OS_WIN
    std::call_once(g_once, [&dumpDir]()
                   {
    QDir dir(dumpDir);
    if (!dir.exists())
      dir.mkpath(QStringLiteral("."));
    const std::wstring nativeDir = QDir::toNativeSeparators(dir.absolutePath()).toStdWString();
    wcsncpy_s(g_dumpDir, _countof(g_dumpDir), nativeDir.c_str(), _TRUNCATE);
    _snwprintf_s(g_logPath, _countof(g_logPath), _TRUNCATE, L"%s\\crash_stack.log", g_dumpDir);
    SetUnhandledExceptionFilter(topLevelFilter);
    // Fail-fast events bypass the unhandled filter; see the handler above.
    AddVectoredExceptionHandler(1, failFastVectoredHandler);
    char installMsg[1280];
    const QByteArray dirUtf8 = dir.absolutePath().toUtf8();
    _snprintf_s(installMsg, sizeof(installMsg), _TRUNCATE, "Crash handler installed: %s", dirUtf8.constData());
    appendCrashLogRaw(installMsg); });
#else
    Q_UNUSED(dumpDir);
#endif
  }
} // namespace
