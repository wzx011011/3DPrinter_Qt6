#pragma once

#include <mutex>

namespace OWzx {

// G-code replay and Print::export_gcode share GCodeProcessor::s_IsBBLPrinter.
// The slice pipeline also mutates global Extruder state. Keep geometry packing
// outside the critical section so it can overlap work on another plate.
inline std::timed_mutex &slic3rEngineMutex()
{
  static std::timed_mutex mutex;
  return mutex;
}

} // namespace OWzx
