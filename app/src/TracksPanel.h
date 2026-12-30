#pragma once

#include "SourceList.h"

#include <QWidget>

class QComboBox;
class QLabel;
class QTreeWidget;

// The tracks of the chosen file, with check marks for those that are used
class TracksPanel : public QWidget {
    Q_OBJECT
public:
    explicit TracksPanel(QWidget *parent = nullptr);
    void setSource(const Source *source);

    // Also used by the tests
    QComboBox *encoding() const { return m_encoding; }
    QString sample() const;

signals:
    void tracksChanged(const std::vector<int> &tracks); // empty: automatic
    void encodingChanged(const QString &encoding, bool everywhere);

private:
    void read();
    void showSample();

    QLabel *m_info;
    QTreeWidget *m_tree;
    QWidget *m_text; // everything about the encoding of subtitles
    QComboBox *m_encoding;
    QLabel *m_sample;
    QString m_file; // for the sample; empty: there is none
    int m_id = 0;
    XvMediaInfo m_media;
    bool m_updating = false;
};
