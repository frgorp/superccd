#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include <QMainWindow>
#include <QImage>
#include <QPoint>
#include <QPointF>
#include <QString>
#include <QJsonObject>

#include <array>

class QListWidget;
class QLineEdit;
class QRadioButton;
class QPushButton;
class QLabel;
class QTimer;
class QSlider;
class QScrollArea;
class QCheckBox;
class QComboBox;
class QGroupBox;
class QButtonGroup;
class QCloseEvent;
class QVBoxLayout;
class QWidget;
class QSpinBox;
class QDoubleSpinBox;
class PreviewCanvas;
class TransitionCurveWidget;
class ExposureToolsWindow;
class PresetManager;
class ImageSettingsManager;

#include "SuperCCDProcessor.h"
#include "PreviewImageProcessing.h"

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private slots:
    void onAddFiles();
    void onRemoveSelectedFiles();
    void onRemoveAllFiles();
    void onSelectOutputFolder();
    void onConvertCurrent();
    void onConvertAll();
    void onExportRaf(bool allFiles);
    void onUpdatePreview();
    void onExportPreview();
    void onPreviewZoomChanged(int value);
    void onWhiteBalancePickerToggled(bool enabled);
    void onPreviewMethodChanged();
    PreviewMethod currentPreviewMethod() const;
    void onDevelopChanged();
    void onPresetSelected(int index);
    void onSavePresetClicked();
    void onResetPresetClicked();
    void onResetCurrentChannelClicked();
    void onAutoPreviewTimer();
    void showPreviewWindow();
    void togglePreviewDocked();
    void onShowExposureToolsToggled(bool enabled);

private:
    void clearPreviewForEmptyList();
    enum class Develop {
        Exposure,
        Contrast,
        Highlights,
        Shadows,
        Whites,
        Blacks,
        Gamma,
        Tint,
        Vibrance,
        Saturation,
        SharpenAmount,
        ReconstructThreshold,
        ReconstructNeutralize,
        Count
    };

    // One develop slider with its spin box. The slider holds an integer, and
    // scale converts it to the value shown and used.
    struct DevelopControl {
        Develop id = Develop::Exposure;
        const char *key = nullptr; // JSON key in presets and per-image settings
        int defaultValue = 0;
        double scale = 1.0;
        QSlider *slider = nullptr;
        QDoubleSpinBox *spinBox = nullptr;
    };

    // Independent develop state kept per channel (Merged, S Only, R Only).
    struct ChannelDevelopState {
        std::array<int, static_cast<size_t>(Develop::Count)> values{};
        int temperatureKelvin = 0; // 0 = as shot
        bool reconstructHighlights = true;
    };

    static size_t channelIndex(superccd::SrChannelMode mode);
    ChannelDevelopState defaultChannelDevelopState() const;
    void saveUiToChannelState(superccd::SrChannelMode mode);
    void loadChannelStateToUi(superccd::SrChannelMode mode);
    void updateActiveChannelBanner();
    void switchChannelMode(superccd::SrChannelMode newMode);
    superccd::EditParams editParamsFromState(const ChannelDevelopState &state) const;
    superccd::EditParams editParamsForChannel(superccd::SrChannelMode mode) const;
    superccd::SrMergeParams currentSrMergeParams() const;
    bool usesDualChannelBlend() const;
    bool ensureChannelSceneLoaded(superccd::SrChannelMode mode,
                                  const QString &inputPath,
                                  QString &error);
    QJsonObject serializeChannelState(const ChannelDevelopState &state) const;
    ChannelDevelopState deserializeChannelState(const QJsonObject &obj) const;

    DevelopControl &developControl(Develop id);
    const DevelopControl &developControl(Develop id) const;
    void addDevelopControl(Develop id,
                           const char *key,
                           const QString &label,
                           const QString &toolTip,
                           int minimum,
                           int maximum,
                           int defaultValue,
                           double scale,
                           int decimals,
                           QVBoxLayout *layout);
    void setDevelopValue(Develop id, int value);
    double developValue(Develop id) const;
    superccd::EditParams currentEditParams() const;
    void setTemperatureKelvin(int kelvin);
    void setCurrentScene(superccd::SceneImagePtr scene, const QString &inputPath);

    void updateControls(bool busy);
    void updatePreviewDisplay(bool preserveViewport = true);
    void showStatus(const QString &message);
    QRect currentPreviewVisibleRect() const;
    void pushExposureToolsFromCache();
    superccd::SrChannelMode currentSrChannelMode() const;
    superccd::SrBlendFormula currentSrBlendFormula() const;
    void updateBlendFormulaUi();
    void updateTransitionCurve();
    ConversionSettings currentSettings() const;
    void applyParameterSettings(const ConversionSettings &settings);
    void loadPreset(const QString &name);
    QJsonObject collectCurrentStateAsJson() const;
    void applyJsonPreset(const QJsonObject &data);
    void refreshPresetCombo();
    void markPresetModified();
    void queueAutoPreview();
    void applyWhiteBalancePickerSample();
    QPointF previewCanvasPosition(QObject *watched, const QPointF &position) const;
    // Switches the preview between fitting the window and 100%, which keeps
    // the point at canvasPosition under the pointer.
    void togglePreviewFitZoom(const QPointF &canvasPosition);
    bool hasCurrentPreview() const;
    bool convertOneFile(const QString &inputPath,
                        const QString &outputFolder,
                        const ConversionSettings &settings,
                        QString &error);
    void loadImageSettingsForCurrentFile();
    void saveImageSettingsForCurrentFile();
    void scheduleImageSettingsSave();
    void flushPendingImageSettingsSave();

    QListWidget *m_fileList;
    QLineEdit *m_outputFolder;
    QButtonGroup *m_channelModeGroup = nullptr;
    QPushButton *m_channelMergedButton = nullptr;
    QPushButton *m_channelSButton = nullptr;
    QPushButton *m_channelRButton = nullptr;
    QLabel *m_activeChannelBanner = nullptr;
    QPushButton *m_resetChannelButton = nullptr;
    QGroupBox *m_transitionGroup = nullptr;
    QComboBox *m_srBlendFormulaCombo = nullptr;
    QWidget *m_smoothCurveParamsWidget = nullptr;
    QWidget *m_s7BlendParamsWidget = nullptr;
    QSlider *m_rTransitionStartSlider;
    QSlider *m_rTransitionDelaySlider;
    QSlider *m_rTransitionSmoothnessSlider;
    QSlider *m_rMixStrengthSlider;
    QSlider *m_s7MixSlider = nullptr;
    QSlider *m_s7GammaSlider = nullptr;
    QSlider *m_s7PowerSlider = nullptr;
    QSlider *m_rExposureSlider;
    QSlider *m_rRedGainSlider;
    QSlider *m_rBlueGainSlider;
    QSlider *m_rLumaNoiseReductionSlider;
    QSlider *m_chromaNoiseReductionSlider;
    QSlider *m_previewZoomSlider;
    QPushButton *m_whiteBalancePickerButton;
    QComboBox *m_previewRotationCombo;
    QWidget *m_previewMethodRow;
    QRadioButton *m_previewMethodReconstructionButton;
    QRadioButton *m_previewMethodAmazeButton;
    QButtonGroup *m_previewMethodGroup;
    QCheckBox *m_correctPreviewOutliersCheckBox;
    QCheckBox *m_autoPreviewCheckBox;
    QCheckBox *m_showExposureToolsCheckBox;
    ExposureToolsWindow *m_exposureToolsWindow;
    QWidget *m_previewWindow;
    QVBoxLayout *m_previewWindowLayout = nullptr;
    QWidget *m_previewDockHost = nullptr;
    QVBoxLayout *m_previewDockLayout = nullptr;
    QWidget *m_previewPoppedOutBanner = nullptr;
    bool m_previewDocked = true;
    QPushButton *m_dockPreviewButton = nullptr;
    QScrollArea *m_previewScrollArea;
    PreviewCanvas *m_previewLabel;
    QPushButton *m_showPreviewButton;
    QPushButton *m_previewButton;
    QPushButton *m_exportPreviewButton;
    QPushButton *m_convertCurrentButton;
    QPushButton *m_convertAllButton;
    QWidget *m_f200RafRow = nullptr;
    QPushButton *m_exportRafButton;
    QPushButton *m_exportAllRafButton;
    QCheckBox *m_exportPlaneImagesCheckBox;
    QCheckBox *m_nativeSuperCcdExportCheckBox;
    QComboBox *m_presetCombo;
    QPushButton *m_savePresetButton;
    QPushButton *m_resetPresetButton;
    PresetManager *m_presetManager;
    ImageSettingsManager *m_imageSettingsManager;
    bool m_presetComboGuard = false;
    bool m_presetModified = false;
    QJsonObject m_loadedPresetData;
    QLabel *m_statusLabel;
    QTimer *m_statusClearTimer;
    QTimer *m_autoPreviewTimer;
    QTimer *m_exposureScopeTimer;
    QTimer *m_settingsSaveTimer;
    bool m_settingsSavePending = false;
    QString m_pendingSettingsFolder;
    QString m_pendingSettingsFilename;
    QJsonObject m_pendingSettingsJson;
    superccd::SceneImagePtr m_scopeScene;
    superccd::EditParams m_scopeParams;
    QSpinBox *m_rTransitionStartSpinBox;
    QSpinBox *m_rTransitionDelaySpinBox;
    QSpinBox *m_rTransitionSmoothnessSpinBox;
    QSpinBox *m_rMixStrengthSpinBox;
    QDoubleSpinBox *m_s7MixSpinBox = nullptr;
    QDoubleSpinBox *m_s7GammaSpinBox = nullptr;
    QDoubleSpinBox *m_s7PowerSpinBox = nullptr;
    QDoubleSpinBox *m_rExposureSpinBox;
    QDoubleSpinBox *m_rRedGainSpinBox;
    QDoubleSpinBox *m_rBlueGainSpinBox;
    QSpinBox *m_rLumaNoiseReductionSpinBox;
    QSpinBox *m_chromaNoiseReductionSpinBox;
    QSlider *m_lumaNoiseReductionSlider = nullptr;
    // F200EXR dead pixels (hidden unless an F200EXR file is selected).
    QWidget *m_f200DefectsSection = nullptr;
    QCheckBox *m_removeDefectsCheckBox = nullptr;
    QPushButton *m_markDefectButton = nullptr;
    QPushButton *m_learnDefectsButton = nullptr;
    QPushButton *m_clearDefectsButton = nullptr;
    void markDefectAt(const QPointF &canvasPosition);
    void updateImageControls();
    QSpinBox *m_lumaNoiseReductionSpinBox = nullptr;
    TransitionCurveWidget *m_transitionCurveWidget;
    QSpinBox *m_previewZoomSpinBox;
    std::array<DevelopControl, static_cast<size_t>(Develop::Count)> m_developControls;
    std::array<ChannelDevelopState, 3> m_channelDevelop;
    superccd::SrChannelMode m_activeChannelMode = superccd::SrChannelMode::Merged;
    QSlider *m_temperatureSlider = nullptr;
    QSpinBox *m_temperatureSpinBox = nullptr;
    QPushButton *m_temperatureAsShotButton = nullptr;
    int m_temperatureKelvin = 0; // 0 keeps the white balance as shot
    QCheckBox *m_reconstructCheckBox = nullptr;
    QString m_reconstructToolTip;
    superccd::SceneImagePtr m_scene;
    superccd::SceneImagePtr m_mergedScene;
    superccd::SceneImagePtr m_sScene;
    superccd::SceneImagePtr m_rScene;
    QImage m_adjustedDisplayImage;
    bool m_previewDragging = false;
    QPoint m_lastPreviewDragPos;
    QString m_lastPreviewedInputPath;
    bool m_busy = false;
    SuperCCDProcessor m_processor;
};

#endif // MAINWINDOW_H
