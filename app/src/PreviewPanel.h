#pragma once

#include "PreviewCanvas.h"
#include "SourceList.h"

#include <XvMedia/XvPlayer.h>
#include <XvMedia/XvPreview.h>

#include <QThread>
#include <QTimer>

#include <atomic>
#include <mutex>

class QButtonGroup;
class QLabel;
class QPushButton;
class QSlider;
class QToolButton;

struct PreviewRequest {
    int serial = 0;
    QString url;
    double time = 0;
    bool source = true; // or the result
    XvEdit edit;
    XvOutputSettings output;
    QSize room; // for the source picture
};

// Makes the pictures in its own thread. Only the latest request counts.
class PreviewWorker : public QObject {
    Q_OBJECT
public:
    std::atomic<int> latest{0};
    void abort(); // from another thread: gives up waiting for a device

public slots:
    void render(const PreviewRequest &request);
    void close(); // so that somebody else can open the device

signals:
    void ready(int serial, const QImage &image, const QString &error);

private:
    QString m_url;
    std::mutex m_mutex; // m_preview is set and reset
    std::unique_ptr<XvPreview> m_preview;
};

// The picture of the chosen file with a time slider. Files without a picture can be listened to.
class PreviewPanel : public QWidget {
    Q_OBJECT
public:
    enum Mode { Crop, Result };

    explicit PreviewPanel(QWidget *parent = nullptr);
    ~PreviewPanel() override;

    void setSource(const Source *source, const XvOutputSettings &output); // nullptr: none
    void setMode(Mode mode);
    void setCropAspect(double aspect) { m_canvas->setCropAspect(aspect); }
    PreviewCanvas *canvas() const { return m_canvas; }
    void stopPlaying();
    // While devices are recorded the preview must not use them; it shows what is recorded instead
    void setRecording(bool recording);
    void showRecorded(int id, const QImage &image);
    // For tests
    QImage picture() const { return m_picture; }
    QToolButton *playButton() const { return m_play; }
    QSlider *slider() const { return m_slider; }
    XvPlayer *player() const { return m_player.get(); }

signals:
    void cropChanged(const XvCrop &crop);
    void logoChanged(const XvLogo &logo);
    void requested(const PreviewRequest &request); // to the worker
    void closeWanted();                            // to the worker
    void pictureShown(int id, const QImage &image); // of a device, for the list

private:
    void refresh();
    void send();
    void updateTime();
    void playOrPause();
    void followPlayer();

    PreviewCanvas *m_canvas;
    QToolButton *m_play;
    QSlider *m_slider;
    QLabel *m_time, *m_size;
    QButtonGroup *m_modes;
    QThread m_thread;
    PreviewWorker *m_worker;
    QTimer m_delay, m_watch;
    std::unique_ptr<XvPlayer> m_player; // made when it is needed
    Mode m_mode = Result;
    int m_serial = 0;

    int m_id = 0;
    QString m_url;
    double m_duration = 0;
    XvTrack m_track;
    bool m_hasVideo = false, m_hasSound = false; // sound: and no video
    bool m_live = false, m_recording = false;
    XvEdit m_edit;
    XvOutputSettings m_output;
    QImage m_picture;
};
