#pragma once

#include <XvMedia/XvMediaInfo.h>

#include <atomic>

#include <QImage>
#include <QObject>
#include <QThreadPool>

// Reads files in the background: what they contain and a small picture.
class MediaLoader : public QObject {
    Q_OBJECT
public:
    explicit MediaLoader(QObject *parent = nullptr);
    ~MediaLoader() override;

    void load(int id, const QString &url);

signals:
    void loaded(int id, const XvMediaInfo &info, const QImage &thumbnail);
    void failed(int id, const QString &url, const QString &error);
    void isList(int id, const std::vector<XvEntry> &entries); // an archive, a playlist or a disc

private:
    QThreadPool m_pool;
    std::atomic<bool> m_abort{false};
};

// Files in a folder and its subfolders that can be media, in natural order. A folder with a disc
// is one entry.
QStringList mediaFiles(const QStringList &paths);
QString mediaFilter(); // for file dialogs
QImage toImage(const struct XvImage &image, bool squarePixels);
