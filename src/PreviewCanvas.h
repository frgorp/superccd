#ifndef PREVIEWCANVAS_H
#define PREVIEWCANVAS_H

#include "PreviewImageProcessing.h"

#include <QImage>
#include <QLabel>
#include <QPointF>
#include <QRect>
#include <cstdint>
#include <memory>
#include <vector>

class PreviewCanvas : public QLabel
{
public:
    explicit PreviewCanvas(QWidget *parent = nullptr);

    void setScene(superccd::SceneImagePtr scene);
    void clearScene();
    void setDisplayState(double zoom, const superccd::EditParams &params);
    void setDualDisplayState(double zoom,
                             superccd::SceneImagePtr sScene,
                             const superccd::EditParams &sParams,
                             superccd::SceneImagePtr rScene,
                             const superccd::EditParams &rParams,
                             const superccd::SrMergeParams &mergeParams);
    void setWhiteBalancePickerEnabled(bool enabled);
    void setWhiteBalancePickerPosition(const QPointF &position);
    void hideWhiteBalancePicker();
    void resizeWhiteBalancePicker(int wheelDelta);
    QRect whiteBalancePickerSourceRect() const;
    // Scene pixel under a canvas position.
    QPointF scenePosition(const QPointF &canvasPosition) const
    {
        return m_zoom > 0.0 ? canvasPosition / m_zoom : QPointF();
    }

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    QRect whiteBalancePickerCanvasRect() const;
    void updateWhiteBalancePickerArea(const QRect &oldRect);
    void updateCanvasSize();
    void invalidateRenderCache();
    void ensureRenderers();

    superccd::SceneImagePtr m_scene;
    superccd::EditParams m_params;
    bool m_dualMode = false;
    superccd::SceneImagePtr m_sScene;
    superccd::EditParams m_sParams;
    superccd::SceneImagePtr m_rScene;
    superccd::EditParams m_rParams;
    superccd::SrMergeParams m_mergeParams;
    double m_zoom = 1.0;

    // Cached renderers and last painted viewport tile to avoid rebuilding LUTs
    // or re-shading pixels on hover, WB picker movement, or unrelated repaints.
    std::unique_ptr<superccd::SceneRenderer> m_renderer;
    std::unique_ptr<superccd::SceneRenderer> m_sRenderer;
    std::unique_ptr<superccd::SceneRenderer> m_rRenderer;
    std::vector<float> m_weightLut;
    bool m_rendererDirty = true;
    bool m_sRendererDirty = true;
    bool m_rRendererDirty = true;
    bool m_weightLutDirty = true;
    QImage m_cachedTile;
    QRect m_cachedRect;
    uint64_t m_stateRevision = 0;
    uint64_t m_cachedRevision = 0;

    bool m_whiteBalancePickerEnabled = false;
    bool m_whiteBalancePickerVisible = false;
    QPointF m_whiteBalancePickerPosition;
    int m_whiteBalancePickerSize = 64;
};

#endif
