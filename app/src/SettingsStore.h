#pragma once

#include <XvMedia/XvSettings.h>

#include <QJsonObject>
#include <QString>

#include <vector>

QJsonObject toJson(const XvOutputSettings &settings);
XvOutputSettings fromJson(const QJsonObject &json);

// The user's own presets, one JSON file for all
class PresetStore {
public:
    explicit PresetStore(const QString &file = {}); // default: in the folder for settings

    const std::vector<XvPreset> &presets() const { return m_presets; }
    bool save(const QString &name, const XvOutputSettings &settings); // replaces one of the same name
    void remove(const QString &id);

private:
    bool write() const;
    QString m_file;
    std::vector<XvPreset> m_presets;
};
