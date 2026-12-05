#ifndef TRANSITIONCURVEWIDGET_H
#define TRANSITIONCURVEWIDGET_H

#include "SrMerge.h"

#include <QWidget>

// Visualizes the S->R merge curve used by SuperCCDProcessor when highlights
// are blended between the small-pixel (S) and large-pixel (R) planes.
class TransitionCurveWidget : public QWidget
{
    Q_OBJECT

public:
    explicit TransitionCurveWidget(QWidget *parent = nullptr);

    void setParameters(double start,
                       double delay,
                       double smoothness,
                       double rMixStrength = 1.0,
                       superccd::SrChannelMode channelMode = superccd::SrChannelMode::Merged,
                       superccd::SrBlendFormula blendFormula = superccd::SrBlendFormula::SmoothCurve,
                       double s7Mix = 0.5,
                       double s7Gamma = 2.2,
                       double s7Power = 1.0);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    double m_start = 0.75;
    double m_delay = 0.20;
    double m_smoothness = 0.5;
    double m_rMixStrength = 1.0;
    superccd::SrChannelMode m_channelMode = superccd::SrChannelMode::Merged;
    superccd::SrBlendFormula m_blendFormula = superccd::SrBlendFormula::SmoothCurve;
    double m_s7Mix = 0.5;
    double m_s7Gamma = 2.2;
    double m_s7Power = 1.0;
};

#endif // TRANSITIONCURVEWIDGET_H
