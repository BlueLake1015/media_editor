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
    QString bank() const;
    void chooseSoundFont(const QString &path);

signals:
    void tracksChanged(const std::vector<int> &tracks); // empty: automatic
    void encodingChanged(const QString &encoding, bool everywhere);
    void soundFontChosen(const QString &path); // empty: the included one

private:
    void read();
    void showSample();
    void showSoundFont();

    QLabel *m_info;
    QTreeWidget *m_tree;
    QWidget *m_text; // everything about the encoding of subtitles
    QComboBox *m_encoding;
    QLabel *m_sample;
    QString m_file; // for the sample; empty: there is none
    QWidget *m_midi; // everything about the sound bank for MIDI files
    QLabel *m_bank;
    int m_id = 0;
    XvMediaInfo m_media;
    bool m_updating = false;
};
