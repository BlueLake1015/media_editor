#include "MediaLoader.h"

#include <XvMedia/XvCapture.h>
#include <XvMedia/XvPreview.h>

#include <QCollator>
#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>

#include <algorithm>
#include <cmath>
#include <cstring>

// What VLC lists for its own dialogs, by the most usual first
static const char *const videoTypes = "mp4 mkv avi mov webm ts m2ts mts mpg mpeg vob wmv flv m4v 3gp 3g2 ogv ogm asf divx f4v mxf mpe m2v m1v mpv2 mp2v m2t trp tp "
                                      "rm rmvb dv dvr-ms wtv nsv nuv nut amv bik roq gxf mjpg mjpeg h264 264 h265 265 hevc av1 ivf y4m yuv nv12 i420 yv12 uyvy yuy2 rgb vro rec tod mod evo ps ty xesc tod mts";
static const char *const audioTypes = "mp3 m4a aac flac wav ogg opus wma ac3 eac3 dts mka oga aiff aif aifc ape alac amr au awb caf dsf dff mp2 mpa mpc oma ra ram "
                                      "s3m sid snd spx tak tta voc vqf w64 wv xm it mod mid midi kar rmi thd truehd mlp adts gsm mpga";
static const char *const otherTypes = "srt ass ssa vtt sub idx sup gif webp apng iso zip rar 7z m3u m3u8 pls xspf asx wpl cue";

static QStringList patterns(const char *types)
{
    QStringList out;
    for (const QString &t : QString::fromLatin1(types).split(QLatin1Char(' ')))
        out << QStringLiteral("*.") + t;
    return out;
}

QString mediaFilter()
{
    const auto line = [](const QString &name, const QStringList &types) { return name + QStringLiteral(" (") + types.join(QLatin1Char(' ')) + QLatin1Char(')'); };
    const QStringList video = patterns(videoTypes), audio = patterns(audioTypes), other = patterns(otherTypes);
    return QStringList{line(MediaLoader::tr("Media files"), video + audio + other), line(MediaLoader::tr("Video"), video), line(MediaLoader::tr("Audio"), audio),
                       line(MediaLoader::tr("Subtitles, animations, archives, disc images and playlists"), other), MediaLoader::tr("All files (*)")}
        .join(QStringLiteral(";;"));
}

QStringList mediaFiles(const QStringList &paths)
{
    QStringList out;
    for (const QString &path : paths) {
        if (!QFileInfo(path).isDir()) {
            out << path;
            continue;
        }
        const QDir dir(path);
        if (dir.exists(QStringLiteral("VIDEO_TS")) || dir.exists(QStringLiteral("BDMV")) || dir.exists(QStringLiteral("VIDEO_TS.IFO"))) {
            out << path;
            continue;
        }
        QStringList found;
        QDirIterator i(path, patterns(videoTypes) + patterns(audioTypes), QDir::Files, QDirIterator::Subdirectories);
        while (i.hasNext())
            found << i.next();
        QCollator order;
        order.setNumericMode(true);
        std::sort(found.begin(), found.end(), order);
        out << found;
    }
    return out;
}

QImage toImage(const XvImage &image, bool squarePixels)
{
    if (!image.isValid())
        return {};
    QImage out(image.width, image.height, QImage::Format_RGB32);
    for (int y = 0; y < image.height; ++y) {
        const uint8_t *from = image.rgba.data() + size_t(y) * size_t(image.width) * 4;
        auto *to = reinterpret_cast<QRgb *>(out.scanLine(y));
        for (int x = 0; x < image.width; ++x, from += 4)
            to[x] = qRgb(from[0], from[1], from[2]);
    }
    if (squarePixels && std::abs(image.pixelAspect - 1) > 0.001)
        out = out.scaled(int(std::lround(image.width * image.pixelAspect)), image.height, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    return out;
}

MediaLoader::MediaLoader(QObject *parent) : QObject(parent)
{
    qRegisterMetaType<XvMediaInfo>();
    qRegisterMetaType<std::vector<XvEntry>>();
    m_pool.setMaxThreadCount(4);
}

MediaLoader::~MediaLoader()
{
    m_abort = true;
    m_pool.clear();
    m_pool.waitForDone();
}

void MediaLoader::load(int id, const QString &url)
{
    m_pool.start([this, id, url, name = url.toStdString()] {
        XvMediaInfo info;
        std::string error;
        if (XvIsCapture(name)) { // the preview shows it, as most devices can only be opened once
            if (XvProbe(name, info, error, XvBackend::FFmpeg, &m_abort))
                emit loaded(id, info, {});
            else if (!m_abort)
                emit failed(id, url, QString::fromStdString(error));
            return;
        }
        // Lists are only looked for in what is not a film itself
        if (!XvProbe(name, info, error, XvBackend::FFmpeg, &m_abort)) {
            if (m_abort)
                return;
            if (const std::vector<XvEntry> entries = XvListEntries(name); !entries.empty()) {
                emit isList(id, entries);
                return;
            }
            if (!XvProbe(name, info, error, XvBackend::Auto, &m_abort)) {
                emit failed(id, url, QString::fromStdString(error));
                return;
            }
        }
        emit loaded(id, info, {});
        XvPreview preview;
        if (preview.open(info.url))
            // Not the first picture, which is often black
            if (const QImage image = toImage(preview.source(std::min(info.duration * 0.1, 30.0), 176, 100), false); !image.isNull())
                emit loaded(id, info, image);
    });
}
