#include "SettingsStore.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>

// Reads or writes all fields through the same list, so that none can be forgotten on one side
namespace {

struct Writer {
    QJsonObject json;
    void field(const char *name, const std::string &v) { json[QLatin1String(name)] = QString::fromStdString(v); }
    void field(const char *name, int v) { json[QLatin1String(name)] = v; }
    void field(const char *name, double v) { json[QLatin1String(name)] = v; }
    void field(const char *name, bool v) { json[QLatin1String(name)] = v; }
    template <class E>
        requires std::is_enum_v<E>
    void field(const char *name, E v) { json[QLatin1String(name)] = int(v); }
    template <class T>
    void group(const char *name, T &v)
    {
        Writer w;
        visit(w, v);
        json[QLatin1String(name)] = w.json;
    }
};

struct Reader {
    QJsonObject json;
    void field(const char *name, std::string &v) { v = json[QLatin1String(name)].toString(QString::fromStdString(v)).toStdString(); }
    void field(const char *name, int &v) { v = json[QLatin1String(name)].toInt(v); }
    void field(const char *name, double &v) { v = json[QLatin1String(name)].toDouble(v); }
    void field(const char *name, bool &v) { v = json[QLatin1String(name)].toBool(v); }
    template <class E>
        requires std::is_enum_v<E>
    void field(const char *name, E &v) { v = E(json[QLatin1String(name)].toInt(int(v))); }
    template <class T>
    void group(const char *name, T &v)
    {
        Reader r{json[QLatin1String(name)].toObject()};
        visit(r, v);
    }
};

template <class A>
void visit(A &a, XvSize &s)
{
    a.field("width", s.width);
    a.field("height", s.height);
    a.field("fit", s.fit);
    a.field("enlarge", s.enlarge);
}

template <class A>
void visit(A &a, XvVideoSettings &v)
{
    a.field("encoder", v.encoder);
    a.field("rateControl", v.rateControl);
    a.field("quality", v.quality);
    a.field("bitrate", v.bitrate);
    a.field("maxBitrate", v.maxBitrate);
    a.field("bufferSize", v.bufferSize);
    a.field("twoPass", v.twoPass);
    a.field("speed", v.speed);
    a.field("tune", v.tune);
    a.field("profile", v.profile);
    a.field("level", v.level);
    a.field("pixelFormat", v.pixelFormat);
    a.field("frameRate", v.frameRate);
    a.field("gop", v.gop);
    a.field("bFrames", v.bFrames);
    a.field("refFrames", v.refFrames);
    a.group("size", v.size);
    a.field("displayAspect", v.displayAspect);
    a.field("deinterlace", v.deinterlace);
    a.field("options", v.options);
}

template <class A>
void visit(A &a, XvAudioSettings &v)
{
    a.field("encoder", v.encoder);
    a.field("rateControl", v.rateControl);
    a.field("quality", v.quality);
    a.field("bitrate", v.bitrate);
    a.field("sampleRate", v.sampleRate);
    a.field("channels", v.channels);
    a.field("sampleFormat", v.sampleFormat);
    a.field("options", v.options);
}

template <class A>
void visit(A &a, XvOutputSettings &o)
{
    a.field("container", o.container);
    a.group("video", o.video);
    a.group("audio", o.audio);
    a.field("subtitles", o.subtitles);
    a.field("chapters", o.chapters);
    a.field("metadata", o.metadata);
    a.field("muxerOptions", o.muxerOptions);
}

} // namespace

QJsonObject toJson(const XvOutputSettings &settings)
{
    XvOutputSettings copy = settings;
    Writer w;
    visit(w, copy);
    return w.json;
}

XvOutputSettings fromJson(const QJsonObject &json)
{
    XvOutputSettings settings;
    Reader r{json};
    visit(r, settings);
    return settings;
}

PresetStore::PresetStore(const QString &file)
    : m_file(file.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + QStringLiteral("/presets.json") : file)
{
    QFile f(m_file);
    if (!f.open(QIODevice::ReadOnly))
        return;
    for (const QJsonValue &v : QJsonDocument::fromJson(f.readAll()).array()) {
        const QString name = v[QLatin1String("name")].toString();
        if (!name.isEmpty())
            m_presets.push_back({"user:" + name.toStdString(), "", name.toStdString(), "", fromJson(v[QLatin1String("settings")].toObject())});
    }
}

bool PresetStore::save(const QString &name, const XvOutputSettings &settings)
{
    const std::string id = "user:" + name.toStdString();
    const auto it = std::find_if(m_presets.begin(), m_presets.end(), [&](const XvPreset &p) { return p.id == id; });
    if (it != m_presets.end())
        it->settings = settings;
    else
        m_presets.push_back({id, "", name.toStdString(), "", settings});
    return write();
}

void PresetStore::remove(const QString &id)
{
    std::erase_if(m_presets, [&](const XvPreset &p) { return p.id == id.toStdString(); });
    write();
}

bool PresetStore::write() const
{
    QJsonArray list;
    for (const XvPreset &p : m_presets)
        list.append(QJsonObject{{QStringLiteral("name"), QString::fromStdString(p.name)}, {QStringLiteral("settings"), toJson(p.settings)}});
    QDir().mkpath(QFileInfo(m_file).absolutePath());
    QSaveFile f(m_file);
    return f.open(QIODevice::WriteOnly) && f.write(QJsonDocument(list).toJson()) > 0 && f.commit();
}
