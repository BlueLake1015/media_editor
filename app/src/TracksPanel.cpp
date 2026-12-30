#include "TracksPanel.h"

#include "Theme.h"

#include <XvMedia/XvCatalog.h>

#include <QComboBox>
#include <QLabel>
#include <QLocale>
#include <QPushButton>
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

TracksPanel::TracksPanel(QWidget *parent) : QWidget(parent), m_info(new QLabel), m_tree(new QTreeWidget), m_text(new QWidget), m_encoding(new QComboBox), m_sample(new QLabel)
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
    setSource(nullptr);
}

void TracksPanel::setSource(const Source *source)
{
    m_updating = true;
    m_tree->clear();
    m_id = source ? source->id : 0;
    m_file.clear();
    m_text->hide();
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
