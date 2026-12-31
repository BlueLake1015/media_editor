// test_media <case> <directory with the clips>        one test, see the end of the file
// test_media convert <preset> <output> <input>...     for trying things out
#include "XvMedia/XvCapture.h"
#include "XvMedia/XvCatalog.h"
#include "XvMedia/XvMidi.h"
#include "XvMedia/XvPlayer.h"
#include "XvMedia/XvPreview.h"
#include "XvMedia/XvRawVideo.h"
#include "XvMedia/XvTranscoder.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/imgutils.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

static std::string media, out;
static std::atomic<int> failures{0};

#define CHECK(condition, ...) \
    do { \
        if (!(condition)) { \
            ++failures; \
            std::printf("%s:%d: %s   ", "test_media.cpp", __LINE__, #condition); \
            std::printf(__VA_ARGS__); \
            std::printf("\n"); \
        } \
    } while (0)

static fs::path path8(const std::string &s) { return fs::path(std::u8string(s.begin(), s.end())); }

// ---- What is in a file -------------------------------------------------------------

struct Decoded {
    std::string error;
    std::string container;
    int width = 0, height = 0;
    double pixelAspect = 1, duration = 0;
    AVPixelFormat format = AV_PIX_FMT_NONE;
    AVColorTransferCharacteristic transfer = AVCOL_TRC_UNSPECIFIED;
    std::vector<double> times;
    std::vector<int> brightness;                // of the middle of each picture
    std::vector<std::vector<uint8_t>> pictures; // RGB, the first ones only
    std::vector<float> sound;                   // first channel of the first audio track
    double soundStart = 0;
    int rate = 0, channels = 0;
    std::vector<std::string> codecs, languages;
    int videoTracks = 0, audioTracks = 0, subtitleTracks = 0, chapters = 0, covers = 0;
    std::vector<std::string> texts;
    std::map<std::string, std::string> metadata;

    const uint8_t *pixel(size_t picture, double x, double y) const
    {
        const int px = std::min(width - 1, int(x * width)), py = std::min(height - 1, int(y * height));
        return pictures[picture].data() + (py * width + px) * 3;
    }
};

static Decoded decode(const std::string &file, size_t keep = 1)
{
    Decoded d;
    AVFormatContext *f = nullptr;
    if (int e = avformat_open_input(&f, file.c_str(), nullptr, nullptr); e < 0) {
        char text[100];
        av_strerror(e, text, sizeof text);
        d.error = text;
        return d;
    }
    avformat_find_stream_info(f, nullptr);
    d.container = f->iformat->name;
    d.duration = f->duration > 0 ? double(f->duration) / AV_TIME_BASE : 0;
    d.chapters = int(f->nb_chapters);
    for (const AVDictionaryEntry *e = nullptr; (e = av_dict_get(f->metadata, "", e, AV_DICT_IGNORE_SUFFIX));)
        d.metadata[e->key] = e->value;
    int video = -1, audio = -1;
    std::vector<AVCodecContext *> decoders(f->nb_streams, nullptr);
    for (unsigned i = 0; i < f->nb_streams; ++i) {
        AVStream *s = f->streams[i];
        const AVMediaType type = s->codecpar->codec_type;
        d.codecs.push_back(avcodec_get_name(s->codecpar->codec_id));
        const AVDictionaryEntry *language = av_dict_get(s->metadata, "language", nullptr, 0);
        d.languages.push_back(language ? language->value : "");
        if (s->disposition & AV_DISPOSITION_ATTACHED_PIC) {
            ++d.covers;
            continue;
        }
        (type == AVMEDIA_TYPE_VIDEO ? d.videoTracks : type == AVMEDIA_TYPE_AUDIO ? d.audioTracks : d.subtitleTracks)++;
        if (type == AVMEDIA_TYPE_VIDEO && video < 0)
            video = int(i);
        else if (type == AVMEDIA_TYPE_AUDIO && audio < 0)
            audio = int(i);
        else if (type != AVMEDIA_TYPE_SUBTITLE)
            continue;
        if (const AVCodec *codec = avcodec_find_decoder(s->codecpar->codec_id)) {
            decoders[i] = avcodec_alloc_context3(codec);
            avcodec_parameters_to_context(decoders[i], s->codecpar);
            decoders[i]->pkt_timebase = s->time_base;
            if (avcodec_open2(decoders[i], codec, nullptr) < 0)
                avcodec_free_context(&decoders[i]);
        }
    }
    AVPacket *packet = av_packet_alloc();
    AVFrame *frame = av_frame_alloc();
    SwsContext *sws = nullptr;
    const double start = f->start_time != AV_NOPTS_VALUE ? double(f->start_time) / AV_TIME_BASE : 0;
    const auto drain = [&](int i) {
        while (avcodec_receive_frame(decoders[size_t(i)], frame) >= 0) {
            const double time = double(frame->best_effort_timestamp) * av_q2d(f->streams[i]->time_base) - start;
            if (i == video) {
                d.width = frame->width;
                d.height = frame->height;
                d.format = AVPixelFormat(frame->format);
                d.transfer = frame->color_trc;
                const AVRational sar = av_guess_sample_aspect_ratio(f, f->streams[i], frame);
                d.pixelAspect = sar.num > 0 ? av_q2d(sar) : 1;
                d.times.push_back(time);
                const AVPixFmtDescriptor *p = av_pix_fmt_desc_get(d.format);
                const int px = frame->width / 2, py = frame->height / 2;
                int y = p->comp[0].depth > 8
                    ? reinterpret_cast<uint16_t *>(frame->data[0] + py * frame->linesize[0])[px] >> (p->comp[0].depth - 8)
                    : frame->data[0][py * frame->linesize[0] + px];
                if (frame->color_range == AVCOL_RANGE_JPEG || d.format == AV_PIX_FMT_YUVJ420P)
                    y = 16 + y * 219 / 255;
                d.brightness.push_back(y);
                if (d.pictures.size() < keep) {
                    sws = sws_getCachedContext(sws, frame->width, frame->height, d.format, frame->width, frame->height, AV_PIX_FMT_RGB24,
                                               SWS_ACCURATE_RND | SWS_POINT, nullptr, nullptr, nullptr);
                    const int matrix = frame->colorspace == AVCOL_SPC_BT709 ? SWS_CS_ITU709 : SWS_CS_ITU601;
                    sws_setColorspaceDetails(sws, sws_getCoefficients(matrix), frame->color_range == AVCOL_RANGE_JPEG, sws_getCoefficients(matrix), 1, 0,
                                             1 << 16, 1 << 16);
                    std::vector<uint8_t> rgb(size_t(frame->width) * size_t(frame->height) * 3 + 64);
                    uint8_t *data[] = {rgb.data()};
                    const int stride[] = {frame->width * 3};
                    sws_scale(sws, frame->data, frame->linesize, 0, frame->height, data, stride);
                    d.pictures.push_back(std::move(rgb));
                }
            } else if (i == audio) {
                if (d.sound.empty())
                    d.soundStart = time;
                d.rate = frame->sample_rate;
                d.channels = frame->ch_layout.nb_channels;
                const auto format = AVSampleFormat(frame->format);
                const int step = av_sample_fmt_is_planar(format) ? 1 : d.channels;
                for (int n = 0; n < frame->nb_samples; ++n) {
                    const int k = n * step;
                    switch (av_get_packed_sample_fmt(format)) {
                    case AV_SAMPLE_FMT_U8: d.sound.push_back(float(frame->data[0][k] - 128) / 128); break;
                    case AV_SAMPLE_FMT_S16: d.sound.push_back(float(reinterpret_cast<int16_t *>(frame->data[0])[k]) / 32768); break;
                    case AV_SAMPLE_FMT_S32: d.sound.push_back(float(reinterpret_cast<int32_t *>(frame->data[0])[k]) / 2147483648.0f); break;
                    case AV_SAMPLE_FMT_FLT: d.sound.push_back(reinterpret_cast<float *>(frame->data[0])[k]); break;
                    default: d.sound.push_back(0);
                    }
                }
            }
            av_frame_unref(frame);
        }
    };
    while (av_read_frame(f, packet) >= 0) {
        const int i = packet->stream_index;
        if (size_t(i) < decoders.size() && decoders[size_t(i)]) {
            if (f->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_SUBTITLE) {
                AVSubtitle s{};
                int got = 0;
                if (avcodec_decode_subtitle2(decoders[size_t(i)], &s, &got, packet) >= 0 && got)
                    for (unsigned r = 0; r < s.num_rects; ++r)
                        d.texts.push_back(std::to_string(int(std::lround(double(packet->pts) * av_q2d(f->streams[i]->time_base) * 1000))) + " "
                                          + (s.rects[r]->ass ? s.rects[r]->ass : ""));
                avsubtitle_free(&s);
            } else {
                avcodec_send_packet(decoders[size_t(i)], packet);
                drain(i);
            }
        }
        av_packet_unref(packet);
    }
    for (const int i : {video, audio})
        if (i >= 0 && decoders[size_t(i)]) {
            avcodec_send_packet(decoders[size_t(i)], nullptr);
            drain(i);
        }
    for (AVCodecContext *&c : decoders)
        avcodec_free_context(&c);
    sws_freeContext(sws);
    av_frame_free(&frame);
    av_packet_free(&packet);
    avformat_close_input(&f);
    return d;
}

// ---- Helpers -----------------------------------------------------------------------

static XvOutputSettings lossless()
{
    XvOutputSettings o;
    o.container = "mkv";
    o.video.encoder = "ffv1";
    o.audio.encoder = "pcm_s16le";
    return o;
}

static XvJob job(const std::vector<std::string> &inputs, const XvOutputSettings &output, const std::string &name)
{
    XvJob j;
    for (const std::string &i : inputs) {
        XvInput input;
        input.url = i.find("://") != std::string::npos ? i : media + "/" + i;
        j.inputs.push_back(input);
    }
    j.output = output;
    j.outputPath = out + "/" + name;
    return j;
}

static std::string lastError;
static std::vector<std::string> lastWarnings;
static std::mutex lastMutex;

static bool run(const XvJob &j)
{
    XvTranscoder t(j);
    double before = -1;
    bool backwards = false;
    XvProgress last;
    const XvResult result = t.run([&](const XvProgress &p) {
        backwards = backwards || p.fraction < before - 1e-9;
        before = p.fraction;
        last = p;
    });
    CHECK(!backwards, "progress goes backwards");
    std::lock_guard lock(lastMutex);
    lastError = t.error();
    lastWarnings = t.warnings();
    if (result == XvResult::Done)
        CHECK(last.fraction == 1 || last.fraction == -1, "ends at %g", last.fraction);
    return result == XvResult::Done;
}

static Decoded convert(const XvJob &j, size_t keep = 1)
{
    const bool done = run(j);
    CHECK(done, "%s: %s", j.outputPath.c_str(), lastError.c_str());
    return done ? decode(j.outputPath, keep) : Decoded{};
}

static bool near(double a, double b, double tolerance) { return std::abs(a - b) <= tolerance; }

static bool colour(const uint8_t *p, int r, int g, int b, int tolerance = 12)
{
    return near(p[0], r, tolerance) && near(p[1], g, tolerance) && near(p[2], b, tolerance);
}

// The clips with counted frames: number of the frame from its brightness
static int frameNumber(int brightness) { return brightness - 16; }

static double loudness(const Decoded &d, double from, double to)
{
    double sum = 0;
    int n = 0;
    for (auto i = std::max<int64_t>(0, int64_t((from - d.soundStart) * d.rate)); i < int64_t((to - d.soundStart) * d.rate) && i < int64_t(d.sound.size()); ++i, ++n)
        sum += std::abs(double(d.sound[size_t(i)]));
    return n ? sum / n : -1;
}

template <class Item, class Work>
static void parallel(const std::vector<Item> &items, unsigned threads, Work work)
{
    std::atomic<size_t> next{0};
    std::vector<std::thread> pool;
    for (unsigned t = 0; t < threads; ++t)
        pool.emplace_back([&] {
            for (size_t i; (i = next++) < items.size();)
                work(items[i]);
        });
    for (std::thread &t : pool)
        t.join();
}

// ---- Tests -------------------------------------------------------------------------

static void testProbe()
{
    XvMediaInfo info;
    std::string error;
    CHECK(XvProbe(media + "/a.mp4", info, error), "%s", error.c_str());
    CHECK(info.tracks.size() == 2 && near(info.duration, 4, 0.05), "%zu tracks, %g s", info.tracks.size(), info.duration);
    const XvTrack *v = info.best(XvTrackType::Video);
    CHECK(v && v->width == 320 && v->height == 180 && v->frameRate == 25 && v->codec == "h264", "video");
    CHECK(info.metadata["title"] == "Test clip", "title");
    CHECK(XvProbe(media + "/turned.mp4", info, error) && info.tracks[0].width == 180 && info.tracks[0].height == 320, "turned: %d x %d",
          info.tracks[0].width, info.tracks[0].height);
    CHECK(XvProbe(media + "/cover.mp3", info, error) && !info.best(XvTrackType::Video) && info.tracks.size() == 2 && info.tracks[1].coverArt, "cover");
    CHECK(XvProbe(media + "/tracks.mkv", info, error) && info.tracks.size() == 4 && info.chapters.size() == 2 && info.tracks[2].language == "ger", "tracks");
    CHECK(XvProbe(media + "/hdr.mkv", info, error) && info.tracks[0].hdr && info.tracks[0].bitDepth == 10, "hdr");
    CHECK(XvProbe(media + "/anamorphic.mpg", info, error) && near(info.best(XvTrackType::Video)->pixelAspect, 64.0 / 45, 0.01), "aspect");
    CHECK(XvProbe(media + "/umlaut äöü 100%/clip #1.mp4", info, error), "%s", error.c_str());
    CHECK(!XvProbe(media + "/nothing.mp4", info, error) && error.find("does not exist") != std::string::npos, "%s", error.c_str());
    CHECK(!XvProbe(media + "/broken.mp4", info, error) && !error.empty(), "broken");
}

static void testPresets()
{
    CHECK(XvCatalog::presets().size() > 40, "%zu presets", XvCatalog::presets().size());
    parallel(XvCatalog::presets(), 6, [](const XvPreset &p) {
        const std::string name = p.id + "/out." + XvCatalog::extension(p.settings);
        fs::create_directories(out + "/" + p.id);
        XvJob j = job({"b.mp4"}, p.settings, name);
        const bool hasVideo = p.settings.video.encoder != XvNone;
        XvTranscoder t(j);
        const XvResult result = t.run();
        CHECK(result == XvResult::Done, "%s: %s", p.id.c_str(), t.error().c_str());
        for (const std::string &w : t.warnings())
            CHECK(false, "%s: %s", p.id.c_str(), w.c_str());
        if (result != XvResult::Done)
            return;
        std::string file = j.outputPath;
        if (p.settings.container == "yuv") { // see testRaw
            CHECK(fs::file_size(file) == 50 * 320 * 180 * 3 / 2, "yuv: %zu bytes", size_t(fs::file_size(file)));
            return;
        }
        if (p.settings.container == "images")
            file.insert(file.rfind('.'), "_%05d");
        const Decoded d = decode(file);
        CHECK(d.error.empty(), "%s: %s", p.id.c_str(), d.error.c_str());
        const char *id = p.id.c_str();
        if (p.settings.container == "webp" && d.width == 0) {
            CHECK(fs::file_size(file) > 500, "%s: empty", id); // older versions of FFmpeg cannot read animations
            return;
        }
        if (hasVideo) {
            const XvPictureSize size = [&] {
                XvMediaInfo info;
                std::string error;
                XvProbe(j.inputs[0].url, info, error);
                return XvResultSize(*info.best(XvTrackType::Video), {}, p.settings);
            }();
            const double rate = p.settings.video.frameRate > 0 ? p.settings.video.frameRate : 25;
            CHECK(d.videoTracks == 1 && d.width == size.width && d.height == size.height, "%s: %d x %d instead of %d x %d", id, d.width, d.height,
                  size.width, size.height);
            // The encoder for WebP shows similar pictures longer instead of storing them again
            CHECK(near(double(d.times.size()), 2 * rate, 1.5) || p.settings.container == "webp", "%s: %zu pictures at %g", id, d.times.size(), rate);
            if (!d.brightness.empty() && p.settings.container != "gif")
                CHECK(near(frameNumber(d.brightness[0]), 100, 4), "%s: the first picture is %d", id, frameNumber(d.brightness[0]));
        }
        if (p.settings.audio.encoder != XvNone) {
            CHECK(d.audioTracks == 1 && near(double(d.sound.size()) / std::max(d.rate, 1), 2, 0.1), "%s: %g s of sound", id,
                  double(d.sound.size()) / std::max(d.rate, 1));
            CHECK(loudness(d, 0.5, 1.5) > 0.03, "%s: silent", id);
            if (hasVideo && !d.times.empty())
                CHECK(near(d.times[0], d.soundStart, 0.08), "%s: video starts at %g, sound at %g", id, d.times[0], d.soundStart);
        } else {
            CHECK(d.audioTracks == 0, "%s: sound", id);
        }
    });
}

// Every container with every encoder that is offered for it
static void testMatrix(int part, int parts)
{
    struct Pair {
        std::string container, video, audio;
    };
    std::vector<Pair> pairs;
    for (const XvContainerInfo &c : XvCatalog::containers()) {
        std::vector<std::string> videos, audios;
        for (const XvEncoderInfo &e : XvCatalog::encoders(XvTrackType::Video, c.id))
            videos.push_back(e.id);
        for (const XvEncoderInfo &e : XvCatalog::encoders(XvTrackType::Audio, c.id))
            audios.push_back(e.id);
        for (size_t i = 0; i < std::max(videos.size(), audios.size()); ++i)
            pairs.push_back({c.id, videos.empty() ? XvNone : videos[i % videos.size()], audios.empty() ? XvNone : audios[i % audios.size()]});
    }
    CHECK(pairs.size() > 120, "%zu combinations", pairs.size());
    std::vector<Pair> mine;
    for (size_t i = 0; i < pairs.size(); ++i)
        if (int(i) % parts == part)
            mine.push_back(pairs[i]);
    std::printf("%zu of %zu combinations\n", mine.size(), pairs.size());
    parallel(mine, 4, [](const Pair &p) {
        XvOutputSettings o;
        o.container = p.container;
        o.video.encoder = p.video;
        o.audio.encoder = p.audio;
        o.video.speed = p.video == "libaom-av1" ? "8" : p.video == "librav1e" ? "10" : p.video == "libsvtav1" ? "10" : "";
        const std::string name = p.container + " " + p.video + " " + p.audio;
        fs::create_directories(out + "/" + name);
        XvJob j = job({"b.mp4"}, o, name + "/out." + XvCatalog::extension(o));
        XvTranscoder t(j);
        const XvResult result = t.run();
        CHECK(result == XvResult::Done, "%s: %s", name.c_str(), t.error().c_str());
        if (result != XvResult::Done)
            return;
        std::string file = j.outputPath;
        if (p.container == "images")
            file.insert(file.rfind('.'), "_%05d");
        if (p.container == "yuv") { // cannot be opened without knowing the size
            XvJob back = job({XvRawVideoUrl(file, {320, 180, "yuv420p", 25})}, lossless(), name + "/back.mkv");
            CHECK(XvTranscoder(back).run() == XvResult::Done, "%s", name.c_str());
            file = back.outputPath;
        }
        const Decoded d = decode(file);
        CHECK(d.error.empty(), "%s: %s", name.c_str(), d.error.c_str());
        if (p.video != XvNone && p.container != "gif") {
            // Theora and WebP do not store pictures that hardly differ
            const bool skips = p.container == "webp" || (p.video == "libtheora" && !d.times.empty() && d.times.back() > 1.85);
            CHECK(near(double(d.times.size()), 50, 2) || skips, "%s: %zu pictures", name.c_str(), d.times.size());
            if (!d.brightness.empty())
                CHECK(near(frameNumber(d.brightness[0]), 100, 6), "%s: the first picture is %d", name.c_str(), frameNumber(d.brightness[0]));
        }
        if (p.audio != XvNone)
            CHECK(loudness(d, 0.5, 1.5) > 0.01 && near(double(d.sound.size()) / d.rate, 2, 0.15), "%s: sound %g for %g s", name.c_str(),
                  loudness(d, 0.5, 1.5), double(d.sound.size()) / std::max(1, d.rate));
    });
}

static void testCopy()
{
    // Without encoding every picture stays the same, wherever it is put
    const Decoded original = decode(media + "/a.mp4", 100);
    for (const char *id : {"copy-mkv", "copy-mov", "copy-ts", "copy-mp4"}) {
        const Decoded d = convert(job({"a.mp4"}, XvCatalog::preset(id)->settings, std::string(id) + "." + XvCatalog::preset(id)->settings.container), 100);
        CHECK(d.pictures == original.pictures && d.brightness == original.brightness, "%s: %zu pictures differ from %zu", id, d.pictures.size(),
              original.pictures.size());
        CHECK(near(double(d.sound.size()), double(original.sound.size()), 2100), "%s: sound", id);
        CHECK(std::string(id) == "copy-ts" || d.metadata.count("title"), "%s: title", id);
    }
    // What the container cannot hold is converted
    const Decoded d = convert(job({"c.mkv"}, XvCatalog::preset("copy-mov")->settings, "converted.mov"));
    CHECK(d.codecs.size() == 2 && d.videoTracks == 1, "tracks");
    XvOutputSettings webm = XvCatalog::preset("copy-mp4")->settings;
    webm.container = "webm";
    const Decoded w = convert(job({"a.mp4"}, webm, "converted.webm"));
    CHECK(lastWarnings.size() == 2 && w.videoTracks == 1 && w.audioTracks == 1, "%zu warnings", lastWarnings.size());
}

static void testTracks()
{
    XvOutputSettings o = lossless();
    const Decoded mkv = convert(job({"tracks.mkv"}, o, "all.mkv"));
    CHECK(mkv.audioTracks == 2 && mkv.subtitleTracks == 1 && mkv.chapters == 2, "%d, %d, %d", mkv.audioTracks, mkv.subtitleTracks, mkv.chapters);
    CHECK(mkv.languages[2] == "ger", "language %s", mkv.languages[2].c_str());

    const Decoded mp4 = convert(job({"tracks.mkv"}, XvCatalog::preset("mp4-h264")->settings, "all.mp4"));
    CHECK(mp4.audioTracks == 2 && mp4.chapters == 2, "%d, %d", mp4.audioTracks, mp4.chapters);
    CHECK(std::count(mp4.codecs.begin(), mp4.codecs.end(), "mov_text") >= 1, "no subtitles");
    bool found = false;
    for (const std::string &t : mp4.texts)
        found = found || (near(std::atoi(t.c_str()), 2000, 30) && t.find("äöü") != std::string::npos);
    CHECK(found, "subtitle at 2 s");

    XvJob j = job({"tracks.mkv"}, o, "one.mkv");
    j.inputs[0].tracks = {0, 2};
    j.output.subtitles = false;
    j.output.chapters = false;
    const Decoded one = convert(j);
    CHECK(one.audioTracks == 1 && one.languages[1] == "ger" && one.subtitleTracks == 0 && one.chapters == 0, "chosen tracks");

    for (const std::string container : {"mkv", "mp4"}) {
        XvOutputSettings plain = XvCatalog::preset("mp4-h264")->settings;
        plain.container = container;
        const auto has = [](const Decoded &d, int time, const char *text) {
            return std::any_of(d.texts.begin(), d.texts.end(),
                               [&](const std::string &t) { return near(std::atoi(t.c_str()), time, 30) && t.find(text) != std::string::npos; });
        };
        XvJob old = job({"a.mp4", "old.srt"}, plain, "old." + container);
        old.merge = XvMerge::Combine;
        CHECK(has(convert(old), 500, "äöü 5 €") && lastWarnings.size() == 1, "%s: old encoding, %zu warnings", container.c_str(), lastWarnings.size());
        XvJob endless = job({"a.mp4", "endless.sub"}, plain, "endless." + container);
        endless.merge = XvMerge::Combine;
        const Decoded d = convert(endless);
        CHECK(has(d, 417, "First") && has(d, 2085, "Last") && lastWarnings.empty(), "%s: endless", container.c_str());
    }

    const Decoded mp3 = convert(job({"tracks.mkv"}, XvCatalog::preset("mp3-128")->settings, "one.mp3"));
    CHECK(mp3.audioTracks == 1 && lastWarnings.size() == 1, "%zu warnings", lastWarnings.size());
}

static void testCrop()
{
    // The four colours are 160 x 90 each
    const struct {
        XvCrop crop;
        int r, g, b;
    } cases[] = {{{0, 0, 160, 90}, 255, 0, 0}, {{160, 0, 160, 90}, 0, 255, 0}, {{0, 90, 160, 90}, 0, 0, 255}, {{160, 90, 160, 90}, 255, 255, 255}, {{161, 91, 33, 21}, 255, 255, 255}};
    for (const auto &c : cases) {
        XvJob j = job({"colours.mkv"}, lossless(), "crop.mkv");
        j.inputs[0].edit.crop = c.crop;
        const Decoded d = convert(j);
        CHECK(d.width == c.crop.width && d.height == c.crop.height, "%d x %d", d.width, d.height);
        for (const double x : {0.0, 0.5, 0.999})
            for (const double y : {0.0, 0.5, 0.999})
                CHECK(!d.pictures.empty() && colour(d.pixel(0, x, y), c.r, c.g, c.b), "colour at %g, %g", x, y);
    }
    // Lossless means lossless
    const Decoded a = decode(media + "/colours.mkv"), b = convert(job({"colours.mkv"}, lossless(), "same.mkv"));
    CHECK(a.pictures == b.pictures && a.format == b.format, "FFV1 changes the picture");
}

static void testResize()
{
    const struct {
        const char *file;
        XvSize size;
        int width, height;
        double pixelAspect;
    } cases[] = {
        {"a.mp4", {640, 0, XvFit::Fit, true}, 640, 360, 1},        {"a.mp4", {0, 90, XvFit::Fit, true}, 160, 90, 1},
        {"a.mp4", {200, 200, XvFit::Fit, true}, 200, 112, 1},      {"a.mp4", {200, 200, XvFit::Pad, true}, 200, 200, 1},
        {"a.mp4", {200, 200, XvFit::Fill, true}, 200, 200, 1},     {"a.mp4", {100, 300, XvFit::Stretch, true}, 100, 300, 1},
        {"a.mp4", {1920, 1080, XvFit::Fit, false}, 320, 180, 1},   {"turned.mp4", {0, 0, XvFit::Fit, true}, 180, 320, 1},
        {"turned.mp4", {90, 0, XvFit::Fit, true}, 90, 160, 1},     {"anamorphic.mpg", {0, 0, XvFit::Fit, true}, 1024, 576, 1},
        {"anamorphic.mpg", {1280, 720, XvFit::Pad, true}, 1280, 720, 1},
    };
    for (const auto &c : cases) {
        XvOutputSettings o = XvCatalog::preset("mp4-h264")->settings;
        XvJob j = job({c.file}, o, "size.mp4");
        j.inputs[0].edit.size = c.size;
        const Decoded d = convert(j);
        CHECK(d.width == c.width && d.height == c.height && near(d.pixelAspect, c.pixelAspect, 0.001), "%s to %d x %d: %d x %d, %g", c.file, c.size.width,
              c.size.height, d.width, d.height, d.pixelAspect);
    }
    // Pad has black borders, Fill has none and Stretch keeps the corners
    for (const XvFit fit : {XvFit::Pad, XvFit::Fill, XvFit::Stretch}) {
        XvJob j = job({"colours.mkv"}, lossless(), "fit.mkv");
        j.inputs[0].edit.size = {200, 200, fit, true};
        const Decoded d = convert(j);
        CHECK(colour(d.pixel(0, 0.1, 0.05), fit == XvFit::Pad ? 0 : 255, 0, 0), "top, fit %d", int(fit));
        CHECK(colour(d.pixel(0, 0.1, 0.4), 255, 0, 0) && colour(d.pixel(0, 0.9, 0.4), 0, 255, 0) && colour(d.pixel(0, 0.1, 0.7), 0, 0, 255), "colours, fit %d",
              int(fit));
    }
    // A phone's video is upright in the result
    const Decoded turned = convert(job({"turned.mp4"}, lossless(), "turned.mkv"));
    CHECK(turned.width == 180 && colour(turned.pixel(0, 0.2, 0.2), 0, 0, 255) && colour(turned.pixel(0, 0.8, 0.2), 255, 0, 0)
              && colour(turned.pixel(0, 0.2, 0.8), 255, 255, 255) && colour(turned.pixel(0, 0.8, 0.8), 0, 255, 0),
          "turned the wrong way");
    // The frame of a DVD
    const Decoded dvd = convert(job({"a.mp4"}, XvCatalog::preset("dvd-pal")->settings, "dvd.vob"));
    CHECK(dvd.width == 720 && dvd.height == 576 && near(dvd.pixelAspect, 64.0 / 45, 0.01), "DVD %d x %d, %g", dvd.width, dvd.height, dvd.pixelAspect);
}

static void testDeinterlace()
{
    // Combs: a line that differs from both neighbours, which are alike
    const auto combs = [](const Decoded &d) {
        int n = 0;
        const auto &p = d.pictures.back();
        for (int y = 100; y < d.height - 100; ++y)
            for (int x = 0; x < d.width; ++x) {
                const auto at = [&](int line) { return int(p[size_t((line * d.width + x) * 3)]); };
                n += std::abs(at(y) - at(y - 1)) > 100 && std::abs(at(y) - at(y + 1)) > 100 && std::abs(at(y - 1) - at(y + 1)) < 30;
            }
        return n;
    };
    XvOutputSettings o = lossless();
    const int automatic = combs(convert(job({"interlaced.mpg"}, o, "auto.mkv"), 12));
    o.video.deinterlace = XvDeinterlace::Off;
    const int off = combs(convert(job({"interlaced.mpg"}, o, "off.mkv"), 12));
    CHECK(off > 2000 && automatic < off / 50, "%d combs, %d without deinterlacing", automatic, off);
    XvMediaInfo info;
    std::string error;
    CHECK(XvProbe(media + "/interlaced.mpg", info, error) && info.best(XvTrackType::Video)->interlaced, "not seen as interlaced");
    CHECK(XvProbe(media + "/a.mp4", info, error) && !info.best(XvTrackType::Video)->interlaced, "seen as interlaced");
}

static void testLogo()
{
    // 64 x 32, magenta. At half of the width it is 160 x 80.
    const auto with = [](double x, double y, double opacity, const char *file = "black.mkv", XvOutputSettings o = lossless()) {
        XvJob j = job({file}, o, "logo.mkv");
        j.inputs[0].edit.logo = {media + "/logo.png", x, y, 0.5, opacity};
        return convert(j, 3);
    };
    const auto isLogo = [](const uint8_t *p) { return colour(p, 255, 0, 255, 14); };
    const auto isBlack = [](const uint8_t *p) { return colour(p, 0, 0, 0); };
    Decoded d = with(0, 0, 1);
    CHECK(isLogo(d.pixel(0, 0.01, 0.01)) && isLogo(d.pixel(0, 0.48, 0.42)) && isBlack(d.pixel(0, 0.52, 0.2)) && isBlack(d.pixel(0, 0.2, 0.47)), "top left");
    CHECK(d.pictures.size() == 3 && d.pictures[0] == d.pictures[2], "not on every picture");
    d = with(1, 1, 1);
    CHECK(isLogo(d.pixel(0, 0.99, 0.99)) && isLogo(d.pixel(0, 0.52, 0.58)) && isBlack(d.pixel(0, 0.48, 0.8)), "bottom right");
    d = with(0.5, 0.5, 0.5);
    CHECK(colour(d.pixel(0, 0.5, 0.5), 128, 0, 128, 16) && isBlack(d.pixel(0, 0.1, 0.5)), "half transparent: %d %d %d", d.pixel(0, 0.5, 0.5)[0],
          d.pixel(0, 0.5, 0.5)[1], d.pixel(0, 0.5, 0.5)[2]);
    // In every kind of pixel format, also with 10 bits and more colour
    for (const char *encoder : {"libx264", "libx265", "prores_ks", "dnxhd"}) {
        XvOutputSettings o = lossless();
        o.container = "mov";
        o.video.encoder = encoder;
        d = with(0, 0, 1, "hdr.mkv", o);
        CHECK(!d.pictures.empty() && d.pixel(0, 0.2, 0.2)[0] > 150 && d.pixel(0, 0.2, 0.2)[1] < 90, "%s", encoder);
    }
    XvJob j = job({"black.mkv"}, lossless(), "nologo.mkv");
    j.inputs[0].edit.logo.path = media + "/nothing.png";
    CHECK(!run(j) && lastError.find("nothing.png") != std::string::npos, "%s", lastError.c_str());
    CHECK(!fs::exists(j.outputPath), "unfinished file");
}

static void testJoin()
{
    // Different sizes, codecs, frame rates and channels; the third one has no sound
    const Decoded d = convert(job({"a.mp4", "c.mkv", "silent.webm", "b.mp4"}, lossless(), "join.mkv"), 1000);
    CHECK(d.width == 320 && d.height == 180, "%d x %d", d.width, d.height);
    CHECK(near(double(d.times.size()), 250, 3), "%zu pictures", d.times.size());
    CHECK(near(double(d.sound.size()) / d.rate, 10, 0.12), "%g s of sound", double(d.sound.size()) / d.rate);
    for (size_t i = 1; i < d.times.size(); ++i)
        CHECK(near(d.times[i] - d.times[i - 1], 0.04, 0.0011), "gap of %g at %zu", d.times[i] - d.times[i - 1], i);
    // Which clip is seen when: they begin with 0, 150, 50 and 100
    const auto at = [&](double t) { return frameNumber(d.brightness[std::min(d.brightness.size() - 1, size_t(t * 25))]); };
    CHECK(near(at(0), 0, 2) && near(at(3.8), 95, 3), "first clip: %d, %d", at(0), at(3.8));
    CHECK(near(at(4.2), 155, 7) && near(at(5.8), 203 - 200, 8), "second clip: %d, %d", at(4.2), at(5.8));
    CHECK(near(at(6.2), 53, 6), "third clip: %d", at(6.2));
    CHECK(near(at(8.2), 104, 5) && near(at(9.9), 147, 5), "fourth clip: %d, %d", at(8.2), at(9.9));
    CHECK(loudness(d, 1, 3) > 0.05 && loudness(d, 4.3, 5.7) > 0.05 && loudness(d, 6.3, 7.7) < 0.001 && loudness(d, 8.3, 9.7) > 0.05,
          "loudness %g %g %g %g", loudness(d, 1, 3), loudness(d, 4.3, 5.7), loudness(d, 6.3, 7.7), loudness(d, 8.3, 9.7));

    // Without encoding: the same pictures in a row
    const Decoded copied = convert(job({"a.mp4", "b.mp4", "a.mp4"}, XvCatalog::preset("copy-mp4")->settings, "copied.mp4"));
    CHECK(copied.times.size() == 250, "%zu pictures", copied.times.size());
    CHECK(near(frameNumber(copied.brightness[100]), 100, 2) && near(frameNumber(copied.brightness[150]), 0, 2), "order");
    CHECK(near(copied.duration, 10, 0.15), "%g s", copied.duration);
    CHECK(!run(job({"a.mp4", "c.mkv"}, XvCatalog::preset("copy-mkv")->settings, "refused.mkv")) && lastError.find("cannot be joined") != std::string::npos, "%s",
          lastError.c_str());
    CHECK(!run(job({"a.mp4", "song.mp3"}, lossless(), "refused.mkv")) && lastError.find("no video") != std::string::npos, "%s", lastError.c_str());
    // Music
    const Decoded music = convert(job({"song.mp3", "surround.flac", "a.mp4"}, XvCatalog::preset("wav-cd")->settings, "music.wav"));
    CHECK(near(double(music.sound.size()) / music.rate, 9, 0.12), "%g s", double(music.sound.size()) / music.rate);
    // Clips with a different edit each
    XvJob j = job({"colours.mkv", "colours.mkv"}, lossless(), "edits.mkv");
    j.inputs[0].edit.crop = {0, 0, 160, 90};
    j.inputs[1].edit.crop = {160, 0, 160, 90};
    const Decoded edits = convert(j, 100);
    CHECK(edits.pictures.size() == 50 && colour(edits.pixel(0, 0.5, 0.5), 255, 0, 0) && colour(edits.pixel(49, 0.5, 0.5), 0, 255, 0), "%zu pictures",
          edits.pictures.size());
}

static void testSync()
{
    // Flash and beep have to begin together, also after joining and changing rates
    for (const bool joined : {false, true}) {
        XvOutputSettings o = lossless();
        o.video.frameRate = 50;
        o.audio.sampleRate = 44100;
        const Decoded d = convert(joined ? job({"flash.mp4", "a.mp4", "flash.mp4"}, o, "sync2.mkv") : job({"flash.mp4"}, o, "sync1.mkv"));
        std::vector<double> flashes, beeps;
        const auto ignored = [&](double t) { return joined && t > 5.5 && t < 9.5; }; // a.mp4 has neither
        for (size_t i = 0; i < d.brightness.size(); ++i)
            if (d.brightness[i] > 128 && (i == 0 || d.brightness[i - 1] <= 128) && !ignored(d.times[i]))
                flashes.push_back(d.times[i]);
        double quietSince = -1;
        for (size_t i = 0; i < d.sound.size(); ++i) {
            const double t = d.soundStart + double(i) / d.rate;
            if (std::abs(d.sound[i]) > 0.2f) {
                if (t - quietSince > 0.3 && !ignored(t))
                    beeps.push_back(t);
                quietSince = t;
            }
        }
        CHECK(flashes.size() == (joined ? 12u : 6u) && beeps.size() == flashes.size(), "%zu flashes, %zu beeps", flashes.size(), beeps.size());
        for (size_t i = 0; i < std::min(flashes.size(), beeps.size()); ++i)
            CHECK(near(flashes[i], beeps[i], 0.025), "flash at %g, beep at %g", flashes[i], beeps[i]);
    }
}

static void testCombine()
{
    XvOutputSettings o = XvCatalog::preset("mp4-h264")->settings;
    XvJob j = job({"a.mp4", "song.mp3", "text.srt"}, o, "combined.mp4");
    j.merge = XvMerge::Combine;
    j.inputs[0].tracks = {0}; // without its own sound
    const Decoded d = convert(j);
    CHECK(d.videoTracks == 1 && d.audioTracks == 1 && d.subtitleTracks == 1 && d.texts.size() == 2, "%d, %d, %d, %zu", d.videoTracks, d.audioTracks,
          d.subtitleTracks, d.texts.size());
    CHECK(d.times.size() == 100 && near(double(d.sound.size()) / d.rate, 3, 0.1), "%zu pictures, %g s", d.times.size(), double(d.sound.size()) / d.rate);
    j = job({"a.mp4", "song.mp3", "text.srt"}, XvCatalog::preset("copy-mkv")->settings, "combined.mkv");
    j.merge = XvMerge::Combine;
    const Decoded copied = convert(j);
    CHECK(copied.videoTracks == 1 && copied.audioTracks == 2 && copied.subtitleTracks == 1 && copied.covers == 0, "%d, %d, %d", copied.videoTracks,
          copied.audioTracks, copied.subtitleTracks);
}

static void testRates()
{
    // Pictures with changing distance become even ones and stay in time
    const Decoded d = convert(job({"variable.mp4"}, lossless(), "even.mkv"));
    CHECK(near(double(d.times.size()), 100, 3), "%zu pictures", d.times.size());
    for (size_t i = 0; i < d.brightness.size(); ++i)
        CHECK(near(frameNumber(d.brightness[i]), double(i), 4), "picture %d at %zu", frameNumber(d.brightness[i]), i);
    XvOutputSettings o = lossless();
    o.video.frameRate = 23.976;
    const Decoded film = convert(job({"a.mp4"}, o, "film.mkv"));
    CHECK(near(double(film.times.size()), 96, 1), "%zu pictures", film.times.size());

}

// Average bit rate, in one and in two passes
static void testBitrate(const std::string &encoder)
{
    for (const bool twice : {false, true}) {
        XvOutputSettings r = lossless();
        r.video = XvCatalog::preset("mp4-h264")->settings.video;
        r.video.encoder = encoder;
        r.video.speed = encoder.rfind("libx", 0) == 0 ? "veryfast" : "5";
        r.video.rateControl = XvRateControl::Bitrate;
        r.video.bitrate = 1000;
        r.video.twoPass = twice;
        const XvJob j = job({"detail.mp4"}, r, twice ? "2.mkv" : "1.mkv");
        if (convert(j, 0).times.empty())
            continue;
        const double kbps = double(fs::file_size(j.outputPath)) * 8 / 6 / 1000;
        CHECK(kbps > 600 && kbps < 1200, "%s, %d passes: %.0f kbit/s", encoder.c_str(), twice ? 2 : 1, kbps);
    }
}

static void testAudio()
{
    Decoded d = convert(job({"surround.flac"}, XvCatalog::preset("flac")->settings, "same.flac"));
    const Decoded original = decode(media + "/surround.flac");
    CHECK(d.sound == original.sound && d.rate == 96000 && d.channels == 6, "FLAC is not lossless: %d Hz, %d channels", d.rate, d.channels);
    d = convert(job({"surround.flac"}, XvCatalog::preset("mp3-320")->settings, "stereo.mp3"));
    CHECK(d.channels == 2 && d.rate == 48000, "MP3 %d channels, %d Hz", d.channels, d.rate);
    d = convert(job({"surround.flac"}, XvCatalog::preset("opus")->settings, "surround.opus"));
    CHECK(d.channels == 6 && d.rate == 48000, "Opus %d channels, %d Hz", d.channels, d.rate);
    d = convert(job({"surround.flac"}, XvCatalog::preset("ac3")->settings, "surround.ac3"));
    CHECK(d.channels == 6 && d.rate == 48000, "AC-3 %d channels, %d Hz", d.channels, d.rate);
    for (const char *id : {"mp3-128", "m4a-aac", "flac"}) {
        d = convert(job({"cover.mp3"}, XvCatalog::preset(id)->settings, std::string("cover.") + XvCatalog::preset(id)->settings.container));
        CHECK(d.covers == 1 && near(double(d.sound.size()) / d.rate, 3, 0.1), "%s: %d covers", id, d.covers);
        CHECK(d.metadata["title"] == "Song" || d.metadata["TITLE"] == "Song", "%s: title", id);
    }
    // One channel with much room, in which the encoder of FFmpeg gets stuck by default
    for (const int kbps : {96, 176, 192, 200}) {
        XvOutputSettings mono = XvCatalog::preset("m4a-aac")->settings;
        mono.audio.bitrate = kbps;
        d = convert(job({"beeps.wav"}, mono, "beeps.m4a"));
        CHECK(d.channels == 1 && near(double(d.sound.size()) / d.rate, 4, 0.1) && loudness(d, 0, 3.9) > 0.01, "mono AAC, %d kbit/s", kbps);
    }
    // The sound of a video
    d = convert(job({"a.mp4"}, XvCatalog::preset("mp3-vbr")->settings, "sound.mp3"));
    CHECK(d.videoTracks == 0 && near(double(d.sound.size()) / d.rate, 4, 0.1), "%d", d.videoTracks);
}

static void testHdr()
{
    const Decoded kept = convert(job({"hdr.mkv"}, XvCatalog::preset("mp4-h265")->settings, "hdr.mp4"));
    CHECK(kept.transfer == AVCOL_TRC_SMPTE2084 && av_pix_fmt_desc_get(kept.format)->comp[0].depth == 10, "HDR is lost");
    const Decoded sdr = convert(job({"hdr.mkv"}, XvCatalog::preset("mp4-h264")->settings, "sdr.mp4"));
    CHECK(sdr.transfer == AVCOL_TRC_BT709 && sdr.format == AV_PIX_FMT_YUV420P, "not converted");
    // Grey stays grey, at a brightness that can be looked at
    const uint8_t *p = sdr.pixel(0, 0.5, 0.5);
    CHECK(std::abs(p[0] - p[1]) < 10 && std::abs(p[1] - p[2]) < 10 && p[1] > 60 && p[1] < 240, "%d %d %d", p[0], p[1], p[2]);
}

static void testVlc()
{
    // From an archive, which only libVLC opens
    const std::vector<XvEntry> entries = XvListEntries(media + "/archive.zip");
    CHECK(entries.size() == 2, "%zu entries", entries.size());
    if (entries.size() != 2)
        return;
    CHECK(entries[0].title == "a.mp4", "%s", entries[0].title.c_str());
    XvMediaInfo info;
    std::string error;
    CHECK(XvProbe(entries[0].url, info, error) && info.backend == XvBackend::LibVlc && near(info.duration, 4, 0.1), "%s, %g s", error.c_str(), info.duration);
    const Decoded d = convert(job({entries[0].url}, XvCatalog::preset("mp4-h264")->settings, "zip.mp4"));
    CHECK(near(double(d.times.size()), 100, 3), "%zu pictures", d.times.size());
    CHECK(!d.brightness.empty() && near(frameNumber(d.brightness[50]), 50, 4), "picture %d", frameNumber(d.brightness[50]));
    // libVLC's muxer loses what waits for the other track at the very end
    CHECK(near(double(d.sound.size()) / d.rate, 3.9, 0.15) && near(d.times[0], d.soundStart, 0.06), "%g s, starts %g", double(d.sound.size()) / d.rate, d.soundStart);
    const Decoded joined = convert(job({entries[0].url, "b.mp4"}, lossless(), "zipjoin.mkv"));
    CHECK(near(double(joined.times.size()), 150, 4), "%zu pictures", joined.times.size());
    XvPreview preview;
    CHECK(preview.open(entries[0].url), "%s", preview.error().c_str());
    const XvImage image = preview.source(2.0);
    // libVLC jumps to a key frame nearby; here they are a second apart
    CHECK(image.isValid() && near(image.rgba[0], 50 * 255 / 219, 32), "%d, %s", image.isValid() ? image.rgba[0] : -1, preview.error().c_str());

    const std::vector<XvEntry> list = XvListEntries(media + "/list.m3u");
    CHECK(list.size() == 2 && fs::equivalent(path8(list[0].url), path8(media + "/a.mp4")), "%zu entries, %s", list.size(), list.empty() ? "" : list[0].url.c_str());
    CHECK(XvListEntries(media + "/a.mp4").empty(), "a film is no list");
    XvInput forced;
    XvJob j = job({"a.mp4"}, lossless(), "forced.mkv");
    j.inputs[0].backend = XvBackend::LibVlc;
    CHECK(near(double(convert(j).times.size()), 100, 3), "libVLC only");
}

static void testPreview()
{
    XvPreview p;
    CHECK(p.open(media + "/a.mp4"), "%s", p.error().c_str());
    for (const double t : {2.0, 0.0, 3.5, 1.0, 1.04}) {
        const XvImage i = p.source(t);
        CHECK(i.width == 320 && near(i.rgba[0], std::lround(t * 25) * 255.0 / 219, 5), "at %g: %d", t, i.isValid() ? i.rgba[0] : -1);
    }
    CHECK(p.source(100).isValid(), "after the end");
    CHECK(p.source(1, 100, 100).width == 100 && p.source(1, 100, 100).height == 56, "small");
    CHECK(p.open(media + "/colours.mkv"), "%s", p.error().c_str());
    XvEdit e;
    e.crop = {160, 0, 160, 90};
    e.size = {100, 100, XvFit::Pad, true};
    const XvImage i = p.result(0.5, e, XvCatalog::preset("mp4-h264")->settings);
    CHECK(i.width == 100 && i.height == 100, "%d x %d", i.width, i.height);
    CHECK(colour(&i.rgba[(50 * 100 + 50) * 4], 0, 255, 0) && colour(&i.rgba[50 * 4], 0, 0, 0), "colours");
    CHECK(p.open(media + "/turned.mp4") && colour(&p.source(0).rgba[0], 0, 0, 255), "turned");
    CHECK(p.open(media + "/anamorphic.mpg") && p.source(1, 512, 512).width == 512 && p.source(1, 512, 512).height == 288, "aspect");
    CHECK(p.open(media + "/cover.mp3") && p.source(0).width == 200, "cover: %s", p.error().c_str());
    CHECK(!p.open(media + "/broken.mp4") && !p.source(0).isValid() && !p.error().empty(), "broken");
}

// FFmpeg loses short clips with this encoder if nothing is done about it
static void testShort()
{
    std::vector<std::pair<std::string, int>> cases;
    for (const char *encoder : {"libvvenc", "libsvtav1", "libx265", "libaom-av1", "libvpx-vp9"})
        for (const int count : {1, 2, 20, 50, 100, 150})
            if (XvCatalog::encoder(encoder))
                cases.emplace_back(encoder, count);
    parallel(cases, 5, [](const std::pair<std::string, int> &c) {
        XvOutputSettings o = lossless();
        o.audio.encoder = XvNone;
        o.video.encoder = c.first;
        o.video.speed = c.first == "libaom-av1" ? "8" : c.first == "libsvtav1" ? "10" : c.first == "libvpx-vp9" ? "5" : "";
        o.video.size = {160, 90, XvFit::Fit, true};
        const std::string name = c.first + std::to_string(c.second);
        const XvJob j = job({"short" + std::to_string(c.second) + ".mkv"}, o, name + ".mkv");
        XvTranscoder t(j);
        CHECK(t.run() == XvResult::Done, "%s: %s", name.c_str(), t.error().c_str());
        const Decoded d = decode(j.outputPath);
        CHECK(int(d.times.size()) == c.second, "%s: %zu of %d pictures", name.c_str(), d.times.size(), c.second);
    });
}

// Files that leave something out or tell nonsense
static void testOdd()
{
    for (const char *name : {"undated.mkv", "untimed.drc"}) {
        const Decoded d = convert(job({name}, lossless(), std::string(name) + ".mkv"));
        CHECK(d.times.size() == 100, "%s: %zu pictures", name, d.times.size());
        for (size_t i = 0; i < d.brightness.size(); ++i)
            CHECK(near(frameNumber(d.brightness[i]), double(i), 3), "%s: picture %d at %zu", name, frameNumber(d.brightness[i]), i);
    }
    for (const char *name : {"ycgco.mp4", "reserved.mov"}) {
        const Decoded d = convert(job({name}, lossless(), std::string(name) + ".mkv"));
        if (d.pictures.empty())
            continue;
        CHECK(colour(d.pixel(0, 0.25, 0.25), 255, 0, 0) && colour(d.pixel(0, 0.75, 0.25), 0, 255, 0) && colour(d.pixel(0, 0.25, 0.75), 0, 0, 255)
                  && colour(d.pixel(0, 0.75, 0.75), 255, 255, 255), "%s: colours", name);
    }
}

// Codecs that only know certain sizes and sample rates, and sources with unusual pictures
static void testOld()
{
    const std::vector<std::array<const char *, 3>> list = {{"mkv", "h261", "none"}, {"rm", "rv10", "none"}, {"rm", "rv20", "none"}, {"roq", "roqvideo", "roq_dpcm"},
                                                           {"wav", "none", "g726"}, {"wav", "none", "g723_1"}, {"y4m", "rawvideo", "none"}};
    for (const auto &[container, video, audio] : list) {
        XvOutputSettings o;
        o.container = container;
        o.video.encoder = video;
        o.audio.encoder = audio;
        const Decoded d = convert(job({"b.mp4"}, o, std::string(video) + audio + "." + XvCatalog::extension(o)));
        if (o.video.encoder != XvNone)
            CHECK(near(double(d.times.size()), 50, 11), "%s: %zu pictures", video, d.times.size());
        else
            CHECK(near(double(d.sound.size()) / std::max(1, d.rate), 2, 0.15) && loudness(d, 0.5, 1.5) > 0.01, "%s: sound", audio);
    }
    for (const char *name : {"blackwhite.pbm", "float.exr"}) {
        const Decoded d = convert(job({name}, lossless(), std::string(name) + ".mkv"));
        CHECK(d.times.size() == 1 && d.width == 320, "%s: %zu pictures", name, d.times.size());
    }
    // The reason is told, not only that it failed
    XvOutputSettings o;
    o.container = "ico";
    o.video.encoder = "png";
    o.audio.encoder = XvNone;
    CHECK(!run(job({"a.mp4"}, o, "large.ico")) && lastError.find("256") != std::string::npos, "%s", lastError.c_str());
}

static void testEncodings()
{
    const std::vector<std::array<std::string, 3>> files = {
        {"cyrillic.srt", "windows-1251", "Привет, мир"}, {"japanese.srt", "shift_jis", "表示ソフト"}, {"chinese.srt", "gb18030", "谢谢"}, {"old.srt", "windows-1252", "äöü 5 €"}};
    const std::vector<XvChoice> known = XvCatalog::textEncodings();
    CHECK(known.size() > 15, "%zu encodings", known.size());
    for (const auto &[file, encoding, text] : files) {
        CHECK(XvSubtitleSample(media + "/" + file, encoding) == text, "%s: %s", file.c_str(), XvSubtitleSample(media + "/" + file, encoding).c_str());
        XvJob j = job({"a.mp4", file}, lossless(), file + ".mkv");
        j.merge = XvMerge::Combine;
        j.inputs[1].textEncoding = encoding;
        const Decoded d = convert(j);
        CHECK(d.texts.size() == 1 && d.texts[0].find(text) != std::string::npos && lastWarnings.empty(), "%s: %s", file.c_str(),
              d.texts.empty() ? "nothing" : d.texts[0].c_str());
    }
    CHECK(XvSubtitleSample(media + "/old.srt") == "äöü 5 €" && XvSubtitleSample(media + "/text.srt", "", 1) == "Zweite Zeile: äöü", "automatic");
    CHECK(XvSubtitleSample(media + "/a.mp4").empty() && XvSubtitleSample(media + "/tracks.mkv").empty(), "not a file with subtitles");
    XvMediaInfo info;
    std::string error;
    CHECK(XvProbe(media + "/old.srt", info, error) && info.tracks[0].plainText, "plain text");
    for (const XvChoice &c : known)
        CHECK(XvSubtitleSample(media + "/endless.sub", c.value, 1) == "First", "%s changes English", c.value.c_str());
}

// Runs a job and ends it when the result has this length
static XvResult finishAt(const XvJob &j, double seconds, bool paused = false)
{
    XvTranscoder t(j);
    std::thread other;
    const XvResult result = t.run([&](const XvProgress &p) {
        if (other.joinable() || p.position < seconds || p.fraction == 1)
            return;
        other = std::thread([&] {
            if (paused) {
                t.setPaused(true);
                std::this_thread::sleep_for(std::chrono::milliseconds(300));
            }
            t.finish();
        });
    });
    CHECK(other.joinable(), "%s: ended by itself", j.outputPath.c_str());
    if (other.joinable())
        other.join();
    lastError = t.error();
    return result;
}

// Ending a job early and keeping what there is
static void testFinish()
{
    XvOutputSettings slow = XvCatalog::preset("mp4-h264")->settings;
    slow.video.speed = "veryslow";
    const auto check = [](const char *name, const XvJob &j, XvResult result, int chapters) {
        CHECK(result == XvResult::Done, "%s: result %d, %s", name, int(result), lastError.c_str());
        if (result != XvResult::Done)
            return;
        const Decoded d = decode(j.outputPath);
        const double picture = double(d.times.size()) / 50, sound = double(d.sound.size()) / std::max(1, d.rate);
        CHECK(d.error.empty() && picture > 0.5 && picture < 10 && near(picture, sound, 0.2), "%s: %g s of pictures, %g s of sound", name, picture, sound);
        CHECK(d.chapters == chapters && near(d.duration, picture, 0.2), "%s: %d chapters, %g s", name, d.chapters, d.duration);
    };
    XvJob j = job({"chapters.mp4"}, slow, "finished.mp4");
    check("finish", j, finishAt(j, 0.5), 1);
    j.outputPath = out + "/paused.mp4";
    check("paused", j, finishAt(j, 0.5, true), 1);
    j = job({"long.mp4", "long.mp4"}, slow, "joined.mp4");
    check("joined", j, finishAt(j, 0.5), 0);

    // Nothing has been written in the first pass
    slow.video.rateControl = XvRateControl::Bitrate;
    slow.video.bitrate = 1000;
    slow.video.twoPass = true;
    j = job({"long.mp4"}, slow, "first.mp4");
    CHECK(finishAt(j, 0.5) == XvResult::Cancelled && !std::filesystem::exists(j.outputPath), "first pass");

    // Without an end. Not every libVLC has the plugin for it.
    XvMediaInfo info;
    std::string error;
    if (!XvProbe(media + "/endless.sid", info, error)) {
        std::printf("endless.sid: %s\n", error.c_str());
        return;
    }
    j = job({"endless.sid"}, XvCatalog::preset("flac")->settings, "endless.flac");
    CHECK(finishAt(j, 2) == XvResult::Done, "endless: %s", lastError.c_str());
    const Decoded d = decode(j.outputPath);
    CHECK(d.error.empty() && double(d.sound.size()) / std::max(1, d.rate) >= 2 && loudness(d, 0.5, 1.5) > 0.01, "endless: %zu", d.sound.size());
}

// How strong this frequency is, compared with everything
static double tone(const Decoded &d, double frequency, double from, double to)
{
    double re = 0, im = 0, all = 0;
    const auto first = size_t(from * d.rate), last = std::min(size_t(to * d.rate), d.sound.size());
    for (size_t i = first; i < last; ++i) {
        const double angle = 2 * 3.14159265358979 * frequency * double(i) / d.rate;
        re += double(d.sound[i]) * std::cos(angle);
        im += double(d.sound[i]) * std::sin(angle);
        all += double(d.sound[i]) * double(d.sound[i]);
    }
    return all > 0 ? 2 * (re * re + im * im) / all / double(last - first) : 0;
}

static void testMidi()
{
    std::string reason;
    if (!XvMidiWorks(&reason)) {
        std::printf("skipped: %s\n", reason.c_str());
        return;
    }
    std::printf("%s\n", XvSoundFont().c_str());
    XvMediaInfo info;
    std::string error;
    CHECK(XvProbe(media + "/notes.mid", info, error) && info.midi && info.tracks.size() == 1 && info.tracks[0].codec == "midi", "%s", error.c_str());
    CHECK(near(info.duration, 5, 0.05), "%g s", info.duration); // and two seconds to fade away
    for (const char *name : {"notes.mid", "notes.rmi"}) {
        const Decoded d = convert(job({name}, XvCatalog::preset("flac")->settings, std::string(name) + ".flac"));
        CHECK(near(double(d.sound.size()) / std::max(1, d.rate), 5, 0.05) && d.channels == 2, "%s: %zu", name, d.sound.size());
        const double a4 = tone(d, 440, 0.2, 0.9), a5 = tone(d, 880, 2.2, 2.9);
        CHECK(a4 > 0.01 && a4 > 20 * tone(d, 466.16, 0.2, 0.9) && a4 > 20 * tone(d, 415.3, 0.2, 0.9), "%s: A4 %g", name, a4);
        CHECK(a5 > 0.01 && a5 > 20 * tone(d, 440, 2.2, 2.9), "%s: A5 %g", name, a5);
        CHECK(loudness(d, 0.2, 0.9) > 0.01 && loudness(d, 1.7, 1.95) < loudness(d, 0.2, 0.9) / 10, "%s: %g, then %g", name, loudness(d, 0.2, 0.9), loudness(d, 1.7, 1.95));
        CHECK(loudness(d, 4.9, 5) < 0.001, "%s: ends with %g", name, loudness(d, 4.9, 5));
    }
    CHECK(convert(job({"notes.mid"}, XvCatalog::preset("mp3-320")->settings, "notes.mp3")).channels == 2, "MP3");
    CHECK(!XvProbe(media + "/damaged.mid", info, error) && !error.empty(), "damaged");
    // Another sound bank, and one that is none
    XvSetSoundFont(media + "/broken.mp4");
    CHECK(!run(job({"notes.mid"}, XvCatalog::preset("flac")->settings, "none.flac")) && lastError.find("sound bank") != std::string::npos, "%s", lastError.c_str());
    XvSetSoundFont({});
}

static void testPlayer()
{
    using State = XvPlayer::State;
    const auto wait = [](int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); };
    const auto until = [&](XvPlayer &p, auto ready) {
        for (int i = 0; i < 1000 && !ready() && p.state() != State::Failed; ++i)
            wait(10);
        return ready();
    };
    std::vector<std::string> files = {"long.mp4"};
    if (XvMidiWorks())
        files.push_back("notes.mid");
    for (const std::string &file : files) {
        const char *name = file.c_str();
        // What would be heard goes into a file
        const std::string heard = out + "/" + file + ".wav";
        {
            XvPlayer p({"--aout=afile", "--audiofile-file=" + heard});
            p.open(media + "/" + file);
            CHECK(p.state() == State::Stopped, "%s", name);
            p.play();
            CHECK(until(p, [&] { return p.position() > 0.5; }), "%s: %g s, %s", name, p.position(), p.error().c_str());
            if (file != "long.mp4")
                CHECK(until(p, [&] { return p.state() == State::Stopped; }) && p.position() == 0, "%s does not end", name);
        }
        const Decoded d = decode(heard);
        CHECK(d.error.empty() && tone(d, file == "long.mp4" ? 300 : 440, 0.3, 0.45) > 0.2, "%s: %s, %g", name, d.error.c_str(), tone(d, 440, 0.3, 0.45));

        XvPlayer p({"--aout=adummy"});
        p.open(media + "/" + file);
        p.play();
        CHECK(until(p, [&] { return p.position() > 0.3; }) && near(p.duration(), file == "long.mp4" ? 20 : 5, 0.1), "%s: %g s", name, p.duration());
        p.pause();
        CHECK(until(p, [&] { return p.state() == State::Paused; }), "%s: pause", name);
        const double at = p.position();
        wait(400);
        CHECK(near(p.position(), at, 0.05), "%s goes on: %g, %g", name, at, p.position());
        p.play();
        CHECK(until(p, [&] { return p.position() > at + 0.2; }), "%s does not go on", name);
        p.seek(2);
        CHECK(until(p, [&] { return p.position() > 2.1; }) && p.position() < 4, "%s: seek %g", name, p.position());
        p.stop();
        CHECK(p.state() == State::Stopped && p.position() == 0, "%s: stop", name);
        p.seek(1.5); // chosen before it begins
        p.play();
        CHECK(p.position() == 1.5 && until(p, [&] { return p.position() > 1.7; }) && p.position() < 2.6, "%s: from %g", name, p.position());
    }
    XvPlayer p({"--aout=adummy"});
    p.open(media + "/nothing.mp3");
    p.play();
    CHECK(until(p, [&] { return p.state() != State::Playing; }) && !p.error().empty(), "missing");
}

// A camera that sees a flash and a microphone that hears a beep in the first tenth of every second of the
// computer's clock. FFmpeg makes both.
static std::string flashingCamera()
{
    XvDevice d;
    d.kind = XvDeviceKind::Camera;
    d.id = "lavfi:color=black:s=320x240:r=30,drawbox=w=iw:h=ih:color=white:t=fill:enable='lt(mod(time(0),1),0.1)',realtime";
    return XvCaptureUrl(d);
}
static std::string beepingMicrophone()
{
    XvDevice d;
    d.kind = XvDeviceKind::Microphone;
    d.id = "lavfi:aevalsrc=exprs='if(lt(mod(time(0),1),0.1),0.5*sin(2*PI*1000*t),0)':s=48000:nb_samples=480,arealtime";
    return XvCaptureUrl(d);
}

static void testCapture()
{
    // What this computer has; nothing of it is recorded here
    for (const XvDeviceKind kind : {XvDeviceKind::Screen, XvDeviceKind::Camera, XvDeviceKind::Microphone, XvDeviceKind::SystemSound}) {
        std::string problem;
        const std::vector<XvDevice> devices = XvDevices(kind, &problem);
        CHECK(!devices.empty() || !problem.empty(), "kind %d", int(kind));
        for (const XvDevice &d : devices)
            std::printf("%s: %s\n", d.name.c_str(), XvCaptureUrl(d).c_str());
        if (devices.empty())
            std::printf("%s\n", problem.c_str());
    }
    CHECK(XvIsCapture(flashingCamera()) && !XvIsCapture(media + "/a.mp4") && !XvIsCapture("http://example.org"), "address");

    XvMediaInfo info;
    std::string error;
    CHECK(XvProbe(flashingCamera(), info, error) && info.live && info.duration == 0 && info.tracks.size() == 1 && info.tracks[0].width == 320
              && info.tracks[0].frameRate == 30, "%s", error.c_str());
    CHECK(!XvProbe("capture://toaster?device=1", info, error) && error.find("toaster") != std::string::npos, "%s", error.c_str());
    XvDevice none;
    none.kind = XvDeviceKind::Camera;
    none.id = "/dev/video77";
    CHECK(!XvProbe(XvCaptureUrl(none), info, error) && !error.empty(), "no camera");

    {
        XvPreview p;
        CHECK(p.open(flashingCamera()), "%s", p.error().c_str());
        const XvImage a = p.source(0, 160, 160);
        CHECK(a.width == 160 && a.height == 120, "%d x %d", a.width, a.height);
        int white = 0;
        XvEdit edit;
        edit.crop = {40, 40, 200, 100};
        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < 40; ++i) { // is always the current picture
            const XvImage b = p.result(0, edit, lossless());
            CHECK(b.width == 200 && b.height == 100, "%d x %d", b.width, b.height);
            white += b.isValid() && b.rgba[0] > 200;
        }
        const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        CHECK(white > 0 && white < 20 && took > 1, "%d white pictures in %g s", white, took);
    }

    struct Recorded {
        XvResult result;
        Decoded d;
        int pictures = 0;
        std::vector<std::string> warnings;
    };
    const auto record = [](const XvJob &j, double seconds, double pauseAt) {
        Recorded r;
        XvTranscoder t(j);
        std::atomic<bool> begun{false};
        std::thread hand([&] {
            const auto wait = [](double s) { std::this_thread::sleep_for(std::chrono::milliseconds(int(s * 1000))); };
            while (!begun)
                wait(0.01);
            if (pauseAt > 0) {
                wait(pauseAt);
                t.setPaused(true);
                wait(1.5);
                t.setPaused(false);
            }
            wait(seconds - pauseAt);
            t.finish();
        });
        r.result = t.run([&](const XvProgress &p) { begun = begun || p.position > 0 || p.fraction == 1; }, [&](const XvImage &i) { r.pictures += i.isValid(); });
        begun = true;
        hand.join();
        lastError = t.error();
        r.warnings = t.warnings();
        if (r.result == XvResult::Done)
            r.d = decode(j.outputPath);
        return r;
    };
    for (const double pause : {0.0, 1.2}) {
        const char *name = pause > 0 ? "with a pause" : "without a pause";
        XvJob j = job({flashingCamera(), beepingMicrophone()}, XvCatalog::preset("mp4-h264")->settings, pause > 0 ? "paused.mp4" : "recorded.mp4");
        j.merge = XvMerge::Combine;
        const Recorded r = record(j, 4, pause);
        CHECK(r.result == XvResult::Done && r.warnings.empty(), "%s: %s", name, lastError.c_str());
        const double picture = double(r.d.times.size()) / 30, sound = double(r.d.sound.size()) / std::max(1, r.d.rate);
        CHECK(picture > 3.7 && picture < 5.3 && near(picture, sound, 0.2), "%s: %g s of pictures, %g s of sound", name, picture, sound);
        CHECK(r.pictures > 10, "%s: %d live pictures", name, r.pictures);
        int flashes = 0;
        for (size_t i = 3; i + 3 < r.d.brightness.size(); ++i) {
            if (r.d.brightness[i] < 128 || r.d.brightness[i - 1] > 128)
                continue;
            // The beep begins near the flash
            const double at = double(i) / 30;
            double begin = -1;
            for (double t = at - 0.3; t < at + 0.3 && begin < 0; t += 0.005)
                if (t > 0 && loudness(r.d, t, t + 0.005) > 0.05)
                    begin = t;
            CHECK(near(begin, at, 0.09), "%s: flash at %g, beep at %g", name, at, begin);
            ++flashes;
        }
        CHECK(flashes >= 3, "%s: %d flashes", name, flashes);
    }

    // Uncompressed pictures are not copied, and two passes are not possible
    XvOutputSettings o = lossless();
    o.video.encoder = XvCopy;
    CHECK(record(job({flashingCamera()}, o, "copied.mkv"), 1, 0).warnings.size() == 1, "%s", lastError.c_str());
    o = XvCatalog::preset("mp4-h264")->settings;
    o.video.rateControl = XvRateControl::Bitrate;
    o.video.bitrate = 1000;
    o.video.twoPass = true;
    const Recorded single = record(job({flashingCamera()}, o, "single.mp4"), 1, 0);
    CHECK(single.result == XvResult::Done && single.warnings.size() == 1, "%s", lastError.c_str());
    CHECK(!run(job({flashingCamera(), "a.mp4"}, o, "joined.mp4")) && lastError.find("joined") != std::string::npos, "%s", lastError.c_str());
    // Sound alone
    const Recorded voice = record(job({beepingMicrophone()}, XvCatalog::preset("mp3-128")->settings, "voice.mp3"), 1.5, 0);
    CHECK(voice.result == XvResult::Done && double(voice.d.sound.size()) / std::max(1, voice.d.rate) > 1.2 && loudness(voice.d, 0, 1.2) > 0.005, "%s", lastError.c_str());
}

static void testRaw()
{
    const auto input = [](const std::string &url) {
        XvInput i;
        i.url = url;
        return i;
    };
    const auto told = [](const std::string &name) {
        const XvRawVideo r = XvGuessRawVideo(name);
        return r.isSet() ? XvRawVideoName(r) : "unknown";
    };
    for (const auto &[name, expected] : std::map<std::string, std::string>{
             {"BasketballDrive_1920x1080_50.yuv", "1920x1080_50fps_yuv420p"},
             {"/x/800x600/Kimono1_1920x1080_24_10bit_420.yuv", "1920x1080_24fps_yuv420p10le"},
             {"akiyo_qcif.yuv", "176x144_25fps_yuv420p"},
             {"C:\\clips\\Foreman_CIF.YUV", "352x288_25fps_yuv420p"},
             {"clip-1280x720p60.nv12", "1280x720_60fps_nv12"},
             {"Film 3840\xc3\x97" "2160 29.97fps p010.yuv", "3840x2160_29.97fps_p010le"},
             {"a_1080p25_yuv422p10le.yuv", "1920x1080_25fps_yuv422p10le"},
             {"a_640x480_bgra.rgb", "640x480_25fps_bgra"},
             {"a_640x480.rgb", "640x480_25fps_rgb24"},
             {"x264_120x80_yv12_23.976fps.yuv", "120x80_23.976fps_yv12"},
             {"http://example.org/a_320x240_15.yuv?size=640x480", "320x240_15fps_yuv420p"},
             {"300_frames.yuv", "unknown"}})
        if (name.rfind("http", 0) != 0) // would ask the server
            CHECK(told(name) == expected, "%s: %s", name.c_str(), told(name).c_str());
    CHECK(XvIsRawVideo("a.YUV") && XvIsRawVideo("rawvideo://?width=1") && !XvIsRawVideo("a.y4m") && !XvIsRawVideo("yuv"), "names");

    XvOutputSettings raw;
    raw.container = "yuv";
    raw.video.encoder = "rawvideo";
    raw.audio.encoder = "aac"; // there is no place for it
    XvMediaInfo info;
    std::string error;
    CHECK(XvProbe(media + "/short50.mkv", info, error), "%s", error.c_str());
    const XvTrack detail = *info.best(XvTrackType::Video);
    const Decoded direct = convert(job({"short50.mkv"}, lossless(), "direct.mkv"), 10);

    // There and back again in every format, with and without a name that tells it
    std::vector<XvChoice> formats = XvRawFormats();
    std::erase_if(formats, [](const XvChoice &c) { return c.value == "yv12"; });
    CHECK(formats.size() > 20, "%zu formats", formats.size());
    parallel(formats, 6, [&](const XvChoice &c) {
        XvOutputSettings o = raw;
        o.video.pixelFormat = c.value;
        const XvRawVideo expected = XvRawResult(detail, {}, o);
        const std::string name = "d_" + XvRawVideoName(expected) + ".yuv";
        CHECK(expected.width == 640 && expected.height == 360 && expected.frameRate == 25 && expected.pixelFormat == c.value, "%s", name.c_str());
        XvJob j = job({"short50.mkv"}, o, name);
        XvTranscoder t(j);
        CHECK(t.run() == XvResult::Done, "%s: %s", name.c_str(), t.error().c_str());
        CHECK(int64_t(fs::file_size(j.outputPath)) == 50 * XvRawPictureBytes(expected), "%s", name.c_str());
        CHECK(XvGuessRawVideo(j.outputPath) == expected, "%s: %s", name.c_str(), told(j.outputPath).c_str());
        XvJob back = job({}, lossless(), c.value + ".mkv");
        back.inputs.push_back(input(j.outputPath));
        XvTranscoder u(back);
        CHECK(u.run() == XvResult::Done && u.warnings().empty(), "%s: %s", name.c_str(), u.error().c_str());
        const Decoded d = decode(back.outputPath, 10);
        CHECK(d.times.size() == 50 && near(d.times.back(), 49 / 25.0, 0.001) && d.width == 640, "%s: %zu pictures", name.c_str(), d.times.size());
        if (c.value.rfind("gray", 0) != 0 && d.pictures.size() == direct.pictures.size() && !d.pictures.empty()) {
            double difference = 0;
            for (size_t i = 0; i < d.pictures[9].size(); ++i)
                difference += std::abs(int(d.pictures[9][i]) - direct.pictures[9][i]);
            CHECK(difference / double(d.pictures[9].size()) < 4, "%s: differs by %g", name.c_str(), difference / double(d.pictures[9].size()));
        }
        const std::string dark = out + "/" + c.value + "/plain.yuv";
        const bool guessed = c.value == "yuv420p" || c.value == "nv12" || c.value == "yuv422p" || c.value == "uyvy422" || c.value == "yuyv422"
            || c.value == "yuv420p10le" || c.value == "p010le" || c.value == "yuv444p";
        if (guessed) {
            fs::create_directories(out + "/" + c.value);
            fs::rename(j.outputPath, dark);
            CHECK(XvGuessRawVideo(dark) == expected, "%s from its content: %s", c.value.c_str(), told(dark).c_str());
        }
    });

    // Colours, and the same with the planes exchanged
    XvJob colours = job({"colours.mkv"}, raw, "colours_320x180.yuv");
    colours.output.video.pixelFormat = "yuv420p";
    CHECK(run(colours), "%s", lastError.c_str());
    XvPreview p;
    CHECK(p.open(colours.outputPath) && p.info().raw && p.info().raw->width == 320, "%s", p.error().c_str());
    const XvImage i420 = p.source(0);
    CHECK(i420.width == 320 && colour(i420.rgba.data() + (20 * 320 + 20) * 4, 255, 0, 0, 16), "red is %d %d %d", i420.rgba[25680], i420.rgba[25681], i420.rgba[25682]);
    CHECK(p.open(XvRawVideoUrl(colours.outputPath, {320, 180, "yv12", 25})), "%s", p.error().c_str());
    const XvImage yv12 = p.source(0);
    CHECK(yv12.isValid() && yv12.rgba[(20 * 320 + 20) * 4 + 2] > 150 && yv12.rgba[(20 * 320 + 20) * 4] < 60, "red has to become blue");

    // The time of single pictures, at the frame rate of the address
    XvJob numbers = job({"a.mp4"}, raw, "numbers 100% äöü #1_320x180.yuv");
    CHECK(run(numbers), "%s", lastError.c_str());
    for (const double rate : {25.0, 29.97, 240.0}) {
        const std::string url = XvRawVideoUrl(numbers.outputPath, {320, 180, "yuv420p", rate});
        const double exact = rate == 29.97 ? 30000.0 / 1001 : rate;
        CHECK(p.open(url) && near(p.info().duration, 100 / exact, 0.001) && near(p.info().tracks[0].frameRate, exact, 0.001), "%g fps: %g s", rate, p.info().duration);
        CHECK(p.info().url == url && p.info().size == int64_t(100) * 320 * 180 * 3 / 2, "%s", p.info().url.c_str());
        for (const int n : {0, 57, 99, 3}) {
            const XvImage image = p.source(n / exact + 0.001);
            const int shown = image.isValid() ? int(std::lround(image.rgba[0] * 219 / 255.0)) : -1;
            CHECK(near(shown, n, 1.1), "%g fps: picture %d instead of %d", rate, shown, n);
        }
    }
    XvJob fast = job({}, lossless(), "fast.mkv");
    fast.inputs.push_back(input(XvRawVideoUrl(numbers.outputPath, {320, 180, "yuv420p", 240})));
    CHECK(near(double(convert(fast).times.size()), 100, 0), "240 fps");

    // Copying: only from raw to raw
    XvJob copy = job({}, raw, "copy_320x180.yuv");
    copy.inputs.push_back(input(numbers.outputPath));
    copy.output.video.encoder = XvCopy;
    CHECK(run(copy) && lastWarnings.empty(), "%s", lastError.c_str());
    const auto content = [](const std::string &file) {
        std::ifstream in(path8(file), std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    CHECK(content(copy.outputPath) == content(numbers.outputPath), "the copy differs");
    copy.output.container = "mkv";
    copy.outputPath = out + "/copied.mkv";
    CHECK(run(copy) && lastWarnings.size() == 1 && decode(copy.outputPath).codecs[0] != "rawvideo", "%s", lastError.c_str());
    XvJob compressed = job({"a.mp4"}, copy.output, "compressed_320x180.yuv");
    compressed.output.container = "yuv";
    CHECK(run(compressed) && content(compressed.outputPath) == content(numbers.outputPath), "%s", lastError.c_str());

    XvJob joined = job({"b.mp4"}, lossless(), "joined.mkv");
    joined.inputs.push_back(input(numbers.outputPath));
    const Decoded j = convert(joined);
    CHECK(near(double(j.brightness.size()), 150, 1) && near(frameNumber(j.brightness[60]), 10, 2), "%zu pictures", j.brightness.size());

    // What can be wrong
    const std::string part = out + "/part_320x180.yuv";
    fs::copy_file(path8(numbers.outputPath), part);
    fs::resize_file(part, 320 * 180 * 3 / 2 * 7 + 1000);
    XvJob broken = job({}, lossless(), "part.mkv");
    broken.inputs.push_back(input(part));
    CHECK(convert(broken).times.size() == 7 && lastWarnings.size() == 1 && lastWarnings[0].find("not complete") != std::string::npos, "a part of a picture");
    const auto refused = [&](const std::string &url, const std::string &reason) {
        const bool opened = XvProbe(url, info, error);
        CHECK(!opened && error.find(reason) != std::string::npos, "%s: %s", url.c_str(), opened ? "opened" : error.c_str());
    };
    fs::copy_file(part, out + "/odd.yuv");
    refused(out + "/odd.yuv", "size of its pictures");
    refused(XvRawVideoUrl(part, {4000, 3000, "yuv420p", 25}), "smaller than one picture");
    refused(XvRawVideoUrl(part, {320, 180, "nonsense", 25}), "nonsense");
    refused(out + "/missing_320x180.yuv", "does not exist");
    CHECK(XvListEntries(out + "/odd.yuv").empty(), "no list");
    XvJob itself = job({}, raw, "part_320x180.yuv");
    itself.inputs.push_back(input(XvRawVideoUrl(part, {320, 180, "yuv420p", 25})));
    CHECK(!run(itself) && lastError.find("also a source") != std::string::npos && fs::exists(part), "%s", lastError.c_str());

    XvOutputSettings y4m = raw;
    y4m.container = "y4m";
    CHECK(run(job({"a.mp4"}, y4m, "with a header.yuv")), "%s", lastError.c_str());
    CHECK(XvProbe(out + "/with a header.yuv", info, error) && !info.raw && info.tracks[0].width == 320, "%s", error.c_str());
}

static void testErrors()
{
    CHECK(!run(job({"nothing.mp4"}, lossless(), "e.mkv")) && !lastError.empty(), "missing");
    CHECK(!run(job({"broken.mp4"}, lossless(), "e.mkv")) && !lastError.empty(), "broken");
    CHECK(!run(job({}, lossless(), "e.mkv")), "nothing");
    CHECK(!run(job({"song.mp3"}, XvCatalog::preset("gif")->settings, "e.gif")) && !lastError.empty(), "no video");
    CHECK(!run(job({"a.mp4"}, lossless(), "no/such/folder/e.mkv")) && lastError.find("Cannot write") != std::string::npos, "%s", lastError.c_str());
    XvJob same = job({"a.mp4"}, lossless(), "e.mkv");
    same.outputPath = media + "/umlaut äöü 100%/../a.mp4";
    const auto size = fs::file_size(media + "/a.mp4");
    CHECK(!run(same) && fs::file_size(media + "/a.mp4") == size, "source overwritten");
    XvOutputSettings o = lossless();
    o.video.options = "nonsense=1";
    CHECK(!run(job({"a.mp4"}, o, "e.mkv")) && lastError.find("nonsense") != std::string::npos, "%s", lastError.c_str());
    CHECK(!fs::exists(out + "/e.mkv"), "unfinished file");
    // Names with everything
    XvJob j = job({"umlaut äöü 100%/clip #1.mp4"}, lossless(), "");
    j.outputPath = out + "/übel 100% #1.mkv";
    CHECK(convert(j).times.size() == 100, "name");

    // Stopping
    for (const int wait : {0, 50, 400}) {
        XvOutputSettings slow = XvCatalog::preset("mp4-h264")->settings;
        slow.video.speed = "placebo";
        const XvJob c = job({"long.mp4"}, slow, "cancelled.mp4");
        XvTranscoder t(c);
        XvResult result{};
        std::thread worker([&] { result = t.run(); });
        std::this_thread::sleep_for(std::chrono::milliseconds(wait));
        const auto start = std::chrono::steady_clock::now();
        t.cancel();
        worker.join();
        const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        // x264 finishes the pictures that it has begun, which takes a while on a busy computer. All of it takes 30 s or more.
        CHECK(result == XvResult::Cancelled && took < 15, "result %d after %g s", int(result), took);
        CHECK(!fs::exists(c.outputPath), "unfinished file");
    }
    // Pausing
    XvTranscoder t(job({"long.mp4"}, XvCatalog::preset("mp4-h264")->settings, "paused.mp4"));
    std::atomic<double> position{0};
    XvResult result{};
    std::thread worker([&] { result = t.run([&](const XvProgress &p) { position = p.position; }); });
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    t.setPaused(true);
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));
    const double before = position;
    std::this_thread::sleep_for(std::chrono::milliseconds(700));
    CHECK(position == before, "goes on while paused: %g, %g", before, position.load());
    t.setPaused(false);
    worker.join();
    CHECK(result == XvResult::Done, "%s", t.error().c_str());
}

static void testCatalog()
{
    std::printf("%s\n", XvCatalog::versions().c_str());
    CHECK(XvCatalog::containers().size() > 35 && XvCatalog::containers(true).size() > XvCatalog::containers().size() + 20, "%zu, %zu",
          XvCatalog::containers().size(), XvCatalog::containers(true).size());
    std::printf("%zu containers, %zu with rare ones\n", XvCatalog::containers().size(), XvCatalog::containers(true).size());
    for (const XvPreset &p : XvCatalog::presets()) {
        const XvContainerInfo *c = XvCatalog::container(p.settings.container);
        CHECK(c, "%s", p.id.c_str());
        for (const auto &[encoder, list] : {std::pair(p.settings.video.encoder, c->videoEncoders), std::pair(p.settings.audio.encoder, c->audioEncoders)})
            CHECK(encoder == XvCopy || encoder == XvNone || std::find(list.begin(), list.end(), encoder) != list.end(), "%s: %s", p.id.c_str(), encoder.c_str());
    }
    for (const XvTrackType type : {XvTrackType::Video, XvTrackType::Audio})
        for (const XvEncoderInfo &e : XvCatalog::encoders(type, "mkv", true))
            std::printf("  %s%s\n", e.id.c_str(), e.hardware ? " (hardware)" : e.common ? "" : " (rare)");
}

int main(int argc, char **argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0); // so that nothing is lost if it crashes
    av_log_set_level(AV_LOG_FATAL);
    const std::string name = argc > 1 ? argv[1] : "";
    if (name == "convert" && argc > 4) {
        const XvPreset *p = XvCatalog::preset(argv[2]);
        if (!p)
            return 2;
        XvJob j;
        j.output = p->settings;
        j.outputPath = argv[3];
        for (int i = 4; i < argc; ++i)
            j.inputs.push_back({.url = argv[i], .backend = XvBackend::Auto, .edit = {}, .tracks = {}, .textEncoding = {}});
        XvTranscoder t(j);
        const XvResult r = t.run([](const XvProgress &q) { std::printf("%5.1f%%  %.1f fps  %.2fx\n", q.fraction * 100, q.framesPerSecond, q.speed); });
        for (const std::string &w : t.warnings())
            std::printf("%s\n", w.c_str());
        std::printf("%s\n", r == XvResult::Done ? "done" : t.error().c_str());
        return r != XvResult::Done;
    }
    const std::map<std::string, std::function<void()>> cases = {
        {"probe", testProbe},     {"presets", testPresets}, {"copy", testCopy},   {"tracks", testTracks},   {"crop", testCrop},
        {"resize", testResize},   {"logo", testLogo},       {"deinterlace", testDeinterlace},       {"join", testJoin},   {"sync", testSync},       {"combine", testCombine},
        {"rates", testRates},     {"audio", testAudio},     {"hdr", testHdr},     {"vlc", testVlc},         {"preview", testPreview},
        {"errors", testErrors},   {"short", testShort}, {"odd", testOdd}, {"capture", testCapture}, {"midi", testMidi}, {"raw", testRaw}, {"player", testPlayer}, {"encodings", testEncodings}, {"finish", testFinish}, {"old", testOld},   {"catalog", testCatalog}, {"matrix0", [] { testMatrix(0, 4); }}, {"matrix1", [] { testMatrix(1, 4); }},
        {"matrix2", [] { testMatrix(2, 4); }}, {"matrix3", [] { testMatrix(3, 4); }},
        {"bitrate_libx264", [] { testBitrate("libx264"); }}, {"bitrate_libx265", [] { testBitrate("libx265"); }},
        {"bitrate_libvpx-vp9", [] { testBitrate("libvpx-vp9"); }}, {"bitrate_mpeg4", [] { testBitrate("mpeg4"); }},
    };
    const auto it = cases.find(name);
    if (it == cases.end() || argc < 3) {
        for (const auto &c : cases)
            std::printf("%s\n", c.first.c_str());
        return 2;
    }
    media = fs::absolute(argv[2]).generic_string();
    out = (fs::temp_directory_path() / ("xvtest-" + name + "-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()))).generic_string();
    fs::create_directories(out);
    it->second();
    if (failures == 0)
        fs::remove_all(out);
    else
        std::printf("%d failures, the files are in %s\n", failures.load(), out.c_str());
    return failures > 0;
}
