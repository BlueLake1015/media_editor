#include "XvMedia/XvCatalog.h"

#include "XvCatalogTables.h"
#include "XvCharset.h"
#include "XvEncoder.h"
#include "XvVlcBridge.h"

#include <algorithm>
#include <cstring>
#include <mutex>
#include <set>
#include <sstream>

namespace xv {

template <class T, size_t N>
static const T *find(const T (&table)[N], const char *id)
{
    const auto it = std::find_if(std::begin(table), std::end(table), [&](const T &t) { return std::strcmp(t.id, id) == 0; });
    return it != std::end(table) ? it : nullptr;
}
const VideoRecipe *videoRecipe(const char *id) { return find(videoRecipes, id); }
const AudioRecipe *audioRecipe(const char *id) { return find(audioRecipes, id); }
const ContainerRecipe *containerRecipe(const char *id) { return find(containerRecipes, id); }

static std::vector<std::string> split(const std::string &text)
{
    std::vector<std::string> parts;
    std::istringstream in(text);
    for (std::string part; std::getline(in, part, ',');)
        parts.push_back(part);
    return parts;
}

static std::vector<XvChoice> choices(const char *text)
{
    std::vector<XvChoice> out;
    for (const std::string &part : split(text)) {
        const size_t eq = part.find('=');
        out.push_back(eq == std::string::npos ? XvChoice{part, part} : XvChoice{part.substr(0, eq), part.substr(eq + 1)});
    }
    return out;
}

static XvEncoderInfo describe(const AVCodec *codec)
{
    XvEncoderInfo e;
    e.id = codec->name;
    e.codec = avcodec_get_name(codec->id);
    e.type = codec->type == AVMEDIA_TYPE_VIDEO ? XvTrackType::Video : XvTrackType::Audio;
    e.label = std::string(codec->long_name ? codec->long_name : codec->name) + " (" + codec->name + ")";
    e.hardware = codec->capabilities & (AV_CODEC_CAP_HARDWARE | AV_CODEC_CAP_HYBRID);
    if (e.type == XvTrackType::Video) {
        for (const AVPixelFormat f : pixelFormats(codec))
            if (!(av_pix_fmt_desc_get(f)->flags & AV_PIX_FMT_FLAG_HWACCEL))
                e.pixelFormats.push_back(av_get_pix_fmt_name(f));
        if (const VideoRecipe *r = videoRecipe(codec->name)) {
            e.common = true;
            e.label = r->label;
            e.hardware = r->hardware;
            e.lossless = r->lossless;
            e.hasQuality = r->qualityOption;
            e.qualityLabel = r->qualityLabel;
            e.qualityMin = r->qualityMin;
            e.qualityMax = r->qualityMax;
            e.qualityDefault = r->qualityDefault;
            e.lowerIsBetter = r->lowerIsBetter;
            e.hasBitrate = r->bitrate > 0;
            e.bitrateDefault = r->bitrate;
            e.twoPass = r->twoPass;
            e.speedLabel = r->speedLabel;
            e.speeds = choices(r->speeds);
            e.speedDefault = r->speedDefault;
            e.tunes = choices(r->tunes);
            e.profiles = choices(r->profiles);
            e.levels = split(r->levels);
            e.gopControl = r->gop;
        } else {
            e.hasBitrate = true;
            e.bitrateDefault = 6000;
        }
    } else {
        e.sampleRates = sampleRates(codec);
        std::sort(e.sampleRates.begin(), e.sampleRates.end());
        e.maxChannels = maxChannels(codec);
        std::set<std::string> formats; // without the difference between planar and packed
        for (const AVSampleFormat f : sampleFormats(codec))
            formats.insert(av_get_sample_fmt_name(av_get_packed_sample_fmt(f)));
        e.sampleFormats.assign(formats.begin(), formats.end());
        if (const AudioRecipe *r = audioRecipe(codec->name)) {
            e.common = true;
            e.label = r->label;
            e.lossless = r->lossless;
            e.hasQuality = r->qualityOption;
            e.qualityLabel = r->qualityLabel;
            e.qualityMin = r->qualityMin;
            e.qualityMax = r->qualityMax;
            e.qualityDefault = r->qualityDefault;
            e.lowerIsBetter = r->lowerIsBetter;
            e.hasBitrate = r->bitratePerChannel > 0;
            e.bitrateDefault = r->bitratePerChannel * 2;
        } else {
            e.hasBitrate = true;
            e.bitrateDefault = 192;
        }
    }
    return e;
}

static const std::vector<XvEncoderInfo> &allEncoders()
{
    static const std::vector<XvEncoderInfo> list = [] {
        initFFmpeg();
        std::vector<XvEncoderInfo> out;
        void *i = nullptr;
        while (const AVCodec *codec = av_codec_iterate(&i)) {
            if (!av_codec_is_encoder(codec) || (codec->type != AVMEDIA_TYPE_VIDEO && codec->type != AVMEDIA_TYPE_AUDIO))
                continue;
            // Not for files, or only for frames in the memory of a graphics card
            const std::string name = codec->name;
#ifndef _WIN32
            if (name == "libxavs2") // crashes in the builds for Linux, also in the ffmpeg program
                continue;
#endif
            if (name == "wrapped_avframe" || name == "vnull" || name == "anull" || name.find("_vulkan") != std::string::npos
                || name.find("_v4l2m2m") != std::string::npos || name.find("_d3d12va") != std::string::npos)
                continue;
            out.push_back(describe(codec));
        }
        return out;
    }();
    return list;
}

static const std::vector<XvContainerInfo> &allContainers()
{
    static const std::vector<XvContainerInfo> list = [] {
        std::vector<XvContainerInfo> out;
        std::set<std::string> known;
        for (const ContainerRecipe &r : containerRecipes) {
            if (!av_guess_format(r.muxer, nullptr, nullptr))
                continue;
            known.insert(r.muxer);
            XvContainerInfo c;
            c.id = r.id;
            c.muxer = r.muxer;
            c.extension = r.extension;
            c.label = r.label;
            c.common = true;
            for (const std::string &id : split(r.video))
                if (avcodec_find_encoder_by_name(id.c_str()))
                    c.videoEncoders.push_back(id);
            for (const std::string &id : split(r.audio))
                if (avcodec_find_encoder_by_name(id.c_str()))
                    c.audioEncoders.push_back(id);
            c.video = !c.videoEncoders.empty();
            c.audio = !c.audioEncoders.empty();
            c.subtitles = r.subtitles[0];
            c.severalAudioTracks = r.severalAudioTracks;
            if (c.video || c.audio)
                out.push_back(std::move(c));
        }
        void *i = nullptr;
        while (const AVOutputFormat *f = av_muxer_iterate(&i)) {
            // Without an extension: devices, network protocols and checksums
            if (known.count(f->name) || !f->extensions || !f->extensions[0]
                || (f->video_codec == AV_CODEC_ID_NONE && f->audio_codec == AV_CODEC_ID_NONE))
                continue;
            XvContainerInfo c;
            c.id = c.muxer = f->name;
            c.extension = split(f->extensions).front();
            c.label = std::string(f->long_name ? f->long_name : f->name) + " (." + c.extension + ")";
            for (const auto &[codec, names] : {std::pair(f->video_codec, &c.videoEncoders), std::pair(f->audio_codec, &c.audioEncoders)})
                if (const AVCodec *e = codec != AV_CODEC_ID_NONE ? avcodec_find_encoder(codec) : nullptr; e && XvCatalog::encoder(e->name))
                    names->push_back(e->name);
            c.video = !c.videoEncoders.empty();
            c.audio = !c.audioEncoders.empty();
            c.subtitles = f->subtitle_codec != AV_CODEC_ID_NONE;
            if (c.video || c.audio)
                out.push_back(std::move(c));
        }
        return out;
    }();
    return list;
}

} // namespace xv

std::vector<XvContainerInfo> XvCatalog::containers(bool all)
{
    std::vector<XvContainerInfo> out;
    for (const XvContainerInfo &c : xv::allContainers())
        if (all || c.common)
            out.push_back(c);
    return out;
}

const XvContainerInfo *XvCatalog::container(const std::string &id)
{
    for (const XvContainerInfo &c : xv::allContainers())
        if (c.id == id)
            return &c;
    return nullptr;
}

const XvEncoderInfo *XvCatalog::encoder(const std::string &id)
{
    for (const XvEncoderInfo &e : xv::allEncoders())
        if (e.id == id)
            return &e;
    return nullptr;
}

std::vector<XvEncoderInfo> XvCatalog::encoders(XvTrackType type, const std::string &containerId, bool all)
{
    std::vector<XvEncoderInfo> out;
    const XvContainerInfo *c = container(containerId);
    if (!c)
        return out;
    const std::vector<std::string> &usual = type == XvTrackType::Video ? c->videoEncoders : c->audioEncoders;
    const auto add = [&](const XvEncoderInfo &e) {
        if (!e.hardware || encoderWorks(e.id))
            out.push_back(e);
    };
    for (const std::string &id : usual)
        if (const XvEncoderInfo *e = encoder(id))
            add(*e);
    if (!all || usual.empty())
        return out;
    const AVOutputFormat *format = av_guess_format(c->muxer.c_str(), nullptr, nullptr);
    for (const XvEncoderInfo &e : xv::allEncoders()) {
        if (e.type != type || std::find(usual.begin(), usual.end(), e.id) != usual.end())
            continue;
        const AVCodec *codec = avcodec_find_encoder_by_name(e.id.c_str());
        if (avformat_query_codec(format, codec->id, FF_COMPLIANCE_NORMAL) == 1)
            add(e);
    }
    return out;
}

bool XvCatalog::encoderWorks(const std::string &id)
{
    static std::mutex mutex;
    static std::map<std::string, bool> results;
    std::lock_guard lock(mutex);
    if (const auto it = results.find(id); it != results.end())
        return it->second;
    xv::initFFmpeg();
    bool works = false;
    const AVCodec *codec = avcodec_find_encoder_by_name(id.c_str());
    try {
        if (codec && codec->type == AVMEDIA_TYPE_VIDEO) {
            XvVideoSettings settings;
            settings.encoder = id;
            xv::VideoFormat format;
            format.width = 640;
            format.height = 480;
            format.format = xv::choosePixelFormat(settings, AV_PIX_FMT_YUV420P);
            format.frameRate = xv::chooseFrameRate(settings, {25, 1}, "");
            xv::VideoEncoder encoder(settings, format, false, nullptr);
            const xv::PacketPtr packet = xv::makePacket();
            for (int i = 0; i < 10 && !works; ++i) {
                const xv::FramePtr frame = xv::makeFrame();
                frame->format = format.format;
                frame->width = format.width;
                frame->height = format.height;
                xv::check(av_frame_get_buffer(frame.get(), 0), "Memory");
                for (int p = 0; p < 4 && frame->buf[p]; ++p)
                    std::memset(frame->buf[p]->data, 128, frame->buf[p]->size);
                frame->pts = i;
                encoder.send(frame.get());
                works = encoder.receive(packet.get());
            }
            if (!works) {
                encoder.send(nullptr);
                works = encoder.receive(packet.get());
            }
        } else if (codec) {
            XvAudioSettings settings;
            settings.encoder = id;
            works = bool(xv::openAudioEncoder(settings, xv::chooseAudioFormat(settings, {}, ""), false));
        }
    } catch (const std::exception &e) {
        xv::log(xv::LogLevel::Info, id + " is not usable: " + e.what());
    } catch (const xv::Cancelled &) {
        xv::log(xv::LogLevel::Info, id + " is not usable");
    }
    return results[id] = works;
}

std::string XvCatalog::extension(const XvOutputSettings &settings)
{
    if (settings.container == "images")
        return settings.video.encoder == "mjpeg" ? "jpg" : settings.video.encoder == "tiff" ? "tif" : settings.video.encoder;
    const XvContainerInfo *c = container(settings.container);
    return c ? c->extension : settings.container;
}

std::vector<XvChoice> XvCatalog::textEncodings()
{
    return xv::textEncodings();
}

std::string XvCatalog::versions()
{
    std::string s = std::string("FFmpeg ") + av_version_info();
    if (const std::string vlc = xv::VlcBridge::version(); !vlc.empty())
        s += ", libVLC " + vlc;
    return s;
}
