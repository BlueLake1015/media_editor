#pragma once

#include <XvMedia/XvMediaInfo.h>
#include <XvMedia/XvRawVideo.h>
#include <XvMedia/XvSettings.h>

#include <QAbstractListModel>
#include <QImage>
#include <QListView>

// A file, or an entry of an archive or disc, with everything that is set for it alone
struct Source {
    enum class State { Reading, Ready, Unreadable, Waiting, Running, Done, Failed, Cancelled };

    int id = 0;
    QString url;   // file name or address
    QString title; // what the list shows
    State state = State::Reading;
    XvMediaInfo info;
    QImage thumbnail;
    XvEdit edit;
    std::vector<int> tracks; // empty: chosen automatically
    QString textEncoding;    // of subtitles, see XvInput
    XvRawVideo raw;          // what the pictures of a raw video are like, once it is known
    QStringList sounds;      // microphones and the like that are recorded together with it
    bool minimize = false;   // the window while this is recorded
    double progress = 0;
    QString message; // error, warning or result
    QString output;  // the finished file

    bool isReadable() const { return state != State::Reading && state != State::Unreadable; }
    bool isRaw() const { return XvIsRawVideo(url.toStdString()) && (state == State::Reading || state == State::Unreadable || info.raw); }
    // For the library
    QString address() const { return raw.isSet() ? QString::fromStdString(XvRawVideoUrl(url.toStdString(), raw)) : url; }
    const XvTrack *video() const { return info.best(XvTrackType::Video); }
};

class SourceModel : public QAbstractListModel {
    Q_OBJECT
public:
    using QAbstractListModel::QAbstractListModel;

    int rowCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : int(m_sources.size()); }
    QVariant data(const QModelIndex &index, int role) const override;
    Qt::ItemFlags flags(const QModelIndex &index) const override;
    // Moving rows with the mouse
    Qt::DropActions supportedDropActions() const override { return Qt::MoveAction; }
    QStringList mimeTypes() const override;
    QMimeData *mimeData(const QModelIndexList &indexes) const override;
    bool dropMimeData(const QMimeData *data, Qt::DropAction action, int row, int column, const QModelIndex &parent) override;

    int add(const QString &url, const QString &title, int row = -1); // returns the id
    void remove(const QList<int> &rows);
    void move(int from, int to);

    const QList<Source> &sources() const { return m_sources; }
    int rowOf(int id) const;
    const Source *find(int id) const;
    template <class Change>
    void change(int id, Change change)
    {
        const int row = rowOf(id);
        if (row < 0)
            return;
        change(m_sources[row]);
        emit dataChanged(index(row), index(row));
    }

signals:
    void filesDropped(const QStringList &urls);

private:
    QList<Source> m_sources;
    int m_nextId = 1;
};

class SourceView : public QListView {
    Q_OBJECT
public:
    explicit SourceView(SourceModel *model, QWidget *parent = nullptr);
    QList<int> selectedRows() const; // ascending
    int currentId() const;

signals:
    void currentSourceChanged(int id); // 0: none
    void removeRequested();
    void openRequested(int id); // double click on a finished file

protected:
    void paintEvent(QPaintEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private:
    SourceModel *m_model;
};

QString describe(const XvMediaInfo &info); // "1920 × 1080, 25 fps, h264, aac"
QStringList droppedUrls(const QMimeData *data);
