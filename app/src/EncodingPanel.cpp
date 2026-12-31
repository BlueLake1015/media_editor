#include "EncodingPanel.h"

#include <XvMedia/XvRawVideo.h>

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QScrollArea>
#include <QSlider>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

static QLabel *heading(const QString &text)
{
    auto *l = new QLabel(text);
    l->setObjectName(QStringLiteral("heading"));
    return l;
}

static QFormLayout *form()
{
    auto *f = new QFormLayout;
    f->setContentsMargins(0, 0, 0, 0);
    f->setHorizontalSpacing(12);
    f->setVerticalSpacing(7);
    f->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    return f;
}

static QSpinBox *number(int max, int min, const QString &special, const QString &unit = {})
{
    auto *s = new QSpinBox;
    s->setRange(min, max);
    s->setSpecialValueText(special);
    s->setSuffix(unit);
    s->setKeyboardTracking(false);
    return s;
}

static void fill(QComboBox *box, const std::vector<XvChoice> &choices, const QString &automatic, const std::string &current)
{
    box->clear();
    box->addItem(automatic, QString());
    for (const XvChoice &c : choices)
        box->addItem(QString::fromStdString(c.label), QString::fromStdString(c.value));
    int i = box->findData(QString::fromStdString(current));
    if (i < 0) { // from a preset or an older version
        box->addItem(QString::fromStdString(current), QString::fromStdString(current));
        i = box->count() - 1;
    }
    box->setCurrentIndex(i);
}

static std::vector<XvChoice> same(const std::vector<std::string> &values)
{
    std::vector<XvChoice> out;
    for (const std::string &v : values)
        out.push_back({v, v});
    return out;
}

static std::string text(const QComboBox *box) { return box->currentData().toString().toStdString(); }

// Selects a number; one that is not in the list is added
static void select(QComboBox *box, double value, const QString &label)
{
    for (int i = 0; i < box->count(); ++i)
        if (std::abs(box->itemData(i).toDouble() - value) < 0.0005) {
            box->setCurrentIndex(i);
            return;
        }
    box->addItem(label, value);
    box->setCurrentIndex(box->count() - 1);
}

EncodingPanel::EncodingPanel(QWidget *parent)
    : QWidget(parent), m_all(new QCheckBox(tr("Also show rare formats and codecs"))), m_container(new QComboBox), m_video(form()), m_advanced(form()),
      m_audio(form()), m_videoEncoder(new QComboBox), m_rateControl(new QComboBox), m_speed(new QComboBox), m_tune(new QComboBox), m_profile(new QComboBox),
      m_level(new QComboBox), m_pixelFormat(new QComboBox), m_frameRate(new QComboBox), m_size(new QComboBox), m_deinterlace(new QComboBox),
      m_quality(new QSlider(Qt::Horizontal)), m_qualityText(new QLabel), m_qualityRow(new QWidget), m_bitrate(number(800000, 0, tr("automatic"), tr(" kbit/s"))),
      m_maxBitrate(number(800000, 0, tr("no limit"), tr(" kbit/s"))), m_gop(number(1000, 0, tr("automatic"), tr(" frames"))), m_bFrames(number(16, -1, tr("automatic"))),
      m_refFrames(number(16, -1, tr("automatic"))), m_twoPass(new QCheckBox(tr("Two passes: slower, hits the size better"))), m_videoOptions(new QLineEdit),
      m_more(new QToolButton), m_advancedBox(new QWidget), m_audioEncoder(new QComboBox), m_audioRateControl(new QComboBox), m_audioBitrate(new QComboBox),
      m_sampleRate(new QComboBox), m_channels(new QComboBox), m_sampleFormat(new QComboBox), m_audioQuality(new QDoubleSpinBox), m_audioOptions(new QLineEdit),
      m_subtitles(new QCheckBox(tr("Subtitles"))), m_chapters(new QCheckBox(tr("Chapters"))), m_metadata(new QCheckBox(tr("Title and other information"))),
      m_muxerOptions(new QLineEdit)
{
    m_rateControl->addItem(tr("Constant quality"), int(XvRateControl::Quality));
    m_rateControl->addItem(tr("Average bit rate"), int(XvRateControl::Bitrate));
    m_audioRateControl->addItem(tr("Bit rate"), int(XvRateControl::Bitrate));
    m_audioRateControl->addItem(tr("Constant quality"), int(XvRateControl::Quality));
    m_frameRate->addItem(tr("As the source"), 0.0);
    for (const double r : {23.976, 24.0, 25.0, 29.97, 30.0, 48.0, 50.0, 59.94, 60.0, 120.0, 15.0, 10.0, 1.0})
        m_frameRate->addItem(tr("%1 fps").arg(QLocale().toString(r, 'g', 5)), r);
    m_size->addItem(tr("As the source"), QSize());
    for (const QSize s : {QSize(7680, 4320), QSize(3840, 2160), QSize(2560, 1440), QSize(1920, 1080), QSize(1280, 720), QSize(854, 480), QSize(640, 360)})
        m_size->addItem(tr("Up to %1 × %2").arg(s.width()).arg(s.height()), s);
    m_deinterlace->addItem(tr("If necessary"), int(XvDeinterlace::Auto));
    m_deinterlace->addItem(tr("Never"), int(XvDeinterlace::Off));
    m_deinterlace->addItem(tr("Always"), int(XvDeinterlace::On));
    m_audioBitrate->addItem(tr("Automatic"), 0);
    for (const int r : {32, 48, 64, 96, 128, 160, 192, 224, 256, 320, 384, 448, 512, 640})
        m_audioBitrate->addItem(tr("%1 kbit/s").arg(r), r);
    m_channels->addItem(tr("As the source"), 0);
    for (const auto &[name, n] : {std::pair(tr("Mono"), 1), std::pair(tr("Stereo"), 2), std::pair(tr("5.1"), 6), std::pair(tr("7.1"), 8)})
        m_channels->addItem(name, n);
    m_audioQuality->setKeyboardTracking(false);
    m_videoOptions->setPlaceholderText(tr("name=value:name=value"));
    m_audioOptions->setPlaceholderText(tr("name=value:name=value"));
    m_muxerOptions->setPlaceholderText(tr("name=value:name=value"));
    for (QLineEdit *e : {m_videoOptions, m_audioOptions})
        e->setToolTip(tr("Options of the encoder in the notation of FFmpeg, for example x264-params=keyint=48"));

    auto *qualityLayout = new QHBoxLayout(m_qualityRow);
    qualityLayout->setContentsMargins(0, 0, 0, 0);
    qualityLayout->addWidget(m_quality, 1);
    m_qualityText->setMinimumWidth(36);
    m_qualityText->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    qualityLayout->addWidget(m_qualityText);

    auto *content = new QWidget;
    auto *column = new QVBoxLayout(content);
    column->setContentsMargins(14, 12, 14, 12);
    column->setSpacing(8);
    column->addWidget(heading(tr("Container")));
    column->addWidget(m_container);
    column->addWidget(m_all);
    column->addSpacing(8);

    column->addWidget(heading(tr("Video")));
    m_video->addRow(tr("Encoder"), m_videoEncoder);
    m_video->addRow(tr("Control"), m_rateControl);
    m_video->addRow(tr("Quality"), m_qualityRow);
    m_video->addRow(tr("Bit rate"), m_bitrate);
    m_video->addRow(QString(), m_twoPass);
    m_video->addRow(tr("Speed"), m_speed);
    m_video->addRow(tr("Profile"), m_profile);
    m_video->addRow(tr("Size"), m_size);
    m_video->addRow(tr("Frame rate"), m_frameRate);
    column->addLayout(m_video);
    m_more->setText(tr("More video settings"));
    m_more->setCheckable(true);
    m_more->setArrowType(Qt::RightArrow);
    m_more->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    column->addWidget(m_more);
    m_advancedBox->setLayout(m_advanced);
    m_advancedBox->setVisible(false);
    m_advanced->addRow(tr("Tune for"), m_tune);
    m_advanced->addRow(tr("Level"), m_level);
    m_advanced->addRow(tr("Pixel format"), m_pixelFormat);
    m_advanced->addRow(tr("Peak bit rate"), m_maxBitrate);
    m_advanced->addRow(tr("Key frame every"), m_gop);
    m_advanced->addRow(tr("B-frames"), m_bFrames);
    m_advanced->addRow(tr("Reference frames"), m_refFrames);
    m_advanced->addRow(tr("Deinterlace"), m_deinterlace);
    m_advanced->addRow(tr("Options"), m_videoOptions);
    column->addWidget(m_advancedBox);
    column->addSpacing(8);

    column->addWidget(heading(tr("Audio")));
    m_audio->addRow(tr("Encoder"), m_audioEncoder);
    m_audio->addRow(tr("Control"), m_audioRateControl);
    m_audio->addRow(tr("Bit rate"), m_audioBitrate);
    m_audio->addRow(tr("Quality"), m_audioQuality);
    m_audio->addRow(tr("Sample rate"), m_sampleRate);
    m_audio->addRow(tr("Channels"), m_channels);
    m_audio->addRow(tr("Sample format"), m_sampleFormat);
    m_audio->addRow(tr("Options"), m_audioOptions);
    column->addLayout(m_audio);
    column->addSpacing(8);

    column->addWidget(heading(tr("Take over from the source")));
    column->addWidget(m_subtitles);
    column->addWidget(m_chapters);
    column->addWidget(m_metadata);
    auto *muxer = form();
    muxer->addRow(tr("Container options"), m_muxerOptions);
    column->addLayout(muxer);
    column->addStretch();

    auto *scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidget(content);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(scroll);

    // The list boxes may be narrower than their longest entry
    for (QComboBox *box : content->findChildren<QComboBox *>()) {
        box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        box->setMinimumContentsLength(12);
        box->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        box->setMaxVisibleItems(18);
        box->setFocusPolicy(Qt::StrongFocus);
    }

    connect(m_more, &QToolButton::toggled, this, [this](bool on) {
        m_more->setArrowType(on ? Qt::DownArrow : Qt::RightArrow);
        m_advancedBox->setVisible(on);
    });
    connect(m_all, &QCheckBox::toggled, this, [this] {
        m_updating = true;
        fillContainers();
        fillEncoders();
        m_updating = false;
    });
    connect(m_container, &QComboBox::activated, this, [this] {
        if (m_settings.container == "yuv") // it knows more pixel formats than others
            m_settings.video.pixelFormat.clear();
        m_settings.container = text(m_container);
        m_settings.muxerOptions.clear(); // of the old one
        // Encoders that the new container has not got are replaced by its usual ones
        const XvContainerInfo *c = XvCatalog::container(m_settings.container);
        const auto offered = [&](XvTrackType type, const std::string &id) {
            if (id == XvCopy)
                return true;
            const std::vector<XvEncoderInfo> list = XvCatalog::encoders(type, m_settings.container, m_all->isChecked());
            return std::any_of(list.begin(), list.end(), [&](const XvEncoderInfo &e) { return e.id == id; });
        };
        m_updating = true;
        if (c && !offered(XvTrackType::Video, m_settings.video.encoder))
            setVideoEncoder(c->video ? c->videoEncoders.front() : XvNone);
        if (c && !offered(XvTrackType::Audio, m_settings.audio.encoder))
            setAudioEncoder(c->audio ? c->audioEncoders.front() : XvNone);
        m_updating = false;
        show();
        edited();
    });
    connect(m_videoEncoder, &QComboBox::activated, this, [this] {
        setVideoEncoder(text(m_videoEncoder));
        show();
        edited();
    });
    connect(m_audioEncoder, &QComboBox::activated, this, [this] {
        setAudioEncoder(text(m_audioEncoder));
        show();
        edited();
    });

    // Everything else only changes one value
    const auto combo = [this](QComboBox *box, auto change) {
        connect(box, &QComboBox::activated, this, [this, box, change] {
            change(box);
            show();
            edited();
        });
    };
    combo(m_rateControl, [this](QComboBox *b) { m_settings.video.rateControl = XvRateControl(b->currentData().toInt()); });
    combo(m_speed, [this](QComboBox *b) { m_settings.video.speed = text(b); });
    combo(m_tune, [this](QComboBox *b) { m_settings.video.tune = text(b); });
    combo(m_profile, [this](QComboBox *b) { m_settings.video.profile = text(b); });
    combo(m_level, [this](QComboBox *b) { m_settings.video.level = text(b); });
    combo(m_pixelFormat, [this](QComboBox *b) { m_settings.video.pixelFormat = text(b); });
    combo(m_frameRate, [this](QComboBox *b) { m_settings.video.frameRate = b->currentData().toDouble(); });
    combo(m_size, [this](QComboBox *b) {
        const QSize s = b->currentData().toSize();
        m_settings.video.size = {std::max(0, s.width()), std::max(0, s.height()), XvFit::Fit, false};
        m_settings.video.displayAspect = 0;
    });
    combo(m_deinterlace, [this](QComboBox *b) { m_settings.video.deinterlace = XvDeinterlace(b->currentData().toInt()); });
    combo(m_audioRateControl, [this](QComboBox *b) { m_settings.audio.rateControl = XvRateControl(b->currentData().toInt()); });
    combo(m_audioBitrate, [this](QComboBox *b) { m_settings.audio.bitrate = b->currentData().toInt(); });
    combo(m_sampleRate, [this](QComboBox *b) { m_settings.audio.sampleRate = b->currentData().toInt(); });
    combo(m_channels, [this](QComboBox *b) { m_settings.audio.channels = b->currentData().toInt(); });
    combo(m_sampleFormat, [this](QComboBox *b) { m_settings.audio.sampleFormat = text(b); });

    const auto spin = [this](QSpinBox *box, int &value) {
        connect(box, &QSpinBox::valueChanged, this, [this, &value](int v) {
            if (m_updating)
                return;
            value = v;
            edited();
        });
    };
    spin(m_bitrate, m_settings.video.bitrate);
    spin(m_maxBitrate, m_settings.video.maxBitrate);
    spin(m_gop, m_settings.video.gop);
    spin(m_bFrames, m_settings.video.bFrames);
    spin(m_refFrames, m_settings.video.refFrames);
    connect(m_quality, &QSlider::valueChanged, this, [this](int v) {
        const XvEncoderInfo *e = XvCatalog::encoder(m_settings.video.encoder);
        if (m_updating || !e)
            return;
        m_settings.video.quality = v;
        m_qualityText->setText(QString::number(v));
        edited();
    });
    connect(m_audioQuality, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        if (m_updating)
            return;
        m_settings.audio.quality = v;
        edited();
    });
    const auto check = [this](QCheckBox *box, bool &value) {
        connect(box, &QCheckBox::toggled, this, [this, &value](bool on) {
            if (m_updating)
                return;
            value = on;
            edited();
        });
    };
    check(m_twoPass, m_settings.video.twoPass);
    check(m_subtitles, m_settings.subtitles);
    check(m_chapters, m_settings.chapters);
    check(m_metadata, m_settings.metadata);
    for (const auto &[edit, value] : {std::pair(m_videoOptions, &m_settings.video.options), std::pair(m_audioOptions, &m_settings.audio.options),
                                      std::pair(m_muxerOptions, &m_settings.muxerOptions)})
        connect(edit, &QLineEdit::editingFinished, this, [this, edit = edit, value = value] {
            if (*value == edit->text().trimmed().toStdString())
                return;
            *value = edit->text().trimmed().toStdString();
            edited();
        });
    show();
}

void EncodingPanel::setSettings(const XvOutputSettings &settings)
{
    m_settings = settings;
    // A preset for a rare format has to be visible
    if (const XvContainerInfo *c = XvCatalog::container(settings.container); c && !c->common)
        m_all->setChecked(true);
    show();
}

void EncodingPanel::edited()
{
    if (!m_updating)
        emit changed(m_settings);
}

// What one encoder calls "medium" means nothing to another one
void EncodingPanel::setVideoEncoder(const std::string &id)
{
    XvVideoSettings &v = m_settings.video;
    XvVideoSettings fresh;
    fresh.encoder = id;
    fresh.rateControl = v.rateControl;
    fresh.bitrate = v.bitrate;
    fresh.maxBitrate = v.maxBitrate;
    fresh.bufferSize = v.bufferSize;
    fresh.twoPass = v.twoPass;
    fresh.frameRate = v.frameRate;
    fresh.gop = v.gop;
    fresh.size = v.size;
    fresh.displayAspect = v.displayAspect;
    fresh.deinterlace = v.deinterlace;
    if (const XvEncoderInfo *e = XvCatalog::encoder(id)) {
        if (!e->hasQuality && e->hasBitrate)
            fresh.rateControl = XvRateControl::Bitrate;
        else if (e->hasQuality && !e->hasBitrate)
            fresh.rateControl = XvRateControl::Quality;
    }
    v = fresh;
}

void EncodingPanel::setAudioEncoder(const std::string &id)
{
    XvAudioSettings &a = m_settings.audio;
    XvAudioSettings fresh;
    fresh.encoder = id;
    fresh.channels = a.channels;
    fresh.sampleRate = a.sampleRate;
    if (const XvEncoderInfo *e = XvCatalog::encoder(id); e && e->hasBitrate && !e->lossless)
        fresh.bitrate = a.bitrate;
    a = fresh;
}

void EncodingPanel::fillContainers()
{
    m_container->clear();
    const std::vector<XvContainerInfo> list = XvCatalog::containers(m_all->isChecked());
    for (const XvContainerInfo &c : list)
        m_container->addItem(QString::fromStdString(c.label), QString::fromStdString(c.id));
    m_container->setCurrentIndex(m_container->findData(QString::fromStdString(m_settings.container)));
}

void EncodingPanel::fillEncoders()
{
    const XvContainerInfo *c = XvCatalog::container(m_settings.container);
    for (const auto &[box, type, current] : {std::tuple(m_videoEncoder, XvTrackType::Video, m_settings.video.encoder), std::tuple(m_audioEncoder, XvTrackType::Audio, m_settings.audio.encoder)}) {
        const bool video = type == XvTrackType::Video;
        box->clear();
        for (const XvEncoderInfo &e : XvCatalog::encoders(type, m_settings.container, m_all->isChecked()))
            box->addItem(QString::fromStdString(e.label), QString::fromStdString(e.id));
        if (c && (video ? c->video : c->audio))
            box->addItem(tr("Copy without encoding"), QString::fromStdString(XvCopy));
        box->addItem(video ? tr("No video") : tr("No sound"), QString::fromStdString(XvNone));
        int i = box->findData(QString::fromStdString(current));
        if (i < 0) {
            const XvEncoderInfo *e = XvCatalog::encoder(current);
            box->addItem(QString::fromStdString(e ? e->label : current), QString::fromStdString(current));
            i = box->count() - 1;
        }
        box->setCurrentIndex(i);
    }
}

void EncodingPanel::show()
{
    m_updating = true;
    fillContainers();
    fillEncoders();
    showVideo();
    showAudio();
    m_subtitles->setChecked(m_settings.subtitles);
    m_chapters->setChecked(m_settings.chapters);
    m_metadata->setChecked(m_settings.metadata);
    m_muxerOptions->setText(QString::fromStdString(m_settings.muxerOptions));
    const XvContainerInfo *c = XvCatalog::container(m_settings.container);
    m_subtitles->setEnabled(c && c->subtitles);
    m_updating = false;
}

void EncodingPanel::showVideo()
{
    const XvVideoSettings &v = m_settings.video;
    const XvEncoderInfo *e = XvCatalog::encoder(v.encoder); // nullptr: copy or none
    const bool quality = e && e->hasQuality && (v.rateControl == XvRateControl::Quality || !e->hasBitrate);
    const bool bitrate = e && e->hasBitrate && !quality;
    m_video->setRowVisible(m_rateControl, e && e->hasQuality && e->hasBitrate);
    m_video->setRowVisible(m_qualityRow, quality);
    m_video->setRowVisible(m_bitrate, bitrate);
    m_video->setRowVisible(m_twoPass, bitrate && e->twoPass);
    m_video->setRowVisible(m_speed, e && !e->speeds.empty());
    m_video->setRowVisible(m_profile, e && !e->profiles.empty());
    m_video->setRowVisible(m_size, e);
    m_video->setRowVisible(m_frameRate, e);
    m_more->setVisible(e);
    m_advancedBox->setVisible(e && m_more->isChecked());
    if (!e)
        return;
    m_rateControl->setCurrentIndex(m_rateControl->findData(int(v.rateControl)));
    if (quality) {
        m_quality->setRange(int(e->qualityMin), int(e->qualityMax));
        // To the right is always better
        m_quality->setInvertedAppearance(e->lowerIsBetter);
        m_quality->setInvertedControls(e->lowerIsBetter);
        m_quality->setValue(int(std::lround(v.quality < e->qualityMin ? e->qualityDefault : v.quality)));
        m_qualityText->setText(QString::number(m_quality->value()));
        if (auto *label = qobject_cast<QLabel *>(m_video->labelForField(m_qualityRow)))
            label->setText(tr("Quality (%1)").arg(QString::fromStdString(e->qualityLabel)));
        m_quality->setToolTip(e->lowerIsBetter ? tr("Smaller numbers are better and make larger files. Usual: %1").arg(e->qualityDefault)
                                               : tr("Larger numbers are better and make larger files. Usual: %1").arg(e->qualityDefault));
    }
    m_bitrate->setValue(v.bitrate);
    m_twoPass->setChecked(v.twoPass);

    const auto defaultOf = [](const std::vector<XvChoice> &choices, const std::string &value) {
        for (const XvChoice &c : choices)
            if (c.value == value)
                return tr("Usual (%1)").arg(QString::fromStdString(c.label));
        return tr("Automatic");
    };
    fill(m_speed, e->speeds, defaultOf(e->speeds, e->speedDefault), v.speed);
    fill(m_profile, e->profiles, tr("Automatic"), v.profile);
    fill(m_tune, e->tunes, tr("Nothing special"), v.tune);
    fill(m_level, same(e->levels), tr("Automatic"), v.level);
    std::vector<XvChoice> formats = same(e->pixelFormats);
    if (m_settings.container == "yuv") {
        formats = XvRawFormats();
        std::erase_if(formats, [](const XvChoice &c) { return c.value == "yv12"; }); // FFmpeg only reads it
    }
    fill(m_pixelFormat, formats, m_settings.container == "yuv" ? tr("As the source") : tr("Automatic"), v.pixelFormat);
    select(m_frameRate, v.frameRate, tr("%1 fps").arg(QLocale().toString(v.frameRate, 'g', 5)));

    while (m_size->count() > 8)
        m_size->removeItem(8);
    const QSize size(v.size.width, v.size.height);
    int row = v.size.isSet() ? -1 : 0;
    for (int i = 1; i < m_size->count(); ++i)
        if (v.size.fit == XvFit::Fit && !v.size.enlarge && m_size->itemData(i).toSize() == size)
            row = i;
    if (row < 0) {
        m_size->addItem(size.height() == 0  ? tr("%1 wide").arg(size.width())
                            : size.width() == 0 ? tr("%1 high").arg(size.height())
                                                : tr("%1 × %2").arg(size.width()).arg(size.height()), size);
        row = m_size->count() - 1;
    }
    m_size->setCurrentIndex(row);

    m_advanced->setRowVisible(m_tune, !e->tunes.empty());
    m_advanced->setRowVisible(m_level, !e->levels.empty());
    m_advanced->setRowVisible(m_pixelFormat, formats.size() > 1);
    m_advanced->setRowVisible(m_maxBitrate, e->hasBitrate);
    for (QSpinBox *b : {m_gop, m_bFrames, m_refFrames})
        m_advanced->setRowVisible(b, e->gopControl);
    m_maxBitrate->setValue(v.maxBitrate);
    m_gop->setValue(v.gop);
    m_bFrames->setValue(v.bFrames);
    m_refFrames->setValue(v.refFrames);
    m_deinterlace->setCurrentIndex(m_deinterlace->findData(int(v.deinterlace)));
    m_videoOptions->setText(QString::fromStdString(v.options));
}

void EncodingPanel::showAudio()
{
    const XvAudioSettings &a = m_settings.audio;
    const XvEncoderInfo *e = XvCatalog::encoder(a.encoder);
    const bool quality = e && e->hasQuality && (a.rateControl == XvRateControl::Quality || !e->hasBitrate);
    m_audio->setRowVisible(m_audioRateControl, e && e->hasQuality && e->hasBitrate);
    m_audio->setRowVisible(m_audioBitrate, e && e->hasBitrate && !quality);
    m_audio->setRowVisible(m_audioQuality, quality);
    m_audio->setRowVisible(m_sampleRate, e);
    m_audio->setRowVisible(m_channels, e);
    m_audio->setRowVisible(m_sampleFormat, e && e->sampleFormats.size() > 1);
    m_audio->setRowVisible(m_audioOptions, e);
    if (!e)
        return;
    m_audioRateControl->setCurrentIndex(m_audioRateControl->findData(int(a.rateControl)));
    select(m_audioBitrate, a.bitrate, tr("%1 kbit/s").arg(a.bitrate));
    if (quality) {
        m_audioQuality->setRange(e->qualityMin, e->qualityMax);
        m_audioQuality->setDecimals(e->id == "libvorbis" ? 1 : 0);
        m_audioQuality->setValue(a.quality < e->qualityMin ? e->qualityDefault : a.quality);
        m_audioQuality->setToolTip(e->lowerIsBetter ? tr("Smaller numbers are better") : tr("Larger numbers are better"));
    }
    m_sampleRate->clear();
    m_sampleRate->addItem(tr("As the source"), 0);
    for (const int r : {8000, 11025, 16000, 22050, 32000, 44100, 48000, 88200, 96000, 192000})
        if (e->sampleRates.empty() || std::find(e->sampleRates.begin(), e->sampleRates.end(), r) != e->sampleRates.end())
            m_sampleRate->addItem(tr("%1 kHz").arg(QLocale().toString(r / 1000.0, 'g', 6)), r);
    select(m_sampleRate, a.sampleRate, tr("%1 Hz").arg(a.sampleRate));
    select(m_channels, a.channels, QString::number(a.channels));
    std::vector<XvChoice> formats;
    for (const std::string &f : e->sampleFormats)
        formats.push_back({f, f == "s16" ? tr("16 bit").toStdString() : f == "s32" ? tr("24 bit").toStdString() : f == "flt" ? tr("32 bit float").toStdString() : f});
    fill(m_sampleFormat, formats, tr("As the source"), a.sampleFormat);
    m_audioOptions->setText(QString::fromStdString(a.options));
}
