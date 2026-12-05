#include "TransitionCurveWidget.h"

#include <QPainter>
#include <QPainterPath>
#include <QPaintEvent>
#include <QPalette>
#include <QFontMetrics>
#include <algorithm>
#include <cmath>

namespace {
double blendTAt(double normalizedS,
                double start,
                double delay,
                double smoothness,
                double rMixStrength,
                superccd::SrChannelMode channelMode,
                superccd::SrBlendFormula blendFormula,
                double s7Mix,
                double s7Gamma,
                double s7Power)
{
    superccd::SrMergeParams params;
    params.channelMode = channelMode;
    params.blendFormula = blendFormula;
    params.start = start;
    params.width = delay;
    params.smoothness = smoothness;
    params.rMixStrength = rMixStrength;
    params.s7Mix = s7Mix;
    params.s7Gamma = s7Gamma;
    params.s7Power = s7Power;
    return superccd::srBlendWeight(normalizedS, params);
}
} // namespace

TransitionCurveWidget::TransitionCurveWidget(QWidget *parent)
    : QWidget(parent)
{
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setMinimumHeight(140);
    // Reasonable default that fits in the right-hand panel.
    setMinimumWidth(220);
    setAttribute(Qt::WA_OpaquePaintEvent, true);
}

QSize TransitionCurveWidget::sizeHint() const
{
    return QSize(260, 160);
}

QSize TransitionCurveWidget::minimumSizeHint() const
{
    return QSize(180, 140);
}

void TransitionCurveWidget::setParameters(double start,
                                          double delay,
                                          double smoothness,
                                          double rMixStrength,
                                          superccd::SrChannelMode channelMode,
                                          superccd::SrBlendFormula blendFormula,
                                          double s7Mix,
                                          double s7Gamma,
                                          double s7Power)
{
    if (m_start == start && m_delay == delay && m_smoothness == smoothness &&
        m_rMixStrength == rMixStrength && m_channelMode == channelMode &&
        m_blendFormula == blendFormula && m_s7Mix == s7Mix &&
        m_s7Gamma == s7Gamma && m_s7Power == s7Power) {
        return;
    }
    m_start = start;
    m_delay = delay;
    m_smoothness = smoothness;
    m_rMixStrength = rMixStrength;
    m_channelMode = channelMode;
    m_blendFormula = blendFormula;
    m_s7Mix = s7Mix;
    m_s7Gamma = s7Gamma;
    m_s7Power = s7Power;
    update();
}

void TransitionCurveWidget::paintEvent(QPaintEvent * /*event*/)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const QRect rect = this->rect();

    // Background — match the rest of the dark UI used by the app.
    const QColor background(32, 32, 32);
    const QColor gridColor(80, 80, 80);
    const QColor axisColor(160, 160, 160);
    const QColor curveColor(120, 200, 255);
    const QColor sLineColor(120, 220, 140);
    const QColor rLineColor(255, 140, 140);
    const QColor textColor(210, 210, 210);

    painter.fillRect(rect, background);

    // Reserve a margin for axis labels. We need enough room for the X tick
    // labels and the X title on a separate line, and enough left room for the
    // Y tick labels plus the rotated "R weight" title.
    const int marginLeft = 44;
    const int marginRight = 10;
    const int marginTop = 8;
    const int marginBottom = 36;

    const QRect plotRect = rect.adjusted(marginLeft, marginTop, -marginRight, -marginBottom);
    if (plotRect.width() <= 2 || plotRect.height() <= 2) {
        return;
    }

    // Plot border.
    painter.setPen(QPen(gridColor, 1));
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(plotRect);

    // Grid lines (every 0.25 on each axis).
    painter.setPen(QPen(QColor(60, 60, 60), 1, Qt::DotLine));
    for (int i = 1; i < 4; ++i) {
        const double frac = i / 4.0;
        const int x = plotRect.left() + static_cast<int>(frac * plotRect.width());
        painter.drawLine(x, plotRect.top(), x, plotRect.bottom());
        const int y = plotRect.bottom() - static_cast<int>(frac * plotRect.height());
        painter.drawLine(plotRect.left(), y, plotRect.right(), y);
    }

    // Axis labels.
    painter.setPen(QPen(textColor, 1));
    QFont smallFont = painter.font();
    smallFont.setPointSizeF(std::max(7.0, smallFont.pointSizeF() - 1.0));
    painter.setFont(smallFont);
    const QFontMetrics fm(smallFont);

    // X axis: 0, 0.5, 1.0.
    const QString xLabels[] = {QStringLiteral("0"), QStringLiteral("0.5"), QStringLiteral("1")};
    const double xFracs[] = {0.0, 0.5, 1.0};
    for (int i = 0; i < 3; ++i) {
        const int x = plotRect.left() + static_cast<int>(xFracs[i] * plotRect.width());
        const QRect textRect(x - 20, plotRect.bottom() + 2, 40, fm.height());
        painter.drawText(textRect, Qt::AlignHCenter | Qt::AlignTop, xLabels[i]);
    }
    // Y axis: 0, 0.5, 1.0.
    const QString yLabels[] = {QStringLiteral("0"), QStringLiteral("0.5"), QStringLiteral("1")};
    for (int i = 0; i < 3; ++i) {
        const double frac = i / 2.0;
        const int y = plotRect.bottom() - static_cast<int>(frac * plotRect.height());
        const QRect textRect(2, y - fm.height() / 2, marginLeft - 4, fm.height());
        painter.drawText(textRect, Qt::AlignRight | Qt::AlignVCenter, yLabels[i]);
    }

    // Axis titles.
    const QString xTitle = tr("S brightness");
    const QString yTitle = tr("R weight");
    const QRect xTitleRect(plotRect.left(), plotRect.bottom() + fm.height() + 3,
                           plotRect.width(), fm.height());
    painter.drawText(xTitleRect, Qt::AlignHCenter | Qt::AlignTop, xTitle);

    // Y title drawn vertically. Centered on the plot rectangle, pushed in
    // from the left edge so the rotated text doesn't sit on top of the Y
    // tick labels.
    painter.save();
    painter.translate(fm.height() / 2 + 2, plotRect.top() + plotRect.height() / 2);
    painter.rotate(-90);
    const int yTitleWidth = fm.horizontalAdvance(yTitle);
    const QRect yTitleRect(-plotRect.height() / 2, -yTitleWidth / 2,
                           plotRect.height(), yTitleWidth);
    painter.drawText(yTitleRect, Qt::AlignHCenter | Qt::AlignVCenter, yTitle);
    painter.restore();

    auto xToScreen = [&](double x) {
        return plotRect.left()
               + static_cast<int>(std::clamp(x, 0.0, 1.0) * plotRect.width());
    };
    auto yToScreen = [&](double y) {
        return plotRect.bottom()
               - static_cast<int>(std::clamp(y, 0.0, 1.0) * plotRect.height());
    };

    // Reference "S only" and "R only" horizontal lines for context.
    painter.setPen(QPen(sLineColor, 1, Qt::DashLine));
    painter.drawLine(plotRect.left(), yToScreen(0.0), plotRect.right(), yToScreen(0.0));
    painter.setPen(QPen(rLineColor, 1, Qt::DashLine));
    painter.drawLine(plotRect.left(), yToScreen(1.0), plotRect.right(), yToScreen(1.0));

    // Build the curve as a smooth path.
    QPainterPath curvePath;
    constexpr int kSamples = 121; // 0.0 .. 1.0 step 1/120
    bool started = false;
    for (int i = 0; i < kSamples; ++i) {
        const double s = i / static_cast<double>(kSamples - 1);
        const double w = blendTAt(s, m_start, m_delay, m_smoothness, m_rMixStrength,
                                  m_channelMode, m_blendFormula, m_s7Mix, m_s7Gamma, m_s7Power);
        const int sx = xToScreen(s);
        const int sy = yToScreen(w);
        if (!started) {
            curvePath.moveTo(sx, sy);
            started = true;
        } else {
            curvePath.lineTo(sx, sy);
        }
    }

    // Filled area under the curve (subtle highlight).
    QPainterPath area = curvePath;
    area.lineTo(xToScreen(1.0), yToScreen(0.0));
    area.lineTo(xToScreen(0.0), yToScreen(0.0));
    area.closeSubpath();
    QColor fillColor = curveColor;
    fillColor.setAlpha(45);
    painter.fillPath(area, fillColor);

    // Curve outline.
    painter.setPen(QPen(curveColor, 2));
    painter.setBrush(Qt::NoBrush);
    painter.drawPath(curvePath);

    // Axis ticks cosmetic.
    painter.setPen(QPen(axisColor, 1));
    painter.drawLine(plotRect.left(), plotRect.top(),
                     plotRect.left(), plotRect.bottom());
    painter.drawLine(plotRect.left(), plotRect.bottom(),
                     plotRect.right(), plotRect.bottom());
}
