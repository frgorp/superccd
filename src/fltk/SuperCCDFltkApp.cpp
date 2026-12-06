#include "SuperCCDFltkApp.h"
#include "DngWriter.h"
#include "JsonLite.h"
#include "SuperCCDEngine.h"

#include <FL/Fl.H>
#include <FL/Fl_Box.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Check_Button.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Group.H>
#include <FL/Fl_Hold_Browser.H>
#include <FL/Fl_Native_File_Chooser.H>
#include <FL/Fl_Scroll.H>
#include <FL/Fl_Tabs.H>
#include <FL/Fl_Value_Slider.H>
#include <FL/fl_ask.H>
#include <FL/fl_draw.H>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#elif defined(__linux__)
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {

// Non-linear mapping for Merge Start slider (0..100 <-> 0.0..1.0), matching
// the original SuperCCD curve so the upper half of the slider gives fine control.
double mergeStartFromSlider(int v)
{
    const double t = std::clamp(static_cast<double>(v), 0.0, 100.0) / 100.0;
    return 1.0 - (1.0 - t) * (1.0 - t);
}

int sliderFromMergeStart(double start)
{
    const double clamped = std::clamp(start, 0.0, 1.0);
    const double t = 1.0 - std::sqrt(std::max(0.0, 1.0 - clamped));
    return std::clamp(static_cast<int>(std::lround(t * 100.0)), 0, 100);
}

std::string executableDirectory()
{
#ifdef _WIN32
    char buf[MAX_PATH] = {};
    DWORD n = GetModuleFileNameA(nullptr, buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        return fs::path(buf).parent_path().string();
    }
#elif defined(__linux__)
    char buf[4096] = {};
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n > 0) {
        buf[n] = '\0';
        return fs::path(buf).parent_path().string();
    }
#endif
    return fs::current_path().string();
}

bool isRafFile(const fs::path &p)
{
    std::string ext = p.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext == ".raf";
}

size_t channelIndex(superccd::SrChannelMode mode)
{
    switch (mode) {
    case superccd::SrChannelMode::SOnly: return 1;
    case superccd::SrChannelMode::ROnly: return 2;
    case superccd::SrChannelMode::Merged:
    default: return 0;
    }
}

std::string channelModeToKey(superccd::SrChannelMode mode)
{
    if (mode == superccd::SrChannelMode::SOnly) return "s_only";
    if (mode == superccd::SrChannelMode::ROnly) return "r_only";
    return "merged";
}

superccd::SrChannelMode channelModeFromKey(const std::string &s)
{
    if (s == "s_only") return superccd::SrChannelMode::SOnly;
    if (s == "r_only") return superccd::SrChannelMode::ROnly;
    return superccd::SrChannelMode::Merged;
}

std::string blendFormulaToKey(superccd::SrBlendFormula f)
{
    switch (f) {
    case superccd::SrBlendFormula::S7Simple: return "s7_simple";
    case superccd::SrBlendFormula::S7Type1: return "s7_type1";
    case superccd::SrBlendFormula::S7Type2: return "s7_type2";
    case superccd::SrBlendFormula::S7Easy: return "s7_easy";
    case superccd::SrBlendFormula::S7Linear: return "s7_linear";
    case superccd::SrBlendFormula::FilmicSoftKnee: return "filmic_soft_knee";
    case superccd::SrBlendFormula::HighlightPriority: return "highlight_priority";
    case superccd::SrBlendFormula::SnrOptimal: return "snr_optimal";
    case superccd::SrBlendFormula::SmoothCurve:
    default: return "smooth_curve";
    }
}

superccd::SrBlendFormula blendFormulaFromKey(const std::string &s)
{
    if (s == "s7_simple") return superccd::SrBlendFormula::S7Simple;
    if (s == "s7_type1") return superccd::SrBlendFormula::S7Type1;
    if (s == "s7_type2") return superccd::SrBlendFormula::S7Type2;
    if (s == "s7_easy") return superccd::SrBlendFormula::S7Easy;
    if (s == "s7_linear") return superccd::SrBlendFormula::S7Linear;
    if (s == "filmic_soft_knee") return superccd::SrBlendFormula::FilmicSoftKnee;
    if (s == "highlight_priority") return superccd::SrBlendFormula::HighlightPriority;
    if (s == "snr_optimal") return superccd::SrBlendFormula::SnrOptimal;
    return superccd::SrBlendFormula::SmoothCurve;
}

// Per-channel develop parameters (stored independently for Merged, S, R).
struct ChannelDevelopState {
    superccd::EditParams edit;
};

jsonlite::Value serializeChannelState(const ChannelDevelopState &st)
{
    jsonlite::Value o = jsonlite::Value::object();
    o["developExposure"] = static_cast<int>(std::lround(st.edit.exposureEv * 100.0));
    o["developTemperatureKelvin"] = static_cast<int>(std::lround(st.edit.kelvin));
    o["developTint"] = static_cast<int>(std::lround(st.edit.tint));
    o["developContrast"] = static_cast<int>(std::lround(st.edit.contrast));
    o["developHighlights"] = static_cast<int>(std::lround(st.edit.highlights));
    o["developShadows"] = static_cast<int>(std::lround(st.edit.shadows));
    o["developWhites"] = static_cast<int>(std::lround(st.edit.whites));
    o["developBlacks"] = static_cast<int>(std::lround(st.edit.blacks));
    o["developGamma"] = static_cast<int>(std::lround(st.edit.gamma * 100.0));
    o["developVibrance"] = static_cast<int>(std::lround(st.edit.vibrance));
    o["developSaturation"] = static_cast<int>(std::lround(st.edit.saturation));
    o["developSharpenAmount"] = static_cast<int>(std::lround(st.edit.sharpenAmount));
    o["developReconstruct"] = st.edit.reconstructHighlights;
    o["developReconstructThreshold"] = static_cast<int>(std::lround(st.edit.reconstructThreshold));
    o["developReconstructNeutralize"] = static_cast<int>(std::lround(st.edit.reconstructNeutralize));
    return o;
}

ChannelDevelopState deserializeChannelState(const jsonlite::Value &o)
{
    ChannelDevelopState st;
    if (!o.isObject()) return st;
    st.edit.exposureEv = std::clamp(o.get("developExposure").asDouble(0.0) / 100.0, -5.0, 5.0);
    st.edit.kelvin = std::clamp(o.get("developTemperatureKelvin").asDouble(0.0), 0.0, 15000.0);
    st.edit.tint = std::clamp(o.get("developTint").asDouble(0.0), -100.0, 100.0);
    st.edit.contrast = std::clamp(o.get("developContrast").asDouble(0.0), -100.0, 100.0);
    st.edit.highlights = std::clamp(o.get("developHighlights").asDouble(0.0), -100.0, 100.0);
    st.edit.shadows = std::clamp(o.get("developShadows").asDouble(0.0), -100.0, 100.0);
    st.edit.whites = std::clamp(o.get("developWhites").asDouble(0.0), -100.0, 100.0);
    st.edit.blacks = std::clamp(o.get("developBlacks").asDouble(0.0), -100.0, 100.0);
    st.edit.gamma = std::clamp(o.get("developGamma").asDouble(100.0) / 100.0, 0.3, 3.0);
    st.edit.vibrance = std::clamp(o.get("developVibrance").asDouble(0.0), -100.0, 100.0);
    st.edit.saturation = std::clamp(o.get("developSaturation").asDouble(0.0), -100.0, 100.0);
    st.edit.sharpenAmount = std::clamp(o.get("developSharpenAmount").asDouble(0.0), 0.0, 100.0);
    st.edit.reconstructHighlights = o.get("developReconstruct").asBool(true);
    st.edit.reconstructThreshold = std::clamp(o.get("developReconstructThreshold").asDouble(92.0), 50.0, 99.0);
    st.edit.reconstructNeutralize = std::clamp(o.get("developReconstructNeutralize").asDouble(60.0), 0.0, 100.0);
    return st;
}

// ============================================================================
// Custom FLTK Widgets: TransitionCurveWidget, HistogramWidget, PreviewCanvas
// ============================================================================

class FltkTransitionCurve : public Fl_Widget {
public:
    FltkTransitionCurve(int X, int Y, int W, int H) : Fl_Widget(X, Y, W, H) {}

    void setParams(const superccd::SrMergeParams &p)
    {
        m_params = p;
        redraw();
    }

    void draw() override
    {
        const int X = x(), Y = y(), W = w(), H = h();
        fl_color(fl_rgb_color(30, 32, 36));
        fl_rectf(X, Y, W, H);

        const int ml = 28, mr = 8, mt = 8, mb = 20;
        const int px = X + ml, py = Y + mt;
        const int pw = std::max(4, W - ml - mr);
        const int ph = std::max(4, H - mt - mb);

        // Grid
        fl_color(fl_rgb_color(55, 58, 64));
        fl_rect(px, py, pw, ph);
        for (int i = 1; i < 4; ++i) {
            const int gx = px + (pw * i) / 4;
            const int gy = py + (ph * i) / 4;
            fl_line(gx, py, gx, py + ph);
            fl_line(px, gy, px + pw, gy);
        }

        // Labels
        fl_font(FL_HELVETICA, 10);
        fl_color(fl_rgb_color(175, 180, 190));
        fl_draw("1", X + 2, py + 8);
        fl_draw("0.5", X + 2, py + ph / 2 + 4);
        fl_draw("0", X + 2, py + ph);
        fl_draw("0", px, Y + H - 4);
        fl_draw("S brightness", px + pw / 2 - 30, Y + H - 4);
        fl_draw("1", px + pw - 8, Y + H - 4);

        // Curve
        constexpr int kSteps = 120;
        fl_color(fl_rgb_color(100, 195, 255));
        fl_line_style(FL_SOLID, 2);
        int prevX = px, prevY = py + ph;
        for (int i = 0; i <= kSteps; ++i) {
            const double s = static_cast<double>(i) / static_cast<double>(kSteps);
            const double wVal = std::clamp(superccd::srBlendWeight(s, m_params), 0.0, 1.0);
            const int cx = px + static_cast<int>(std::lround(s * pw));
            const int cy = py + ph - static_cast<int>(std::lround(wVal * ph));
            if (i > 0) {
                fl_line(prevX, prevY, cx, cy);
            }
            prevX = cx;
            prevY = cy;
        }
        fl_line_style(0);
    }

private:
    superccd::SrMergeParams m_params;
};

class FltkHistogram : public Fl_Widget {
public:
    FltkHistogram(int X, int Y, int W, int H) : Fl_Widget(X, Y, W, H) {}

    void computeFromRgb24(const RgbImage8 &img)
    {
        m_r.fill(0);
        m_g.fill(0);
        m_b.fill(0);
        m_l.fill(0);
        m_hasData = false;
        if (!img.isValid()) {
            redraw();
            return;
        }
        const size_t n = static_cast<size_t>(img.width) * static_cast<size_t>(img.height);
        const size_t step = std::max<size_t>(1, n / 120000);
        const uint8_t *p = img.rgb.data();
        for (size_t i = 0; i < n; i += step) {
            const uint8_t r = p[i * 3 + 0];
            const uint8_t g = p[i * 3 + 1];
            const uint8_t b = p[i * 3 + 2];
            const uint8_t l = static_cast<uint8_t>((77u * r + 150u * g + 29u * b) >> 8);
            ++m_r[r];
            ++m_g[g];
            ++m_b[b];
            ++m_l[l];
        }
        m_hasData = true;
        redraw();
    }

    void clear()
    {
        m_hasData = false;
        redraw();
    }

    void draw() override
    {
        const int X = x(), Y = y(), W = w(), H = h();
        fl_color(fl_rgb_color(24, 26, 30));
        fl_rectf(X, Y, W, H);
        fl_color(fl_rgb_color(52, 56, 62));
        fl_rect(X, Y, W, H);

        if (!m_hasData || W < 8 || H < 8) {
            fl_font(FL_HELVETICA, 11);
            fl_color(fl_rgb_color(120, 125, 135));
            fl_draw("RGB Histogram", X + 8, Y + H / 2 + 4);
            return;
        }

        // Ignore extreme 0 and 255 spikes for auto-scaling so midtones stay readable.
        uint32_t peak = 1;
        for (int i = 2; i < 254; ++i) {
            peak = std::max({peak, m_r[i], m_g[i], m_b[i], m_l[i]});
        }

        const int px = X + 2, py = Y + 2, pw = W - 4, ph = H - 4;
        auto binHeight = [&](const std::array<uint32_t, 256> &bins, int bx) -> int {
            const int b0 = (bx * 256) / pw;
            const int b1 = std::max(b0 + 1, ((bx + 1) * 256) / pw);
            uint32_t v = 0;
            for (int k = b0; k < b1 && k < 256; ++k) v = std::max(v, bins[k]);
            const float norm = std::min(1.0f, static_cast<float>(v) / static_cast<float>(peak));
            return static_cast<int>(norm * (ph - 2));
        };

        // Filled luminance background
        fl_color(fl_rgb_color(68, 72, 82));
        for (int bx = 0; bx < pw; ++bx) {
            const int bh = binHeight(m_l, bx);
            if (bh > 0) {
                fl_line(px + bx, py + ph - 1, px + bx, py + ph - 1 - bh);
            }
        }

        // Crisp R, G, B curves on top so all three channels remain visible together
        auto drawCurve = [&](const std::array<uint32_t, 256> &bins, Fl_Color col) {
            fl_color(col);
            int prevY = py + ph - 1 - binHeight(bins, 0);
            for (int bx = 1; bx < pw; ++bx) {
                const int curY = py + ph - 1 - binHeight(bins, bx);
                fl_line(px + bx - 1, prevY, px + bx, curY);
                prevY = curY;
            }
        };
        fl_line_style(FL_SOLID, 2);
        drawCurve(m_r, fl_rgb_color(235, 85, 85));
        drawCurve(m_g, fl_rgb_color(85, 215, 110));
        drawCurve(m_b, fl_rgb_color(95, 160, 250));
        fl_line_style(0);
    }

private:
    std::array<uint32_t, 256> m_r{}, m_g{}, m_b{}, m_l{};
    bool m_hasData = false;
};

class FltkPreviewCanvas : public Fl_Widget {
public:
    std::function<void(int sx, int sy, int sw, int sh)> onWhiteBalanceSample;
    std::function<void(double newZoom)> onZoomChanged;
    std::function<void(const RgbImage8 &)> onViewportRendered;

    FltkPreviewCanvas(int X, int Y, int W, int H) : Fl_Widget(X, Y, W, H) {}

    void clearScene(const std::string &msg = "Add or drop Fujifilm S3/S5 Pro .RAF files to begin")
    {
        m_scene.reset();
        m_dualMode = false;
        m_sScene.reset();
        m_rScene.reset();
        m_renderer.reset();
        m_sRenderer.reset();
        m_rRenderer.reset();
        m_weightLut.clear();
        m_cachedTile = RgbImage8();
        m_placeholder = msg;
        redraw();
    }

    void setSingleDisplay(superccd::SceneImagePtr scene, const superccd::EditParams &params, bool resetView)
    {
        const bool sceneChanged = (m_scene != scene);
        const bool modeChanged = m_dualMode;
        const bool paramsChanged = (m_params != params);

        m_dualMode = false;
        m_sScene.reset();
        m_rScene.reset();
        m_sRenderer.reset();
        m_rRenderer.reset();

        if (sceneChanged) {
            m_scene = std::move(scene);
            m_renderer.reset();
            m_rendererDirty = true;
        }
        if (paramsChanged) {
            m_params = params;
            m_rendererDirty = true;
        }
        if (resetView && m_scene) {
            fitToView();
        }
        if (sceneChanged || modeChanged || paramsChanged || resetView) {
            invalidateTile();
        }
        redraw();
    }

    void setDualDisplay(superccd::SceneImagePtr sScene,
                        const superccd::EditParams &sParams,
                        superccd::SceneImagePtr rScene,
                        const superccd::EditParams &rParams,
                        const superccd::SrMergeParams &mergeParams,
                        bool resetView)
    {
        bool changed = !m_dualMode;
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
        if (m_weightLut.empty() || !sameBlend(m_mergeParams, mergeParams)) {
            m_mergeParams = mergeParams;
            m_weightLutDirty = true;
            changed = true;
        } else {
            m_mergeParams = mergeParams;
        }
        m_dualMode = (m_sScene && m_rScene && m_sScene->isValid() && m_rScene->isValid());
        if (m_dualMode) {
            m_scene = m_sScene;
        }
        if (resetView && m_scene) {
            fitToView();
            changed = true;
        }
        if (changed) {
            invalidateTile();
        }
        redraw();
    }

    void setZoom(double z)
    {
        const double clamped = std::clamp(z, 0.05, 4.0);
        if (std::abs(clamped - m_zoom) > 1e-4) {
            m_zoom = clamped;
            clampPan();
            invalidateTile();
            redraw();
        }
    }

    double zoom() const { return m_zoom; }

    void fitToView()
    {
        if (!m_scene || !m_scene->isValid() || w() <= 4 || h() <= 4) return;
        const double zx = static_cast<double>(w() - 8) / static_cast<double>(m_scene->width);
        const double zy = static_cast<double>(h() - 8) / static_cast<double>(m_scene->height);
        m_zoom = std::clamp(std::min(zx, zy), 0.05, 4.0);
        m_panX = m_scene->width * 0.5;
        m_panY = m_scene->height * 0.5;
        invalidateTile();
        if (onZoomChanged) onZoomChanged(m_zoom);
        redraw();
    }

    void setWbPickerEnabled(bool en)
    {
        m_wbPicker = en;
        if (!en) m_wbHover = false;
        redraw();
    }

    void resize(int X, int Y, int W, int H) override
    {
        Fl_Widget::resize(X, Y, W, H);
        invalidateTile();
    }

    void draw() override
    {
        const int X = x(), Y = y(), W = w(), H = h();
        fl_push_clip(X, Y, W, H);
        fl_color(fl_rgb_color(20, 22, 26));
        fl_rectf(X, Y, W, H);

        if (!m_scene || !m_scene->isValid()) {
            fl_font(FL_HELVETICA, 14);
            fl_color(fl_rgb_color(155, 160, 172));
            fl_draw(m_placeholder.c_str(), X, Y, W, H, FL_ALIGN_CENTER | FL_ALIGN_WRAP);
            fl_pop_clip();
            return;
        }

        // Compute displayed rectangle in widget coordinates
        const double scaledW = m_scene->width * m_zoom;
        const double scaledH = m_scene->height * m_zoom;
        const int imgLeft = X + static_cast<int>(std::lround(W * 0.5 - m_panX * m_zoom));
        const int imgTop = Y + static_cast<int>(std::lround(H * 0.5 - m_panY * m_zoom));
        const int imgRight = imgLeft + std::max(1, static_cast<int>(std::lround(scaledW)));
        const int imgBottom = imgTop + std::max(1, static_cast<int>(std::lround(scaledH)));

        const int visL = std::max(X, imgLeft);
        const int visT = std::max(Y, imgTop);
        const int visR = std::min(X + W, imgRight);
        const int visB = std::min(Y + H, imgBottom);
        const int visW = visR - visL;
        const int visH = visB - visT;

        if (visW > 0 && visH > 0) {
            const bool cacheHit = m_cachedRevision == m_stateRevision &&
                                  m_cachedTile.isValid() &&
                                  m_cachedVisL == visL && m_cachedVisT == visT &&
                                  m_cachedTile.width == visW && m_cachedTile.height == visH;
            if (!cacheHit) {
                ensureRenderers();
                const double srcX = (visL - imgLeft) / m_zoom;
                const double srcY = (visT - imgTop) / m_zoom;
                const double srcW = visW / m_zoom;
                const double srcH = visH / m_zoom;

                m_cachedTile = m_dualMode
                    ? SuperCCDEngine::renderDualRegionRgb24(
                          *m_sScene, *m_sRenderer, *m_rRenderer, m_weightLut,
                          srcX, srcY, srcW, srcH, visW, visH)
                    : SuperCCDEngine::renderRegionRgb24(
                          *m_renderer, srcX, srcY, srcW, srcH, visW, visH);
                m_cachedVisL = visL;
                m_cachedVisT = visT;
                m_cachedRevision = m_stateRevision;
                if (onViewportRendered && m_cachedTile.isValid()) {
                    onViewportRendered(m_cachedTile);
                }
            }
            if (m_cachedTile.isValid()) {
                fl_draw_image(m_cachedTile.rgb.data(), visL, visT, visW, visH, 3, visW * 3);
            }
        }

        // White balance picker overlay
        if (m_wbPicker && m_wbHover) {
            const int half = m_wbBoxSize / 2;
            const int bx = m_mouseX - half;
            const int by = m_mouseY - half;
            fl_color(FL_BLACK);
            fl_line_style(FL_SOLID, 3);
            fl_rect(bx, by, m_wbBoxSize, m_wbBoxSize);
            fl_color(FL_WHITE);
            fl_line_style(FL_DASH, 1);
            fl_rect(bx, by, m_wbBoxSize, m_wbBoxSize);
            fl_line_style(0);
        }

        fl_pop_clip();
    }

    int handle(int event) override
    {
        if (!m_scene || !m_scene->isValid()) {
            return Fl_Widget::handle(event);
        }
        switch (event) {
        case FL_ENTER:
            m_mouseX = Fl::event_x();
            m_mouseY = Fl::event_y();
            if (m_wbPicker) {
                m_wbHover = true;
                redraw();
            }
            return 1;
        case FL_LEAVE:
            if (m_wbHover) {
                m_wbHover = false;
                redraw();
            }
            return 1;
        case FL_MOVE:
            m_mouseX = Fl::event_x();
            m_mouseY = Fl::event_y();
            if (m_wbPicker) {
                m_wbHover = true;
                redraw();
            }
            return 1;
        case FL_PUSH:
            take_focus();
            m_mouseX = Fl::event_x();
            m_mouseY = Fl::event_y();
            if (m_wbPicker && Fl::event_button() == FL_LEFT_MOUSE) {
                sampleWhiteBalanceAt(m_mouseX, m_mouseY);
                return 1;
            }
            if (Fl::event_button() == FL_LEFT_MOUSE) {
                if (Fl::event_clicks() > 0) {
                    // Double-click toggles Fit <-> 100%
                    if (std::abs(m_zoom - 1.0) < 0.05) {
                        fitToView();
                    } else {
                        const double imgX = m_panX + (m_mouseX - (x() + w() * 0.5)) / m_zoom;
                        const double imgY = m_panY + (m_mouseY - (y() + h() * 0.5)) / m_zoom;
                        m_zoom = 1.0;
                        m_panX = imgX;
                        m_panY = imgY;
                        clampPan();
                        invalidateTile();
                        if (onZoomChanged) onZoomChanged(m_zoom);
                        redraw();
                    }
                    return 1;
                }
                m_dragging = true;
                m_dragStartX = m_mouseX;
                m_dragStartY = m_mouseY;
                m_dragPanX = m_panX;
                m_dragPanY = m_panY;
                return 1;
            }
            return 0;
        case FL_DRAG:
            if (m_dragging) {
                const int dx = Fl::event_x() - m_dragStartX;
                const int dy = Fl::event_y() - m_dragStartY;
                m_panX = m_dragPanX - dx / m_zoom;
                m_panY = m_dragPanY - dy / m_zoom;
                clampPan();
                invalidateTile();
                redraw();
                return 1;
            }
            return 0;
        case FL_RELEASE:
            m_dragging = false;
            return 1;
        case FL_MOUSEWHEEL: {
            const int dy = Fl::event_dy();
            if (dy == 0) return 1;
            if (m_wbPicker) {
                m_wbBoxSize = std::clamp(m_wbBoxSize + (dy < 0 ? 8 : -8), 16, 256);
                redraw();
                return 1;
            }
            const double factor = dy < 0 ? 1.18 : (1.0 / 1.18);
            const double oldZoom = m_zoom;
            const double newZoom = std::clamp(oldZoom * factor, 0.05, 4.0);
            const double mx = Fl::event_x() - (x() + w() * 0.5);
            const double my = Fl::event_y() - (y() + h() * 0.5);
            const double imgX = m_panX + mx / oldZoom;
            const double imgY = m_panY + my / oldZoom;
            m_zoom = newZoom;
            m_panX = imgX - mx / newZoom;
            m_panY = imgY - my / newZoom;
            clampPan();
            invalidateTile();
            if (onZoomChanged) onZoomChanged(m_zoom);
            redraw();
            return 1;
        }
        default:
            return Fl_Widget::handle(event);
        }
    }

private:
    static bool sameBlend(const superccd::SrMergeParams &a, const superccd::SrMergeParams &b)
    {
        return a.blendFormula == b.blendFormula &&
               a.start == b.start && a.width == b.width &&
               a.smoothness == b.smoothness && a.rMixStrength == b.rMixStrength &&
               a.s7Mix == b.s7Mix && a.s7Gamma == b.s7Gamma && a.s7Power == b.s7Power;
    }

    void clampPan()
    {
        if (!m_scene) return;
        m_panX = std::clamp(m_panX, 0.0, static_cast<double>(m_scene->width));
        m_panY = std::clamp(m_panY, 0.0, static_cast<double>(m_scene->height));
    }

    void invalidateTile()
    {
        ++m_stateRevision;
    }

    void ensureRenderers()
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
                m_weightLut = SuperCCDEngine::buildDualWeightLut(m_mergeParams);
                m_weightLutDirty = false;
            }
        } else if ((m_rendererDirty || !m_renderer) && m_scene) {
            m_renderer = std::make_unique<superccd::SceneRenderer>(*m_scene, m_params);
            m_rendererDirty = false;
        }
    }

    void sampleWhiteBalanceAt(int wx, int wy)
    {
        if (!m_scene || !onWhiteBalanceSample) return;
        const double imgX = m_panX + (wx - (x() + w() * 0.5)) / m_zoom;
        const double imgY = m_panY + (wy - (y() + h() * 0.5)) / m_zoom;
        const double half = (m_wbBoxSize * 0.5) / m_zoom;
        const int left = std::clamp(static_cast<int>(std::floor(imgX - half)), 0, m_scene->width - 1);
        const int top = std::clamp(static_cast<int>(std::floor(imgY - half)), 0, m_scene->height - 1);
        const int right = std::clamp(static_cast<int>(std::ceil(imgX + half)), left + 1, m_scene->width);
        const int bottom = std::clamp(static_cast<int>(std::ceil(imgY + half)), top + 1, m_scene->height);
        onWhiteBalanceSample(left, top, right - left, bottom - top);
    }

    superccd::SceneImagePtr m_scene;
    superccd::EditParams m_params;
    bool m_dualMode = false;
    superccd::SceneImagePtr m_sScene;
    superccd::EditParams m_sParams;
    superccd::SceneImagePtr m_rScene;
    superccd::EditParams m_rParams;
    superccd::SrMergeParams m_mergeParams;

    std::unique_ptr<superccd::SceneRenderer> m_renderer;
    std::unique_ptr<superccd::SceneRenderer> m_sRenderer;
    std::unique_ptr<superccd::SceneRenderer> m_rRenderer;
    std::vector<float> m_weightLut;
    bool m_rendererDirty = true;
    bool m_sRendererDirty = true;
    bool m_rRendererDirty = true;
    bool m_weightLutDirty = true;

    double m_zoom = 0.25;
    double m_panX = 0.0;
    double m_panY = 0.0;
    bool m_dragging = false;
    int m_dragStartX = 0, m_dragStartY = 0;
    double m_dragPanX = 0.0, m_dragPanY = 0.0;

    bool m_wbPicker = false;
    bool m_wbHover = false;
    int m_wbBoxSize = 48;
    int m_mouseX = 0, m_mouseY = 0;

    RgbImage8 m_cachedTile;
    int m_cachedVisL = 0, m_cachedVisT = 0;
    uint64_t m_stateRevision = 0;
    uint64_t m_cachedRevision = 0;
    std::string m_placeholder = "Add or drop Fujifilm S3/S5 Pro .RAF files to begin";
};

// Window subclass that accepts drag-and-drop of .RAF files/folders.
class DropWindow : public Fl_Double_Window {
public:
    std::function<void(const std::string &)> onDropText;
    DropWindow(int W, int H, const char *L) : Fl_Double_Window(W, H, L) {}

    int handle(int event) override
    {
        if (event == FL_DND_ENTER || event == FL_DND_DRAG || event == FL_DND_RELEASE) {
            return 1;
        }
        if (event == FL_PASTE) {
            if (onDropText && Fl::event_text()) {
                onDropText(std::string(Fl::event_text(), static_cast<size_t>(Fl::event_length())));
            }
            return 1;
        }
        return Fl_Double_Window::handle(event);
    }
};

// ============================================================================
// Main Application State
// ============================================================================

struct App {
    DropWindow *win = nullptr;
    SuperCCDEngine engine;

    // File list & state
    std::vector<std::string> files;
    int currentFileIdx = -1;
    std::string lastPreviewPath;
    std::string presetsDir;
    std::vector<std::string> presetNames;

    // Scenes for Merged, S, R
    superccd::SceneImagePtr mergedScene;
    superccd::SceneImagePtr sScene;
    superccd::SceneImagePtr rScene;
    superccd::SceneImagePtr activeScene;

    // Independent develop state per channel (0=Merged, 1=S, 2=R)
    std::array<ChannelDevelopState, 3> channelDevelop;
    superccd::SrChannelMode activeChannel = superccd::SrChannelMode::Merged;
    ConversionSettings settings;

    // Background worker coordination
    std::mutex workerMutex;
    std::atomic<uint64_t> renderToken{0};
    bool busy = false;
    bool settingsSavePending = false;
    std::string pendingSaveFolder;
    std::string pendingSaveFilename;
    jsonlite::Value pendingSaveJson;

    // Left pane widgets
    Fl_Hold_Browser *fileBrowser = nullptr;

    // Center pane widgets
    FltkPreviewCanvas *canvas = nullptr;
    Fl_Box *exifBar = nullptr;
    FltkHistogram *histogram = nullptr;
    Fl_Value_Slider *slZoom = nullptr;
    Fl_Button *btnWbPicker = nullptr;
    Fl_Box *statusBar = nullptr;

    // Right pane: preset + channel selector
    Fl_Choice *chPreset = nullptr;
    Fl_Button *btnChanMerged = nullptr;
    Fl_Button *btnChanS = nullptr;
    Fl_Button *btnChanR = nullptr;
    Fl_Box *lblChannelBanner = nullptr;
    Fl_Box *lblChannelNote = nullptr;

    // Right pane Tab 1: Develop sliders
    Fl_Value_Slider *slExp = nullptr;
    Fl_Value_Slider *slTemp = nullptr;
    Fl_Value_Slider *slTint = nullptr;
    Fl_Value_Slider *slContrast = nullptr;
    Fl_Value_Slider *slHighlights = nullptr;
    Fl_Value_Slider *slShadows = nullptr;
    Fl_Value_Slider *slSaturation = nullptr;
    Fl_Check_Button *cbReconstruct = nullptr;
    Fl_Value_Slider *slRecThreshold = nullptr;
    Fl_Value_Slider *slRecNeutralize = nullptr;
    Fl_Value_Slider *slSharpen = nullptr;
    Fl_Value_Slider *slLumaNr = nullptr;
    Fl_Value_Slider *slChromaNr = nullptr;

    // Right pane Tab 2: S->R Blend
    Fl_Choice *chBlendFormula = nullptr;
    Fl_Group *grpSmoothCurve = nullptr;
    Fl_Value_Slider *slMergeStart = nullptr;
    Fl_Value_Slider *slMergeWidth = nullptr;
    Fl_Value_Slider *slMergeSmooth = nullptr;
    Fl_Value_Slider *slRMix = nullptr;

    Fl_Group *grpS7Blend = nullptr;
    Fl_Value_Slider *slS7Mix = nullptr;
    Fl_Value_Slider *slS7Gamma = nullptr;
    Fl_Value_Slider *slS7Power = nullptr;

    Fl_Value_Slider *slRExp = nullptr;
    FltkTransitionCurve *curveWidget = nullptr;
    Fl_Box *lblAutoBlendNote = nullptr;

    bool uiGuard = false;

    void setStatus(const std::string &msg)
    {
        if (statusBar) {
            statusBar->copy_label(msg.c_str());
            statusBar->redraw();
        }
    }

    static std::string formatExifSummary(const SuperCCDMetadata &meta)
    {
        std::vector<std::string> parts;
        auto trim = [](std::string s) {
            while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
            while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
            return s;
        };

        std::string cam = trim(meta.model);
        const std::string mk = trim(meta.make);
        if (!mk.empty() && cam.find(mk) == std::string::npos) {
            cam = cam.empty() ? mk : (mk + " " + cam);
        }
        if (!cam.empty()) parts.push_back(cam);

        const std::string lens = trim(meta.lensModel);
        if (!lens.empty()) parts.push_back(lens);

        char buf[64];
        if (meta.focalLength > 0.0) {
            if (std::abs(meta.focalLength - std::round(meta.focalLength)) < 0.05) {
                std::snprintf(buf, sizeof(buf), "%.0f mm", meta.focalLength);
            } else {
                std::snprintf(buf, sizeof(buf), "%.1f mm", meta.focalLength);
            }
            parts.push_back(buf);
        }
        if (meta.aperture > 0.0) {
            if (std::abs(meta.aperture - std::round(meta.aperture)) < 0.05) {
                std::snprintf(buf, sizeof(buf), "f/%.0f", meta.aperture);
            } else {
                std::snprintf(buf, sizeof(buf), "f/%.1f", meta.aperture);
            }
            parts.push_back(buf);
        }
        if (meta.shutter > 0.0) {
            if (meta.shutter < 0.5) {
                const int denom = std::max(1, static_cast<int>(std::lround(1.0 / meta.shutter)));
                std::snprintf(buf, sizeof(buf), "1/%d s", denom);
            } else {
                std::snprintf(buf, sizeof(buf), "%.1f s", meta.shutter);
            }
            parts.push_back(buf);
        }
        if (meta.iso > 0.0) {
            std::snprintf(buf, sizeof(buf), "ISO %.0f", meta.iso);
            parts.push_back(buf);
        }
        if (!meta.dateTime.empty()) {
            std::string dt = meta.dateTime;
            if (dt.size() >= 10 && dt[4] == ':' && dt[7] == ':') {
                dt[4] = '-';
                dt[7] = '-';
            }
            parts.push_back(dt);
        }

        if (parts.empty()) return "  EXIF: (no metadata)";
        std::string out = "  EXIF: ";
        for (size_t i = 0; i < parts.size(); ++i) {
            if (i > 0) out += "  |  ";
            out += parts[i];
        }
        return out;
    }

    void setExifText(const std::string &text)
    {
        if (exifBar) {
            exifBar->copy_label(text.c_str());
            exifBar->redraw();
        }
    }

    superccd::SrMergeParams currentMergeParams() const
    {
        superccd::SrMergeParams mp;
        mp.channelMode = activeChannel;
        mp.blendFormula = settings.srBlendFormula;
        mp.start = settings.rTransitionStart;
        mp.width = settings.rTransitionDelay;
        mp.smoothness = settings.rTransitionSmoothness;
        mp.rMixStrength = settings.rMixStrength;
        mp.s7Mix = settings.s7Mix;
        mp.s7Gamma = settings.s7Gamma;
        mp.s7Power = settings.s7Power;
        mp.rExposureEv = settings.rExposureEv;
        mp.rRedGain = settings.rRedGain;
        mp.rBlueGain = settings.rBlueGain;
        return mp;
    }

    bool usesDualChannelBlend() const
    {
        return SuperCCDEngine::hasCustomChannelEdits(channelDevelop[1].edit) ||
               SuperCCDEngine::hasCustomChannelEdits(channelDevelop[2].edit);
    }

    // ---- JSON Serialization (compatible with presets/*.json) ----
    jsonlite::Value collectStateAsJson() const
    {
        jsonlite::Value j = serializeChannelState(channelDevelop[0]);
        j["version"] = APP_VERSION_STRING;
        j["srChannelMode"] = channelModeToKey(activeChannel);
        j["srBlendFormula"] = blendFormulaToKey(settings.srBlendFormula);
        j["rTransitionStart"] = settings.rTransitionStart;
        j["rTransitionDelay"] = settings.rTransitionDelay;
        j["rTransitionSmoothness"] = settings.rTransitionSmoothness;
        j["rMixStrength"] = settings.rMixStrength;
        j["s7Mix"] = settings.s7Mix;
        j["s7Gamma"] = settings.s7Gamma;
        j["s7Power"] = settings.s7Power;
        j["rExposureEv"] = settings.rExposureEv;
        j["rRedGain"] = settings.rRedGain;
        j["rBlueGain"] = settings.rBlueGain;
        j["rLumaNoiseReduction"] = settings.rLumaNoiseReduction;
        j["lumaNoiseReduction"] = settings.lumaNoiseReduction;
        j["chromaNoiseReduction"] = settings.chromaNoiseReduction;
        j["correctPreviewOutliers"] = settings.correctPreviewOutliers;
        if (SuperCCDEngine::hasCustomChannelEdits(channelDevelop[1].edit)) {
            j["sChannelDevelop"] = serializeChannelState(channelDevelop[1]);
        }
        if (SuperCCDEngine::hasCustomChannelEdits(channelDevelop[2].edit)) {
            j["rChannelDevelop"] = serializeChannelState(channelDevelop[2]);
        }
        return j;
    }

    void applyStateFromJson(const jsonlite::Value &j)
    {
        if (!j.isObject()) return;
        activeChannel = channelModeFromKey(j.get("srChannelMode").asString("merged"));
        settings.srChannelMode = activeChannel;
        settings.srBlendFormula = blendFormulaFromKey(j.get("srBlendFormula").asString("smooth_curve"));
        settings.rTransitionStart = std::clamp(j.get("rTransitionStart").asDouble(0.90), 0.0, 1.0);
        settings.rTransitionDelay = std::clamp(j.get("rTransitionDelay").asDouble(0.20), 0.01, 1.0);
        settings.rTransitionSmoothness = std::clamp(j.get("rTransitionSmoothness").asDouble(0.50), 0.0, 1.0);
        settings.rMixStrength = std::clamp(j.get("rMixStrength").asDouble(1.0), 0.0, 1.0);
        settings.s7Mix = std::clamp(j.get("s7Mix").asDouble(0.50), 0.0, 1.0);
        settings.s7Gamma = std::clamp(j.get("s7Gamma").asDouble(2.20), 0.5, 4.0);
        settings.s7Power = std::clamp(j.get("s7Power").asDouble(1.00), 0.1, 4.0);
        settings.rExposureEv = std::clamp(j.get("rExposureEv").asDouble(0.0), -2.0, 2.0);
        settings.rRedGain = std::clamp(j.get("rRedGain").asDouble(1.0), 0.5, 1.5);
        settings.rBlueGain = std::clamp(j.get("rBlueGain").asDouble(1.0), 0.5, 1.5);
        settings.rLumaNoiseReduction = std::clamp(j.get("rLumaNoiseReduction").asDouble(0.0), 0.0, 1.0);
        settings.lumaNoiseReduction = std::clamp(j.get("lumaNoiseReduction").asDouble(0.5), 0.0, 1.0);
        settings.chromaNoiseReduction = std::clamp(j.get("chromaNoiseReduction").asDouble(0.5), 0.0, 1.0);
        settings.correctPreviewOutliers = j.get("correctPreviewOutliers").asBool(false);

        channelDevelop[0] = deserializeChannelState(j);
        channelDevelop[1] = j.contains("sChannelDevelop")
            ? deserializeChannelState(j.get("sChannelDevelop"))
            : ChannelDevelopState{};
        channelDevelop[2] = j.contains("rChannelDevelop")
            ? deserializeChannelState(j.get("rChannelDevelop"))
            : ChannelDevelopState{};

        syncUiFromState();
    }

    // ---- Debounced per-image settings persistence ----
    static void flushSettingsTimerCb(void *ud)
    {
        static_cast<App *>(ud)->flushPendingSettingsSave();
    }

    void scheduleSettingsSave()
    {
        if (currentFileIdx < 0 || currentFileIdx >= static_cast<int>(files.size())) return;
        const fs::path p(files[static_cast<size_t>(currentFileIdx)]);
        pendingSaveFolder = p.parent_path().string();
        pendingSaveFilename = p.filename().string();
        pendingSaveJson = collectStateAsJson();
        settingsSavePending = true;
        Fl::remove_timeout(flushSettingsTimerCb, this);
        Fl::add_timeout(0.4, flushSettingsTimerCb, this);
    }

    void flushPendingSettingsSave()
    {
        Fl::remove_timeout(flushSettingsTimerCb, this);
        if (!settingsSavePending || pendingSaveFolder.empty() || pendingSaveFilename.empty()) {
            settingsSavePending = false;
            return;
        }
        const std::string settingsFile = (fs::path(pendingSaveFolder) / ".superccd_settings.json").string();
        jsonlite::Value root = jsonlite::Value::object();
        jsonlite::parseFile(settingsFile, root);
        if (!root.isObject()) root = jsonlite::Value::object();
        root[pendingSaveFilename] = pendingSaveJson;
        jsonlite::writeFile(settingsFile, root);
        settingsSavePending = false;
    }

    void loadSettingsForCurrentFile()
    {
        if (currentFileIdx < 0 || currentFileIdx >= static_cast<int>(files.size())) return;
        const fs::path p(files[static_cast<size_t>(currentFileIdx)]);
        const std::string settingsFile = (p.parent_path() / ".superccd_settings.json").string();
        jsonlite::Value root;
        if (jsonlite::parseFile(settingsFile, root) && root.contains(p.filename().string())) {
            applyStateFromJson(root.get(p.filename().string()));
        } else {
            loadPresetByName("Default", false);
        }
    }

    // ---- Embedded Built-in Presets ----
    struct BuiltinPreset {
        const char *name;
        const char *json;
    };

    static const std::vector<BuiltinPreset> &builtinPresets()
    {
        static const std::vector<BuiltinPreset> kPresets = {
            {"Default", R"JSON({
                "chromaNoiseReduction": 0.5, "correctPreviewOutliers": false,
                "developBlacks": 0, "developContrast": 0, "developExposure": 0,
                "developGamma": 100, "developHighlights": 0, "developReconstruct": true,
                "developReconstructNeutralize": 60, "developReconstructThreshold": 92,
                "developSaturation": 0, "developShadows": 0, "developSharpenAmount": 0,
                "developTemperatureKelvin": 0, "developTint": 0, "developVibrance": 0,
                "developWhites": 0, "lumaNoiseReduction": 0.5,
                "rBlueGain": 1, "rExposureEv": 0, "rLumaNoiseReduction": 0,
                "rMixStrength": 1, "rRedGain": 1, "removeDefects": true,
                "rTransitionDelay": 0.2, "rTransitionSmoothness": 0.5, "rTransitionStart": 0.9,
                "s7Gamma": 2.2, "s7Mix": 0.5, "s7Power": 1,
                "srBlendFormula": "smooth_curve", "srChannelMode": "merged", "version": "2.2.0"
            })JSON"},
            {"Filmic Soft Knee", R"JSON({
                "chromaNoiseReduction": 0.5, "correctPreviewOutliers": false,
                "developBlacks": 0, "developContrast": 0, "developExposure": 0,
                "developGamma": 100, "developHighlights": 0, "developReconstruct": true,
                "developReconstructNeutralize": 60, "developReconstructThreshold": 92,
                "developSaturation": 0, "developShadows": 0, "developSharpenAmount": 0,
                "developTemperatureKelvin": 0, "developTint": 0, "developVibrance": 0,
                "developWhites": 0, "lumaNoiseReduction": 0.5,
                "rBlueGain": 1, "rExposureEv": 0, "rLumaNoiseReduction": 0,
                "rMixStrength": 1, "rRedGain": 1, "removeDefects": true,
                "rTransitionDelay": 0.38, "rTransitionSmoothness": 0.55, "rTransitionStart": 0.76,
                "s7Gamma": 2.2, "s7Mix": 0.5, "s7Power": 1,
                "srBlendFormula": "filmic_soft_knee", "srChannelMode": "merged", "version": "2.2.0"
            })JSON"},
            {"Highlight Priority (HDR)", R"JSON({
                "chromaNoiseReduction": 0.5, "correctPreviewOutliers": false,
                "developBlacks": 0, "developContrast": 0, "developExposure": 0,
                "developGamma": 100, "developHighlights": 0, "developReconstruct": true,
                "developReconstructNeutralize": 60, "developReconstructThreshold": 92,
                "developSaturation": 0, "developShadows": 0, "developSharpenAmount": 0,
                "developTemperatureKelvin": 0, "developTint": 0, "developVibrance": 0,
                "developWhites": 0, "lumaNoiseReduction": 0.5,
                "rBlueGain": 1, "rExposureEv": 0, "rLumaNoiseReduction": 0,
                "rMixStrength": 1, "rRedGain": 1, "removeDefects": true,
                "rTransitionDelay": 0.24, "rTransitionSmoothness": 0.45, "rTransitionStart": 0.88,
                "s7Gamma": 2.2, "s7Mix": 0.5, "s7Power": 1,
                "srBlendFormula": "highlight_priority", "srChannelMode": "merged", "version": "2.2.0"
            })JSON"},
            {"SNR-Optimal (High ISO)", R"JSON({
                "chromaNoiseReduction": 0.5, "correctPreviewOutliers": false,
                "developBlacks": 0, "developContrast": 0, "developExposure": 0,
                "developGamma": 100, "developHighlights": 0, "developReconstruct": true,
                "developReconstructNeutralize": 60, "developReconstructThreshold": 92,
                "developSaturation": 0, "developShadows": 0, "developSharpenAmount": 0,
                "developTemperatureKelvin": 0, "developTint": 0, "developVibrance": 0,
                "developWhites": 0, "lumaNoiseReduction": 0.5,
                "rBlueGain": 1, "rExposureEv": 0, "rLumaNoiseReduction": 0,
                "rMixStrength": 1, "rRedGain": 1, "removeDefects": true,
                "rTransitionDelay": 0.18, "rTransitionSmoothness": 0.7, "rTransitionStart": 0.92,
                "s7Gamma": 2.2, "s7Mix": 0.5, "s7Power": 1,
                "srBlendFormula": "snr_optimal", "srChannelMode": "merged", "version": "2.2.0"
            })JSON"},
            {"s7raw - Easy", R"JSON({
                "chromaNoiseReduction": 0.5, "correctPreviewOutliers": false,
                "developBlacks": 0, "developContrast": 0, "developExposure": 0,
                "developGamma": 100, "developHighlights": 0, "developReconstruct": true,
                "developReconstructNeutralize": 60, "developReconstructThreshold": 92,
                "developSaturation": 0, "developShadows": 0, "developSharpenAmount": 0,
                "developTemperatureKelvin": 0, "developTint": 0, "developVibrance": 0,
                "developWhites": 0, "lumaNoiseReduction": 0.5,
                "rBlueGain": 1, "rExposureEv": 0, "rLumaNoiseReduction": 0,
                "rMixStrength": 1, "rRedGain": 1, "removeDefects": true,
                "rTransitionDelay": 0.2, "rTransitionSmoothness": 0.5, "rTransitionStart": 0.9,
                "s7Gamma": 2.2, "s7Mix": 0.5, "s7Power": 1,
                "srBlendFormula": "s7_easy", "srChannelMode": "merged", "version": "2.2.0"
            })JSON"},
            {"s7raw - Linear", R"JSON({
                "chromaNoiseReduction": 0.5, "correctPreviewOutliers": false,
                "developBlacks": 0, "developContrast": 0, "developExposure": 0,
                "developGamma": 100, "developHighlights": 0, "developReconstruct": true,
                "developReconstructNeutralize": 60, "developReconstructThreshold": 92,
                "developSaturation": 0, "developShadows": 0, "developSharpenAmount": 0,
                "developTemperatureKelvin": 0, "developTint": 0, "developVibrance": 0,
                "developWhites": 0, "lumaNoiseReduction": 0.5,
                "rBlueGain": 1, "rExposureEv": 0, "rLumaNoiseReduction": 0,
                "rMixStrength": 1, "rRedGain": 1, "removeDefects": true,
                "rTransitionDelay": 0.2, "rTransitionSmoothness": 0.5, "rTransitionStart": 0.9,
                "s7Gamma": 2.2, "s7Mix": 0.5, "s7Power": 1,
                "srBlendFormula": "s7_linear", "srChannelMode": "merged", "version": "2.2.0"
            })JSON"},
            {"s7raw - Simple", R"JSON({
                "chromaNoiseReduction": 0.5, "correctPreviewOutliers": false,
                "developBlacks": 0, "developContrast": 0, "developExposure": 0,
                "developGamma": 100, "developHighlights": 0, "developReconstruct": true,
                "developReconstructNeutralize": 60, "developReconstructThreshold": 92,
                "developSaturation": 0, "developShadows": 0, "developSharpenAmount": 0,
                "developTemperatureKelvin": 0, "developTint": 0, "developVibrance": 0,
                "developWhites": 0, "lumaNoiseReduction": 0.5,
                "rBlueGain": 1, "rExposureEv": 0, "rLumaNoiseReduction": 0,
                "rMixStrength": 1, "rRedGain": 1, "removeDefects": true,
                "rTransitionDelay": 0.2, "rTransitionSmoothness": 0.5, "rTransitionStart": 0.9,
                "s7Gamma": 2.2, "s7Mix": 0.5, "s7Power": 1,
                "srBlendFormula": "s7_simple", "srChannelMode": "merged", "version": "2.2.0"
            })JSON"},
            {"s7raw - Type 1", R"JSON({
                "chromaNoiseReduction": 0.5, "correctPreviewOutliers": false,
                "developBlacks": 0, "developContrast": 0, "developExposure": 0,
                "developGamma": 100, "developHighlights": 0, "developReconstruct": true,
                "developReconstructNeutralize": 60, "developReconstructThreshold": 92,
                "developSaturation": 0, "developShadows": 0, "developSharpenAmount": 0,
                "developTemperatureKelvin": 0, "developTint": 0, "developVibrance": 0,
                "developWhites": 0, "lumaNoiseReduction": 0.5,
                "rBlueGain": 1, "rExposureEv": 0, "rLumaNoiseReduction": 0,
                "rMixStrength": 1, "rRedGain": 1, "removeDefects": true,
                "rTransitionDelay": 0.2, "rTransitionSmoothness": 0.5, "rTransitionStart": 0.9,
                "s7Gamma": 2.2, "s7Mix": 0.5, "s7Power": 1,
                "srBlendFormula": "s7_type1", "srChannelMode": "merged", "version": "2.2.0"
            })JSON"},
            {"s7raw - Type 2", R"JSON({
                "chromaNoiseReduction": 0.5, "correctPreviewOutliers": false,
                "developBlacks": 0, "developContrast": 0, "developExposure": 0,
                "developGamma": 100, "developHighlights": 0, "developReconstruct": true,
                "developReconstructNeutralize": 60, "developReconstructThreshold": 92,
                "developSaturation": 0, "developShadows": 0, "developSharpenAmount": 0,
                "developTemperatureKelvin": 0, "developTint": 0, "developVibrance": 0,
                "developWhites": 0, "lumaNoiseReduction": 0.5,
                "rBlueGain": 1, "rExposureEv": 0, "rLumaNoiseReduction": 0,
                "rMixStrength": 1, "rRedGain": 1, "removeDefects": true,
                "rTransitionDelay": 0.2, "rTransitionSmoothness": 0.5, "rTransitionStart": 0.9,
                "s7Gamma": 2.2, "s7Mix": 0.5, "s7Power": 1,
                "srBlendFormula": "s7_type2", "srChannelMode": "merged", "version": "2.2.0"
            })JSON"},
        };
        return kPresets;
    }

    static bool findBuiltinPresetJson(const std::string &name, jsonlite::Value &out)
    {
        for (const auto &p : builtinPresets()) {
            if (name == p.name) {
                const std::string src(p.json);
                jsonlite::Parser parser(src);
                return parser.parse(out) && out.isObject();
            }
        }
        return false;
    }

    // ---- Presets ----
    void scanPresets()
    {
        presetNames.clear();
        chPreset->clear();

        std::vector<std::string> others;
        auto addUnique = [&](const std::string &stem) {
            if (stem == "Default") return;
            if (std::find(others.begin(), others.end(), stem) == others.end()) {
                others.push_back(stem);
            }
        };

        // Always include the embedded built-in presets
        for (const auto &p : builtinPresets()) {
            addUnique(p.name);
        }

        // Also include any user-saved custom presets on disk
        std::error_code ec;
        if (fs::exists(presetsDir, ec)) {
            for (const auto &entry : fs::directory_iterator(presetsDir, ec)) {
                if (!entry.is_regular_file()) continue;
                if (entry.path().extension() == ".json") {
                    addUnique(entry.path().stem().string());
                }
            }
        }

        std::sort(others.begin(), others.end());
        presetNames.push_back("Default");
        for (const auto &n : others) presetNames.push_back(n);

        for (const std::string &name : presetNames) {
            // Escape '/' for FLTK menu syntax
            std::string esc;
            for (char c : name) {
                if (c == '/') esc += "\\/";
                else esc += c;
            }
            chPreset->add(esc.c_str());
        }
        chPreset->value(0);
    }

    void loadPresetByName(const std::string &name, bool triggerPreview)
    {
        const std::string path = (fs::path(presetsDir) / (name + ".json")).string();
        jsonlite::Value j;
        if (jsonlite::parseFile(path, j) && j.isObject()) {
            applyStateFromJson(j);
        } else if (findBuiltinPresetJson(name, j)) {
            applyStateFromJson(j);
        } else {
            settings = ConversionSettings();
            for (auto &st : channelDevelop) st = ChannelDevelopState{};
            activeChannel = superccd::SrChannelMode::Merged;
            syncUiFromState();
        }
        if (triggerPreview) {
            scheduleSettingsSave();
            queueAutoPreview();
        }
    }

    // ---- UI Sync ----
    void syncUiFromState()
    {
        uiGuard = true;

        // Channel buttons styling
        auto styleChanBtn = [](Fl_Button *b, bool active) {
            b->color(active ? fl_rgb_color(45, 115, 195) : fl_rgb_color(52, 56, 64));
            b->labelcolor(active ? FL_WHITE : fl_rgb_color(205, 210, 218));
            b->redraw();
        };
        styleChanBtn(btnChanMerged, activeChannel == superccd::SrChannelMode::Merged);
        styleChanBtn(btnChanS, activeChannel == superccd::SrChannelMode::SOnly);
        styleChanBtn(btnChanR, activeChannel == superccd::SrChannelMode::ROnly);

        if (activeChannel == superccd::SrChannelMode::SOnly) {
            lblChannelBanner->label("Editing: S Channel (Primary)");
            lblChannelBanner->labelcolor(fl_rgb_color(130, 225, 155));
            lblChannelNote->label("Large high-sensitivity pixels capturing shadows, midtones & main detail.");
        } else if (activeChannel == superccd::SrChannelMode::ROnly) {
            lblChannelBanner->label("Editing: R Channel (Highlights)");
            lblChannelBanner->labelcolor(fl_rgb_color(255, 160, 120));
            lblChannelNote->label("Small low-sensitivity pixels (~2 EV darker) for recovering bright highlights.");
        } else {
            lblChannelBanner->label(usesDualChannelBlend()
                ? "Editing: S + R Merged (custom S/R)"
                : "Editing: S + R Merged");
            lblChannelBanner->labelcolor(fl_rgb_color(130, 200, 255));
            lblChannelNote->label("S = shadows/midtones (high sensitivity); R = highlights (low sensitivity).");
        }
        lblChannelBanner->redraw();
        lblChannelNote->redraw();

        // Develop controls for active channel
        const superccd::EditParams &ep = channelDevelop[channelIndex(activeChannel)].edit;
        slExp->value(ep.exposureEv);
        slTemp->value(ep.kelvin > 0.0 ? ep.kelvin : 5500.0);
        slTint->value(ep.tint);
        slContrast->value(ep.contrast);
        slHighlights->value(ep.highlights);
        slShadows->value(ep.shadows);
        slSaturation->value(ep.saturation);
        cbReconstruct->value(ep.reconstructHighlights ? 1 : 0);
        slRecThreshold->value(ep.reconstructThreshold);
        slRecNeutralize->value(ep.reconstructNeutralize);
        slSharpen->value(ep.sharpenAmount);

        slLumaNr->value(settings.lumaNoiseReduction * 100.0);
        slChromaNr->value(settings.chromaNoiseReduction * 100.0);

        // Blend formula & sliders
        int formulaIdx = 0;
        switch (settings.srBlendFormula) {
        case superccd::SrBlendFormula::FilmicSoftKnee: formulaIdx = 1; break;
        case superccd::SrBlendFormula::HighlightPriority: formulaIdx = 2; break;
        case superccd::SrBlendFormula::SnrOptimal: formulaIdx = 3; break;
        case superccd::SrBlendFormula::S7Easy: formulaIdx = 4; break;
        case superccd::SrBlendFormula::S7Simple: formulaIdx = 5; break;
        case superccd::SrBlendFormula::S7Type1: formulaIdx = 6; break;
        case superccd::SrBlendFormula::S7Type2: formulaIdx = 7; break;
        case superccd::SrBlendFormula::S7Linear: formulaIdx = 8; break;
        case superccd::SrBlendFormula::SmoothCurve:
        default: formulaIdx = 0; break;
        }
        chBlendFormula->value(formulaIdx);

        slMergeStart->value(sliderFromMergeStart(settings.rTransitionStart));
        slMergeWidth->value(settings.rTransitionDelay * 100.0);
        slMergeSmooth->value(settings.rTransitionSmoothness * 100.0);
        slRMix->value(settings.rMixStrength * 100.0);

        slS7Mix->value(settings.s7Mix);
        slS7Gamma->value(settings.s7Gamma);
        slS7Power->value(settings.s7Power);

        slRExp->value(settings.rExposureEv);

        updateBlendFormulaVisibility();
        curveWidget->setParams(currentMergeParams());
        uiGuard = false;
    }

    void updateBlendFormulaVisibility()
    {
        const bool isCurveMode = !superccd::srIsS7RawFormula(settings.srBlendFormula);
        if (isCurveMode) {
            grpSmoothCurve->show();
            grpS7Blend->hide();
        } else {
            grpSmoothCurve->hide();
            grpS7Blend->show();
            const bool usesG = (settings.srBlendFormula != superccd::SrBlendFormula::S7Linear);
            const bool usesN = (settings.srBlendFormula != superccd::SrBlendFormula::S7Simple);
            if (usesG) slS7Gamma->activate(); else slS7Gamma->deactivate();
            if (usesN) slS7Power->activate(); else slS7Power->deactivate();
        }
    }

    struct AutoBlendAsyncResult {
        App *app = nullptr;
        bool ok = false;
        std::string error;
        superccd::AutoBlendRecommendation rec;
    };

    static void onAutoBlendCompleteAwake(void *data)
    {
        std::unique_ptr<AutoBlendAsyncResult> res(static_cast<AutoBlendAsyncResult *>(data));
        App *app = res->app;
        if (!res->ok) {
            app->setStatus("Auto Blend failed: " + res->error);
            if (app->lblAutoBlendNote) {
                app->lblAutoBlendNote->copy_label(("Auto Blend failed: " + res->error).c_str());
                app->lblAutoBlendNote->redraw();
            }
            return;
        }
        app->settings.srBlendFormula = res->rec.formula;
        app->settings.rTransitionStart = res->rec.start;
        app->settings.rTransitionDelay = res->rec.width;
        app->settings.rTransitionSmoothness = res->rec.smoothness;
        app->settings.rMixStrength = res->rec.rMixStrength;
        if (app->activeChannel != superccd::SrChannelMode::Merged) {
            app->activeChannel = superccd::SrChannelMode::Merged;
            app->settings.srChannelMode = superccd::SrChannelMode::Merged;
        }
        app->syncUiFromState();
        app->scheduleSettingsSave();
        if (app->lblAutoBlendNote) {
            app->lblAutoBlendNote->copy_label(res->rec.summary.c_str());
            app->lblAutoBlendNote->redraw();
        }
        app->setStatus(res->rec.summary);
        if (app->usesDualChannelBlend() && app->sScene && app->rScene) {
            app->updatePreviewDisplay(false);
        } else {
            app->startAsyncPreviewUpdate();
        }
    }

    void runAutoBlend()
    {
        if (currentFileIdx < 0 || currentFileIdx >= static_cast<int>(files.size())) {
            setStatus("Load an S3/S5 Pro .RAF file first to run Auto Blend.");
            return;
        }
        const std::string inputPath = files[static_cast<size_t>(currentFileIdx)];
        setStatus("Analyzing S & R highlights for Auto Blend...");
        std::thread([this, inputPath]() {
            auto res = std::make_unique<AutoBlendAsyncResult>();
            res->app = this;
            std::lock_guard<std::mutex> lock(workerMutex);
            res->ok = engine.recommendAutoBlend(inputPath, res->rec, res->error);
            Fl::awake(onAutoBlendCompleteAwake, res.release());
        }).detach();
    }

    // ---- Live Preview Display (no scene rebuild) ----
    void updatePreviewDisplay(bool resetView = false)
    {
        if (!activeScene || !activeScene->isValid()) return;
        const bool dual = (activeChannel == superccd::SrChannelMode::Merged &&
                           usesDualChannelBlend() && sScene && rScene);
        if (dual) {
            const superccd::EditParams sEff = SuperCCDEngine::composeEditParams(
                channelDevelop[1].edit, channelDevelop[0].edit);
            const superccd::EditParams rEff = SuperCCDEngine::composeEditParams(
                channelDevelop[2].edit, channelDevelop[0].edit);
            canvas->setDualDisplay(sScene, sEff, rScene, rEff, currentMergeParams(), resetView);
        } else {
            canvas->setSingleDisplay(activeScene, channelDevelop[channelIndex(activeChannel)].edit, resetView);
        }
    }

    // ---- Background Scene Loading / Rebuilding ----
    static void autoPreviewTimerCb(void *ud)
    {
        static_cast<App *>(ud)->startAsyncPreviewUpdate();
    }

    void queueAutoPreview()
    {
        if (currentFileIdx < 0 || currentFileIdx >= static_cast<int>(files.size())) return;
        Fl::remove_timeout(autoPreviewTimerCb, this);
        Fl::add_timeout(0.18, autoPreviewTimerCb, this);
    }

    struct RenderResult {
        App *app = nullptr;
        uint64_t token = 0;
        std::string inputPath;
        superccd::SrChannelMode mode = superccd::SrChannelMode::Merged;
        bool dualMerged = false;
        bool ok = false;
        std::string error;
        double elapsedMs = 0.0;
        superccd::SceneImagePtr merged;
        superccd::SceneImagePtr s;
        superccd::SceneImagePtr r;
        SuperCCDMetadata metadata;
        bool hasMetadata = false;
    };

    static void onRenderCompleteAwake(void *data)
    {
        std::unique_ptr<RenderResult> res(static_cast<RenderResult *>(data));
        App *app = res->app;
        if (res->token != app->renderToken.load()) {
            return; // Superseded by a newer request
        }
        app->busy = false;
        if (!res->ok) {
            app->canvas->clearScene("Preview failed:\n" + res->error);
            app->histogram->clear();
            app->setExifText("  EXIF: --");
            app->setStatus("Preview failed: " + res->error);
            return;
        }
        if (res->merged) app->mergedScene = res->merged;
        if (res->s) app->sScene = res->s;
        if (res->r) app->rScene = res->r;

        superccd::SceneImagePtr nextActive =
            res->dualMerged ? app->sScene :
            (res->mode == superccd::SrChannelMode::SOnly ? app->sScene :
             (res->mode == superccd::SrChannelMode::ROnly ? app->rScene : app->mergedScene));

        const bool resetView = !app->activeScene ||
                               app->lastPreviewPath != res->inputPath ||
                               app->activeScene->width != nextActive->width ||
                               app->activeScene->height != nextActive->height;
        app->activeScene = nextActive;
        app->lastPreviewPath = res->inputPath;
        app->updatePreviewDisplay(resetView);
        if (res->hasMetadata) {
            app->setExifText(formatExifSummary(res->metadata));
        }

        char msg[256];
        std::snprintf(msg, sizeof(msg), "Loaded %s (%dx%d, +%.1f EV headroom) in %.0f ms",
                      fs::path(res->inputPath).filename().string().c_str(),
                      nextActive->width, nextActive->height,
                      nextActive->headroomEv, res->elapsedMs);
        app->setStatus(msg);
    }

    void startAsyncPreviewUpdate()
    {
        if (currentFileIdx < 0 || currentFileIdx >= static_cast<int>(files.size())) {
            setStatus("Select a .RAF file from the list.");
            return;
        }
        const std::string inputPath = files[static_cast<size_t>(currentFileIdx)];
        const superccd::SrChannelMode mode = activeChannel;
        const bool dualMerged = (mode == superccd::SrChannelMode::Merged && usesDualChannelBlend());
        ConversionSettings reqSettings = settings;
        const uint64_t tok = ++renderToken;

        busy = true;
        setStatus("Developing preview for " + fs::path(inputPath).filename().string() + "...");

        std::thread([this, tok, inputPath, mode, dualMerged, reqSettings]() {
            auto res = std::make_unique<RenderResult>();
            res->app = this;
            res->token = tok;
            res->inputPath = inputPath;
            res->mode = mode;
            res->dualMerged = dualMerged;

            const auto t0 = std::chrono::steady_clock::now();
            std::lock_guard<std::mutex> lock(workerMutex);
            if (tok != renderToken.load()) {
                return;
            }
            if (dualMerged) {
                ConversionSettings sSet = reqSettings;
                sSet.srChannelMode = superccd::SrChannelMode::SOnly;
                ConversionSettings rSet = reqSettings;
                rSet.srChannelMode = superccd::SrChannelMode::ROnly;
                res->ok = engine.renderScene(inputPath, sSet, res->s, res->error) &&
                          engine.renderScene(inputPath, rSet, res->r, res->error);
            } else {
                ConversionSettings cSet = reqSettings;
                cSet.srChannelMode = mode;
                superccd::SceneImagePtr out;
                res->ok = engine.renderScene(inputPath, cSet, out, res->error);
                if (res->ok) {
                    if (mode == superccd::SrChannelMode::SOnly) res->s = out;
                    else if (mode == superccd::SrChannelMode::ROnly) res->r = out;
                    else res->merged = out;
                }
            }
            if (res->ok && engine.hasCachedMetadata()) {
                res->metadata = engine.cachedMetadata();
                res->hasMetadata = true;
            }
            res->elapsedMs = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - t0).count();
            Fl::awake(onRenderCompleteAwake, res.release());
        }).detach();
    }

    // ---- File Management ----
    void addFilePath(const std::string &pathStr)
    {
        std::error_code ec;
        const fs::path p(pathStr);
        if (fs::is_directory(p, ec)) {
            std::vector<fs::path> found;
            for (const auto &entry : fs::directory_iterator(p, ec)) {
                if (entry.is_regular_file() && isRafFile(entry.path())) {
                    found.push_back(entry.path());
                }
            }
            std::sort(found.begin(), found.end());
            for (const auto &f : found) addFilePath(f.string());
            return;
        }
        if (!fs::is_regular_file(p, ec) || !isRafFile(p)) return;
        const std::string canonical = p.string();
        if (std::find(files.begin(), files.end(), canonical) != files.end()) return;
        files.push_back(canonical);
        fileBrowser->add(p.filename().string().c_str());
    }

    void selectFileIndex(int idx)
    {
        if (idx < 0 || idx >= static_cast<int>(files.size())) return;
        flushPendingSettingsSave();
        currentFileIdx = idx;
        fileBrowser->select(idx + 1);
        mergedScene.reset();
        sScene.reset();
        rScene.reset();
        activeScene.reset();
        loadSettingsForCurrentFile();
        settings.previewRotation = SuperCCDEngine::readFileRotationDegrees(files[static_cast<size_t>(idx)]);
        if (lblAutoBlendNote) {
            lblAutoBlendNote->label("Click Auto Blend to analyze S/R highlight clipping, R headroom & ISO.");
            lblAutoBlendNote->redraw();
        }
        syncUiFromState();
        startAsyncPreviewUpdate();
    }

    // ---- Channel Switching ----
    void switchChannel(superccd::SrChannelMode newMode)
    {
        if (newMode == activeChannel) return;
        activeChannel = newMode;
        settings.srChannelMode = newMode;
        syncUiFromState();
        scheduleSettingsSave();

        if (currentFileIdx < 0 || currentFileIdx >= static_cast<int>(files.size())) return;
        const bool dualMerged = (newMode == superccd::SrChannelMode::Merged && usesDualChannelBlend());
        const bool haveReady =
            (newMode == superccd::SrChannelMode::SOnly && sScene) ||
            (newMode == superccd::SrChannelMode::ROnly && rScene) ||
            (dualMerged && sScene && rScene) ||
            (!dualMerged && newMode == superccd::SrChannelMode::Merged && mergedScene);
        if (haveReady && lastPreviewPath == files[static_cast<size_t>(currentFileIdx)]) {
            activeScene = dualMerged ? sScene :
                (newMode == superccd::SrChannelMode::SOnly ? sScene :
                 (newMode == superccd::SrChannelMode::ROnly ? rScene : mergedScene));
            updatePreviewDisplay(false);
            setStatus("Switched channel view (cached).");
        } else {
            startAsyncPreviewUpdate();
        }
    }

    // ---- DNG & Preview Export ----
    std::string buildOutputDngPath(const std::string &inputPath) const
    {
        const fs::path inP(inputPath);
        return (inP.parent_path() / (inP.stem().string() + "_superccd.dng")).string();
    }

    void convertFiles(const std::vector<std::string> &paths)
    {
        if (paths.empty()) {
            setStatus("No files selected to convert.");
            return;
        }
        ConversionSettings expSet = settings;
        expSet.exportMode = ExportMode::NativeSuperCcdDng;
        expSet.exportPlaneImages = false;
        // Propagate independent S/R exposure into DNG export
        expSet.sExposureEv = std::clamp(channelDevelop[1].edit.exposureEv, -2.0, 2.0);
        expSet.rExposureEv = std::clamp(settings.rExposureEv + channelDevelop[2].edit.exposureEv, -2.0, 2.0);

        int okCount = 0;
        std::string lastErr;
        for (size_t i = 0; i < paths.size(); ++i) {
            const std::string outPath = buildOutputDngPath(paths[i]);
            setStatus("Exporting (" + std::to_string(i + 1) + "/" + std::to_string(paths.size()) +
                      "): " + fs::path(outPath).filename().string());
            Fl::check();
            std::string err;
            std::lock_guard<std::mutex> lock(workerMutex);
            if (engine.process(paths[i], outPath, expSet, err)) {
                ++okCount;
            } else {
                lastErr = err;
            }
        }
        if (okCount == static_cast<int>(paths.size())) {
            setStatus("Exported " + std::to_string(okCount) + " DNG file(s).");
        } else {
            setStatus("Exported " + std::to_string(okCount) + "/" + std::to_string(paths.size()) +
                      " (error: " + lastErr + ")");
        }
    }

    void exportPreviewImage()
    {
        if (!activeScene || !activeScene->isValid() || currentFileIdx < 0) {
            setStatus("Render a preview before exporting.");
            return;
        }
        Fl_Native_File_Chooser chooser;
        chooser.title("Export Preview (JPEG or 16-bit TIFF)");
        chooser.type(Fl_Native_File_Chooser::BROWSE_SAVE_FILE);
        chooser.filter("JPEG Image\t*.jpg\n16-bit TIFF Image\t*.tif");
        const fs::path inP(files[static_cast<size_t>(currentFileIdx)]);
        chooser.directory(inP.parent_path().string().c_str());
        chooser.preset_file((inP.stem().string() + ".jpg").c_str());
        if (chooser.show() != 0) return;

        std::string outPath = chooser.filename();
        std::string ext = fs::path(outPath).extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        const bool isTiff = (ext == ".tif" || ext == ".tiff" || chooser.filter_value() == 1);
        if (ext.empty()) outPath += isTiff ? ".tif" : ".jpg";

        setStatus("Rendering full-size preview for export...");
        Fl::check();

        const bool dual = (activeChannel == superccd::SrChannelMode::Merged &&
                           usesDualChannelBlend() && sScene && rScene);
        std::string err;
        bool ok = false;
        if (isTiff) {
            RgbImage16 img16 = dual
                ? SuperCCDEngine::renderDualFullRgb16(
                      *sScene, SuperCCDEngine::composeEditParams(channelDevelop[1].edit, channelDevelop[0].edit),
                      *rScene, SuperCCDEngine::composeEditParams(channelDevelop[2].edit, channelDevelop[0].edit),
                      currentMergeParams())
                : SuperCCDEngine::renderFullRgb16(*activeScene, channelDevelop[channelIndex(activeChannel)].edit);
            const SuperCCDMetadata *meta = engine.hasCachedMetadata() ? &engine.cachedMetadata() : nullptr;
            ok = DngWriter::writeRgbTiff16(outPath, img16, meta, err);
        } else {
            RgbImage8 img8 = dual
                ? SuperCCDEngine::renderDualFullRgb24(
                      *sScene, SuperCCDEngine::composeEditParams(channelDevelop[1].edit, channelDevelop[0].edit),
                      *rScene, SuperCCDEngine::composeEditParams(channelDevelop[2].edit, channelDevelop[0].edit),
                      currentMergeParams())
                : SuperCCDEngine::renderFullRgb24(*activeScene, channelDevelop[channelIndex(activeChannel)].edit);
            ok = DngWriter::writeRgbJpeg(outPath, img8, 92, err);
        }
        if (ok) {
            setStatus("Saved preview: " + fs::path(outPath).filename().string());
        } else {
            setStatus("Export failed: " + err);
        }
    }
};

Fl_Value_Slider *makeDarkSlider(int X, int Y, int W, int H, const char *label,
                                double mn, double mx, double step, double val)
{
    auto *s = new Fl_Value_Slider(X, Y + 13, W, H, label);
    s->type(FL_HOR_NICE_SLIDER);
    s->align(FL_ALIGN_TOP_LEFT);
    s->labelsize(11);
    s->textsize(10);
    s->color(fl_rgb_color(44, 47, 54));
    s->selection_color(fl_rgb_color(75, 145, 225));
    s->labelcolor(fl_rgb_color(210, 214, 222));
    s->textcolor(fl_rgb_color(225, 228, 234));
    s->bounds(mn, mx);
    s->step(step);
    s->value(val);
    return s;
}

} // namespace

int runSuperCcdFltkApp(int argc, char *argv[], const std::string &initialFile)
{
    Fl::lock();
    Fl::scheme("gtk+");
    Fl::background(38, 41, 47);
    Fl::background2(30, 32, 38);
    Fl::foreground(225, 228, 235);

    App app;
    app.presetsDir = (fs::path(executableDirectory()) / "presets").string();

    constexpr int W = 1320;
    constexpr int H = 820;
    constexpr int leftW = 210;
    constexpr int rightW = 300;
    constexpr int statusH = 22;
    constexpr int toolbarH = 34;
    constexpr int histH = 74;
    const int centerX = leftW;
    const int centerW = W - leftW - rightW;
    const int bodyH = H - statusH;

    app.win = new DropWindow(W, H, "SuperCCD SR — FinePix S3/S5 Pro");
    app.win->size_range(960, 620);

    // ---- LEFT PANE: S3/S5 Pro RAF List & Export ----
    auto *leftPane = new Fl_Group(0, 0, leftW, bodyH);
    leftPane->box(FL_FLAT_BOX);
    leftPane->color(fl_rgb_color(34, 37, 43));
    {
        int lx = 8, ly = 8, lw = leftW - 16;
        auto *hdr = new Fl_Box(lx, ly, lw, 18, "S3 / S5 Pro RAFs");
        hdr->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        hdr->labelfont(FL_HELVETICA_BOLD);
        hdr->labelsize(12);
        ly += 22;

        const int b1 = 62;
        const int b2 = 66;
        const int b3 = lw - b1 - b2 - 8;
        auto *btnAdd = new Fl_Button(lx, ly, b1, 24, "+ Files");
        auto *btnDir = new Fl_Button(lx + b1 + 4, ly, b2, 24, "+ Folder");
        auto *btnClr = new Fl_Button(lx + b1 + b2 + 8, ly, b3, 24, "Clear");
        btnAdd->labelsize(11);
        btnDir->labelsize(11);
        btnClr->labelsize(11);
        btnAdd->callback([](Fl_Widget *, void *ud) {
            auto *a = static_cast<App *>(ud);
            Fl_Native_File_Chooser ch;
            ch.title("Select FinePix S3/S5 Pro RAF Files");
            ch.type(Fl_Native_File_Chooser::BROWSE_MULTI_FILE);
            ch.filter("Fujifilm RAF\t*.{raf,RAF}");
            if (ch.show() == 0) {
                const bool wasEmpty = a->files.empty();
                for (int i = 0; i < ch.count(); ++i) {
                    a->addFilePath(ch.filename(i));
                }
                if (wasEmpty && !a->files.empty()) a->selectFileIndex(0);
            }
        }, &app);
        btnDir->callback([](Fl_Widget *, void *ud) {
            auto *a = static_cast<App *>(ud);
            Fl_Native_File_Chooser ch;
            ch.title("Select Folder of S3/S5 Pro RAF Files");
            ch.type(Fl_Native_File_Chooser::BROWSE_DIRECTORY);
            if (ch.show() == 0 && ch.filename()) {
                const bool wasEmpty = a->files.empty();
                a->addFilePath(ch.filename());
                if (wasEmpty && !a->files.empty()) a->selectFileIndex(0);
            }
        }, &app);
        btnClr->callback([](Fl_Widget *, void *ud) {
            auto *a = static_cast<App *>(ud);
            a->flushPendingSettingsSave();
            a->files.clear();
            a->fileBrowser->clear();
            a->currentFileIdx = -1;
            a->activeScene.reset();
            a->mergedScene.reset();
            a->sScene.reset();
            a->rScene.reset();
            a->canvas->clearScene();
            a->histogram->clear();
            a->setExifText("  EXIF: --");
            a->setStatus("Cleared file list.");
        }, &app);
        ly += 30;

        const int bottomControlsH = 98;
        const int browserH = std::max(120, bodyH - ly - bottomControlsH);
        app.fileBrowser = new Fl_Hold_Browser(lx, ly, lw, browserH);
        app.fileBrowser->textsize(11);
        app.fileBrowser->callback([](Fl_Widget *, void *ud) {
            auto *a = static_cast<App *>(ud);
            const int sel = a->fileBrowser->value();
            if (sel > 0 && sel - 1 != a->currentFileIdx) {
                a->selectFileIndex(sel - 1);
            }
        }, &app);
        ly += browserH + 8;

        auto *btnConvOne = new Fl_Button(lx, ly, lw, 26, "Export DNG");
        btnConvOne->color(fl_rgb_color(42, 118, 196));
        btnConvOne->labelcolor(FL_WHITE);
        btnConvOne->labelfont(FL_HELVETICA_BOLD);
        btnConvOne->labelsize(11);
        btnConvOne->callback([](Fl_Widget *, void *ud) {
            auto *a = static_cast<App *>(ud);
            if (a->currentFileIdx >= 0 && a->currentFileIdx < static_cast<int>(a->files.size())) {
                a->convertFiles({a->files[static_cast<size_t>(a->currentFileIdx)]});
            }
        }, &app);
        ly += 30;

        auto *btnConvAll = new Fl_Button(lx, ly, lw, 24, "Export All DNG");
        btnConvAll->labelsize(11);
        btnConvAll->callback([](Fl_Widget *, void *ud) {
            auto *a = static_cast<App *>(ud);
            a->convertFiles(a->files);
        }, &app);
        ly += 28;

        auto *btnExpPrev = new Fl_Button(lx, ly, lw, 24, "Save JPG / 16-bit TIFF...");
        btnExpPrev->labelsize(11);
        btnExpPrev->callback([](Fl_Widget *, void *ud) {
            static_cast<App *>(ud)->exportPreviewImage();
        }, &app);

        leftPane->resizable(app.fileBrowser);
    }
    leftPane->end();

    // ---- CENTER PANE: Minimal Toolbar + Preview Canvas + Live Histogram ----
    auto *centerPane = new Fl_Group(centerX, 0, centerW, bodyH);
    centerPane->box(FL_FLAT_BOX);
    centerPane->color(fl_rgb_color(26, 28, 33));
    {
        auto *tb = new Fl_Group(centerX, 0, centerW, toolbarH);
        tb->box(FL_FLAT_BOX);
        tb->color(fl_rgb_color(40, 43, 50));
        int tx = centerX + 6;
        auto *btnFit = new Fl_Button(tx, 5, 36, 24, "Fit");
        btnFit->labelsize(11);
        btnFit->callback([](Fl_Widget *, void *ud) { static_cast<App *>(ud)->canvas->fitToView(); }, &app);
        tx += 40;

        auto *btn100 = new Fl_Button(tx, 5, 42, 24, "100%");
        btn100->labelsize(11);
        btn100->callback([](Fl_Widget *, void *ud) {
            auto *a = static_cast<App *>(ud);
            a->canvas->setZoom(1.0);
            a->slZoom->value(100.0);
        }, &app);
        tx += 46;

        app.slZoom = new Fl_Value_Slider(tx, 6, 130, 22);
        app.slZoom->type(FL_HOR_NICE_SLIDER);
        app.slZoom->bounds(10, 400);
        app.slZoom->step(1);
        app.slZoom->value(25);
        app.slZoom->textsize(10);
        app.slZoom->callback([](Fl_Widget *w, void *ud) {
            auto *a = static_cast<App *>(ud);
            a->canvas->setZoom(static_cast<Fl_Value_Slider *>(w)->value() / 100.0);
        }, &app);
        tx += 138;

        app.btnWbPicker = new Fl_Button(tx, 5, 64, 24, "Pick WB");
        app.btnWbPicker->type(FL_TOGGLE_BUTTON);
        app.btnWbPicker->labelsize(11);
        app.btnWbPicker->selection_color(fl_rgb_color(55, 130, 210));
        app.btnWbPicker->callback([](Fl_Widget *w, void *ud) {
            auto *a = static_cast<App *>(ud);
            a->canvas->setWbPickerEnabled(static_cast<Fl_Button *>(w)->value() != 0);
        }, &app);
        tx += 70;

        auto *btnRotate = new Fl_Button(tx, 5, 64, 24, "Rot 90");
        btnRotate->labelsize(11);
        btnRotate->callback([](Fl_Widget *, void *ud) {
            auto *a = static_cast<App *>(ud);
            a->settings.previewRotation = (a->settings.previewRotation + 90) % 360;
            a->startAsyncPreviewUpdate();
        }, &app);

        auto *tbSpacer = new Fl_Box(tx + 68, 5, std::max(1, centerX + centerW - (tx + 68)), 24);
        tb->resizable(tbSpacer);
        tb->end();

        constexpr int exifH = 22;
        app.canvas = new FltkPreviewCanvas(centerX, toolbarH, centerW, bodyH - toolbarH - histH - exifH);
        app.exifBar = new Fl_Box(centerX, bodyH - histH - exifH, centerW, exifH, "  EXIF: --");
        app.exifBar->box(FL_FLAT_BOX);
        app.exifBar->color(fl_rgb_color(32, 35, 41));
        app.exifBar->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_CLIP);
        app.exifBar->labelsize(11);
        app.exifBar->labelcolor(fl_rgb_color(185, 192, 205));
        app.histogram = new FltkHistogram(centerX, bodyH - histH, centerW, histH);

        app.canvas->onZoomChanged = [&app](double z) {
            app.slZoom->value(std::clamp(std::round(z * 100.0), 10.0, 400.0));
        };
        app.canvas->onViewportRendered = [&app](const RgbImage8 &tile) {
            app.histogram->computeFromRgb24(tile);
            // Defer redraw onto the event loop because onViewportRendered runs inside canvas::draw()
            Fl::add_timeout(0.0, [](void *ud) {
                static_cast<Fl_Widget *>(ud)->redraw();
            }, app.histogram);
        };
        app.canvas->onWhiteBalanceSample = [&app](int sx, int sy, int sw, int sh) {
            if (!app.activeScene) return;
            double kelvin = 0.0, tint = 0.0;
            if (superccd::estimateNeutralWhiteBalance(*app.activeScene, sx, sy, sw, sh, kelvin, tint)) {
                auto &ep = app.channelDevelop[channelIndex(app.activeChannel)].edit;
                ep.kelvin = std::clamp(std::round(kelvin), 2000.0, 15000.0);
                ep.tint = std::clamp(std::round(tint), -100.0, 100.0);
                app.syncUiFromState();
                app.scheduleSettingsSave();
                app.updatePreviewDisplay(false);
                char buf[128];
                std::snprintf(buf, sizeof(buf), "WB sampled: %.0f K, tint %.0f", ep.kelvin, ep.tint);
                app.setStatus(buf);
            }
        };

        centerPane->resizable(app.canvas);
    }
    centerPane->end();

    // ---- RIGHT PANE: Presets, Channel Mode, Develop & S->R Blend Tabs ----
    const int rx = W - rightW;
    auto *rightPane = new Fl_Group(rx, 0, rightW, bodyH);
    rightPane->box(FL_FLAT_BOX);
    rightPane->color(fl_rgb_color(34, 37, 43));
    {
        int x0 = rx + 8, y0 = 8, cw = rightW - 16;

        // Preset row
        app.chPreset = new Fl_Choice(x0 + 46, y0, cw - 134, 24, "Preset:");
        app.chPreset->labelsize(11);
        app.chPreset->textsize(11);
        app.chPreset->callback([](Fl_Widget *w, void *ud) {
            auto *a = static_cast<App *>(ud);
            const int idx = static_cast<Fl_Choice *>(w)->value();
            if (idx >= 0 && idx < static_cast<int>(a->presetNames.size())) {
                a->loadPresetByName(a->presetNames[static_cast<size_t>(idx)], true);
                a->setStatus("Applied preset: " + a->presetNames[static_cast<size_t>(idx)]);
            }
        }, &app);

        auto *btnSaveP = new Fl_Button(x0 + cw - 84, y0, 40, 24, "Save");
        auto *btnResetP = new Fl_Button(x0 + cw - 42, y0, 42, 24, "Reset");
        btnSaveP->labelsize(11);
        btnResetP->labelsize(11);
        btnSaveP->callback([](Fl_Widget *, void *ud) {
            auto *a = static_cast<App *>(ud);
            const char *name = fl_input("Save preset name:", "Custom");
            if (!name || !*name) return;
            std::error_code ec;
            fs::create_directories(a->presetsDir, ec);
            const std::string p = (fs::path(a->presetsDir) / (std::string(name) + ".json")).string();
            if (jsonlite::writeFile(p, a->collectStateAsJson())) {
                a->scanPresets();
                for (size_t i = 0; i < a->presetNames.size(); ++i) {
                    if (a->presetNames[i] == name) {
                        a->chPreset->value(static_cast<int>(i));
                        break;
                    }
                }
                a->setStatus(std::string("Saved preset: ") + name);
            }
        }, &app);
        btnResetP->callback([](Fl_Widget *, void *ud) {
            auto *a = static_cast<App *>(ud);
            const int idx = a->chPreset->value();
            if (idx >= 0 && idx < static_cast<int>(a->presetNames.size())) {
                a->loadPresetByName(a->presetNames[static_cast<size_t>(idx)], true);
            }
        }, &app);
        y0 += 30;

        // Channel selector segmented buttons
        const int cbw = (cw - 56) / 3;
        app.btnChanMerged = new Fl_Button(x0, y0, cbw, 24, "S+R");
        app.btnChanS = new Fl_Button(x0 + cbw + 2, y0, cbw, 24, "S");
        app.btnChanR = new Fl_Button(x0 + 2 * (cbw + 2), y0, cbw, 24, "R");
        auto *btnResetCh = new Fl_Button(x0 + cw - 48, y0, 48, 24, "Reset");
        for (Fl_Button *b : {app.btnChanMerged, app.btnChanS, app.btnChanR, btnResetCh}) {
            b->labelsize(11);
        }
        app.btnChanMerged->tooltip("Combined S (primary) + R (highlight) image");
        app.btnChanS->tooltip("S pixels: large, high-sensitivity (shadows & midtones)");
        app.btnChanR->tooltip("R pixels: small, low-sensitivity (highlight recovery)");
        app.btnChanMerged->callback([](Fl_Widget *, void *ud) {
            static_cast<App *>(ud)->switchChannel(superccd::SrChannelMode::Merged);
        }, &app);
        app.btnChanS->callback([](Fl_Widget *, void *ud) {
            static_cast<App *>(ud)->switchChannel(superccd::SrChannelMode::SOnly);
        }, &app);
        app.btnChanR->callback([](Fl_Widget *, void *ud) {
            static_cast<App *>(ud)->switchChannel(superccd::SrChannelMode::ROnly);
        }, &app);
        btnResetCh->callback([](Fl_Widget *, void *ud) {
            auto *a = static_cast<App *>(ud);
            a->channelDevelop[channelIndex(a->activeChannel)] = ChannelDevelopState{};
            a->syncUiFromState();
            a->scheduleSettingsSave();
            a->updatePreviewDisplay(false);
            a->setStatus("Reset active channel settings.");
        }, &app);
        y0 += 26;

        app.lblChannelBanner = new Fl_Box(x0, y0, cw, 16, "Editing: S + R Merged");
        app.lblChannelBanner->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        app.lblChannelBanner->labelsize(11);
        app.lblChannelBanner->labelfont(FL_HELVETICA_BOLD);
        y0 += 17;

        app.lblChannelNote = new Fl_Box(x0, y0, cw, 28,
            "S = shadows/midtones (high sensitivity); R = highlights (low sensitivity).");
        app.lblChannelNote->align(FL_ALIGN_LEFT | FL_ALIGN_TOP | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
        app.lblChannelNote->labelsize(10);
        app.lblChannelNote->labelcolor(fl_rgb_color(170, 176, 188));
        y0 += 31;

        // Tabs: Develop & S->R Blend
        auto *tabs = new Fl_Tabs(rx + 4, y0, rightW - 8, bodyH - y0 - 4);
        tabs->selection_color(fl_rgb_color(48, 52, 60));

        // --- TAB 1: DEVELOP ---
        auto *tabDev = new Fl_Scroll(rx + 6, y0 + 24, rightW - 12, bodyH - y0 - 30, "Develop");
        tabDev->type(Fl_Scroll::VERTICAL);
        tabDev->color(fl_rgb_color(34, 37, 43));
        {
            const int sx = rx + 12;
            const int sw = rightW - 38;
            int sy = y0 + 30;

            auto wireDev = [&](Fl_Value_Slider *sl, auto setter) {
                sl->callback([](Fl_Widget *w, void *ud) {
                    auto *pair = static_cast<std::pair<App *, std::function<void(superccd::EditParams &, double)>> *>(ud);
                    App *a = pair->first;
                    if (a->uiGuard) return;
                    auto &ep = a->channelDevelop[channelIndex(a->activeChannel)].edit;
                    pair->second(ep, static_cast<Fl_Value_Slider *>(w)->value());
                    a->scheduleSettingsSave();
                    a->updatePreviewDisplay(false);
                }, new std::pair<App *, std::function<void(superccd::EditParams &, double)>>(&app, setter));
            };

            app.slExp = makeDarkSlider(sx, sy, sw, 18, "Exposure (EV):", -5.0, 5.0, 0.05, 0.0);
            wireDev(app.slExp, [](superccd::EditParams &e, double v) { e.exposureEv = v; });
            sy += 35;

            app.slTemp = makeDarkSlider(sx, sy, sw - 56, 18, "Temp (K):", 2000, 15000, 50, 5500);
            wireDev(app.slTemp, [](superccd::EditParams &e, double v) { e.kelvin = v; });
            auto *btnAsShot = new Fl_Button(sx + sw - 52, sy + 12, 52, 20, "As Shot");
            btnAsShot->labelsize(10);
            btnAsShot->callback([](Fl_Widget *, void *ud) {
                auto *a = static_cast<App *>(ud);
                a->channelDevelop[channelIndex(a->activeChannel)].edit.kelvin = 0.0;
                a->syncUiFromState();
                a->scheduleSettingsSave();
                a->updatePreviewDisplay(false);
            }, &app);
            sy += 35;

            app.slTint = makeDarkSlider(sx, sy, sw, 18, "Tint:", -100, 100, 1, 0);
            wireDev(app.slTint, [](superccd::EditParams &e, double v) { e.tint = v; });
            sy += 35;

            app.slContrast = makeDarkSlider(sx, sy, sw, 18, "Contrast:", -100, 100, 1, 0);
            wireDev(app.slContrast, [](superccd::EditParams &e, double v) { e.contrast = v; });
            sy += 35;

            app.slHighlights = makeDarkSlider(sx, sy, sw, 18, "Highlights:", -100, 100, 1, 0);
            wireDev(app.slHighlights, [](superccd::EditParams &e, double v) { e.highlights = v; });
            sy += 35;

            app.slShadows = makeDarkSlider(sx, sy, sw, 18, "Shadows:", -100, 100, 1, 0);
            wireDev(app.slShadows, [](superccd::EditParams &e, double v) { e.shadows = v; });
            sy += 35;

            app.slSaturation = makeDarkSlider(sx, sy, sw, 18, "Saturation:", -100, 100, 1, 0);
            wireDev(app.slSaturation, [](superccd::EditParams &e, double v) { e.saturation = v; });
            sy += 40;

            app.cbReconstruct = new Fl_Check_Button(sx, sy, sw, 20, "Highlight Recovery");
            app.cbReconstruct->labelfont(FL_HELVETICA_BOLD);
            app.cbReconstruct->labelsize(11);
            app.cbReconstruct->value(1);
            app.cbReconstruct->callback([](Fl_Widget *w, void *ud) {
                auto *a = static_cast<App *>(ud);
                if (a->uiGuard) return;
                a->channelDevelop[channelIndex(a->activeChannel)].edit.reconstructHighlights =
                    static_cast<Fl_Check_Button *>(w)->value() != 0;
                a->scheduleSettingsSave();
                a->updatePreviewDisplay(false);
            }, &app);
            sy += 24;

            app.slRecThreshold = makeDarkSlider(sx, sy, sw, 18, "Threshold (%):", 50, 99, 1, 92);
            wireDev(app.slRecThreshold, [](superccd::EditParams &e, double v) { e.reconstructThreshold = v; });
            sy += 35;

            app.slRecNeutralize = makeDarkSlider(sx, sy, sw, 18, "Neutralize (%):", 0, 100, 1, 60);
            wireDev(app.slRecNeutralize, [](superccd::EditParams &e, double v) { e.reconstructNeutralize = v; });
            sy += 40;

            app.slSharpen = makeDarkSlider(sx, sy, sw, 18, "Sharpening:", 0, 100, 1, 0);
            wireDev(app.slSharpen, [](superccd::EditParams &e, double v) { e.sharpenAmount = v; });
            sy += 35;

            app.slLumaNr = makeDarkSlider(sx, sy, sw, 18, "Luma NR:", 0, 100, 1, 50);
            app.slLumaNr->when(FL_WHEN_RELEASE);
            app.slLumaNr->callback([](Fl_Widget *w, void *ud) {
                auto *a = static_cast<App *>(ud);
                if (a->uiGuard) return;
                a->settings.lumaNoiseReduction = static_cast<Fl_Value_Slider *>(w)->value() / 100.0;
                a->scheduleSettingsSave();
                a->queueAutoPreview();
            }, &app);
            sy += 35;

            app.slChromaNr = makeDarkSlider(sx, sy, sw, 18, "Chroma NR:", 0, 100, 1, 50);
            app.slChromaNr->when(FL_WHEN_RELEASE);
            app.slChromaNr->callback([](Fl_Widget *w, void *ud) {
                auto *a = static_cast<App *>(ud);
                if (a->uiGuard) return;
                a->settings.chromaNoiseReduction = static_cast<Fl_Value_Slider *>(w)->value() / 100.0;
                a->scheduleSettingsSave();
                a->queueAutoPreview();
            }, &app);
        }
        tabDev->end();

        // --- TAB 2: S->R BLEND ---
        auto *tabBlend = new Fl_Scroll(rx + 6, y0 + 24, rightW - 12, bodyH - y0 - 30, "S->R Blend");
        tabBlend->type(Fl_Scroll::VERTICAL);
        tabBlend->color(fl_rgb_color(34, 37, 43));
        {
            const int sx = rx + 12;
            const int sw = rightW - 38;
            int sy = y0 + 32;

            app.chBlendFormula = new Fl_Choice(sx, sy + 14, sw - 76, 24, "Blend Formula:");
            app.chBlendFormula->align(FL_ALIGN_TOP_LEFT);
            app.chBlendFormula->labelsize(11);
            app.chBlendFormula->textsize(11);
            app.chBlendFormula->add("Smooth Curve");
            app.chBlendFormula->add("Filmic Soft Knee");
            app.chBlendFormula->add("Highlight Priority (HDR)");
            app.chBlendFormula->add("SNR-Optimal (High ISO)");
            app.chBlendFormula->add("s7raw Easy");
            app.chBlendFormula->add("s7raw Simple");
            app.chBlendFormula->add("s7raw Type 1");
            app.chBlendFormula->add("s7raw Type 2");
            app.chBlendFormula->add("s7raw Linear");
            app.chBlendFormula->value(0);
            app.chBlendFormula->callback([](Fl_Widget *w, void *ud) {
                auto *a = static_cast<App *>(ud);
                if (a->uiGuard) return;
                const int idx = static_cast<Fl_Choice *>(w)->value();
                static const superccd::SrBlendFormula kMap[9] = {
                    superccd::SrBlendFormula::SmoothCurve,
                    superccd::SrBlendFormula::FilmicSoftKnee,
                    superccd::SrBlendFormula::HighlightPriority,
                    superccd::SrBlendFormula::SnrOptimal,
                    superccd::SrBlendFormula::S7Easy,
                    superccd::SrBlendFormula::S7Simple,
                    superccd::SrBlendFormula::S7Type1,
                    superccd::SrBlendFormula::S7Type2,
                    superccd::SrBlendFormula::S7Linear
                };
                a->settings.srBlendFormula = kMap[std::clamp(idx, 0, 8)];
                a->updateBlendFormulaVisibility();
                a->curveWidget->setParams(a->currentMergeParams());
                a->scheduleSettingsSave();
                if (a->activeChannel == superccd::SrChannelMode::Merged &&
                    a->usesDualChannelBlend() && a->sScene && a->rScene) {
                    a->updatePreviewDisplay(false);
                } else {
                    a->queueAutoPreview();
                }
            }, &app);

            auto *btnAutoBlend = new Fl_Button(sx + sw - 72, sy + 14, 72, 24, "Auto Blend");
            btnAutoBlend->color(fl_rgb_color(42, 138, 128));
            btnAutoBlend->labelcolor(FL_WHITE);
            btnAutoBlend->labelfont(FL_HELVETICA_BOLD);
            btnAutoBlend->labelsize(11);
            btnAutoBlend->tooltip("Analyze S & R highlights and ISO to pick the best blend");
            btnAutoBlend->callback([](Fl_Widget *, void *ud) {
                static_cast<App *>(ud)->runAutoBlend();
            }, &app);
            sy += 44;

            const int paramBlockY = sy;
            const int paramBlockH = 144;

            // Smooth curve sliders group
            app.grpSmoothCurve = new Fl_Group(sx, paramBlockY, sw, paramBlockH);
            {
                int py = paramBlockY;
                app.slMergeStart = makeDarkSlider(sx, py, sw, 18, "Merge Start:", 0, 100, 1, sliderFromMergeStart(0.90));
                app.slMergeStart->when(FL_WHEN_CHANGED | FL_WHEN_RELEASE);
                app.slMergeStart->callback([](Fl_Widget *w, void *ud) {
                    auto *a = static_cast<App *>(ud);
                    if (a->uiGuard) return;
                    a->settings.rTransitionStart = mergeStartFromSlider(static_cast<int>(static_cast<Fl_Value_Slider *>(w)->value()));
                    a->curveWidget->setParams(a->currentMergeParams());
                    if (a->activeChannel == superccd::SrChannelMode::Merged && a->usesDualChannelBlend() && a->sScene && a->rScene) {
                        a->updatePreviewDisplay(false);
                    }
                    if (!Fl::pushed()) {
                        a->scheduleSettingsSave();
                        if (!(a->activeChannel == superccd::SrChannelMode::Merged && a->usesDualChannelBlend() && a->sScene && a->rScene))
                            a->queueAutoPreview();
                    }
                }, &app);
                py += 35;

                app.slMergeWidth = makeDarkSlider(sx, py, sw, 18, "Transition Width:", 1, 100, 1, 20);
                app.slMergeWidth->when(FL_WHEN_CHANGED | FL_WHEN_RELEASE);
                app.slMergeWidth->callback([](Fl_Widget *w, void *ud) {
                    auto *a = static_cast<App *>(ud);
                    if (a->uiGuard) return;
                    a->settings.rTransitionDelay = static_cast<Fl_Value_Slider *>(w)->value() / 100.0;
                    a->curveWidget->setParams(a->currentMergeParams());
                    if (a->activeChannel == superccd::SrChannelMode::Merged && a->usesDualChannelBlend() && a->sScene && a->rScene) {
                        a->updatePreviewDisplay(false);
                    }
                    if (!Fl::pushed()) {
                        a->scheduleSettingsSave();
                        if (!(a->activeChannel == superccd::SrChannelMode::Merged && a->usesDualChannelBlend() && a->sScene && a->rScene))
                            a->queueAutoPreview();
                    }
                }, &app);
                py += 35;

                app.slMergeSmooth = makeDarkSlider(sx, py, sw, 18, "Smoothness:", 0, 100, 1, 50);
                app.slMergeSmooth->when(FL_WHEN_CHANGED | FL_WHEN_RELEASE);
                app.slMergeSmooth->callback([](Fl_Widget *w, void *ud) {
                    auto *a = static_cast<App *>(ud);
                    if (a->uiGuard) return;
                    a->settings.rTransitionSmoothness = static_cast<Fl_Value_Slider *>(w)->value() / 100.0;
                    a->curveWidget->setParams(a->currentMergeParams());
                    if (a->activeChannel == superccd::SrChannelMode::Merged && a->usesDualChannelBlend() && a->sScene && a->rScene) {
                        a->updatePreviewDisplay(false);
                    }
                    if (!Fl::pushed()) {
                        a->scheduleSettingsSave();
                        if (!(a->activeChannel == superccd::SrChannelMode::Merged && a->usesDualChannelBlend() && a->sScene && a->rScene))
                            a->queueAutoPreview();
                    }
                }, &app);
                py += 35;

                app.slRMix = makeDarkSlider(sx, py, sw, 18, "R Mix (%):", 0, 100, 1, 100);
                app.slRMix->when(FL_WHEN_CHANGED | FL_WHEN_RELEASE);
                app.slRMix->callback([](Fl_Widget *w, void *ud) {
                    auto *a = static_cast<App *>(ud);
                    if (a->uiGuard) return;
                    a->settings.rMixStrength = static_cast<Fl_Value_Slider *>(w)->value() / 100.0;
                    a->curveWidget->setParams(a->currentMergeParams());
                    if (a->activeChannel == superccd::SrChannelMode::Merged && a->usesDualChannelBlend() && a->sScene && a->rScene) {
                        a->updatePreviewDisplay(false);
                    }
                    if (!Fl::pushed()) {
                        a->scheduleSettingsSave();
                        if (!(a->activeChannel == superccd::SrChannelMode::Merged && a->usesDualChannelBlend() && a->sScene && a->rScene))
                            a->queueAutoPreview();
                    }
                }, &app);
            }
            app.grpSmoothCurve->end();

            // s7raw sliders group (shares same vertical slot)
            app.grpS7Blend = new Fl_Group(sx, paramBlockY, sw, paramBlockH);
            {
                int py = paramBlockY;
                app.slS7Mix = makeDarkSlider(sx, py, sw, 18, "SR Mix (m):", 0.0, 1.0, 0.02, 0.50);
                app.slS7Mix->when(FL_WHEN_CHANGED | FL_WHEN_RELEASE);
                app.slS7Mix->callback([](Fl_Widget *w, void *ud) {
                    auto *a = static_cast<App *>(ud);
                    if (a->uiGuard) return;
                    a->settings.s7Mix = static_cast<Fl_Value_Slider *>(w)->value();
                    a->curveWidget->setParams(a->currentMergeParams());
                    if (a->activeChannel == superccd::SrChannelMode::Merged && a->usesDualChannelBlend() && a->sScene && a->rScene)
                        a->updatePreviewDisplay(false);
                    if (!Fl::pushed()) {
                        a->scheduleSettingsSave();
                        if (!(a->activeChannel == superccd::SrChannelMode::Merged && a->usesDualChannelBlend() && a->sScene && a->rScene))
                            a->queueAutoPreview();
                    }
                }, &app);
                py += 35;

                app.slS7Gamma = makeDarkSlider(sx, py, sw, 18, "SR Gamma (g):", 0.50, 4.00, 0.05, 2.20);
                app.slS7Gamma->when(FL_WHEN_CHANGED | FL_WHEN_RELEASE);
                app.slS7Gamma->callback([](Fl_Widget *w, void *ud) {
                    auto *a = static_cast<App *>(ud);
                    if (a->uiGuard) return;
                    a->settings.s7Gamma = static_cast<Fl_Value_Slider *>(w)->value();
                    a->curveWidget->setParams(a->currentMergeParams());
                    if (!Fl::pushed()) {
                        a->scheduleSettingsSave();
                        a->queueAutoPreview();
                    }
                }, &app);
                py += 35;

                app.slS7Power = makeDarkSlider(sx, py, sw, 18, "SR Power (n):", 0.10, 4.00, 0.05, 1.00);
                app.slS7Power->when(FL_WHEN_CHANGED | FL_WHEN_RELEASE);
                app.slS7Power->callback([](Fl_Widget *w, void *ud) {
                    auto *a = static_cast<App *>(ud);
                    if (a->uiGuard) return;
                    a->settings.s7Power = static_cast<Fl_Value_Slider *>(w)->value();
                    a->curveWidget->setParams(a->currentMergeParams());
                    if (a->activeChannel == superccd::SrChannelMode::Merged && a->usesDualChannelBlend() && a->sScene && a->rScene)
                        a->updatePreviewDisplay(false);
                    if (!Fl::pushed()) {
                        a->scheduleSettingsSave();
                        if (!(a->activeChannel == superccd::SrChannelMode::Merged && a->usesDualChannelBlend() && a->sScene && a->rScene))
                            a->queueAutoPreview();
                    }
                }, &app);
            }
            app.grpS7Blend->end();
            app.grpS7Blend->hide();

            sy += paramBlockH + 8;

            app.curveWidget = new FltkTransitionCurve(sx, sy, sw, 118);
            sy += 128;

            app.slRExp = makeDarkSlider(sx, sy, sw, 18, "R Plane Exposure (EV):", -2.0, 2.0, 0.05, 0.0);
            app.slRExp->when(FL_WHEN_RELEASE);
            app.slRExp->callback([](Fl_Widget *w, void *ud) {
                auto *a = static_cast<App *>(ud);
                if (a->uiGuard) return;
                a->settings.rExposureEv = static_cast<Fl_Value_Slider *>(w)->value();
                a->scheduleSettingsSave();
                a->queueAutoPreview();
            }, &app);
            sy += 40;

            app.lblAutoBlendNote = new Fl_Box(sx, sy, sw, 42,
                "Click Auto Blend to analyze S/R highlight clipping, R headroom & ISO.");
            app.lblAutoBlendNote->align(FL_ALIGN_LEFT | FL_ALIGN_TOP | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
            app.lblAutoBlendNote->labelsize(10);
            app.lblAutoBlendNote->labelcolor(fl_rgb_color(155, 195, 190));
        }
        tabBlend->end();

        tabs->end();
        rightPane->resizable(tabs);
    }
    rightPane->end();

    // ---- BOTTOM STATUS BAR ----
    app.statusBar = new Fl_Box(0, bodyH, W, statusH, "Ready.");
    app.statusBar->box(FL_FLAT_BOX);
    app.statusBar->color(fl_rgb_color(28, 30, 35));
    app.statusBar->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    app.statusBar->labelsize(11);

    app.win->resizable(centerPane);
    app.win->end();

    // Drag-and-drop handler (handles file:// URLs and newline-separated paths)
    app.win->onDropText = [&app](const std::string &text) {
        const bool wasEmpty = app.files.empty();
        size_t pos = 0;
        while (pos < text.size()) {
            size_t end = text.find_first_of("\r\n", pos);
            if (end == std::string::npos) end = text.size();
            std::string line = text.substr(pos, end - pos);
            pos = end + 1;
            if (line.rfind("file://", 0) == 0) {
                line = line.substr(7);
#ifdef _WIN32
                if (line.size() > 2 && line[0] == '/' && line[2] == ':') line.erase(0, 1);
#endif
            }
            if (!line.empty()) app.addFilePath(line);
        }
        if (wasEmpty && !app.files.empty()) {
            app.selectFileIndex(0);
        }
    };

    app.win->callback([](Fl_Widget *w, void *ud) {
        static_cast<App *>(ud)->flushPendingSettingsSave();
        w->hide();
    }, &app);

    app.scanPresets();
    app.loadPresetByName("Default", false);
    if (!initialFile.empty()) {
        app.addFilePath(initialFile);
        if (!app.files.empty()) app.selectFileIndex(0);
    }

    (void)argc;
    (void)argv;
    app.win->show();
    const int rc = Fl::run();
    app.flushPendingSettingsSave();
    return rc;
}
