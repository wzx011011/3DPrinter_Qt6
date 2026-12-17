#pragma once

#include <QtGlobal>

namespace OWzx::OrcaPresetLimits
{
// The writer must never publish a bundle larger than the reader accepts.
inline constexpr qint64 maxJson = 4 * 1024 * 1024;
inline constexpr qint64 maxTotalJson = 32 * 1024 * 1024;
inline constexpr qint64 maxTotalAssets = 64 * 1024 * 1024;
inline constexpr qint64 maxArchive = 128 * 1024 * 1024;
inline constexpr int maxEntries = 4096;
}
