#pragma once

#include <QObject>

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
  // Orca Sidebar PanelColors (Plater.cpp:2537-2543): preset card cell
  // border, normal vs focused/hovered.
  const char *presetBorder;
  const char *presetBorderHover;
  // Notification severity palette, indexed by NotificationLevel
  // (0=Info .. 9=Other; see BackendContext.h).
  const char *severityColors[10];
};

// Theme-independent brand/data values shared by both palettes.
struct StaticTokens
{
  const char *accent;
  const char *plateLabel;
  // Orca sidebar accent (Plater.cpp PanelColors bd_hover/bd_focus #009688).
  const char *sidebarAccent;
  // Orca preset-card focused background (Plater.cpp bg_focus #E5F0EE).
  const char *presetFocusBg;
  // Orca modified-preset / dirty-tab marker (#F54A45 family).
  const char *presetDirty;
};

inline const StaticTokens &staticTokens()
{
  static constexpr StaticTokens kStatic{"#18c75e", "#18c75e", "#009688",
                                        "#e5f0ee", "#f54a45"};
  return kStatic;
}

inline const Palette &palette(bool dark)
{
  static const Palette kDark{
      "#2f3034", "#3a3a3c", "#4b4b4d", "#3a3a3c",
      "#2d2d31", "#36363b", "#3e3e45", "#000000",
      "#4b4b4d", "#262628", "#d94f4f51", "#555557", "#5f5f61", "#343436",
      "#0e6636", "#0a4d28",
      "#f5f5f5", "#c9c9c9", "#a3a3a3", "#6f6f6f", "#ababab",
      "#5a5a5c", "#525254", "#666668", "#565658", "#6e6e70",
      "#010101", "#0f0f10", "#1f2124", "#27292c", "#262628", "#fefefe",
      "#b4b4b4",
      "#18c75e", "#f5a623", "#e04040", "#3b9eff", "#4a1c1c", "#3a3420",
      "#959595", "#7e7e80", "#171717",
      "#3f3f41", "#f5f5f5", "#2d2d31", "#8e8e83", "#56564f",
      "#2f3034", "#2a2b2e", "#3a3a3c", "#4b4b4d", "#5a5a5c", "#009688",
      {"#18c75e", "#18c75e", "#c87840", "#f05545", "#e04848",
       "#58a6ff", "#7c6aef", "#7c6aef", "#3b9cf0", "#18c75e"}};
  // Light sidebar + light viewport while keeping top chrome dark.
  static const Palette kLight{
      "#e7e7e7", "#ffffff", "#ffffff", "#ffffff",
      "#ffffff", "#eef1f4", "#d8dbe0", "#d5d8dd",
      "#ffffff", "#e3e6ea", "#d9f5f7fa", "#e7eaee", "#dde1e6", "#fbfcfd",
      "#dcf5e7", "#c3ecd5",
      "#1b1d21", "#4d5157", "#6b7075", "#9a9fa6", "#7f858d",
      "#c5c9d0", "#d3d6db", "#b3b8c0", "#c8ccd2", "#a3a9b1",
      "#262e30", "#020202", "#3a4446", "#27292c", "#262628", "#fefefe",
      "#b4b4b4",
      "#0f9e48", "#b9790a", "#d13a3a", "#1e78d6", "#fbe9e9", "#faf0da",
      "#7e8080", "#5f6161", "#ebecee",
      "#c2c6cd", "#ffffff", "#ffffff", "#c6c8c0", "#6e7068",
      "#f8f8f8", "#f1f1f1", "#eeeeee", "#cecece", "#dbdbdb", "#009688",
      {"#0f9e48", "#0f9e48", "#a05f28", "#d63c2c", "#c23a3a",
       "#2a7fd4", "#6355d6", "#6355d6", "#2379cc", "#0f9e48"}};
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
  bool isDark() const { return m_isDark; }
  void setDark(bool dark)
  {
    if (m_isDark == dark)
      return;
    m_isDark = dark;
    emit darkChanged();
  }
signals:
  void darkChanged();

private:
  ThemeState() = default;
  bool m_isDark = true;
};
