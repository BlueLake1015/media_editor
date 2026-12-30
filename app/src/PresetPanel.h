#pragma once

#include "SettingsStore.h"

#include <QWidget>

class QLabel;
class QLineEdit;
class QTreeWidget;
class QTreeWidgetItem;

// The predefined formats and the user's own ones
class PresetPanel : public QWidget {
    Q_OBJECT
public:
    explicit PresetPanel(QWidget *parent = nullptr);

    void setSettings(const XvOutputSettings &settings); // marks the preset with these settings
    void choose(const QString &id);
    QString current() const { return m_current; }
    QString currentName() const; // "MP4, H.264" or "MP4, H.264 (changed)"

signals:
    void chosen(const XvOutputSettings &settings);

private:
    void fill();
    void filter(const QString &text);
    void savePreset();
    const XvPreset *find(const QString &id) const;
    QTreeWidgetItem *itemOf(const QString &id) const;
    void describeCurrent();

    PresetStore m_store;
    QLineEdit *m_search;
    QTreeWidget *m_tree;
    QLabel *m_description;
    QString m_current;
    XvOutputSettings m_settings;
};
