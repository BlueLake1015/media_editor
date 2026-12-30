#pragma once

#include "SourceList.h"

#include <QWidget>

class QLabel;
class QTreeWidget;

// The tracks of the chosen file, with check marks for those that are used
class TracksPanel : public QWidget {
    Q_OBJECT
public:
    explicit TracksPanel(QWidget *parent = nullptr);
    void setSource(const Source *source);

signals:
    void tracksChanged(const std::vector<int> &tracks); // empty: automatic

private:
    void read();

    QLabel *m_info;
    QTreeWidget *m_tree;
    int m_id = 0;
    XvMediaInfo m_media;
    bool m_updating = false;
};
