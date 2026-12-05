#include "PreviewCanvas.h"

#include <QPaintEvent>
#include <QPainter>
#include <QPen>

#include <algorithm>
#include <cmath>

namespace {
constexpr int kMinimumWhiteBalancePickerSize = 16;
constexpr int kMaximumWhiteBalancePickerSize = 256;
constexpr int kWhiteBalancePickerSizeStep = 8;

bool sameMergeBlendCurve(const superccd::SrMergeParams &a, const superccd::SrMergeParams &b)
{
    return a.blendFormula == b.blendFormula &&
           a.start == b.start &&
           a.width == b.width &&
           a.smoothness == b.smoothness &&
           a.rMixStrength == b.rMixStrength &&
           a.s7Mix == b.s7Mix &&
           a.s7Gamma == b.s7Gamma &&
           a.s7Power == b.s7Power;
}
}

PreviewCanvas::PreviewCanvas(QWidget *parent)
    : QLabel(parent)
{
    setAlignment(Qt::AlignCenter);
    setMinimumSize(480, 480);
    setAttribute(Qt::WA_OpaquePaintEvent);
}

void PreviewCanvas::setScene(superccd::SceneImagePtr scene)
{
    if (m_scene != scene) {
        m_scene = std::move(scene);
        m_renderer.reset();
        m_rendererDirty = true;
        invalidateRenderCache();
    }
    setMinimumSize(1, 1);
    setText(QString());
    m_whiteBalancePickerVisible = false;
    updateCanvasSize();
    update();
}

void PreviewCanvas::clearScene()
{
    m_scene.reset();
    m_dualMode = false;
    m_sScene.reset();
    m_rScene.reset();
    m_renderer.reset();
    m_sRenderer.reset();
    m_rRenderer.reset();
    m_weightLut.clear();
    m_rendererDirty = true;
    m_sRendererDirty = true;
    m_rRendererDirty = true;
    m_weightLutDirty = true;
    invalidateRenderCache();
    m_whiteBalancePickerVisible = false;
    setMinimumSize(480, 480);
    resize(480, 480);
    update();
}

void PreviewCanvas::setDisplayState(double zoom, const superccd::EditParams &params)
{
    const double clampedZoom = std::max(zoom, 0.01);
    const bool modeChanged = m_dualMode;
    const bool paramsChanged = (m_params != params);
    const bool zoomChanged = (m_zoom != clampedZoom);

    m_dualMode = false;
    m_sScene.reset();
    m_rScene.reset();
    m_sRenderer.reset();
    m_rRenderer.reset();
    m_sRendererDirty = true;
    m_rRendererDirty = true;

    if (paramsChanged) {
        m_params = params;
        m_rendererDirty = true;
    }
    m_zoom = clampedZoom;
    if (modeChanged || paramsChanged || zoomChanged) {
        invalidateRenderCache();
    }
    updateCanvasSize();
    update();
}

void PreviewCanvas::setDualDisplayState(double zoom,
                                        superccd::SceneImagePtr sScene,
                                        const superccd::EditParams &sParams,
                                        superccd::SceneImagePtr rScene,
                                        const superccd::EditParams &rParams,
                                        const superccd::SrMergeParams &mergeParams)
{
    const double clampedZoom = std::max(zoom, 0.01);
    const bool newDualMode = (sScene && rScene && sScene->isValid() && rScene->isValid());
    bool changed = (newDualMode != m_dualMode) || (clampedZoom != m_zoom);

    if (m_sScene != sScene || m_sParams != sParams) {
        m_sScene = std::move(sScene);
        m_sParams = sParams;
        m_sRenderer.reset();
        m_sRendererDirty = true;
        changed = true;
    }
    if (m_rScene != rScene || m_rParams != rParams) {
        m_rScene = std::move(rScene);
        m_rParams = rParams;
        m_rRenderer.reset();
        m_rRendererDirty = true;
        changed = true;
    }
    if (m_weightLut.empty() || !sameMergeBlendCurve(m_mergeParams, mergeParams)) {
        m_mergeParams = mergeParams;
        m_weightLutDirty = true;
        changed = true;
    } else {
        m_mergeParams = mergeParams;
    }

    m_dualMode = newDualMode;
    if (m_dualMode && m_scene != m_sScene) {
        m_scene = m_sScene;
        m_renderer.reset();
        m_rendererDirty = true;
        changed = true;
    }
    m_zoom = clampedZoom;
    if (changed) {
        invalidateRenderCache();
    }
    updateCanvasSize();
    update();
}

void PreviewCanvas::setWhiteBalancePickerEnabled(bool enabled)
{
    const QRect oldRect = whiteBalancePickerCanvasRect();
    m_whiteBalancePickerEnabled = enabled;
    if (!enabled) {
        m_whiteBalancePickerVisible = false;
    }
    updateWhiteBalancePickerArea(oldRect);
}

void PreviewCanvas::setWhiteBalancePickerPosition(const QPointF &position)
{
    const QRect oldRect = whiteBalancePickerCanvasRect();
    m_whiteBalancePickerPosition = position;
    m_whiteBalancePickerVisible =
        m_whiteBalancePickerEnabled && rect().contains(position.toPoint());
    updateWhiteBalancePickerArea(oldRect);
}

void PreviewCanvas::hideWhiteBalancePicker()
{
    const QRect oldRect = whiteBalancePickerCanvasRect();
    m_whiteBalancePickerVisible = false;
    updateWhiteBalancePickerArea(oldRect);
}

void PreviewCanvas::resizeWhiteBalancePicker(int wheelDelta)
{
    if (!m_whiteBalancePickerEnabled || wheelDelta == 0) {
        return;
    }

    const QRect oldRect = whiteBalancePickerCanvasRect();
    const int direction = wheelDelta > 0 ? 1 : -1;
    m_whiteBalancePickerSize = std::clamp(
        m_whiteBalancePickerSize + direction * kWhiteBalancePickerSizeStep,
        kMinimumWhiteBalancePickerSize,
        kMaximumWhiteBalancePickerSize);
    updateWhiteBalancePickerArea(oldRect);
}

QRect PreviewCanvas::whiteBalancePickerSourceRect() const
{
    if (!m_scene || !m_whiteBalancePickerEnabled
        || !m_whiteBalancePickerVisible || m_zoom <= 0.0) {
        return QRect();
    }

    const QRect canvasRect = whiteBalancePickerCanvasRect().intersected(rect());
    if (canvasRect.isEmpty()) {
        return QRect();
    }

    const int left = static_cast<int>(std::floor(canvasRect.left() / m_zoom));
    const int top = static_cast<int>(std::floor(canvasRect.top() / m_zoom));
    const int right = static_cast<int>(
        std::ceil((canvasRect.right() + 1.0) / m_zoom));
    const int bottom = static_cast<int>(
        std::ceil((canvasRect.bottom() + 1.0) / m_zoom));
    return QRect(QPoint(left, top), QPoint(right - 1, bottom - 1))
        .intersected(QRect(0, 0, m_scene->width, m_scene->height));
}

void PreviewCanvas::invalidateRenderCache()
{
    ++m_stateRevision;
    m_cachedTile = QImage();
    m_cachedRect = QRect();
}

void PreviewCanvas::ensureRenderers()
{
    if (m_dualMode) {
        if ((m_sRendererDirty || !m_sRenderer) && m_sScene) {
            m_sRenderer = std::make_unique<superccd::SceneRenderer>(*m_sScene, m_sParams);
            m_sRendererDirty = false;
        }
        if ((m_rRendererDirty || !m_rRenderer) && m_rScene) {
            m_rRenderer = std::make_unique<superccd::SceneRenderer>(*m_rScene, m_rParams);
            m_rRendererDirty = false;
        }
        if (m_weightLutDirty || m_weightLut.empty()) {
            m_weightLut = PreviewImageProcessing::buildDualWeightLut(m_mergeParams);
            m_weightLutDirty = false;
        }
    } else if ((m_rendererDirty || !m_renderer) && m_scene) {
        m_renderer = std::make_unique<superccd::SceneRenderer>(*m_scene, m_params);
        m_rendererDirty = false;
    }
}

void PreviewCanvas::paintEvent(QPaintEvent *event)
{
    if (!m_scene) {
        QLabel::paintEvent(event);
        return;
    }

    const QRect targetRect = event->rect().intersected(rect());
    if (targetRect.isEmpty()) {
        return;
    }

    QPainter painter(this);

    // Fast blit when the requested rect is already covered by our cached render
    // (e.g. moving the WB picker overlay, focus changes, tooltip dismissal).
    if (m_cachedRevision == m_stateRevision &&
        !m_cachedTile.isNull() &&
        m_cachedRect.contains(targetRect)) {
        const QRect srcSubRect(targetRect.topLeft() - m_cachedRect.topLeft(), targetRect.size());
        painter.drawImage(targetRect.topLeft(), m_cachedTile, srcSubRect);
    } else {
        ensureRenderers();

        // Only the exposed part of the view is developed, so slider feedback stays
        // fast at any zoom.
        const QRectF sourceRect(
            static_cast<double>(targetRect.x()) / m_zoom,
            static_cast<double>(targetRect.y()) / m_zoom,
            static_cast<double>(targetRect.width()) / m_zoom,
            static_cast<double>(targetRect.height()) / m_zoom);
        const QImage tile = m_dualMode
            ? PreviewImageProcessing::renderDualRegion8(
                  *m_sScene, *m_sRenderer, *m_rRenderer, m_weightLut,
                  sourceRect, targetRect.size())
            : PreviewImageProcessing::renderRegion8(
                  *m_renderer, sourceRect, targetRect.size());

        painter.drawImage(targetRect.topLeft(), tile);

        // Remember full/large viewport tiles so small overlay repaints reuse them.
        if (m_cachedRevision != m_stateRevision ||
            targetRect.width() * targetRect.height() >=
                m_cachedRect.width() * m_cachedRect.height()) {
            m_cachedTile = tile;
            m_cachedRect = targetRect;
            m_cachedRevision = m_stateRevision;
        }
    }

    if (m_whiteBalancePickerEnabled && m_whiteBalancePickerVisible) {
        const QRect pickerRect = whiteBalancePickerCanvasRect();
        painter.setBrush(QColor(255, 255, 255, 20));
        painter.setPen(QPen(Qt::black, 3));
        painter.drawRect(pickerRect);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(Qt::white, 1, Qt::DashLine));
        painter.drawRect(pickerRect);
    }
}

QRect PreviewCanvas::whiteBalancePickerCanvasRect() const
{
    if (!m_whiteBalancePickerEnabled || !m_whiteBalancePickerVisible) {
        return QRect();
    }

    const int left = static_cast<int>(
        std::lround(m_whiteBalancePickerPosition.x() - m_whiteBalancePickerSize * 0.5));
    const int top = static_cast<int>(
        std::lround(m_whiteBalancePickerPosition.y() - m_whiteBalancePickerSize * 0.5));
    return QRect(left, top, m_whiteBalancePickerSize, m_whiteBalancePickerSize);
}

void PreviewCanvas::updateWhiteBalancePickerArea(const QRect &oldRect)
{
    const QRect newRect = whiteBalancePickerCanvasRect();
    if (!oldRect.isEmpty()) {
        update(oldRect.adjusted(-3, -3, 3, 3));
    }
    if (!newRect.isEmpty()) {
        update(newRect.adjusted(-3, -3, 3, 3));
    }
}

void PreviewCanvas::updateCanvasSize()
{
    if (!m_scene) {
        return;
    }

    const QSize scaledSize(
        std::max(1, static_cast<int>(std::lround(m_scene->width * m_zoom))),
        std::max(1, static_cast<int>(std::lround(m_scene->height * m_zoom))));
    if (size() != scaledSize) {
        resize(scaledSize);
    }
}
