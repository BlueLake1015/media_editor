#pragma once

#include <XvMedia/XvCatalog.h>

#include <QWidget>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QFormLayout;
class QGroupBox;
class QLabel;
class QLineEdit;
class QSlider;
class QSpinBox;
class QToolButton;

// Container, encoders and all their parameters
class EncodingPanel : public QWidget {
    Q_OBJECT
public:
    explicit EncodingPanel(QWidget *parent = nullptr);

    void setSettings(const XvOutputSettings &settings);
    const XvOutputSettings &settings() const { return m_settings; }

signals:
    void changed(const XvOutputSettings &settings);

private:
    void show();      // m_settings in the controls
    void showVideo();
    void showAudio();
    void edited();
    void fillContainers();
    void fillEncoders();
    void setVideoEncoder(const std::string &id);
    void setAudioEncoder(const std::string &id);

    XvOutputSettings m_settings;
    bool m_updating = false;

    QCheckBox *m_all;
    QComboBox *m_container;

    QFormLayout *m_video, *m_advanced, *m_audio;
    QComboBox *m_videoEncoder, *m_rateControl, *m_speed, *m_tune, *m_profile, *m_level, *m_pixelFormat, *m_frameRate, *m_size, *m_deinterlace;
    QSlider *m_quality;
    QLabel *m_qualityText;
    QWidget *m_qualityRow;
    QSpinBox *m_bitrate, *m_maxBitrate, *m_gop, *m_bFrames, *m_refFrames;
    QCheckBox *m_twoPass;
    QLineEdit *m_videoOptions;
    QToolButton *m_more;
    QWidget *m_advancedBox;

    QComboBox *m_audioEncoder, *m_audioRateControl, *m_audioBitrate, *m_sampleRate, *m_channels, *m_sampleFormat;
    QDoubleSpinBox *m_audioQuality;
    QLineEdit *m_audioOptions;

    QCheckBox *m_subtitles, *m_chapters, *m_metadata;
    QLineEdit *m_muxerOptions;
};
