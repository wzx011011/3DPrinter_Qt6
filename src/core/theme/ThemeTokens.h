#pragma once

#include <QObject>
#include <atomic>

// Single source of truth for the C++ design-token palette and process-wide
// dark/light theme state. Owned by src/core/theme so both core viewmodels
// (e.g. AmsMaterialsViewModel) and QML/RHI layers (BackendContext,
// RhiViewport) consume it along a strict one-way dependency edge.
namespace ThemeTokens {

// One theme's color values. Field names mirror Theme.qml token names 1:1
// (BackendContext::themeTokens projects them into a QVariantMap keyed by the
// same names).
struct Palette
{
  // Background stack.
  const char *bgBase;
  const char *bgSurface;
  const char *bgPanel;
  const char *bgCard;
  const char *surfaceDeep;
  const char *bannerSurface;
  const char *overlayBorder;
  const char *separator;
  const char *bgElevated;
  const char *bgInset;
  const char *bgFloating;   // #AARRGGBB (translucent popup layer)
  const char *bgHover;
  const char *bgPressed;
  const char *bgTooltip;
  // Accent tints (brand fills themselves are theme-independent, see accent).
  const char *accentSubtle;
  const char *accentSubtlePressed;
  // Text.
  const char *textPrimary;
  const char *textSecondary;
  const char *textTertiary;
  const char *textDisabled;
  const char *textMuted;
  // Border.
  const char *borderDefault;
  const char *borderSubtle;
  const char *borderStrong;
  const char *borderInput;
  const char *borderActive;
  // Chrome / title bar.
  const char *chromeSurface;
  const char *chromeSurfaceAlt;
  const char *chromeHover;
  const char *chromePressed;
  const char *chromeBorder;
  const char *chromeText;
  const char *chromeTextMuted;
  // Status (text-facing tones; fill-only error dark/pressed stay static).
  const char *statusSuccess;
  const char *statusWarning;
  const char *statusError;
  const char *statusInfo;
  const char *bgErrorSubtle;
  const char *bgWarningSubtle;
  // Scrollbar.
  const char *scrollBarColor;
  const char *scrollBarHoverColor;
  const char *scrollBarTrackColor;
  // Controls.
  const char *switchTrackOff;
  const char *switchKnob;
  const char *menuBackground;
  const char *controlDisabledBg;
  const char *controlDisabledText;
  // Prepare-page sidebar section band (Plater.cpp:2449 title_bg gradient,
  // SetBackgroundColor/BackgroundColor2) and its separators.
  const char *titleBandTop;
  const char *titleBandBottom;
  const char *sidebarHairline;
  const char *tabStripLine;
  // EmberSlice sidebar preset-card bands (Orca Plater.cpp:2537-2543
  // PanelColors layout): cell border, normal vs focused/hovered.
  const char *presetBorder;
  const char *presetBorderHover;
  // Notification severity palette, indexed by NotificationLevel
  // (0=Info .. 9=Other; see BackendContext.h).
  const char *severityColors[10];
};

// Theme-independent brand/data values shared by both palettes. The EmberSlice
// brand accent is Claude terracotta (#D97757) in every surface it fills.
struct StaticTokens
{
  const char *accent;
  const char *plateLabel;
  // Sidebar accent (Orca Plater.cpp PanelColors bd_hover/bd_focus, rebranded
  // from the upstream #009688 teal to EmberSlice terracotta).
  const char *sidebarAccent;
  // Preset-card focused background (Orca bg_focus #E5F0EE, rebranded to a
  // warm terracotta tint).
  const char *presetFocusBg;
  // Modified-preset / dirty-tab marker (#E05246 family).
  const char *presetDirty;
};

inline const StaticTokens &staticTokens()
{
  static constexpr StaticTokens kStatic{"#d97757", "#d97757", "#d97757",
                                        "#f7ebe6", "#e05246"};
  return kStatic;
}

inline const Palette &palette(bool dark)
{
  // Warm carbon charcoal (Claude Code dark): deep warm neutrals with a
  // terracotta accent lift.
  static const Palette kDark{
      "#1e1d1b", "#262522", "#2e2c29", "#2a2825",
      "#191816", "#262421", "#3d3a35", "#121110",
      "#33302c", "#181715", "#de282623", "#383530", "#423e39", "#22201e",
      "#4a271b", "#3a1e15",
      "#f5f3ee", "#c8c3ba", "#9e988e", "#6e6961", "#a6a096",
      "#45423d", "#383530", "#59554e", "#47443e", "#d97757",
      "#141312", "#1c1b19", "#2a2825", "#33302c", "#302d2a", "#f5f3ee",
      "#b0aaa0",
      "#2eb872", "#e8a23a", "#e05246", "#4b9cf0", "#4a1e1c", "#3d301d",
      "#8c867d", "#b0a99f", "#171614",
      "#3d3a35", "#f5f3ee", "#22201e", "#5c5851", "#8a847b",
      "#262522", "#21201d", "#383530", "#45423d", "#45423d", "#d97757",
      {"#d97757", "#2eb872", "#d98845", "#e85a4a", "#e05246",
       "#58a6ff", "#8b78f2", "#8b78f2", "#4b9cf0", "#d97757"}};
  // Warm alabaster sidebar + light viewport while keeping top chrome dark.
  static const Palette kLight{
      "#eae6df", "#faf8f5", "#ffffff", "#ffffff",
      "#f4f1eb", "#f2ede6", "#d9d3c9", "#ded8ce",
      "#ffffff", "#f0ece5", "#e6faf8f5", "#ede8e0", "#e3ddd3", "#fdfcfa",
      "#f8e7df", "#f0d4c8",
      "#1e1c1a", "#524d47", "#756e66", "#a39c93", "#857e75",
      "#d6d0c7", "#e4dfd7", "#bdb6ac", "#cfc8be", "#c96442",
      "#1e1d1b", "#141312", "#2e2c29", "#3a3733", "#302d2a", "#f5f3ee",
      "#b0aaa0",
      "#1e8e5a", "#b87314", "#cc3d33", "#2574cc", "#fbeae8", "#fbf1df",
      "#999289", "#736c64", "#ede9e2",
      "#cfc8be", "#ffffff", "#ffffff", "#d6d0c7", "#857e75",
      "#f7f4ee", "#f0ece5", "#e4dfd7", "#d6d0c7", "#d6d0c7", "#d97757",
      {"#c96442", "#1e8e5a", "#b86b2b", "#d64538", "#cc3d33",
       "#2574cc", "#6858d6", "#6858d6", "#2574cc", "#c96442"}};
  return dark ? kDark : kLight;
}

}  // namespace ThemeTokens

// Process-wide theme state singleton flipped by BackendContext::applyTheme.
class ThemeState : public QObject
{
  Q_OBJECT
public:
  static ThemeState &instance()
  {
    static ThemeState s_state;
    return s_state;
  }
  bool isDark() const { return m_isDark.load(std::memory_order_acquire); }
  void setDark(bool dark)
  {
    if (m_isDark.exchange(dark, std::memory_order_acq_rel) == dark)
      return;
    emit darkChanged();
  }
signals:
  void darkChanged();

private:
  ThemeState() = default;
  std::atomic<bool> m_isDark{true};
};
