#pragma once

#include <QString>

namespace OWzx
{

// Path aliases and same-name replacements must not inherit approval.
struct SliceFileVersion
{
  quint64 volume = 0;
  quint64 file = 0;
  qint64 size = -1;
  qint64 modified = 0;

  bool operator==(const SliceFileVersion &other) const
  {
    return volume == other.volume && file == other.file
        && size == other.size && modified == other.modified;
  }
};

// The plate and its immutable slice metadata share the worker's verdict.
// A diagnostic result remains valid for preview even if it cannot print.
struct SliceOutputChecks {
  QString outputPath;
  SliceFileVersion outputVersion;
  bool toolpathOutside = false;
  int gcodeCheckErrorCode = 0;
  bool filamentConflict = false;

  bool blocksPrint() const {
    return toolpathOutside || gcodeCheckErrorCode != 0 || filamentConflict;
  }
};

} // namespace OWzx
