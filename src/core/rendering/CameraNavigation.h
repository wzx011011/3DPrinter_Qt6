#pragma once

#include <algorithm>
#include <cmath>

namespace OWzx::CameraNavigation {

// AppConfig.cpp and Preferences.cpp share these persisted indexes.
enum Style { Mouse = 0, Touchpad = 1 };
enum Action { Disabled = 0, Pan = 1, Rotate = 2 };

inline Action dragAction(int index, Action fallback)
{
  return index >= Disabled && index <= Rotate ? static_cast<Action>(index) : fallback;
}

inline double orbitMultiplier(double value)
{
  return std::isfinite(value) ? std::round(std::clamp(value, 0.05, 2.0) * 100.0) / 100.0 : 1.0;
}

} // namespace OWzx::CameraNavigation
