#include "PreviewPanel.h"

#include "Icons.h"
#include "MediaLoader.h"
#include "Theme.h"

#include <QButtonGroup>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSlider>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

void PreviewWorker::close()
{
    std::lock_guard lock(m_mutex);
    m_preview.reset();
    m_url.clear();
}

void PreviewWorker::abort()
{
    std::lock_guard lock(m_mutex);
    if (m_preview)
        m_preview->abort();
}

void PreviewWorker::render(const PreviewRequest &r)
{
    if (r.serial != latest)
        return; // a newer one waits already
    if (!m_preview || m_url != r.url) {
        close();
        {
            std::lock_guard lock(m_mutex);
            m_preview = std::make_unique<XvPreview>();
        }
        m_url = r.url;
        if (!m_preview->open(r.url.toStdString())) {
            emit ready(r.serial, {}, QString::fromStdString(m_preview->error()));
            close();
            return;
        }
    }
    const XvImage image = r.source ? m_preview->source(r.time, r.room.width(), r.room.height()) : m_preview->result(r.time, r.edit, r.output);
    if (r.serial == latest)
        emit ready(r.serial, toImage(image, true), QString::fromStdString(m_preview->error()));
}

PreviewPanel::PreviewPanel(QWidget *parent)
    : QWidget(parent), m_canvas(new PreviewCanvas), m_play(new QToolButton), m_slider(new QSlider(Qt::Horizontal)), m_time(new QLabel), m_size(new QLabel),
      m_modes(new QButtonGroup(this)), m_worker(new PreviewWorker)
{
    qRegisterMetaType<PreviewRequest>();
    m_worker->moveToThread(&m_thread);
    connect(&m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(this, &PreviewPanel::requested, m_worker, &PreviewWorker::render);
    connect(this, &PreviewPanel::closeWanted, m_worker, &PreviewWorker::close);
    connect(m_worker, &PreviewWorker::ready, this, [this](int serial, const QImage &image, const QString &error) {
        if (serial != m_serial)
            return;
        m_picture = image;
        if (m_live && !image.isNull()) {
            emit pictureShown(m_id, image);
            m_delay.start(50); // the next one
        }
        if (image.isNull())
            m_canvas->showMessage(error);
        else if (m_mode == Crop)
            m_canvas->showSource(image, {m_track.width, m_track.height}, m_edit.crop);
        else
            m_canvas->showResult(image, m_edit.logo);
    });
    m_thread.start();

    auto *bar = new QHBoxLayout;
    bar->setContentsMargins(10, 8, 10, 0);
    bar->setSpacing(6);
    for (const auto &[mode, text] : {std::pair(Result, tr("Result")), std::pair(Crop, tr("Crop"))}) {
        auto *b = new QPushButton(text);
        b->setCheckable(true);
        b->setChecked(mode == m_mode);
        b->setFocusPolicy(Qt::TabFocus);
        m_modes->addButton(b, mode);
        bar->addWidget(b);
    }
    bar->addStretch();
    m_size->setObjectName(QStringLiteral("hint"));
    bar->addWidget(m_size);

    auto *bottom = new QHBoxLayout;
    bottom->setContentsMargins(12, 0, 12, 10);
    bottom->setSpacing(12);
    m_slider->setRange(0, 1000);
    m_time->setObjectName(QStringLiteral("hint"));
    m_play->setIcon(icon(Icon::Start));
    m_play->setToolTip(tr("Listen"));
    m_play->setAccessibleName(tr("Listen"));
    bottom->addWidget(m_play);
    bottom->addWidget(m_slider, 1);
    bottom->addWidget(m_time);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);
    layout->addLayout(bar);
    layout->addWidget(m_canvas, 1);
    layout->addLayout(bottom);

    connect(m_modes, &QButtonGroup::idClicked, this, [this](int mode) { setMode(Mode(mode)); });
    connect(m_slider, &QSlider::valueChanged, this, [this] {
        updateTime();
        m_delay.start(m_hasSound ? 150 : 30);
    });
    connect(m_play, &QToolButton::clicked, this, &PreviewPanel::playOrPause);
    connect(&m_watch, &QTimer::timeout, this, &PreviewPanel::followPlayer);
    connect(m_canvas, &PreviewCanvas::cropChanged, this, &PreviewPanel::cropChanged);
    connect(m_canvas, &PreviewCanvas::logoChanged, this, &PreviewPanel::logoChanged);
    m_delay.setSingleShot(true);
    connect(&m_delay, &QTimer::timeout, this, &PreviewPanel::send);
    setSource(nullptr, {});
}

PreviewPanel::~PreviewPanel()
{
    m_worker->latest = -1;
    m_worker->abort();
    m_thread.quit();
    m_thread.wait();
}

void PreviewPanel::setMode(Mode mode)
{
    m_mode = mode;
    m_modes->button(mode)->setChecked(true);
    refresh();
}

void PreviewPanel::setSource(const Source *source, const XvOutputSettings &output)
{
    const int id = source ? source->id : 0;
    const bool other = id != m_id;
    m_id = id;
    if (other)
        stopPlaying();
    if (other && m_live) { // the light of a camera goes out
        m_worker->latest = ++m_serial;
        emit closeWanted();
    }
    m_hasVideo = m_hasSound = m_live = false;
    m_output = output;
    if (source && source->isReadable()) {
        m_url = source->address();
        m_edit = source->edit;
        if (const XvTrack *v = source->video()) {
            m_track = *v;
            m_hasVideo = true;
        }
        m_live = source->info.live;
        m_hasSound = !m_hasVideo && !m_live && source->info.best(XvTrackType::Audio);
        if (other || m_duration != source->info.duration) {
            m_duration = source->info.duration;
            const QSignalBlocker blocker(m_slider);
            m_slider->setRange(0, std::max(1, int(m_duration * 1000)));
            m_slider->setValue(m_hasSound ? 0 : int(std::min(m_duration * 0.1, 30.0) * 1000)); // the first picture is often black
        }
    } else if (other) {
        m_duration = 0;
    }
    if (other)
        m_picture = {};
    m_play->setVisible(m_hasSound);
    m_slider->setEnabled((m_hasVideo || m_hasSound) && m_duration > 0);
    m_slider->setPageStep(int(std::max(1000.0, m_duration * 50)));
    m_slider->setSingleStep(m_hasSound ? 5000 : m_hasVideo && m_track.frameRate > 0 ? int(std::lround(1000 / m_track.frameRate)) : 40);
    for (QAbstractButton *b : m_modes->buttons())
        b->setEnabled(m_hasVideo);
    updateTime();
    if (!source)
        m_canvas->showMessage(tr("Choose a file to see it here"));
    else if (source->state == Source::State::Reading)
        m_canvas->showMessage(tr("Reading…"));
    else if (source->state == Source::State::Unreadable)
        m_canvas->showMessage(source->message);
    else if (m_hasSound)
        m_canvas->showMessage(source->title);
    else if (m_live && !m_hasVideo)
        m_canvas->showMessage(tr("%1\n\nPress Start to record").arg(source->title));
    else if (!m_hasVideo)
        m_canvas->showMessage(tr("This file has no video"));
    refresh();
}

void PreviewPanel::setRecording(bool recording)
{
    m_recording = recording;
    if (!recording) {
        refresh();
        return;
    }
    m_delay.stop();
    m_worker->latest = ++m_serial;
    m_worker->abort();
    // The device has to be free before the recording opens it
    QMetaObject::invokeMethod(m_worker, &PreviewWorker::close, Qt::BlockingQueuedConnection);
}

void PreviewPanel::showRecorded(int id, const QImage &image)
{
    if (id != m_id || image.isNull())
        return;
    m_picture = image;
    m_canvas->showResult(image, {}); // the logo is in it already
}

void PreviewPanel::updateTime()
{
    if (m_live) {
        m_time->setText(tr("Live"));
        return;
    }
    // Without a known end, for example internet radio, the slider cannot tell the time
    const double now = m_hasSound && m_duration <= 0 && m_player ? m_player->position() : m_slider->value() / 1000.0;
    m_time->setText(m_hasVideo || m_hasSound ? formatTime(now, true) + (m_duration > 0 ? QStringLiteral(" / ") + formatTime(m_duration, true) : QString()) : QString());
}

void PreviewPanel::playOrPause()
{
    if (!m_hasSound)
        return;
    if (m_player && m_player->state() == XvPlayer::State::Playing) {
        m_player->pause();
    } else {
        if (!m_player) {
            std::vector<std::string> options;
            if (const QString output = qEnvironmentVariable("XV_AUDIO_OUTPUT"); !output.isEmpty())
                options.push_back("--aout=" + output.toStdString()); // "adummy" for the tests
            m_player = std::make_unique<XvPlayer>(options);
        }
        if (m_player->state() != XvPlayer::State::Paused) {
            m_player->open(m_url.toStdString());
            m_player->seek(m_slider->value() / 1000.0);
        }
        m_player->play();
    }
    m_watch.start(100);
    followPlayer();
}

void PreviewPanel::followPlayer()
{
    const XvPlayer::State state = m_player ? m_player->state() : XvPlayer::State::Stopped;
    const bool playing = state == XvPlayer::State::Playing;
    m_play->setIcon(icon(playing ? Icon::Pause : Icon::Start));
    m_play->setToolTip(playing ? tr("Pause") : tr("Listen"));
    if (state == XvPlayer::State::Failed)
        m_canvas->showMessage(QString::fromStdString(m_player->error()));
    if (!playing && state != XvPlayer::State::Paused)
        m_watch.stop();
    if (!m_slider->isSliderDown() && !m_delay.isActive()) { // it is being moved otherwise
        const QSignalBlocker blocker(m_slider);
        m_slider->setValue(state == XvPlayer::State::Failed || !m_player ? 0 : int(m_player->position() * 1000));
    }
    updateTime();
}

void PreviewPanel::stopPlaying()
{
    if (!m_player || m_player->state() == XvPlayer::State::Stopped)
        return;
    m_player->stop();
    followPlayer();
}

void PreviewPanel::refresh()
{
    m_size->clear();
    if (!m_hasVideo)
        return;
    if (m_mode == Crop) {
        m_canvas->setPixelAspect(m_track.pixelAspect);
        m_canvas->setCrop(m_edit.crop);
        const int w = m_edit.crop.isSet() ? m_edit.crop.width : m_track.width, h = m_edit.crop.isSet() ? m_edit.crop.height : m_track.height;
        m_size->setText(tr("%1 × %2 of %3 × %4").arg(w).arg(h).arg(m_track.width).arg(m_track.height));
    } else if (m_output.video.encoder == XvCopy) {
        m_size->setText(tr("Video is copied without changes"));
    } else if (m_output.video.encoder == XvNone) {
        m_size->setText(tr("The result has no video"));
    } else {
        const XvPictureSize s = XvResultSize(m_track, m_edit, m_output);
        m_size->setText(tr("%1 × %2").arg(s.width).arg(s.height));
        m_canvas->setLogo(m_edit.logo);
    }
    m_delay.start(40); // several changes at once make one picture
}

void PreviewPanel::send()
{
    if (m_hasSound && m_player && (m_player->state() == XvPlayer::State::Playing || m_player->state() == XvPlayer::State::Paused))
        m_player->seek(m_slider->value() / 1000.0);
    if (!m_hasVideo || (m_live && m_recording))
        return;
    if (m_live && (!isVisible() || window()->isMinimized())) { // nobody looks
        emit closeWanted();
        m_delay.start(500);
        return;
    }
    PreviewRequest r;
    r.serial = ++m_serial;
    m_worker->latest = m_serial;
    r.url = m_url;
    r.time = m_slider->value() / 1000.0;
    r.source = m_mode == Crop || m_output.video.encoder == XvCopy || m_output.video.encoder == XvNone;
    r.edit = m_edit;
    r.edit.logo = {}; // is drawn by the canvas, where it can be moved
    if (m_output.video.encoder == XvCopy || m_output.video.encoder == XvNone)
        m_edit.logo = {};
    r.output = m_output;
    r.room = m_canvas->size() * m_canvas->devicePixelRatioF();
    emit requested(r);
}
