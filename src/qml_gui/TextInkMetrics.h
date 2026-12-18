// TextInkMetrics — rendering-faithful text ink/line metrics for optical
// vertical centering (Worker M checkbox audit, ctl-7 pixel pass).
//
// Why this exists: QFontMetrics and the QML FontMetrics element report
// metrics that disagree with what Qt Quick actually lays out and rasterizes
// (measured on macOS 12px HarmonyOS Sans SC: Quick line height 15.0 vs
// FontMetrics 14.05; rendered CJK ink center 5.43px above the baseline vs
// FontMetrics tightBoundingRect 4.21). Centering the font line box with
// Text.AlignVCenter therefore leaves the visible ink up to ~2px off the
// geometric center of the 15px checkbox indicator. This probe shapes text
// through QTextLayout/QGlyphRun — the same engine Quick uses — and reports
// the three numbers needed for exact ink centering:
//   lineHeight  the laid-out line height (what AlignVCenter centers),
//   lineAscent  the laid-out baseline position within the line,
//   inkAbove    the rendered ink center's distance above the baseline.
// For a host of height H, the ink lands on H/2 when the label is shifted by
//   shift = lineHeight/2 - lineAscent + inkAbove
// (positive = ink must move down). CxCheckBox applies that shift via
// asymmetric padding; see controls/CxCheckBox.qml.
#pragma once

#include <QObject>
#include <QString>
#include <QFont>
#include <QVariantMap>
#include <QtQml/QtQml>

class TextInkMetrics : public QObject
{
    Q_OBJECT
    QML_NAMED_ELEMENT(TextInkMetrics)

public:
    explicit TextInkMetrics(QObject *parent = nullptr);

    // Shape [text] in [font] on a single unwrapped line and return
    // {inkAbove, lineAscent, lineHeight} (all in pixels). Empty text yields
    // zeros so callers can skip the shift outright.
    Q_INVOKABLE QVariantMap measure(const QFont &font, const QString &text) const;
};
