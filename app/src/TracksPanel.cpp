#include "TracksPanel.h"

#include "Theme.h"

#include <XvMedia/XvCatalog.h>
#include <XvMedia/XvMidi.h>

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QPushButton>
#include <QSpinBox>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>

// What is used if nothing is chosen
static std::vector<int> automatic(const XvMediaInfo &info)
{
    std::vector<int> out;
    const XvTrack *video = info.best(XvTrackType::Video);
    for (const XvTrack &t : info.tracks)
        if (t.type == XvTrackType::Video ? &t == video : t.type != XvTrackType::Other && t.decodable)
            out.push_back(t.index);
    return out;
}

static QString describe(const XvTrack &t)
{
    QStringList parts{QString::fromStdString(t.codec)};
    if (t.coverArt) {
        parts << QObject::tr("cover, is taken over into music files");
    } else if (t.type == XvTrackType::Video) {
        parts << QStringLiteral("%1 × %2").arg(t.width).arg(t.height);
        if (t.frameRate > 0)
            parts << QObject::tr("%1 fps").arg(QLocale().toString(t.frameRate, 'g', 5));
        if (t.bitDepth > 8)
            parts << QObject::tr("%1 bit").arg(t.bitDepth);
        if (t.hdr)
            parts << QObject::tr("HDR");
        if (t.interlaced)
            parts << QObject::tr("interlaced");
    } else if (t.type == XvTrackType::Audio) {
        parts << QObject::tr("%1 kHz").arg(QLocale().toString(t.sampleRate / 1000.0, 'g', 6)) << QString::fromStdString(t.channelLayout);
    }
    if (t.bitRate > 0)
        parts << QObject::tr("%1 kbit/s").arg(t.bitRate / 1000);
    if (!t.decodable)
        parts << QObject::tr("cannot be decoded");
    return parts.join(QStringLiteral(", "));
}

TracksPanel::TracksPanel(QWidget *parent) : QWidget(parent), m_info(new QLabel), m_tree(new QTreeWidget), m_text(new QWidget), m_encoding(new QComboBox), m_sample(new QLabel),
      m_midi(new QWidget), m_bank(new QLabel), m_raw(new QWidget), m_rawWidth(new QSpinBox), m_rawHeight(new QSpinBox), m_rawFormat(new QComboBox),
      m_rawFrameRate(new QDoubleSpinBox), m_rawNote(new QLabel)
{
    m_info->setWordWrap(true);
    m_info->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_tree->setHeaderHidden(true);
    m_tree->setRootIsDecorated(false);
    m_tree->setIndentation(0);
    m_tree->setSelectionMode(QAbstractItemView::NoSelection);
    m_tree->setWordWrap(true);
    m_tree->setFocusPolicy(Qt::StrongFocus);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(10);
    layout->addWidget(m_info);
    layout->addWidget(m_tree, 1);

    auto *heading = new QLabel(tr("Text encoding of the subtitles"));
    heading->setObjectName(QStringLiteral("heading"));
    m_encoding->addItem(tr("Automatic (UTF-8, else Western European)"), QString());
    for (const XvChoice &c : XvCatalog::textEncodings())
        m_encoding->addItem(QString::fromStdString(c.label), QString::fromStdString(c.value));
    m_encoding->setToolTip(tr("Only for old files whose letters are wrong. New ones are in UTF-8."));
    m_sample->setObjectName(QStringLiteral("sample"));
    m_sample->setStyleSheet(QStringLiteral("#sample { background: #15171a; border: 1px solid #2f333a; border-radius: 4px; padding: 8px; }"));
    m_sample->setWordWrap(true);
    m_sample->setTextFormat(Qt::PlainText);
    auto *all = new QPushButton(tr("Use this encoding for all files"));
    auto *text = new QVBoxLayout(m_text);
    text->setContentsMargins(0, 0, 0, 0);
    text->setSpacing(8);
    text->addWidget(heading);
    text->addWidget(m_encoding);
    text->addWidget(m_sample);
    text->addWidget(all);
    layout->addWidget(m_text);
    connect(m_encoding, &QComboBox::currentIndexChanged, this, [this] {
        if (m_updating)
            return;
        showSample();
        emit encodingChanged(m_encoding->currentData().toString(), false);
    });
    connect(all, &QPushButton::clicked, this, [this] { emit encodingChanged(m_encoding->currentData().toString(), true); });
    connect(m_tree, &QTreeWidget::itemChanged, this, [this] {
        if (!m_updating)
            read();
    });

    auto *title = new QLabel(tr("Sound bank for MIDI files"));
    title->setObjectName(QStringLiteral("heading"));
    m_bank->setWordWrap(true);
    m_bank->setTextFormat(Qt::PlainText);
    auto *note = new QLabel(tr("A MIDI file contains notes. The instruments come from a sound bank (SoundFont, .sf2 or .sf3)."));
    note->setObjectName(QStringLiteral("hint"));
    note->setWordWrap(true);
    auto *choose = new QPushButton(tr("Choose…"));
    auto *included = new QPushButton(tr("Use the included one"));
    auto *buttons = new QHBoxLayout;
    buttons->setSpacing(8);
    buttons->addWidget(choose);
    buttons->addWidget(included);
    auto *midi = new QVBoxLayout(m_midi);
    midi->setContentsMargins(0, 0, 0, 0);
    midi->setSpacing(8);
    midi->addWidget(title);
    midi->addWidget(m_bank);
    midi->addLayout(buttons);
    midi->addWidget(note);
    layout->addWidget(m_midi);
    connect(choose, &QPushButton::clicked, this, [this] {
        const QString file = QFileDialog::getOpenFileName(this, tr("Sound bank for MIDI files"), QFileInfo(QString::fromStdString(XvSoundFont())).path(),
                                                          tr("Sound banks (*.sf2 *.sf3)") + QStringLiteral(";;") + tr("All files (*)"));
        if (!file.isEmpty())
            chooseSoundFont(file);
    });
    connect(included, &QPushButton::clicked, this, [this] { chooseSoundFont({}); });
    buildRaw();
    layout->addWidget(m_raw);
    setSource(nullptr);
}

void TracksPanel::buildRaw()
{
    auto *heading = new QLabel(tr("Raw video"));
    heading->setObjectName(QStringLiteral("heading"));
    for (QSpinBox *b : {m_rawWidth, m_rawHeight}) {
        b->setRange(0, 16384);
        b->setSpecialValueText(tr("unknown"));
        b->setKeyboardTracking(false); // not while a number is being written
    }
    m_rawWidth->setAccessibleName(tr("Width"));
    m_rawHeight->setAccessibleName(tr("Height"));
    for (const XvChoice &c : XvRawFormats())
        m_rawFormat->addItem(QString::fromStdString(c.label), QString::fromStdString(c.value));
    m_rawFormat->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_rawFrameRate->setRange(1, 1000);
    m_rawFrameRate->setDecimals(3);
    m_rawFrameRate->setSuffix(tr(" fps"));
    m_rawFrameRate->setKeyboardTracking(false);
    auto *size = new QHBoxLayout;
    size->setSpacing(6);
    size->addWidget(m_rawWidth, 1);
    size->addWidget(new QLabel(QStringLiteral("×")));
    size->addWidget(m_rawHeight, 1);
    auto *form = new QFormLayout;
    form->setHorizontalSpacing(12);
    form->setVerticalSpacing(8);
    form->addRow(tr("Size"), size);
    form->addRow(tr("Pixel format"), m_rawFormat);
    form->addRow(tr("Frame rate"), m_rawFrameRate);
    m_rawNote->setObjectName(QStringLiteral("hint"));
    m_rawNote->setWordWrap(true);
    auto *all = new QPushButton(tr("Use this for all raw videos"));
    auto *box = new QVBoxLayout(m_raw);
    box->setContentsMargins(0, 0, 0, 0);
    box->setSpacing(8);
    box->addWidget(heading);
    box->addLayout(form);
    box->addWidget(m_rawNote);
    box->addWidget(all);
    const auto changed = [this] {
        // Only one of both numbers makes no picture yet
        if (!m_updating && rawVideo().isSet())
            emit rawVideoChanged(rawVideo(), false);
    };
    connect(m_rawWidth, &QSpinBox::valueChanged, this, changed);
    connect(m_rawHeight, &QSpinBox::valueChanged, this, changed);
    connect(m_rawFormat, &QComboBox::currentIndexChanged, this, changed);
    connect(m_rawFrameRate, &QDoubleSpinBox::valueChanged, this, changed);
    connect(all, &QPushButton::clicked, this, [this] {
        if (rawVideo().isSet())
            emit rawVideoChanged(rawVideo(), true);
    });
}

XvRawVideo TracksPanel::rawVideo() const
{
    return {m_rawWidth->value(), m_rawHeight->value(), m_rawFormat->currentData().toString().toStdString(), m_rawFrameRate->value()};
}

QString TracksPanel::rawNote() const { return m_rawNote->text(); }

void TracksPanel::showRaw(const Source &source)
{
    const bool same = m_rawShown == source.id;
    m_rawShown = source.id;
    if (source.raw.isSet() || !same) { // what somebody is writing stays
        m_rawWidth->setValue(source.raw.width);
        m_rawHeight->setValue(source.raw.height);
        const QString format = QString::fromStdString(source.raw.pixelFormat);
        if (m_rawFormat->findData(format) < 0)
            m_rawFormat->addItem(format, format);
        m_rawFormat->setCurrentIndex(m_rawFormat->findData(format));
        m_rawFrameRate->setValue(source.raw.frameRate);
    }
    const qint64 bytes = XvRawPictureBytes(source.raw), size = QFileInfo(source.url).size();
    if (bytes > 0 && size > 0 && size % bytes != 0)
        m_rawNote->setText(tr("The size of the file does not fit: %n picture(s) and a part of another one. Something is probably wrong.", nullptr, int(size / bytes)));
    else if (bytes > 0 && size > 0)
        m_rawNote->setText(tr("%n picture(s). The file itself does not tell all this. If the picture looks wrong, try other values.", nullptr, int(size / bytes)));
    else
        m_rawNote->setText(tr("The file does not tell how large its pictures are, and it could not be found out. Enter it here."));
    m_raw->show();
}

void TracksPanel::chooseSoundFont(const QString &path)
{
    if (!path.isEmpty() && !XvIsSoundFont(path.toStdString())) {
        m_bank->setText(tr("%1 is no sound bank.").arg(QFileInfo(path).fileName()));
        return;
    }
    XvSetSoundFont(path.toStdString());
    showSoundFont();
    emit soundFontChosen(path);
}

void TracksPanel::showSoundFont()
{
    const QString file = QString::fromStdString(XvSoundFont());
    m_bank->setText(file.isEmpty() ? tr("None was found") : QFileInfo(file).completeBaseName());
    m_bank->setToolTip(file);
}

QString TracksPanel::bank() const { return m_bank->text(); }

void TracksPanel::setSource(const Source *source)
{
    m_updating = true;
    m_tree->clear();
    m_id = source ? source->id : 0;
    m_file.clear();
    m_text->hide();
    m_midi->hide();
    if (source && source->isRaw())
        showRaw(*source);
    else
        m_raw->hide();
    if (!source || !source->isReadable()) {
        m_info->setText(!source ? tr("Choose a file to see its tracks.") : source->state == Source::State::Reading ? tr("Reading…") : source->message);
        m_updating = false;
        return;
    }
    m_media = source->info;
    QStringList lines{QStringLiteral("<b>%1</b>").arg(source->title.toHtmlEscaped())};
    QStringList facts;
    if (!m_media.containerName.empty())
        facts << QString::fromStdString(m_media.containerName);
    if (m_media.duration > 0)
        facts << formatTime(m_media.duration);
    if (m_media.size > 0)
        facts << formatSize(m_media.size);
    if (m_media.bitRate > 0)
        facts << tr("%1 kbit/s").arg(m_media.bitRate / 1000);
    if (m_media.backend == XvBackend::LibVlc)
        facts << tr("opened with libVLC");
    lines << facts.join(QStringLiteral(" · ")).toHtmlEscaped();
    if (!m_media.chapters.empty())
        lines << tr("%n chapter(s)", nullptr, int(m_media.chapters.size()));
    m_info->setText(lines.join(QStringLiteral("<br>")));

    if (std::any_of(m_media.tracks.begin(), m_media.tracks.end(), [](const XvTrack &t) { return t.plainText; })) {
        m_encoding->setCurrentIndex(std::max(0, m_encoding->findData(source->textEncoding)));
        // Reading a film only for this would take too long
        if (m_media.tracks.size() == 1 && m_media.backend == XvBackend::FFmpeg && !source->url.contains(QStringLiteral("://")))
            m_file = source->url;
        m_text->show();
        showSample();
    }

    if (m_media.midi) {
        showSoundFont();
        m_midi->show();
    }

    const std::vector<int> used = source->tracks.empty() ? automatic(m_media) : source->tracks;
    for (const auto &[type, name] : {std::pair(XvTrackType::Video, tr("Video")), std::pair(XvTrackType::Audio, tr("Audio")), std::pair(XvTrackType::Subtitle, tr("Subtitles"))}) {
        int number = 0;
        for (const XvTrack &t : m_media.tracks) {
            if (t.type != type)
                continue;
            QString title = QStringLiteral("%1 %2").arg(name).arg(++number);
            if (!t.language.empty())
                title += QStringLiteral(" · ") + QString::fromStdString(t.language);
            if (!t.title.empty())
                title += QStringLiteral(" · ") + QString::fromStdString(t.title);
            auto *i = new QTreeWidgetItem(m_tree, {title + QStringLiteral("\n") + describe(t)});
            i->setData(0, Qt::UserRole, t.index);
            i->setToolTip(0, QString::fromStdString(t.codecName));
            if (t.coverArt)
                i->setFlags(Qt::ItemIsEnabled);
            else
                i->setCheckState(0, std::find(used.begin(), used.end(), t.index) != used.end() ? Qt::Checked : Qt::Unchecked);
        }
    }
    m_updating = false;
}

void TracksPanel::showSample()
{
    const QString text = m_file.isEmpty() ? QString() : QString::fromStdString(XvSubtitleSample(m_file.toStdString(), m_encoding->currentData().toString().toStdString()));
    m_sample->setText(text);
    m_sample->setVisible(!text.isEmpty());
}

QString TracksPanel::sample() const { return m_sample->text(); }

void TracksPanel::read()
{
    std::vector<int> chosen;
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i)
        if (m_tree->topLevelItem(i)->data(0, Qt::CheckStateRole).toInt() == Qt::Checked)
            chosen.push_back(m_tree->topLevelItem(i)->data(0, Qt::UserRole).toInt());
    if (chosen.empty()) { // a file without tracks makes no sense: remove it instead
        emit tracksChanged({});
        return;
    }
    std::vector<int> usual = automatic(m_media);
    std::vector<int> sorted = chosen;
    std::sort(sorted.begin(), sorted.end());
    std::sort(usual.begin(), usual.end());
    emit tracksChanged(sorted == usual ? std::vector<int>() : chosen);
}
