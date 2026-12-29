#include "CliRunner.h"

#include "core/services/SliceConfigBuilder.h"
#include "core/util/PrintableArea.h"
#include "core/util/ProjectConfigOverlay.h"

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QTextStream>
#include <libslic3r/PrintConfig.hpp>
#include <algorithm>
#include <cmath>

namespace {
// ConfigBase::set_deserialize_nothrow silently ignores obsolete and unknown
// names. Resolve aliases before merging so they override the canonical key.
const Slic3r::ConfigOptionDef *optionDefinition(const QString &name)
{
    const auto key = name.toStdString();
    if (const auto *def = Slic3r::print_config_def.get(key))
        return def;
    for (const auto &entry : Slic3r::print_config_def.options) {
        const auto &aliases = entry.second.aliases;
        if (std::find(aliases.begin(), aliases.end(), key) != aliases.end())
            return &entry.second;
    }
    return nullptr;
}

bool acceptsValue(const Slic3r::ConfigOptionDef &def, const QVariant &value)
{
    if (def.nullable && Slic3r::is_filament_extruder_override_key(def.opt_key))
        return bool(OWzx::SliceConfigBuilder::parseFilamentOverride(def, value));
    QString text;
    QStringList parts;
    if (owzx::formatProjectConfigArray(value, parts)) {
        if (def.type == Slic3r::coStrings)
            return true; // Native slots are already decoded, including script text.
        if (parts.isEmpty() || parts.contains(QString()) || (def.is_scalar() && parts.size() != 1))
            return false;
        text = parts.join(QLatin1Char(','));
    } else if (!owzx::formatProjectConfigScalar(value, text)) {
        return false;
    }

    if (def.type == Slic3r::coBool || def.type == Slic3r::coBools)
        text = owzx::projectBoolValues(text);
    // Some upstream numeric readers accept a prefix or silently append
    // zero on failure. Validate complete tokens before handing them over.
    const int kind = def.type & ~Slic3r::coVectorType;
    if (kind == Slic3r::coInt || kind == Slic3r::coFloat ||
        kind == Slic3r::coPercent || kind == Slic3r::coFloatOrPercent) {
        const auto tokens = text.split(QLatin1Char(','));
        if (def.is_scalar() && tokens.size() != 1)
            return false;
        for (auto token : tokens) {
            token = token.trimmed();
            if (def.nullable && token == QLatin1String("nil"))
                continue;
            const bool percent = token.endsWith(QLatin1Char('%'));
            if (percent) {
                if (kind != Slic3r::coPercent && kind != Slic3r::coFloatOrPercent)
                    return false;
                token.chop(1);
            }
            bool ok = false;
            const double n = kind == Slic3r::coInt ? token.toInt(&ok) : token.toDouble(&ok);
            if (!ok || !std::isfinite(n))
                return false;
            // A percentage of another option is not in absolute units.
            if (!(percent && kind == Slic3r::coFloatOrPercent) && !def.is_value_valid(n))
                return false;
        }
    }
    try {
        Slic3r::DynamicPrintConfig probe;
        probe.set_deserialize_strict(def.opt_key, text.toStdString());
        if (def.opt_key == "layer_height" || def.opt_key == "initial_layer_print_height")
            return probe.opt_float(def.opt_key) > 0.0;
        return true;
    } catch (const std::exception &) {
        return false;
    }
}
} // namespace

bool CliRunner::extractConfigOverrides(const QStringList &rawArgs,
                                       const QStringList &knownOptions, QStringList &filteredArgs)
{
    // Keep the original argv spelling for Qt. Consume a validated override
    // here, before replacing its alias with the canonical PrintConfig key.
    filteredArgs.clear();
    filteredArgs.reserve(rawArgs.size());
    for (int i = 0; i < rawArgs.size(); ++i) {
        const QString &arg = rawArgs.at(i);
        if (i == 0 || !arg.startsWith(QStringLiteral("--")) || knownOptions.contains(arg.mid(2).section('=', 0, 0))) {
            filteredArgs.append(arg);
            continue;
        }
        if (arg == QStringLiteral("--")) {
            filteredArgs.append(rawArgs.mid(i));
            break;
        }
        const QString body = arg.mid(2);
        const qsizetype eqPos = body.indexOf(QLatin1Char('='));
        QString name;
        QString value;
        bool hasInlineValue = false;
        if (eqPos >= 0) {
            name = body.left(eqPos);
            value = body.mid(eqPos + 1);
            hasInlineValue = true;
            if (name.isEmpty()) {
                QTextStream(stderr) << "Error: unknown option: " << arg << "\n";
                return false;
            }
        } else {
            name = body;
            if (i + 1 >= rawArgs.size()
                || (rawArgs.at(i + 1).startsWith(QLatin1Char('-'))
                    && rawArgs.at(i + 1).length() > 1
                    && !rawArgs.at(i + 1).at(1).isDigit())) {
                QTextStream err(stderr);
                err << "Error: option --" << name << " requires a value\n";
                return false;
            }
            value = rawArgs.at(i + 1);
        }
        const auto *def = optionDefinition(name);
        if (!def) {
            QTextStream(stderr) << "Error: unknown option: --" << name << "\n";
            return false;
        }
        if (!acceptsValue(*def, value)) {
            QTextStream(stderr) << "Error: invalid value for --" << name << "\n";
            return false;
        }
        configOverrides_.insert(QString::fromStdString(def->opt_key), value);
        if (!hasInlineValue)
            ++i;
    }
    return true;
}

bool CliRunner::loadSettingsJson(const QString &path, QHash<QString, QVariant> &settings)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        QTextStream(stderr) << "Error: --load-settings " << path << ": " << file.errorString() << "\n";
        return false;
    }
    QJsonParseError error;
    const auto doc = QJsonDocument::fromJson(file.readAll(), &error);
    if (!doc.isObject()) {
        QTextStream(stderr) << "Error: --load-settings " << path << ": "
                            << (error.error == QJsonParseError::NoError
                                ? QStringLiteral("expected a JSON object") : error.errorString()) << "\n";
        return false;
    }

    // Header and OWzx project identity fields are outside PrintConfig.
    static const QSet<QString> metadata = {
        "name", "type", "from", "version", "inherits", "vendor", "setting_id",
        "is_custom", "renamed_from", "readonly", "instantiation", "filament_id",
        "printer_preset_id", "print_preset_id", "filament_preset_id", "filament_presets"
    };
    const auto object = doc.object();
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        const QString key = it.key();
        const auto reject = [&](const char *reason) {
            QTextStream(stderr) << "Error: --load-settings " << path << ": " << reason << " " << key << "\n";
            return false;
        };
        const QJsonValue json = it.value();
        if (key == QLatin1String("printable_area") || key == QLatin1String("bed_shape")) {
            const auto area = json.toVariant();
            if (owzx::printableAreaPointsMm(area).isEmpty())
                return reject("invalid bed polygon for");
            settings.insert(key, area);
            continue;
        }
        QVariant value;
        if (json.isArray()) {
            QStringList items;
            if (!owzx::formatProjectConfigJsonArray(json.toArray(), items))
                return reject("invalid array for");
            value = items;
        } else {
            value = json.toVariant();
        }
        if (metadata.contains(key)) {
            settings.insert(key, value);
            continue;
        }
        const auto *def = optionDefinition(key);
        if (!def)
            return reject("unknown option");
        const auto canonical = QString::fromStdString(def->opt_key);
        if (settings.contains(canonical))
            return reject("duplicate option");
        if (!acceptsValue(*def, value))
            return reject("invalid value for");
        settings.insert(canonical, value);
    }
    return true;
}
