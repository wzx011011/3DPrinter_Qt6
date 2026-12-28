pragma Singleton
import QtQuick
pragma ComponentBehavior: Bound

// =============================================================================
// OWzx Theme — single source of truth for all design tokens.
//
// Phase 160 (DS-01, v5.2 UI Excellence): canonical token list. Every visible
// value in QML should reference one of these tokens; new code MUST NOT
// introduce hardcoded hex literals, font.pixelSize integers, or arbitrary
// spacing values. Later phases (161-169) migrate existing hardcodes here.
// Phase 170 (DS-03): reality-aligned radius/spacing scales, motion tier,
// display type rungs, data/mode palette; controls/ fully tokenized.
// Phase 171 (P1): dual-theme. Every chrome color token is a conditional
// binding on `theme` ("dark" default | "light"); token NAMES are stable so
// the ~3900 existing Theme.* references need no change. Brand terracotta fills
// are theme-independent; text/border/status tokens pick contrast-safe light
// variants. Upstream-measured literals (e.g. topbar-13 AddSpacer(10)) live
// at their call sites and are exempt.
// S6 (2026-10-14): the theme-conditional VALUES moved to the C++
// ThemeTokens constant tables (src/qml_gui/Renderer/RhiViewport.h) and reach
// QML through Backend.themeTokens; `theme` itself is the projection of
// Backend.qmlTheme and setTheme forwards into the merged single chain
// (storage key "themeIndex" -> BackendContext::applyTheme). The C++/GL side
// (plate icon atlas, AmsMaterials defaults) reads the same tables, so a
// token can no longer drift between languages. Theme-independent tokens
// that no C++ consumer needs (accentLight/accentDark, borderFocus,
// chromeDanger*, statusErrorDark/Pressed, textOnAccent, overlayDim) stay as
// local literals — they were already single-source in this file.
//
// Token groups:
//   Theme mode          — theme/isDark/setTheme (Phase 171; S6 projection)
//   Background palette  — bg* (page/panel/card/elevated/inset/floating/hover/pressed/tooltip)
//   Accent / Brand      — accent* (the EmberSlice terracotta)
//   Text                — text* (primary/secondary/tertiary/disabled/muted/onAccent)
//   Border              — border* (default/subtle/strong/focus/input/active)
//   Chrome / Title bar  — chrome* (surface/hover/pressed/border/text/danger)
//   Status              — status* + severityColors list (notification palette)
//   Typography          — fontSize* (8-step scale + 13 + display tier) + fontMono
//   Motion              — motionFast/Normal/Slow + easingStandard (Phase 170)
//   Spacing             — spacing* (7-step scale incl. XXS)
//   Radii               — radius* (7-step scale incl. XS/Hero)
//   Control             — switch*/progress*/overlay/menu/selection + sizing
//   Layout              — sidebar*/rightPanel*/titleBar/tabBar
//   Data & mode         — asm*/cali*/tipGlass*/extruderPalette/visibilityTypeColors
// =============================================================================

QtObject {
    // ── Theme mode (Phase 171, P1; S6 merged chain)
    // `theme` is a READ-ONLY projection of the C++ chain: the storage key is
    // SettingsViewModel's "themeIndex", the single dispatch point is
    // BackendContext::applyTheme, and Backend.qmlTheme reflects its outcome.
    // setTheme forwards into that chain (Backend.requestTheme persists and
    // re-dispatches); it validates "dark"/"light" exactly as before, so the
    // topbar toggle and command-palette call sites are unchanged.
    readonly property string theme: Backend.qmlTheme
    readonly property bool isDark: theme !== "light"
    function setTheme(name) {
        Backend.requestTheme(name)
    }

    // ── S6: the active ThemeTokens palette, keyed by token name.
    // Backend re-publishes the map on every theme flip (NOTIFY themeChanged),
    // which re-evaluates every conditional token below in one shot.
    readonly property var tokens: Backend.themeTokens

    // ── Density (Phase 173, P3)
    // "comfortable" preserves the measured/upstream control metrics; "compact"
    // steps the control-height family down 4-6px for dense workflows. Spacing
    // and layout-truth tokens are density-independent by design.
    property string density: "comfortable"
    readonly property bool compactMode: density === "compact"
    function setDensity(name) {
        if (name === "comfortable" || name === "compact")
            density = name
    }

    // ── Background palette
    // ctl-1 (direction=ref): neutral-gray rebase. The reference screenshot is
    // a flat neutral gray scale -- sidebar/inputs #4B4B4D, viewport #363638,
    // left card #2F3034, topbar #010101 -- with no blue cast, so every bg*
    // token maps to an un-tinted gray at a comparable lift over its old role.
    readonly property color bgBase:      tokens.bgBase
    readonly property color bgSurface:   tokens.bgSurface
    readonly property color bgPanel:     tokens.bgPanel
    // U01 fix: the dark bgCard value was "#3a3a3c00" -- 9-digit hex parses as
    // #AARRGGBB, i.e. alpha 0x3a (~22.7%) over an olive RGB (58,60,0). That
    // tint is what pixel-blended to the measured #47483b separator/border
    // values in config-wizard (separator y=496), notification-center
    // (#47483b stroke / #2a2b1f separator), cali-history and about-dialog.
    // The corrected opaque value now lives in the ThemeTokens table.
    readonly property color bgCard:      tokens.bgCard

    // ── Overlay / popup surfaces (U01: §2 & upstream-anchored literals).
    // These values are also the R1 global surface-convergence targets: the
    // deferred bgElevated/bgSurface stack must fold onto them without drift.
    readonly property color surfaceDeep:   tokens.surfaceDeep   // §2 body base = upstream notification window bg (NotificationManager.cpp:239)
    readonly property color bannerSurface: tokens.bannerSurface // §2 banner band token
    readonly property color overlayBorder: tokens.overlayBorder // upstream notification window border (NotificationManager.cpp:247)
    readonly property color separator:     tokens.separator     // §2 dialog 1px separator line
    readonly property color bgElevated:  tokens.bgElevated
    readonly property color bgInset:     tokens.bgInset
    readonly property color bgFloating:  tokens.bgFloating
    readonly property color bgHover:     tokens.bgHover
    readonly property color bgPressed:   tokens.bgPressed
    readonly property color bgTooltip:   tokens.bgTooltip

    // ── Accent / Brand
    // Brand fills are theme-independent (EmberSlice terracotta); only the
    // subtle *tint* surface tier flips (dark needs a deep ember glass, light
    // a pale terracotta wash).
    readonly property color accent:           tokens.accent
    readonly property color accentLight:      "#e48a6c"
    readonly property color accentDark:       "#bf5f40"
    readonly property color accentSubtle:     tokens.accentSubtle
    // Phase 160 (DS-01): pressed-state accent for use in CxIconButton/CxButton
    // (replaces Qt.darker(accentSubtle, 1.2) at CxIconButton.qml:48).
    readonly property color accentSubtlePressed: tokens.accentSubtlePressed

    // ── Prepare sidebar reference tokens (Orca Plater.cpp Sidebar)
    // sidebarAccent = PanelColors bd_hover/bd_focus, rebranded from the
    // upstream #009688 teal to EmberSlice terracotta: section pills, params
    // tab underline, preset card hover border, mode switch. presetFocusBg =
    // the card's focused fill (warm terracotta tint).
    // presetDirty = the modified-preset marker (revert arrow + modified tab
    // label).
    readonly property color sidebarAccent:   tokens.sidebarAccent
    readonly property color presetFocusBg:   tokens.presetFocusBg
    readonly property color presetDirty:     tokens.presetDirty
    // Section title band gradient (title_bg 248,248,248 → BackgroundColor2
    // 0xF1F1F1), the params group hairline, and the tab strip baseline.
    readonly property color titleBandTop:    tokens.titleBandTop
    readonly property color titleBandBottom: tokens.titleBandBottom
    readonly property color sidebarHairline: tokens.sidebarHairline
    readonly property color tabStripLine:    tokens.tabStripLine
    readonly property color presetBorder:        tokens.presetBorder
    readonly property color presetBorderHover:   tokens.presetBorderHover

    // ── Text
    // ctl-1: near-white neutral grays (no blue cast).
    readonly property color textPrimary:     tokens.textPrimary
    readonly property color textSecondary:   tokens.textSecondary
    readonly property color textTertiary:    tokens.textTertiary
    readonly property color textDisabled:    tokens.textDisabled
    readonly property color textMuted:       tokens.textMuted
    readonly property color textOnAccent:    "#ffffff"

    // ── Border
    // ctl-1: neutral #5a5a5c family; borderFocus keeps the brand terracotta.
    readonly property color borderDefault:   tokens.borderDefault
    readonly property color borderSubtle:    tokens.borderSubtle
    readonly property color borderStrong:    tokens.borderStrong
    readonly property color borderFocus:     "#d97757"
    readonly property color borderInput:     tokens.borderInput
    // Phase 160 (DS-01): borderActive was referenced in QML but undefined
    // (silent undefined runtime). Sourced from the active-border usage in
    // PreparePage focus indicators — slightly brighter than borderStrong.
    readonly property color borderActive:    tokens.borderActive

    // ── Chrome / Title bar
    // topbar-1/ctl-2 (direction=ref): the reference topbar measures #010101
    // and its second toolbar band #27292C with white text; upstream's dark
    // map (BBLTopbar.cpp:106 rgb(38,46,48)) reads the same neutral way.
    // Light mode lifts the chrome bands (upstream light chrome is light too).
    readonly property color chromeSurface:       tokens.chromeSurface
    readonly property color chromeSurfaceAlt:    tokens.chromeSurfaceAlt
    readonly property color chromeHover:         tokens.chromeHover
    readonly property color chromePressed:       tokens.chromePressed
    readonly property color chromeBorder:        tokens.chromeBorder
    readonly property color chromeText:          tokens.chromeText
    readonly property color chromeTextMuted:     tokens.chromeTextMuted
    readonly property color chromeDangerHover:   "#d33241"
    readonly property color chromeDangerPressed: "#aa1f2d"

    // ── Status
    // Text-facing status tones darken in light mode for contrast on white;
    // fill-only tones (error dark/pressed) stay fixed.
    readonly property color statusSuccess:   tokens.statusSuccess
    readonly property color statusWarning:   tokens.statusWarning
    readonly property color statusError:     tokens.statusError
    readonly property color statusInfo:      tokens.statusInfo
    readonly property color bgErrorSubtle:   tokens.bgErrorSubtle
    readonly property color bgWarningSubtle: tokens.bgWarningSubtle
    // Phase 160 (DS-01): error pressed/dark for CxButton danger variant
    // (replaces Qt.darker(statusError, 1.2) at CxButton.qml:31-32).
    readonly property color statusErrorDark:    "#b03333"
    readonly property color statusErrorPressed: "#8a2828"

    // ── Scrollbar (Phase 160 DS-01: was hardcoded across CxScrollView)
    // R13 (restoration-map.md:43): slot #171717 / thumb #959595.
    readonly property color scrollBarColor:       tokens.scrollBarColor
    readonly property color scrollBarHoverColor:  tokens.scrollBarHoverColor
    readonly property color scrollBarTrackColor:  tokens.scrollBarTrackColor

    // ── Typography
    readonly property int fontSizeXS:   10
    readonly property int fontSizeSM:   11
    readonly property int fontSizeMD:   12
    // Phase 160 (DS-01): fontSize13 used 17x in pages but missing from scale.
    readonly property int fontSize13:   13
    readonly property int fontSizeLG:   14
    readonly property int fontSizeXL:   16
    readonly property int fontSizeXXL:  20
    // Phase 170 (DS-03): display tier for page/hero headers and empty-state
    // art, previously satisfied by scattered 22/24/28/29/30/34/48/56/64
    // literals.
    readonly property int fontSizeDisplay:    24
    readonly property int fontSizeAddIcon: 26
    readonly property int fontSizeDisplayXL:  32
    // Phase 160 (DS-01): monospace font token — replaces 26
    // `font.family: "Consolas"` hardcodes across 8 component files.
    readonly property string fontMono:      Qt.platform.os === "osx"
                                            ? "Menlo"
                                            : (Qt.platform.os === "windows" ? "Consolas" : "Monospace")
    readonly property string fontMonoAlt:   Qt.platform.os === "osx" ? "SF Mono" : "Cascadia Mono"
    // ctl-4: default UI font family. Upstream privately installs
    // "HarmonyOS Sans SC" (Label.cpp:22; AddPrivateFont at Label.cpp:99-100)
    // and builds every Head_/Body_ font on it. main_qml.cpp loads the bundled
    // TTFs via QFontDatabase::addApplicationFont and installs the same family
    // as the QGuiApplication font -- keep the two names in sync.
    readonly property string fontFamily:    "HarmonyOS Sans SC"

    // ── Motion (Phase 170, DS-03)
    // Three transition rungs + one standard easing. Fact-of-code baseline:
    // 120ms was the dominant micro-transition, 150-220ms the mid tier, with
    // 30/30 sites already on Easing.OutCubic. Loop animations whose duration
    // is the cycle time (busy spinner 900ms, progress pulses 1000/1400ms) are
    // exempt -- they are periods, not transition speeds.
    readonly property var styleHints: Qt.styleHints
    readonly property bool reducedMotion: styleHints?.accessibility?.motionPreference === Qt.MotionPreference.ReducedMotion
    readonly property int motionFast:     reducedMotion ? 0 : 120
    readonly property int motionNormal:   reducedMotion ? 0 : 200
    readonly property int motionSlow:     reducedMotion ? 0 : 300
    readonly property int easingStandard: Easing.OutCubic

    // ── Spacing
    // Phase 170 (DS-03): added the spacingXXS=2 hairline rung — 2px gaps are
    // the dominant micro-spacing in dense lists/chips and were previously
    // unsatisfiable from the scale (forcing 1/2/3 literals).
    readonly property int spacingXXS: 2
    readonly property int spacingXS:  4
    readonly property int spacingSM:  6
    readonly property int spacingMD:  8
    readonly property int spacingLG:  12
    readonly property int spacingXL:  16
    readonly property int spacingXXL: 24

    // ── Inset scale (2026-10-25 UI-consistency sweep)
    // The wx-ported dialog surfaces (SelectMachineDialog, MultiMachinePage,
    // CreatePresetsDialog, CalibrationDialog family) run their container
    // insets on the upstream 5-multiple grid — 15px dialog content margins,
    // 10px section padding, 5px micro insets — and restoration-map.md pins
    // many of those values as upstream-measured (wxLEFT/wxTOP comments), so
    // they must NOT be re-spaced onto the 7-step spacing scale above.
    // Adjudicated (same reality-aligned logic as the Phase 170 radius
    // rebase): the 5-grid becomes a sanctioned parallel TOKEN family for
    // container insets in wx-ported surfaces. Pages/panels keep spacing*;
    // within one surface the families do not mix. Bare numeric insets are
    // a style_literal_gate finding either way.
    readonly property int insetSM: 5
    readonly property int insetCompactPanel: 7
    readonly property int insetMD: 10
    readonly property int insetLG: 15
    readonly property int insetXL: 20

    // ── Radii
    // Phase 170 (DS-03): scale redefined to the codebase-reality system
    // 2/4/6/8/12/16/24 (previously 3/5/8/12/16, which ~250 hardcoded sites
    // ignored). Upstream corner tiers corroborate: Button.cpp:191-221 uses
    // 4/8/12 (Choice/Compact/Window). radiusSM 3→4 and radiusMD 5→6 shift
    // existing token consumers by 1px -- adjudicated as the reality-aligned
    // unification (2026-10-09 design-quality round).
    readonly property int radiusXS:   2
    readonly property int radiusSwatch: 3
    readonly property int radiusSM:   4
    readonly property int radiusMD:   6
    readonly property int radiusLG:   8
    readonly property int radiusXL:   12
    readonly property int radiusXXL:  16
    readonly property int radiusHero: 24

    // ── Control tokens (aliases where colors match existing tokens)
    readonly property color switchTrackOff:   tokens.switchTrackOff
    // Phase 171 (P1): explicit knob white in both themes (was aliased to
    // textPrimary, which would render a dark knob in light mode).
    readonly property color switchKnob:       tokens.switchKnob
    readonly property color progressTrack:    borderSubtle
    readonly property color progressFill:     accent
    readonly property color overlayDim:       "#80000000"    // black at 50%
    // U01 (prepare-context-menus gap12): popup-layer surface anchored to the
    // §2 body base = upstream notification window dark bg
    // (NotificationManager.cpp:239). Popup-layer only -- not part of the
    // deferred bgElevated/bgSurface global stack.
    readonly property color menuBackground:   tokens.menuBackground
    readonly property color selectionColor:   accent
    readonly property color selectionText:    isDark ? bgBase : "#ffffff"

    // R14 (restoration-map.md:44) disabled control capsule, measured from the
    // prepare-page export capsule at (1200,58). U01 applies it to CxButton's
    // Primary disabled state, replacing the old accentSubtle + 0.45 opacity
    // overlay. Light mode lifts the pair to a matching neutral.
    readonly property color controlDisabledBg:   tokens.controlDisabledBg
    readonly property color controlDisabledText: tokens.controlDisabledText

    // ── Control sizing (height family is density-aware, Phase 173 P3)
    readonly property int controlHeightSM:  compactMode ? 24 : 28
    readonly property int controlHeightMD:  compactMode ? 28 : 34
    readonly property int controlHeightLG:  compactMode ? 34 : 40
    // Phase 160 (DS-01): extend scale for taller CTAs (e.g. wizard buttons).
    readonly property int controlHeightXL:  compactMode ? 40 : 46
    readonly property int iconButtonSizeSM: compactMode ? 28 : 32
    readonly property int iconButtonSizeMD: compactMode ? 30 : 34
    readonly property int iconButtonSizeLG: compactMode ? 34 : 38
    readonly property int pillHeight:       compactMode ? 30 : 34
    readonly property int panelPadding:     compactMode ? 10 : 12
    // Phase 160 (DS-01): smaller padding for scroll gutters / dense rows.
    readonly property int panelPaddingSM:   8

    // ── Component sizing tokens (Phase 160 DS-01: replace hand-rolled values
    //     in CxSlider/CxSwitch/CxDialog). Phase 161 will migrate consumers.
    readonly property int sliderTrackHeight:    4
    readonly property int sliderHandleSize:     14
    readonly property int switchTrackWidth:     42
    readonly property int switchTrackHeight:    22
    readonly property int dialogHeaderHeight:   44
    readonly property int dialogFooterHeight:   52

    // ── Sidebar
    // Phase 160 (DS-01): old sidebarWidth=240 was never read (dead). Real
    // width comes from min/max/default below. R8 (2026-09-24): default
    // restored to 392 -- the upstream-measured sidebar width incl. its 18px
    // scrollbar gutter (docs/ui-reference/restoration-map.md).
    readonly property int sidebarWidth:         392   // legacy alias (= default)
    readonly property int sidebarWidthMin:      300
    readonly property int sidebarWidthMax:      520
    readonly property int sidebarWidthDefault:  392
    readonly property int rightPanelWidth:      300
    readonly property int rightPanelWidthMin:   240
    readonly property int rightPanelWidthMax:   480

    // ── Title bar
    // layout-1: no statusBarHeight token -- upstream MainFrame has no status
    // bar (MainFrame.cpp:524,1025) and the OWzx StatusBar was removed.
    readonly property int titleBarHeight:  40
    readonly property int tabBarHeight:    36

    // ── Data & mode palette (Phase 170, DS-03)
    // Functional/data colors that live OUTSIDE the chrome palette: assembly
    // mode indicators, extruder swatches, visibility type colors, tooltip
    // glass. They are named here (not inline hex) so pages stay token-clean;
    // values are preserved 1:1 from the pages they migrated out of. They are
    // theme-independent: they color viewport/canvas content, not chrome.
    readonly property color asmSelectTeal:    "#009688"   // AssemblePage select-first mode
    readonly property color asmRevertOrange:  "#FF6F00"   // AssemblePage revert mode
    readonly property color asmPurple:        "#A437A4"   // AssemblePage auxiliary mode
    // AssemblePage measurement card (light surface independent of app theme)
    readonly property color asmCardBg:        "#FAFAFA"
    readonly property color asmCardBgAlt:     "#FAFAFC"
    readonly property color asmCardBorder:    "#E7E7E7"
    readonly property color asmCardTextDim:   "#C8C8C8"
    readonly property color asmCardText:      "#545859"
    readonly property color asmMeasureGreen:  "#57DF3D"
    readonly property color asmMeasureDark:   "#004E00"
    // Calibration light history card
    readonly property color caliCardBg:       "#262e30"
    readonly property color caliCardTextDim:  "#cecece"
    readonly property color caliCardText:     "#eeeeee"
    // Viewport tooltip glass (ToolPositionTooltip / GLToolbars family)
    // Qt reads 8-digit colours as #AARRGGBB. These glass tokens were written
    // RGBA (alpha last), which turned the dark 80% glass into a 7% blue tint
    // and the 60% white border into opaque yellow (2026-11-03).
    readonly property color tipGlassBg:       "#cc11151d"
    readonly property color tipGlassBorder:   "#99ffffff"
    readonly property color tipGlassDim:      "#80808080"
    readonly property color tipGlassShadow:   "#40333333"
    // Extruder / filament swatch data palette (PreparePage squeeze colors)
    readonly property var extruderPalette: [
        "#4444FF", "#e066a0", "#00AE42", "#8B5CF6",
        "#EC4899", "#84CC16", "#D946EF", "#A855F7"
    ]
    // VisibilityFilter per-type marker colors
    readonly property var visibilityTypeColors: [
        "#FFFF00", "#CD22D6", "#49ADCE", "#E6E6E6", "#C1BE63"
    ]

    // ── Canvas glass & data markers (2026-10-25 UI-consistency sweep)
    // Live viewport/canvas colors that previously rode inline hex/Qt.rgba
    // literals at their call sites. They stay theme-independent (canvas
    // content, not chrome) but are now named so pages stay token-clean and
    // the style_literal_gate can hold the line.
    readonly property color glassWindow:      "#d020242b"  // gcode-window glass (PreviewPage)
    readonly property color glassWindowHover: "#cc20242b"  // gcode-window glass, hovered
    readonly property color glassFloor:       "#cc262627"  // gcode-window floor (ref-measured)
    readonly property color glassPanel:       "#d11a1a1c"  // floating panel glass (AI edge panel)
    readonly property color scrimCardBorder:  "#52000000"  // card-image border scrim (plugin cards)
    readonly property color markerOrange:     "#f2754e"    // unsliced plate / gcode-window hot
    readonly property color markerAmber:      "#eb8043"    // Color.hpp:136 heat marker
    readonly property color markerRust:       "#c16737"    // gcode-window outline
    readonly property color markerRed:        "#d94040"    // plate error / calibration fail
    readonly property color markerYellow:     "#cccc00"    // preview data marker
    readonly property color caliInfoBlue:     "#3b9eff"    // calibration in-progress row tint base
    readonly property color tipGlassText:     "#f5f5f5"    // primary text on the pinned-dark glass overlays
    readonly property color tipGlassTextDim:  "#c9c9c9"    // secondary text on dark glass
    readonly property color bedShapeFill:     "#14d97757"  // bed-shape accent fill @8% (AARRGGBB)
    readonly property color bedShapeFillAlt:  "#0f566070"  // bed-shape inactive fill (AARRGGBB)

    // Swatches, cut guides and overlay indicators.
    readonly property color swatchFallback: "#888888"
    readonly property color swatchOutline: "#999999"
    readonly property color textOnLightSwatch: "#000000"
    readonly property color optionUnset: "#F1754E"
    readonly property color cutUpper: "#00B4D8"
    readonly property color cutLower: "#C724B4"
    readonly property color vibeInk: isDark ? "#8cdecd" : "#146e64"
    readonly property color vibeBackdrop: isDark ? "#202d32" : "#eaf1f0"
    readonly property color monitorRecordingBadge: Qt.rgba(239/255, 68/255, 68/255, 0.85)
    readonly property color monitorTimelapseBadge: Qt.rgba(59/255, 130/255, 246/255, 0.85)

    // Color math helpers — shared so controls stop re-implementing blends
    // and call sites stay free of Qt.rgba/darker/lighter literals.
    function tint(base, alpha) {
        return Qt.rgba(base.r, base.g, base.b, alpha)
    }
    function blend(from, to, t) {
        return Qt.rgba(from.r + (to.r - from.r) * t,
                       from.g + (to.g - from.g) * t,
                       from.b + (to.b - from.b) * t, 1)
    }

    // ── Notification severity palette (Phase 160 DS-01, consumed by Phase 167).
    // One source of truth — collapses the 3 private 10-level tables in
    // ErrorBanner/ErrorToast/NotificationCenter (~50 duplicated hex literals).
    // Indices follow BackendContext severity convention:
    //   0=Info 1=Success 2=Warning 3=Error 4=SeriousWarning
    //   5=Hint 6=PrintInfo 7=PrintInfoShort 8=Progress 9=Other
    // Phase 171 (P1): light mode darkens the text-facing tones for contrast.
    // S6: both tone rows live in the ThemeTokens table (Backend re-publishes
    // the active row through themeTokens on every flip).
    readonly property var severityColors: tokens.severityColors
    readonly property var severityIcons: [
        "i",  // 0 Info
        "✓",  // 1 Success
        "⚠",  // 2 Warning
        "✕",  // 3 Error
        "⚠",  // 4 SeriousWarning
        "?",  // 5 Hint
        "ℹ",  // 6 PrintInfo
        "ℹ",  // 7 PrintInfoShort
        "⟳",  // 8 Progress
        "•"   // 9 Other
    ]
}
