#include "CrashHandlerMac.h"

#if defined(Q_OS_UNIX) || defined(__APPLE__)

#include <QDateTime>
#include <QDir>
#include <QStandardPaths>
#include <QString>

#include <fcntl.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>
#include <execinfo.h>
#include <cstring>

namespace
{
// The log directory is captured at install time (a fixed char buffer, no
// Qt/heap work in the handler) so the signal path only ever touches
// async-signal-safe primitives: open/write/close/clock_gettime/raise.
char g_logDir[1024] = {0};
size_t g_logDirLen = 0;

void writeAll(int fd, const char *data, size_t len)
{
  size_t total = 0;
  while (total < len)
  {
    const ssize_t n = ::write(fd, data + total, len - total);
    if (n <= 0)
      break;
    total += static_cast<size_t>(n);
  }
}

void writeStr(int fd, const char *s)
{
  writeAll(fd, s, ::strlen(s));
}

// Pure integer formatting (no libc formatting helpers in the signal path).
char *appendUnsigned(char *out, unsigned long value, int width)
{
  char digits[24];
  int count = 0;
  do
  {
    digits[count++] = static_cast<char>('0' + (value % 10));
    value /= 10;
  } while (value != 0);
  while (count < width)
    digits[count++] = '0';
  while (count > 0)
    *out++ = digits[--count];
  return out;
}

// Days-since-epoch -> civil date (Howard Hinnant's algorithm; integer only).
void civilFromDays(long z, int &year, int &month, int &day)
{
  z += 719468;
  const long era = (z >= 0 ? z : z - 146096) / 146097;
  const unsigned long doe = static_cast<unsigned long>(z - era * 146097);
  const unsigned long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  year = static_cast<int>(yoe) + static_cast<int>(era) * 400;
  const unsigned long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned long mp = (5 * doy + 2) / 153;
  day = static_cast<int>(doy - (153 * mp + 2) / 5) + 1;
  month = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
  if (month <= 2)
    ++year;
}

void handleCrashSignal(int sig)
{
  // Restore the default disposition first: whatever happens below, the
  // process must still die with the original crash semantics.
  struct sigaction dfl {};
  ::memset(&dfl, 0, sizeof(dfl));
  dfl.sa_handler = SIG_DFL;
  ::sigaction(sig, &dfl, nullptr);

  if (g_logDirLen > 0)
  {
    struct timespec ts {};
    ::clock_gettime(CLOCK_REALTIME, &ts);
    int year = 0, month = 0, day = 0;
    civilFromDays(static_cast<long>(ts.tv_sec / 86400), year, month, day);
    long secsOfDay = static_cast<long>(ts.tv_sec % 86400);
    if (secsOfDay < 0)
      secsOfDay += 86400;

    // AppDataLocation/crash_logs/crash_YYYYMMDD_HHMMSS.log
    char path[1280];
    char *out = path;
    for (size_t i = 0; i < g_logDirLen; ++i)
      *out++ = g_logDir[i];
    const char prefix[] = "/crash_";
    for (const char *p = prefix; *p; ++p)
      *out++ = *p;
    out = appendUnsigned(out, static_cast<unsigned long>(year), 4);
    out = appendUnsigned(out, static_cast<unsigned long>(month), 2);
    out = appendUnsigned(out, static_cast<unsigned long>(day), 2);
    *out++ = '_';
    out = appendUnsigned(out, static_cast<unsigned long>(secsOfDay / 3600), 2);
    *out++ = ':';
    out = appendUnsigned(out, static_cast<unsigned long>((secsOfDay / 60) % 60), 2);
    *out++ = ':';
    out = appendUnsigned(out, static_cast<unsigned long>(secsOfDay % 60), 2);
    const char suffix[] = ".log";
    for (const char *p = suffix; *p; ++p)
      *out++ = *p;
    *out = '\0';

    const int fd = ::open(path, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0)
    {
      char header[128];
      char *h = header;
      const char *label = "crash signal ";
      for (const char *p = label; *p; ++p)
        *h++ = *p;
      h = appendUnsigned(h, static_cast<unsigned long>(sig), 0);
      const char *tail = " at ";
      for (const char *p = tail; *p; ++p)
        *h++ = *p;
      const size_t headerLen = static_cast<size_t>(h - header);
      writeAll(fd, header, headerLen);
      // ISO-8601 timestamp line (the filename carries the same stamp).
      char stamp[24];
      char *s = stamp;
      s = appendUnsigned(s, static_cast<unsigned long>(year), 4);
      *s++ = '-';
      s = appendUnsigned(s, static_cast<unsigned long>(month), 2);
      *s++ = '-';
      s = appendUnsigned(s, static_cast<unsigned long>(day), 2);
      *s++ = 'T';
      s = appendUnsigned(s, static_cast<unsigned long>(secsOfDay / 3600), 2);
      *s++ = ':';
      s = appendUnsigned(s, static_cast<unsigned long>((secsOfDay / 60) % 60), 2);
      *s++ = ':';
      s = appendUnsigned(s, static_cast<unsigned long>(secsOfDay % 60), 2);
      *s++ = 'Z';
      *s++ = '\n';
      writeAll(fd, stamp, static_cast<size_t>(s - stamp));

      void *frames[128];
      const int frameCount = ::backtrace(frames, 128);
      if (frameCount > 0)
        ::backtrace_symbols_fd(frames, frameCount, fd);
      ::close(fd);
    }
  }

  // Re-raise with the ORIGINAL crash semantics: the signal is still blocked
  // for the duration of this handler, so unblock it first — otherwise raise()
  // would only queue it and _exit() below would fake an exit code instead of
  // letting the platform kill the process with the real signal.
  {
    sigset_t unblock;
    sigemptyset(&unblock);
    sigaddset(&unblock, sig);
    ::sigprocmask(SIG_UNBLOCK, &unblock, nullptr);
  }
  ::raise(sig);
  // If the process somehow survives, do not loop.
  _exit(128 + sig);
}
} // namespace

void CrashHandlerMac::install()
{
  const QString dir =
      QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
      + QStringLiteral("/crash_logs");
  QDir().mkpath(dir);
  const QByteArray encoded = dir.toUtf8();
  const size_t length = qMin(encoded.size(), static_cast<int>(sizeof(g_logDir) - 1));
  ::memcpy(g_logDir, encoded.constData(), length);
  g_logDir[length] = '\0';
  g_logDirLen = length;

  const int crashSignals[] = {SIGSEGV, SIGABRT, SIGBUS, SIGILL, SIGFPE};
  for (int sig : crashSignals)
  {
    struct sigaction action {};
    ::memset(&action, 0, sizeof(action));
    action.sa_handler = handleCrashSignal;
    // sigemptyset/sigaddset are macros on Darwin — no global qualifier.
    sigemptyset(&action.sa_mask);
    // Block the other crash signals while one handler runs so a fault
    // inside the handler cannot recurse into itself.
    for (int other : crashSignals)
      sigaddset(&action.sa_mask, other);
    // SA_RESETHAND: the disposition is default again the moment the handler
    // runs, so the raise() below (and any nested fault) terminates the
    // process with the platform's own crash semantics. The current signal
    // stays blocked for the duration of the handler (no SA_NODEFER), which
    // keeps a fault inside the handler from recursing.
    action.sa_flags = SA_RESETHAND;
    ::sigaction(sig, &action, nullptr);
  }
}

#else

void CrashHandlerMac::install() {}

#endif
