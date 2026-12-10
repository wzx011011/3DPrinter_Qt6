#include "core/services/project/PrimitiveGeometry.h"

#include <QRegularExpression>

#include <algorithm>
#include <cmath>
#include <limits>

namespace OWzx::Primitives {

namespace {
// Reference side length shared by both creation entry points when no
// bed-proportional side is available. Upstream asks the size dialog for a
// bed-proportional side (get_size_proportional_to_max_bed_size(0.1)); the
// dialog carries the bed side, and this constant backs the non-interactive
// default plus the unknown-bed fallback of defaultSideForBed.
constexpr double kDefaultSideMm = 20.0;
// Upstream Disc default height (GUI_ObjectList.cpp:2519: {_L("Height"), 0.2}).
constexpr double kDefaultDiscHeightMm = 0.2;
} // namespace

const char *displayName(int type)
{
    switch (type)
    {
    case int(Type::Cube): return "Cube";
    case int(Type::Sphere): return "Sphere";
    case int(Type::Cylinder): return "Cylinder";
    case int(Type::Cone): return "Cone";
    case int(Type::Torus): return "Torus";
    case int(Type::Disc): return "Disc";
    default: return nullptr;
    }
}

double angleStepForRadius(double radius)
{
    const double step = 2.0 * std::acos(1.0 - std::min(1.0, 0.002 / radius));
    return std::clamp(step, 2.0 * M_PI / 720.0, 2.0 * M_PI / 16.0);
}

double defaultSideForBed(double maxBedDim)
{
    // Upstream get_size_proportional_to_max_bed_size(0.1). A missing or
    // non-positive bed keeps the established 20 mm reference side.
    if (maxBedDim <= 0.0)
        return kDefaultSideMm;
    return 0.1 * maxBedDim;
}

PrimitiveSizeSpec primitiveSizeSpec(int type, double sideMm)
{
    PrimitiveSizeSpec spec;
    if (!isValidType(type))
        return spec;
    switch (type)
    {
    case int(Type::Cube):
        spec.labelIds = {QStringLiteral("X"), QStringLiteral("Y"), QStringLiteral("Z")};
        spec.defaults = {sideMm, sideMm, sideMm};
        break;
    case int(Type::Sphere):
        spec.labelIds = {QStringLiteral("Diameter")};
        spec.defaults = {sideMm};
        break;
    case int(Type::Cylinder):
        spec.labelIds = {QStringLiteral("Diameter"), QStringLiteral("Height")};
        spec.defaults = {sideMm, sideMm};
        break;
    case int(Type::Cone):
        spec.labelIds = {QStringLiteral("Diameter"), QStringLiteral("Height")};
        spec.defaults = {sideMm, sideMm};
        break;
    case int(Type::Torus):
        // Inner diameter = 0.75 * side, tube diameter = 0.25 * side
        // (GUI_ObjectList.cpp:2520-2522).
        spec.labelIds = {QStringLiteral("Inner diameter"), QStringLiteral("Tube diameter")};
        spec.defaults = {0.75 * sideMm, 0.25 * sideMm};
        break;
    case int(Type::Disc):
        spec.labelIds = {QStringLiteral("Diameter"), QStringLiteral("Height")};
        spec.defaults = {sideMm, kDefaultDiscHeightMm};
        break;
    default:
        break;
    }
    return spec;
}

namespace {
// Upstream string_to_double_decimal_point: parse with either decimal
// separator, locale-free. Returns false when no finite number is present.
bool parseSizeToken(const QString &token, double &value)
{
    QString normalized = token.trimmed();
    if (normalized.isEmpty())
        return false;
    normalized.replace(QLatin1Char(','), QLatin1Char('.'));
    bool ok = false;
    const double parsed = normalized.toDouble(&ok);
    if (!ok || !std::isfinite(parsed))
        return false;
    value = parsed;
    return true;
}
} // namespace

bool applySavedPrimitiveSize(PrimitiveSizeSpec &spec, const QString &saved)
{
    // boost::split + token_compress_on: whitespace-separated tokens, an
    // entirely blank string splits to zero tokens.
    const QStringList tokens = saved.split(QRegularExpression(QStringLiteral("\\s+")),
                                           Qt::SkipEmptyParts);
    if (size_t(tokens.size()) != spec.defaults.size())
        return false;
    std::vector<double> values;
    values.reserve(spec.defaults.size());
    for (const QString &token : tokens)
    {
        double value = 0.0;
        if (!parseSizeToken(token, value) || value <= 0.0)
            return false;
        values.push_back(value);
    }
    for (size_t i = 0; i < values.size(); ++i)
        spec.defaults[i] = values[i];
    return true;
}

QString formatSavedPrimitiveSize(const std::vector<double> &values)
{
    // float_to_string_decimal_point analogue: always a decimal point,
    // enough significant digits to round-trip the stored values.
    QString joined;
    for (double value : values)
    {
        if (!joined.isEmpty())
            joined += QLatin1Char(' ');
        joined += QString::number(value, 'g', 15);
    }
    return joined;
}

std::vector<double> computeUniformScaledValues(int changedIndex, double newValue,
                                               const std::vector<double> &lastValidValues)
{
    // Upstream PrimitiveSizeDialog::on_input_changed: non-finite or
    // non-positive input leaves every field untouched; otherwise the other
    // fields multiply by edited/lastValid and the edited field stores the
    // new value.
    if (changedIndex < 0 || size_t(changedIndex) >= lastValidValues.size())
        return lastValidValues;
    if (!std::isfinite(newValue) || newValue <= 0.0)
        return lastValidValues;
    const double lastValid = lastValidValues[size_t(changedIndex)];
    if (!std::isfinite(lastValid) || lastValid <= 0.0)
        return lastValidValues;
    std::vector<double> scaled = lastValidValues;
    const double ratio = newValue / lastValid;
    for (size_t i = 0; i < scaled.size(); ++i)
    {
        if (int(i) == changedIndex)
            continue;
        scaled[i] *= ratio;
    }
    scaled[size_t(changedIndex)] = newValue;
    return scaled;
}

indexed_triangle_set makeIndexedMesh(int type, const std::vector<double> &size)
{
    if (!isValidType(type))
        return {};
    // Wrong-count size vectors fall back to the built-in 20 mm reference
    // defaults (the same shape the non-interactive path builds), so a
    // malformed stored size can never produce a wrong-shape mesh.
    const PrimitiveSizeSpec defaultSpec = primitiveSizeSpec(type, kDefaultSideMm);
    std::vector<double> effective = size;
    if (effective.size() != defaultSpec.defaults.size())
    {
        effective = defaultSpec.defaults;
    }
    else
    {
        for (double value : effective)
        {
            if (!std::isfinite(value) || value <= 0.0)
            {
                effective = defaultSpec.defaults;
                break;
            }
        }
    }

    switch (type)
    {
    case int(Type::Cube):
        // Sitting on the print bed, left front corner at (0, 0) -- the raw
        // its_make_cube frame upstream create_mesh uses.
        return Slic3r::its_make_cube(effective[0], effective[1], effective[2]);
    case int(Type::Sphere):
        // Centered around 0, half the sphere below the print bed, half above.
    {
        const double radius = 0.5 * effective[0];
        return Slic3r::its_make_sphere(radius, angleStepForRadius(radius));
    }
    case int(Type::Cylinder):
    case int(Type::Disc):
        // Centered around 0, sitting on the print bed. Disc rides the
        // Cylinder branch upstream (GUI_ObjectList.cpp:2587-2589) with its
        // own height field (0.2 mm default).
    {
        const double radius = 0.5 * effective[0];
        return Slic3r::its_make_cylinder(radius, effective[1], angleStepForRadius(radius));
    }
    case int(Type::Cone):
    {
        const double radius = 0.5 * effective[0];
        return Slic3r::its_make_cone(radius, effective[1], angleStepForRadius(radius));
    }
    case int(Type::Torus):
    {
        // Upstream Torus (GUI_ObjectList.cpp:2598-2602): tube radius is half
        // the tube diameter, ring radius = half the inner diameter + tube
        // radius.
        const double tubeRadius = 0.5 * effective[1];
        const double ringRadius = 0.5 * effective[0] + tubeRadius;
        return Slic3r::its_make_torus(ringRadius, tubeRadius,
                                      angleStepForRadius(ringRadius + tubeRadius),
                                      angleStepForRadius(tubeRadius));
    }
    default:
        return {};
    }
}

indexed_triangle_set makeIndexedMesh(int type)
{
    if (!isValidType(type))
        return {};
    return makeIndexedMesh(type, primitiveSizeSpec(type, kDefaultSideMm).defaults);
}

} // namespace OWzx::Primitives
