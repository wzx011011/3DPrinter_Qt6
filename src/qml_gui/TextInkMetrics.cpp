#include "TextInkMetrics.h"

#include <QGlyphRun>
#include <QList>
#include <QRawFont>
#include <QRectF>
#include <QTextLayout>
#include <QTextLine>
#include <QTextOption>
#include <QVector>

TextInkMetrics::TextInkMetrics(QObject *parent)
    : QObject(parent)
{
}

QVariantMap TextInkMetrics::measure(const QFont &font, const QString &text) const
{
    QVariantMap out;
    out.insert(QStringLiteral("inkAbove"), 0.0);
    out.insert(QStringLiteral("lineAscent"), 0.0);
    out.insert(QStringLiteral("lineHeight"), 0.0);
    if (text.isEmpty())
        return out;

    // One unwrapped line on an unbounded width: matches how CxCheckBox's
    // label lays out its line (elide trims the ink horizontally only, and
    // checkbox labels are single-line by design).
    QTextLayout layout(text, font);
    QTextOption opt;
    opt.setWrapMode(QTextOption::NoWrap);
    layout.setTextOption(opt);
    layout.beginLayout();
    QTextLine line = layout.createLine();
    line.setLineWidth(1.0e7);
    line.setPosition(QPointF(0, 0));
    layout.endLayout();

    out.insert(QStringLiteral("lineAscent"), line.ascent());
    out.insert(QStringLiteral("lineHeight"), layout.boundingRect().height());

    // Ink bounds from the real glyph runs (per-run raw fonts honor fallback:
    // a Latin primary with CJK fallback reports the CJK glyphs' own ink).
    // Glyph origins sit on the baseline (line is at y=0), so the ink center's
    // distance above the baseline is ascent - inkCenterY.
    QRectF ink;
    bool any = false;
    const QList<QGlyphRun> runs = line.glyphRuns();
    for (const QGlyphRun &run : runs) {
        const QRawFont raw = run.rawFont();
        if (!raw.isValid())
            continue;
        const QVector<quint32> glyphs = run.glyphIndexes();
        const QVector<QPointF> positions = run.positions();
        for (int i = 0; i < glyphs.size() && i < positions.size(); ++i) {
            const QRectF bounds = raw.boundingRect(glyphs.at(i));
            if (bounds.isEmpty())
                continue;
            const QRectF placed = bounds.translated(positions.at(i));
            ink = any ? ink.united(placed) : placed;
            any = true;
        }
    }
    if (any)
        out.insert(QStringLiteral("inkAbove"),
                   line.ascent() - ink.center().y());
    return out;
}
