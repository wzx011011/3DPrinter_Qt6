#pragma once

#include "ColorRecipe.h"

#include <QColor>
#include <QFuture>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

// MixedFilamentService - pure-function surface over the v2.5.3 libslic3r
// FilamentMixer engine for the Qt mixed-filament UI. Zero state: the
// mixed-slot metadata lives on ConfigViewModel (upstream
// PresetBundle::project_config), this namespace only adapts the engine calls
// (Slic3r::filament_mixer_lerp / sample_gradient_curve /
// validate_mixed_filament_params / parse & format helpers) so no Qt layer
// ever re-implements the color math or the wire formats. Mirrors the
// upstream GUI helpers FilamentBitmapUtils::blend_mixed_color /
// mixed_gradient_ramp (FilamentBitmapUtils.cpp:198-285) and
// Plater::serialize_mixed_gradient_curve_if_custom (Plater.cpp:5014-5040).
namespace OWzx::MixedFilamentService
{
/// One gradient-curve anchor for the editor payload: x in [0,1], y in
/// [0.1, 0.9] (kGradientMinRatio..kGradientMaxRatio), optional tangent
/// overrides (absent = PCHIP default, upstream GradientAnchor NaN).
QVariantMap gradientAnchor(double x, double y, const QVariant &mIn = {},
                           const QVariant &mOut = {});

/// "1,3" -> {1, 3} (1-based physical component ids; Slic3r::
/// parse_mixed_components). Invalid tokens are dropped, negatives too.
QList<int> parseComponents(const QString &text);
/// {1, 3} -> "1,3" (Slic3r::format_mixed_components).
QString formatComponents(const QList<int> &components);
/// "0.7,0.3" -> {0.7, 0.3} normalized to sum 1 (Slic3r::parse_mixed_ratios;
/// empty / mismatched input falls back to 1/n each).
QList<double> parseRatios(const QString &text, int nComponents);
/// Percent weights {1, 2} -> "0.3333,0.6667" (Slic3r::format_mixed_ratios;
/// a non-positive sum reads as 100).
QString formatRatios(const QList<int> &weights);
/// Stored ratio text -> integer percent list for the UI ({50,50}).
QList<int> ratiosPercentFromText(const QString &text);

/// Preserve Hyper PLA's reference family even when filament_type is just PLA.
/// The colour-specific product code is distinct from the preset's filament_id.
QString recipeMaterial(const QString &type, const QString &presetName);

/// Cancellable worker search. Publish only if Result::revision is still current.
/// Pass a preloaded snapshot for repeated requests from an open editor.
QFuture<ColorRecipe::Result> recommendColor(ColorRecipe::Request request,
    std::optional<ColorRecipe::Catalog> catalog = std::nullopt);

/// Material-free estimates use only the engine's polynomial pigment model.
/// Use ColorRecipe::Catalog::predict for known materials and reference data.
QString blendMulti(const QStringList &hexColors, const QList<int> &weights);
/// Two-colour blend by ratio of colour B (Slic3r::blend_color).
QString blendPair(const QString &hexA, const QString &hexB, float ratioB);

/// The effective Z-gradient curve of a slot (upstream FilamentBitmapUtils::
/// mixed_gradient_curve, FilamentBitmapUtils.cpp:235-258): a non-empty
/// custom curve with >= 2 anchors wins, otherwise the linear ramp over
/// gradientRange ("start,end", the component-0 ratio across the print), and
/// an absent range falls back to the upstream default 0.1 -> 0.9.
/// Returns the anchors as QVariantMaps (see gradientAnchor()).
QVariantList effectiveGradientCurve(const QString &curveText, const QString &rangeText);
/// Component-0 ratio sampled at t in [0,1] over effectiveGradientCurve()
/// (Slic3r::sample_gradient_curve; PCHIP with per-anchor tangent overrides).
double sampleGradientRatio(const QVariantList &curveAnchors, double t);
/// The gradient swatch ramp: `steps` blended colours bottom-to-top over the
/// curve (upstream FilamentBitmapUtils::sample_gradient_ramp:
/// FilamentBitmapUtils.cpp:215-233 -- blend via the engine, not hand math).
QVariantList gradientRampColors(const QString &firstHex, const QString &secondHex,
                                const QString &curveText, const QString &rangeText,
                                int steps);
/// Raw ratio samples of the curve at `steps` midpoints for the editor preview.
QVariantList gradientCurveSamples(const QString &curveText, const QString &rangeText,
                                  int steps);
/// QVariantList of gradientAnchor() maps -> serialized "x0,y0[...]|x1,y1[...]"
/// (Slic3r::serialize_gradient_curve: 2 fields per anchor unless a tangent
/// override is finite; empty list -> "").
QString serializeGradientCurve(const QVariantList &anchors);
/// Serialized curve text -> anchor maps (Slic3r::parse_gradient_curve;
/// empty/unparsable -> empty list).
QVariantList parseGradientCurveAnchors(const QString &text);
/// Upstream serialize_mixed_gradient_curve_if_custom (Plater.cpp:5014-5040):
/// a 2-component gradient with a custom curve serializes it; the untouched
/// default curve (2 anchors at the direction's endpoints, no tangents)
/// serializes as "" so unchanged projects stay byte-identical.
/// gradientDirection: 0 = A->B (range "0.9,0.1"), 1 = B->A ("0.1,0.9").
QString serializeCurveIfCustom(int gradientDirection, int componentCount,
                               const QVariantList &anchors);

/// Structured validation error map from Slic3r::validate_mixed_filament_params.
/// Returns {ok: bool, errors: QVariantMap key -> message} with the engine's
/// option-keyed messages (slot numbers included, upstream wording).
QVariantMap validateMixedFilamentParams(const QVariantList &isMixed,
                                        const QStringList &components,
                                        const QStringList &ratios,
                                        const QVariantList &gradient,
                                        const QStringList &gradientRange,
                                        const QStringList &gradientCurve);

/// Upstream Plater::find_fixed_mixed_filament over the raw stored texts:
/// 0-based config index of the fixed-ratio mixed slot blending `components`
/// in `weights` (percent), or -1. Gradient slots never match.
int findFixedMixedSlot(const QStringList &isMixedOrFlags,
                       const QStringList &components,
                       const QStringList &ratios,
                       const QList<int> &components1Based,
                       const QList<int> &weightsPercent,
                       const QStringList &gradientFlags = {});

/// Slic3r::expand_mixed_filaments over stored texts: expand every mixed slot
/// id in `extruders0Based` into its 1-based physical components (sorted,
/// deduplicated, non-mixed entries pass through unchanged).
QList<int> expandMixedExtruders(const QList<int> &extruders0Based,
                                const QStringList &isMixedFlags,
                                const QStringList &components);
} // namespace OWzx::MixedFilamentService
