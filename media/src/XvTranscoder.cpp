#include "XvMedia/XvTranscoder.h"

#include "XvAudioChain.h"
#include "XvEncoder.h"
#include "XvMedia/XvCatalog.h"
#include "XvMuxer.h"
#include "XvQueue.h"
#include "XvRawVideo.h"
#include "XvSource.h"
#include "XvVideoChain.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <future>
#include <thread>

// How a file is made:
//
//   reader ──┬─ video packets ─> decoder + filters ─ frames ─> encoder ─┬─> muxer
//            ├─ audio packets ─> decoder + filters + encoder ───────────┤   (one per track)
//            └─ copied tracks and subtitles ────────────────────────────┘
//
// Joined files are read one after another by one reader. Before the next one starts, all tracks tell
// how far they got, and it begins after the longest. Combined files have a reader each.

using namespace xv;
using namespace std::chrono_literals;

namespace {

using Clock = std::chrono::steady_clock;

// One input file with the tracks that are used from it
struct Clip {
    const XvInput *input = nullptr;
    std::unique_ptr<Source> source;
    int video = -1, cover = -1;
    std::vector<int> audio, subtitles;
};

// Shared by all threads of a job
struct Shared {
    std::atomic<bool> abort{false};
    std::atomic<bool> stop{false};     // the sources end here
    std::atomic<bool> keepable{false}; // there is something that can be kept
    std::atomic<int64_t> frames{0};
    std::atomic<double> position{0};
    LiveClock clock; // of a recording
    std::function<void(const XvImage &)> picture;

    void fail(const std::string &message)
    {
        std::lock_guard lock(mutex);
        if (error.empty())
            error = message;
        abort = true;
    }
    void warn(const std::string &message)
    {
        std::lock_guard lock(mutex);
        if (std::find(warnings.begin(), warnings.end(), message) == warnings.end())
            warnings.push_back(message);
    }

    void setPaused(bool on)
    {
        std::lock_guard lock(pauseMutex);
        paused = on;
        clock.setPaused(on);
        pauseCv.notify_all();
    }
    void waitWhilePaused()
    {
        std::unique_lock lock(pauseMutex);
        pauseCv.wait(lock, [this] { return !paused || abort; });
    }

    std::mutex mutex, pauseMutex;
    std::condition_variable pauseCv;
    bool paused = false;
    std::string error;
    std::vector<std::string> warnings;
};

// A track of the result. Called by the reader only.
class Track {
public:
    virtual ~Track() = default;
    virtual void begin(Clip &clip, int track, double offset) = 0; // track -1: the clip has none
    virtual void packet(PacketPtr packet) = 0;
    virtual void end() = 0;
    virtual double length() = 0; // of the clip that ended, in seconds; waits for it
    virtual void finish(double total) = 0;
    virtual void abort() {}
    virtual void join() {}
};

// ---- Copied tracks -----------------------------------------------------------------

class CopyTrack : public Track {
public:
    CopyTrack(Muxer &muxer, Shared &shared, bool main) : m_muxer(muxer), m_shared(shared), m_main(main), m_stream(muxer.announce()) {}

    void begin(Clip &clip, int track, double offset) override
    {
        m_offset = offset;
        m_length = 0;
        m_active = track >= 0;
        if (!m_active)
            return;
        const AVStream *s = clip.source->stream(track);
        m_timeBase = s->time_base;
        if (!m_first) {
            m_first.reset(avcodec_parameters_alloc());
            check(avcodec_parameters_copy(m_first.get(), s->codecpar), "Copy");
            const XvTrack &info = clip.source->info().tracks[size_t(track)];
            m_muxer.describe(m_stream, {s->codecpar, s->time_base, s->avg_frame_rate, info.language, info.title, s->disposition});
        }
    }

    void packet(PacketPtr p) override
    {
        if (!m_active)
            return;
        if (p->dts == AV_NOPTS_VALUE)
            p->dts = p->pts != AV_NOPTS_VALUE ? p->pts : m_next;
        if (p->pts == AV_NOPTS_VALUE)
            p->pts = p->dts;
        if (p->pts == AV_NOPTS_VALUE)
            p->pts = p->dts = 0;
        m_next = p->dts + std::max<int64_t>(p->duration, 1);
        m_length = std::max(m_length, double(p->pts + p->duration) * av_q2d(m_timeBase));
        // In microseconds, as joined files can count differently
        av_packet_rescale_ts(p.get(), m_timeBase, AV_TIME_BASE_Q);
        const int64_t offset = std::llround(m_offset * AV_TIME_BASE);
        p->pts += offset;
        p->dts += offset;
        if (m_main) {
            m_shared.position = std::max(m_shared.position.load(), double(p->dts) / AV_TIME_BASE);
            ++m_shared.frames;
        }
        m_muxer.write(m_stream, std::move(p), AV_TIME_BASE_Q);
    }

    void end() override { m_next = 0; }
    double length() override { return m_length; }
    void finish(double) override { m_muxer.drop(m_stream); }

private:
    Muxer &m_muxer;
    Shared &m_shared;
    const bool m_main;
    const int m_stream;
    ParametersPtr m_first;
    AVRational m_timeBase{1, 1000};
    double m_offset = 0, m_length = 0;
    int64_t m_next = 0;
    bool m_active = false;
};

bool isText(AVCodecID id)
{
    const AVCodecDescriptor *d = avcodec_descriptor_get(id);
    return d && (d->props & AV_CODEC_PROP_TEXT_SUB);
}

// Text subtitles in another notation
class SubtitleTrack : public Track {
public:
    SubtitleTrack(Muxer &muxer, const AVCodec *encoder) : m_muxer(muxer), m_codec(encoder), m_stream(muxer.announce()) {}

    void begin(Clip &clip, int track, double offset) override
    {
        m_offset = offset;
        m_length = 0;
        m_decoder.reset();
        if (track < 0)
            return;
        m_decoder = clip.source->openDecoder(track);
        m_timeBase = clip.source->stream(track)->time_base;
        if (m_encoder)
            return;
        m_encoder.reset(avcodec_alloc_context3(m_codec));
        m_encoder->time_base = {1, 1000};
        if (m_muxer.wantsGlobalHeader())
            m_encoder->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        if (m_decoder->subtitle_header) { // styles
            m_encoder->subtitle_header = static_cast<uint8_t *>(av_mallocz(size_t(m_decoder->subtitle_header_size) + 1));
            std::memcpy(m_encoder->subtitle_header, m_decoder->subtitle_header, size_t(m_decoder->subtitle_header_size));
            m_encoder->subtitle_header_size = m_decoder->subtitle_header_size;
        }
        check(avcodec_open2(m_encoder.get(), m_codec, nullptr), "Subtitles");
        const ParametersPtr parameters(avcodec_parameters_alloc());
        check(avcodec_parameters_from_context(parameters.get(), m_encoder.get()), "Subtitles");
        const XvTrack &info = clip.source->info().tracks[size_t(track)];
        m_muxer.describe(m_stream, {parameters.get(), {1, 1000}, {0, 1}, info.language, info.title, clip.source->stream(track)->disposition});
    }

    void packet(PacketPtr p) override
    {
        if (!m_decoder || p->pts == AV_NOPTS_VALUE)
            return;
        AVSubtitle subtitle{};
        int found = 0;
        if (avcodec_decode_subtitle2(m_decoder.get(), &subtitle, &found, p.get()) < 0 || !found)
            return;
        if (subtitle.num_rects > 0) {
            const int64_t start = av_rescale_q(p->pts, m_timeBase, {1, 1000}) + subtitle.start_display_time;
            int64_t duration = av_rescale_q(p->duration, m_timeBase, {1, 1000});
            if (duration <= 0)
                duration = int64_t(int32_t(subtitle.end_display_time)) - subtitle.start_display_time;
            if (duration <= 0)
                duration = 4000; // the last one has no end in some formats
            subtitle.pts = start * 1000;
            subtitle.start_display_time = 0;
            subtitle.end_display_time = uint32_t(duration);
            PacketPtr out = makePacket();
            check(av_new_packet(out.get(), 64 * 1024), "Subtitles");
            const int size = avcodec_encode_subtitle(m_encoder.get(), out->data, out->size, &subtitle);
            if (size > 0) {
                av_shrink_packet(out.get(), size);
                out->pts = out->dts = start + std::llround(m_offset * 1000);
                out->duration = duration;
                m_length = std::max(m_length, double(start + duration) / 1000);
                m_muxer.write(m_stream, std::move(out), {1, 1000});
            }
        }
        avsubtitle_free(&subtitle);
    }

    void end() override {}
    double length() override { return m_length; }
    void finish(double) override { m_muxer.drop(m_stream); }

private:
    Muxer &m_muxer;
    const AVCodec *m_codec;
    const int m_stream;
    CodecContextPtr m_decoder, m_encoder;
    AVRational m_timeBase{1, 1000};
    double m_offset = 0, m_length = 0;
};

// ---- Encoded tracks ----------------------------------------------------------------

// The part that audio and video have in common: a queue of packets and a thread that decodes them
class DecodedTrack : public Track {
public:
    explicit DecodedTrack(Shared &shared) : m_shared(shared) {}

    void begin(Clip &clip, int track, double offset) override
    {
        Message m{Message::Begin};
        m.clip = &clip;
        m.track = track;
        m.offset = offset;
        if (track >= 0) // here, because the reader changes what it reads from later
            m.decoder = clip.source->openDecoder(track);
        // Uncompressed pictures would fill the memory. With sound in the same file the reader must not wait for them.
        const auto &tracks = clip.source->info().tracks;
        if (track >= 0 && tracks[size_t(track)].type == XvTrackType::Video
            && (clip.source->info().live || (tracks.size() == 1 && clip.source->stream(track)->codecpar->codec_id == AV_CODEC_ID_RAWVIDEO)))
            m_queue.limit(6);
        m_queue.push(std::move(m));
    }
    void packet(PacketPtr packet) override
    {
        Message m{Message::Packet};
        m.packet = std::move(packet);
        m_queue.push(std::move(m));
    }
    void end() override
    {
        Message m{Message::End};
        m_length = m.length.get_future();
        m_queue.push(std::move(m));
    }
    double length() override
    {
        while (m_length.wait_for(100ms) != std::future_status::ready)
            if (m_shared.abort)
                throw Cancelled();
        try {
            return m_length.get();
        } catch (const std::future_error &) {
            throw Cancelled();
        }
    }
    void finish(double total) override
    {
        Message m{Message::Finish};
        m.offset = total;
        m_queue.push(std::move(m));
    }
    void abort() override { m_queue.abort(); }
    void join() override
    {
        if (m_thread.joinable())
            m_thread.join();
    }

protected:
    virtual void onBegin(Clip &clip, int track, double offset) = 0;
    virtual void onFrame(AVFrame *frame) = 0;
    virtual double onEnd() = 0;
    virtual void onFinish(double total) = 0;

    void start()
    {
        m_thread = std::thread([this] { guarded([this] { run(); }); });
    }
    // Every thread of a job ends this way
    template <class Work>
    void guarded(Work work)
    {
        try {
            work();
        } catch (const std::exception &e) {
            m_shared.fail(e.what());
        } catch (const Cancelled &) {
        }
    }

    Shared &m_shared;
    AVRational m_timeBase{1, 1000};

private:
    struct Message {
        enum Kind { Begin, Packet, End, Finish } kind;
        PacketPtr packet{};
        CodecContextPtr decoder{};
        Clip *clip = nullptr;
        int track = -1;
        double offset = 0;
        std::promise<double> length{};
        Message(Kind k) : kind(k) {}
    };

    void run()
    {
        CodecContextPtr decoder;
        const FramePtr frame = makeFrame();
        const auto decode = [&](const AVPacket *packet) {
            if (!decoder)
                return;
            int error = avcodec_send_packet(decoder.get(), packet);
            // Damaged data is left out, as players do
            if (error < 0 && error != AVERROR_EOF)
                log(LogLevel::Info, "Damaged data: " + errorString(error));
            while ((error = avcodec_receive_frame(decoder.get(), frame.get())) >= 0) {
                if (frame->best_effort_timestamp != AV_NOPTS_VALUE)
                    frame->pts = frame->best_effort_timestamp;
                onFrame(frame.get());
                av_frame_unref(frame.get());
            }
            if (error == AVERROR(ENOMEM))
                check(error, "Decoder");
        };
        for (;;) {
            Message m = m_queue.pop();
            switch (m.kind) {
            case Message::Begin:
                decoder = std::move(m.decoder);
                if (decoder)
                    m_timeBase = decoder->pkt_timebase;
                onBegin(*m.clip, m.track, m.offset);
                break;
            case Message::Packet:
                decode(m.packet.get());
                break;
            case Message::End:
                decode(nullptr);
                decoder.reset();
                m.length.set_value(onEnd());
                break;
            case Message::Finish:
                onFinish(m.offset);
                return;
            }
        }
    }

    Queue<Message> m_queue{128};
    std::future<double> m_length;
    std::thread m_thread;
};

class AudioTrack : public DecodedTrack {
public:
    AudioTrack(Muxer &muxer, Shared &shared, const XvAudioSettings &settings, const XvTrack &source, const std::string &container, bool main)
        : DecodedTrack(shared), m_muxer(muxer), m_main(main), m_stream(muxer.announce())
    {
        AudioFormat format;
        format.sampleRate = source.sampleRate > 0 ? source.sampleRate : 48000;
        format.channels = source.channels > 0 ? source.channels : 2;
        // Compressed formats have no bits; decoded to 16 they lose nothing that could be heard
        const AVCodecDescriptor *d = avcodec_descriptor_get_by_name(source.codec.c_str());
        format.bits = d && (d->props & AV_CODEC_PROP_LOSSLESS) ? source.bitDepth > 0 ? source.bitDepth : 16 : 16;
        m_encoder = openAudioEncoder(settings, chooseAudioFormat(settings, format, container), muxer.wantsGlobalHeader());
        m_chain = std::make_unique<AudioChain>(m_encoder.get());
        m_language = source.language;
        m_title = source.title;
        m_disposition = source.isDefault || main ? AV_DISPOSITION_DEFAULT : 0;
        start();
    }
    ~AudioTrack() override
    {
        abort();
        join();
    }

protected:
    void onBegin(Clip &, int, double offset) override
    {
        m_offset = offset;
        m_chain->beginClip(offset);
        encode(false);
    }
    void onFrame(AVFrame *frame) override
    {
        m_chain->push(frame, m_timeBase);
        encode(false);
    }
    double onEnd() override
    {
        m_chain->endClip();
        encode(false);
        return m_chain->end() - m_offset;
    }
    void onFinish(double total) override
    {
        if (total > 0)
            m_chain->padTo(total);
        encode(true);
        send(nullptr);
        m_muxer.drop(m_stream); // if there was not a single frame
    }

private:
    void encode(bool last)
    {
        const FramePtr frame = makeFrame();
        while (m_chain->pull(frame.get(), last))
            send(frame.get());
    }
    void send(AVFrame *frame)
    {
        if (!m_described) {
            if (!frame)
                return;
            m_described = true;
            const ParametersPtr p(avcodec_parameters_alloc());
            check(avcodec_parameters_from_context(p.get(), m_encoder.get()), "Audio encoder");
            m_muxer.describe(m_stream, {p.get(), m_encoder->time_base, {0, 1}, m_language, m_title, m_disposition});
        }
        check(avcodec_send_frame(m_encoder.get(), frame), "Encoding of the sound failed");
        for (;;) {
            PacketPtr packet = makePacket();
            const int error = avcodec_receive_packet(m_encoder.get(), packet.get());
            if (error == AVERROR(EAGAIN) || error == AVERROR_EOF)
                return;
            check(error, "Encoding of the sound failed");
            if (m_main)
                m_shared.position = double(packet->pts) * av_q2d(m_encoder->time_base);
            m_muxer.write(m_stream, std::move(packet), m_encoder->time_base);
        }
    }

    Muxer &m_muxer;
    const bool m_main;
    const int m_stream;
    CodecContextPtr m_encoder;
    std::unique_ptr<AudioChain> m_chain;
    std::string m_language, m_title;
    int m_disposition = 0;
    double m_offset = 0;
    bool m_described = false;
};

class VideoTrack : public DecodedTrack {
public:
    // Without a muxer: the first of two passes
    VideoTrack(Muxer *muxer, Shared &shared, const XvVideoSettings &settings, const std::string &container, double duration, int pass, PassLog *passLog)
        : DecodedTrack(shared), m_muxer(muxer), m_settings(settings), m_container(container), m_duration(duration), m_pass(pass), m_passLog(passLog),
          m_stream(muxer ? muxer->announce() : -1)
    {
        m_encodeThread = std::thread([this] { guarded([this] { encode(); }); });
        start();
    }
    ~VideoTrack() override
    {
        abort();
        join();
    }
    void abort() override
    {
        DecodedTrack::abort();
        m_frames.abort();
    }
    void join() override
    {
        DecodedTrack::join();
        if (m_encodeThread.joinable())
            m_encodeThread.join();
    }

protected:
    void onBegin(Clip &clip, int track, double offset) override
    {
        const XvTrack &info = clip.source->info().tracks[size_t(track)];
        m_edit = clip.input->edit;
        m_source = clip.source->picture(track);
        m_language = info.language;
        m_chain.reset();
        m_offset = offset;
        m_count = 0;
        m_lastTime = AV_NOPTS_VALUE;
    }

    void onFrame(AVFrame *frame) override
    {
        const int64_t step = av_rescale_q(1, av_inv_q(m_source.frameRate), m_timeBase);
        if (frame->pts == AV_NOPTS_VALUE)
            frame->pts = m_lastTime != AV_NOPTS_VALUE ? m_lastTime + step : 0;
        else if (m_source.untimed && m_lastTime != AV_NOPTS_VALUE && frame->pts < m_lastTime + step / 4)
            frame->pts = m_lastTime + step; // FFmpeg makes up useless times for some of these
        m_lastTime = frame->pts;
        if (!m_chain) {
            if (frame->sample_aspect_ratio.num > 0)
                m_source.pixelAspect = frame->sample_aspect_ratio;
            if (!m_planned)
                plan(frame);
            m_chain = std::make_unique<VideoChain>(m_edit, m_settings, m_target, m_source);
        }
        m_chain->push(frame);
        forward();
    }

    double onEnd() override
    {
        if (m_chain) {
            m_chain->push(nullptr);
            forward();
        }
        return double(m_count) * m_target.format.frameRate.den / m_target.format.frameRate.num;
    }

    void onFinish(double) override { m_frames.push(nullptr); }

private:
    // The first picture decides about the format of the whole result
    void plan(const AVFrame *frame)
    {
        VideoFormat &out = m_target.format;
        m_settings = fixedFormat(m_settings, av_q2d(m_source.frameRate));
        if (m_container == "y4m" && m_settings.pixelFormat.empty() && isRgb(AVPixelFormat(frame->format)))
            m_settings.pixelFormat = "yuv444p"; // it knows no RGB
        if (m_container == "yuv" && m_settings.pixelFormat.empty())
            m_settings.pixelFormat = av_get_pix_fmt_name(rawFormatLike(AVPixelFormat(frame->format)));
        if (m_container == "ico" && m_settings.pixelFormat.empty())
            m_settings.pixelFormat = m_settings.encoder == "png" ? "rgba" : "bgra";
        out.format = choosePixelFormat(m_settings, AVPixelFormat(frame->format));
        int width = frame->width, height = frame->height;
        AVRational aspect = m_source.pixelAspect;
        if (m_source.orientation.turn % 180) {
            std::swap(width, height);
            aspect = av_inv_q(aspect);
        }
        const Geometry g = planPicture(width, height, av_q2d(aspect), m_edit, m_settings, out.format);
        out.width = g.width;
        out.height = g.height;
        out.pixelAspect = av_d2q(g.pixelAspect, 1000);
        out.frameRate = chooseFrameRate(m_settings, m_source.frameRate, m_container);
        out.colour = planColour(frame, out, m_settings.encoder);
        m_target.deinterlace = m_settings.deinterlace;
        // FFmpeg takes it for the end of the video when VVenC has nothing ready after the last picture. That
        // can happen as long as nothing has come out at all, which takes it up to a hundred pictures or
        // so. Short videos are encoded without looking ahead, and encode() gets everything out itself.
        m_pushOut = m_settings.encoder == "libvvenc" && m_duration * av_q2d(out.frameRate) < 300;
        if (m_pushOut)
            m_settings.options = "vvenc-params=GOPSize=8\\:PicReordering=0\\:DecodingRefreshType=none\\:LookAhead=0"
                + (m_settings.options.empty() ? "" : ":" + m_settings.options);
        m_target.palette = out.format == AV_PIX_FMT_PAL8 && m_settings.encoder == "gif";
        m_planned = true;
    }

    void forward()
    {
        const int64_t first = std::llround(m_offset * av_q2d(m_target.format.frameRate));
        for (;;) {
            FramePtr frame = makeFrame();
            if (!m_chain->pull(frame.get()))
                return;
            m_count = std::max(m_count, frame->pts + 1);
            frame->pts += first;
            m_frames.push(std::move(frame));
        }
    }

    void encode()
    {
        std::unique_ptr<VideoEncoder> encoder;
        FramePtr last;
        int64_t next = 0, packets = 0, end = INT64_MAX, firstFrame = 0;
        const auto send = [&](AVFrame *frame) {
            encoder->send(frame);
            for (;;) {
                PacketPtr packet = makePacket();
                if (!encoder->receive(packet.get()))
                    return;
                if (packet->pts >= end)
                    continue;
                ++packets;
                if (packet->pts != AV_NOPTS_VALUE)
                    m_shared.position = std::max(m_shared.position.load(), double(packet->pts) * av_q2d(encoder->context()->time_base));
                ++m_shared.frames;
                if (packet->duration <= 0)
                    packet->duration = 1;
                if (m_muxer)
                    m_muxer->write(m_stream, std::move(packet), encoder->context()->time_base);
            }
        };
        std::chrono::steady_clock::time_point shown{};
        while (FramePtr frame = m_frames.pop()) {
            m_shared.waitWhilePaused();
            if (m_shared.picture && std::chrono::steady_clock::now() - shown > 100ms) {
                shown = std::chrono::steady_clock::now();
                m_shared.picture(toImage(frame.get(), av_q2d(m_target.format.pixelAspect), 960));
            }
            if (!encoder) {
                encoder = std::make_unique<VideoEncoder>(m_settings, m_target.format, m_muxer && m_muxer->wantsGlobalHeader(), frame.get(), m_pass,
                                                         m_passLog);
                const ParametersPtr p(avcodec_parameters_alloc());
                check(avcodec_parameters_from_context(p.get(), encoder->context()), "Video encoder");
                if (m_muxer)
                    m_muxer->describe(m_stream, {p.get(), encoder->context()->time_base, m_target.format.frameRate, m_language, "", AV_DISPOSITION_DEFAULT});
                next = firstFrame = frame->pts;
            }
            // A joined clip whose sound is longer: its last picture stays
            for (; last && next < frame->pts; ++next) {
                const FramePtr copy(av_frame_clone(last.get()));
                copy->pts = next;
                send(copy.get());
            }
            if (frame->pts < next)
                continue;
            next = frame->pts + 1;
            last.reset(av_frame_clone(frame.get()));
            send(frame.get());
        }
        if (!encoder)
            throw Error("No picture of the video could be decoded");
        if (m_pushOut) {
            const int64_t sent = next - firstFrame;
            end = next;
            for (int i = 0; packets < sent && i < 500; ++i) {
                const FramePtr copy(av_frame_clone(last.get()));
                copy->pts = next++;
                send(copy.get());
            }
            if (packets < sent)
                packets = 0;
        } else {
            send(nullptr);
        }
        if (packets == 0 && m_muxer) // the first of two passes has no other result than its log
            throw Error("The encoder " + m_settings.encoder + " returned nothing. Choose another one.");
    }

    Muxer *m_muxer;
    XvVideoSettings m_settings;
    const std::string m_container;
    const double m_duration; // of the result, 0 if unknown
    const int m_pass;
    PassLog *m_passLog;
    const int m_stream;

    XvEdit m_edit;
    Source::Picture m_source;
    bool m_planned = false, m_pushOut = false;
    std::string m_language;
    VideoTarget m_target;
    std::unique_ptr<VideoChain> m_chain;
    double m_offset = 0;
    int64_t m_count = 0, m_lastTime = AV_NOPTS_VALUE;

    Queue<FramePtr> m_frames{8};
    std::thread m_encodeThread;
};

bool sameFile(const std::string &a, const std::string &b)
{
    std::error_code ec;
    return std::filesystem::equivalent(toPath(fileOf(a)), toPath(b), ec) && !ec;
}

} // namespace

// ---- The job -----------------------------------------------------------------------

class XvTranscoder::Impl {
public:
    explicit Impl(XvJob j) : job(std::move(j)) {}

    XvResult run(const std::function<void(const XvProgress &)> &callback);

    XvJob job;
    Shared shared;
    std::atomic<bool> cancelled{false};

private:
    // Files that are read one after another, and which track of them goes where
    struct Lane {
        std::vector<Clip *> clips;
        struct Route {
            std::unique_ptr<Track> track;
            std::vector<int> sources; // track number in each clip, -1: none
        };
        std::vector<Route> routes;
        std::vector<int> covers; // of the first clip
    };

    void check();
    void openClips();
    void chooseTracks(Clip &clip);
    void adaptToDevices();
    void resolveCopies();
    void requireSame(const std::vector<int> &sources, const char *what);
    void addTracks(Lane &lane, Muxer *muxer, int pass, bool withVideo, size_t &audioCount, bool main);
    void runPass(int pass, int passes, const std::function<void(const XvProgress &)> &callback);
    void read(Lane &lane, Muxer *muxer, int cover, const Clip *coverClip);

    const XvContainerInfo *container = nullptr;
    XvOutputSettings settings; // of the job, with everything resolved
    std::vector<std::unique_ptr<Clip>> clips;
    PassLog passLog;
    double duration = 0;
};

void XvTranscoder::Impl::check()
{
    if (job.inputs.empty())
        throw Error("There is nothing to convert");
    if (job.outputPath.empty())
        throw Error("There is no name for the output file");
    settings = job.output;
    container = XvCatalog::container(settings.container);
    if (!container)
        throw Error("Unknown container: " + settings.container);
    for (const XvInput &input : job.inputs)
        if (sameFile(input.url, job.outputPath))
            throw Error("The output file is also a source: " + job.outputPath);
    if (settings.video.encoder != XvNone && !container->video)
        settings.video.encoder = XvNone;
    if (settings.audio.encoder != XvNone && !container->audio)
        settings.audio.encoder = XvNone;
    for (const std::string &encoder : {settings.video.encoder, settings.audio.encoder})
        if (encoder != XvCopy && encoder != XvNone && !avcodec_find_encoder_by_name(encoder.c_str()))
            throw Error("This FFmpeg has no encoder " + encoder);
    if ((container->muxer == "hls" || container->muxer == "dash") && settings.video.gop <= 0)
        settings.video.gop = 60; // a segment can only begin with a key frame
    if (container->id == "avi" && settings.video.bFrames < 0)
        settings.video.bFrames = 0; // AVI has no presentation times, so they would delay the picture
}

void XvTranscoder::Impl::openClips()
{
    clips.clear();
    for (const XvInput &input : job.inputs) {
        auto clip = std::make_unique<Clip>();
        clip->input = &input;
        try {
            Source::Options options;
            options.stop = &shared.stop;
            options.textEncoding = input.textEncoding;
            options.clock = &shared.clock;
            clip->source = std::make_unique<Source>(input.url, input.backend, shared.abort, options);
        } catch (const std::exception &e) {
            throw Error(fileOf(input.url) + ": " + e.what());
        }
        chooseTracks(*clip);
        clips.push_back(std::move(clip));
    }
    duration = 0;
    for (const auto &clip : clips) {
        const double length = clip->source->info().duration;
        if (clip->source->info().live && job.merge == XvMerge::Join && clips.size() > 1)
            throw Error("A recording cannot be joined with something else. Record it first.");
        if (job.merge == XvMerge::Join || clips.size() == 1) {
            if (length <= 0) {
                duration = 0;
                break;
            }
            duration += length;
        } else {
            duration = std::max(duration, length);
        }
    }
}

void XvTranscoder::Impl::chooseTracks(Clip &clip)
{
    const XvMediaInfo &info = clip.source->info();
    const auto add = [&](const XvTrack &t, bool chosen) {
        switch (t.type) {
        case XvTrackType::Video:
            if (t.coverArt)
                clip.cover = clip.cover < 0 ? t.index : clip.cover;
            else if (chosen && clip.video < 0)
                clip.video = t.index;
            break;
        case XvTrackType::Audio:
            if (t.decodable || settings.audio.encoder == XvCopy)
                clip.audio.push_back(t.index);
            break;
        case XvTrackType::Subtitle:
            clip.subtitles.push_back(t.index);
            break;
        case XvTrackType::Other:
            break;
        }
    };
    if (clip.input->tracks.empty()) {
        for (const XvTrack &t : info.tracks)
            add(t, false);
        const XvTrack *video = info.best(XvTrackType::Video);
        clip.video = video ? video->index : -1;
    } else {
        for (const int index : clip.input->tracks)
            if (index >= 0 && index < int(info.tracks.size()))
                add(info.tracks[size_t(index)], true);
    }
    if (settings.video.encoder == XvNone)
        clip.video = -1;
    if (settings.audio.encoder == XvNone)
        clip.audio.clear();
    if (!settings.subtitles)
        clip.subtitles.clear();
    if (clip.video < 0 && clip.audio.empty() && clip.subtitles.empty())
        throw Error("Nothing of " + fileOf(info.url) + " can be used for this format");
}

// Tracks that should be copied into a container that cannot hold them are encoded instead
void XvTranscoder::Impl::resolveCopies()
{
    const auto resolve = [&](std::string &encoder, const std::vector<std::string> &usual, bool video) {
        if (encoder != XvCopy)
            return;
        for (const auto &clip : clips) {
            std::vector<int> tracks = clip->audio;
            if (video)
                tracks = clip->video >= 0 ? std::vector<int>{clip->video} : std::vector<int>{};
            for (const int t : tracks) {
                const AVCodecID id = clip->source->stream(t)->codecpar->codec_id;
                const bool raw = clip->source->info().raw.has_value();
                if (video && container->id == "yuv" ? raw : !raw && canStore(*container, id))
                    continue;
                if (raw) {
                    encoder = usual.empty() ? throw Error(container->label + " cannot hold raw video") : usual.front();
                    shared.warn("Raw video is not copied, because most programs could not open it. It was encoded with " + encoder + ".");
                    return;
                }
                if (usual.empty())
                    throw Error(container->label + " cannot hold " + avcodec_get_name(id));
                encoder = usual.front();
                shared.warn(container->label + " cannot hold " + avcodec_get_name(id) + ". It was converted with " + encoder + ".");
                return;
            }
        }
    };
    resolve(settings.video.encoder, container->videoEncoders, true);
    resolve(settings.audio.encoder, container->audioEncoders, false);
    if (settings.video.encoder == XvCopy)
        for (const XvInput &input : job.inputs)
            if (input.edit != XvEdit()) {
                shared.warn("Cropping, resizing and the logo need the video to be encoded again. They were left out.");
                break;
            }
}

// Copied tracks can only be joined if a decoder does not notice where they meet
void XvTranscoder::Impl::requireSame(const std::vector<int> &sources, const char *what)
{
    const AVCodecParameters *first = nullptr;
    for (size_t i = 0; i < clips.size(); ++i) {
        if (sources[i] < 0)
            throw Error(std::string("These files cannot be joined without encoding: ") + fileOf(clips[i]->input->url) + " has no " + what);
        const AVCodecParameters *p = clips[i]->source->stream(sources[i])->codecpar;
        if (!first) {
            first = p;
            continue;
        }
        const bool inBand = container->muxer == "mpegts" || container->muxer == "mpeg" || container->muxer == "dvd";
        const bool header = inBand || first->extradata_size == 0 || p->extradata_size == 0
            || (first->extradata_size == p->extradata_size && std::memcmp(first->extradata, p->extradata, size_t(p->extradata_size)) == 0);
        if (p->codec_id != first->codec_id || p->width != first->width || p->height != first->height || p->sample_rate != first->sample_rate
            || p->ch_layout.nb_channels != first->ch_layout.nb_channels || !header
            || (p->codec_id == AV_CODEC_ID_RAWVIDEO && (p->format != first->format || p->codec_tag != first->codec_tag)))
            throw Error(std::string("These files cannot be joined without encoding: the ") + what + " of " + fileOf(clips[i]->input->url)
                        + " differs from the first file. Choose an encoder.");
    }
}

void XvTranscoder::Impl::addTracks(Lane &lane, Muxer *muxer, int pass, bool withVideo, size_t &audioCount, bool main)
{
    const auto addRoute = [&](std::unique_ptr<Track> track, std::vector<int> sources) {
        lane.routes.push_back({std::move(track), std::move(sources)});
    };
    if (withVideo) {
        std::vector<int> sources;
        for (const Clip *clip : lane.clips) {
            if (clip->video < 0)
                throw Error("These files cannot be joined: " + fileOf(clip->input->url) + " has no video");
            sources.push_back(clip->video);
        }
        if (settings.video.encoder == XvCopy) {
            if (lane.clips.size() > 1)
                requireSame(sources, "video");
            addRoute(std::make_unique<CopyTrack>(*muxer, shared, main), sources);
        } else {
            addRoute(std::make_unique<VideoTrack>(muxer, shared, settings.video, container->id, duration, pass, &passLog), sources);
        }
        main = false;
    }
    if (!muxer)
        return;

    // Joined files share the audio tracks that all have. A silent clip gets silence.
    size_t count = 0, most = 0;
    for (const Clip *clip : lane.clips) {
        const size_t n = clip->audio.size();
        count = count == 0 ? n : n == 0 ? count : std::min(count, n);
        most = std::max(most, n);
    }
    if (!container->severalAudioTracks && audioCount + count > 1) {
        count = audioCount == 0 ? 1 : 0;
        shared.warn(container->label + " holds one audio track. The others were left out.");
    } else if (count < most) {
        shared.warn("Not all of the joined files have the same number of audio tracks. Only those that all have were used.");
    }
    for (size_t i = 0; i < count; ++i) {
        std::vector<int> sources;
        const XvTrack *first = nullptr;
        for (const Clip *clip : lane.clips) {
            sources.push_back(i < clip->audio.size() ? clip->audio[i] : -1);
            if (!first && sources.back() >= 0)
                first = &clip->source->info().tracks[size_t(sources.back())];
        }
        if (settings.audio.encoder == XvCopy) {
            if (lane.clips.size() > 1)
                requireSame(sources, "audio");
            addRoute(std::make_unique<CopyTrack>(*muxer, shared, main), sources);
        } else {
            addRoute(std::make_unique<AudioTrack>(*muxer, shared, settings.audio, *first, container->id, main), sources);
        }
        main = false;
        ++audioCount;
    }

    const Clip &firstClip = *lane.clips.front();
    for (size_t i = 0; i < firstClip.subtitles.size(); ++i) {
        std::vector<int> sources;
        const AVCodecID id = firstClip.source->stream(firstClip.subtitles[i])->codecpar->codec_id;
        for (const Clip *clip : lane.clips) {
            const int track = i < clip->subtitles.size() ? clip->subtitles[i] : -1;
            const AVCodecID other = track >= 0 ? clip->source->stream(track)->codecpar->codec_id : id;
            sources.push_back(other == id || (isText(other) && isText(id)) ? track : -1);
        }
        const AVCodec *encoder = nullptr;
        const bool sameKind = std::all_of(lane.clips.begin(), lane.clips.end(), [&, c = size_t(0)](const Clip *clip) mutable {
            const int track = sources[c++];
            return track < 0 || clip->source->stream(track)->codecpar->codec_id == id;
        });
        const bool copy = canStore(*container, id) && (sameKind || !isText(id));
        if (!copy && isText(id) && avcodec_find_decoder(id))
            for (const char *name : {"mov_text", "subrip", "webvtt", "ass"})
                if (const AVCodec *e = avcodec_find_encoder_by_name(name); e && !encoder && canStore(*container, e->id))
                    encoder = e;
        if (copy)
            addRoute(std::make_unique<CopyTrack>(*muxer, shared, false), sources);
        else if (encoder)
            addRoute(std::make_unique<SubtitleTrack>(*muxer, encoder), sources);
        else if (container->video) // nobody expects them in an MP3
            shared.warn(container->label + " cannot hold subtitles of the type " + avcodec_get_name(id) + ". They were left out.");
    }
}

void XvTranscoder::Impl::read(Lane &lane, Muxer *muxer, int cover, const Clip *coverClip)
{
    double offset = 0;
    for (size_t c = 0; c < lane.clips.size(); ++c) {
        Clip &clip = *lane.clips[c];
        std::vector<Track *> targets(clip.source->info().tracks.size(), nullptr);
        for (Lane::Route &route : lane.routes) {
            route.track->begin(clip, route.sources[c], offset);
            if (route.sources[c] >= 0)
                targets[size_t(route.sources[c])] = route.track.get();
        }
        PacketPtr packet = makePacket();
        while (clip.source->read(packet.get())) {
            shared.keepable = muxer != nullptr;
            if (!clip.source->info().live) // devices go on, but nothing of it is used
                shared.waitWhilePaused();
            const int index = packet->stream_index;
            if (Track *target = targets[size_t(index)]) {
                target->packet(std::move(packet));
                packet = makePacket();
            } else if (muxer && cover >= 0 && &clip == coverClip && index == clip.cover) {
                packet->pts = packet->dts = 0;
                packet->duration = 0;
                muxer->write(cover, std::move(packet), {1, 1000});
                cover = -1;
                packet = makePacket();
            }
            av_packet_unref(packet.get());
        }
        for (Lane::Route &route : lane.routes)
            route.track->end();
        if (muxer && clip.source->hadOldText()
            && std::any_of(clip.subtitles.begin(), clip.subtitles.end(), [&](int track) { return targets[size_t(track)]; }))
            shared.warn("The subtitles are not in UTF-8 and were taken for Western European (Windows-1252). If letters are wrong, choose "
                        "their encoding.");
        if (muxer && !clip.source->broken().empty())
            shared.warn(clip.source->info().live ? "The recording ended by itself: " + clip.source->broken() + "."
                                                 : fileOf(clip.input->url) + " could not be read to the end (" + clip.source->broken() + ").");
        if (clip.source->info().live && clip.video >= 0) {
            // Cameras deliver fewer pictures when it is dark; a screen always could deliver all
            const double wanted = shared.position * clip.source->info().tracks[size_t(clip.video)].frameRate;
            if (parseCapture(clip.input->url).kind == XvDeviceKind::Screen && shared.position > 3 && double(clip.source->pictures()) < 0.8 * wanted)
                shared.warn("The computer was too slow for all pictures of the screen. A faster setting of the encoder, a lower frame rate or a "
                            "smaller part of the screen helps.");
        }
        double longest = 0;
        if (lane.clips.size() > 1)
            for (Lane::Route &route : lane.routes)
                longest = std::max(longest, route.track->length());
        offset += longest;
        if (shared.stop)
            break;
    }
    if (cover >= 0 && muxer)
        muxer->drop(cover);
    for (Lane::Route &route : lane.routes)
        route.track->finish(lane.clips.size() > 1 ? offset : 0);
}

void XvTranscoder::Impl::runPass(int pass, int passes, const std::function<void(const XvProgress &)> &callback)
{
    if (clips.empty())
        openClips();
    shared.position = 0;
    shared.frames = 0;
    const bool writes = pass == passes;
    std::unique_ptr<Muxer> muxer;
    if (writes)
        muxer = std::make_unique<Muxer>(job.outputPath, *container, settings.muxerOptions, shared.abort);

    // Who reads what
    std::vector<Lane> lanes;
    if (job.merge == XvMerge::Join || clips.size() == 1) {
        lanes.emplace_back();
        for (const auto &clip : clips)
            lanes[0].clips.push_back(clip.get());
    } else {
        for (const auto &clip : clips)
            lanes.emplace_back().clips.push_back(clip.get());
    }
    int cover = -1;
    const Clip *coverClip = nullptr;
    size_t audioCount = 0;
    bool hasVideo = false;
    for (Lane &lane : lanes) {
        const bool video = !hasVideo && std::any_of(lane.clips.begin(), lane.clips.end(), [](const Clip *c) { return c->video >= 0; });
        hasVideo = hasVideo || video;
        addTracks(lane, muxer.get(), passes > 1 ? pass : 0, video, audioCount, &lane == &lanes.front() || video);
    }
    std::erase_if(lanes, [](const Lane &lane) { return lane.routes.empty(); });
    if (lanes.empty())
        throw Error("Nothing of these files can be used for this format");

    // The cover of music files
    static const std::string withCover[] = {"mp3", "m4a", "flac", "mp4", "mov"};
    if (muxer && !hasVideo && std::find(std::begin(withCover), std::end(withCover), container->id) != std::end(withCover)) {
        for (const auto &clip : clips) {
            if (clip->cover < 0)
                continue;
            const AVStream *s = clip->source->stream(clip->cover);
            if (s->codecpar->codec_id != AV_CODEC_ID_MJPEG && s->codecpar->codec_id != AV_CODEC_ID_PNG)
                continue;
            coverClip = clip.get();
            cover = muxer->announce();
            muxer->describe(cover, {s->codecpar, {1, 1000}, {0, 1}, "", "", AV_DISPOSITION_ATTACHED_PIC});
            break;
        }
    }
    if (muxer && settings.metadata)
        muxer->setMetadata(clips.front()->source->format()->metadata);
    if (muxer && settings.chapters) {
        double offset = 0;
        for (const auto &clip : clips) {
            for (const XvChapter &c : clip->source->info().chapters)
                muxer->addChapter(offset + c.start, offset + c.end, c.title);
            if (job.merge == XvMerge::Combine)
                break;
            offset += clip->source->info().duration;
        }
    }

    const auto start = Clock::now();
    shared.clock.start();
    std::vector<std::thread> readers;
    std::atomic<int> running{int(lanes.size())};
    std::mutex doneMutex;
    std::condition_variable doneCv;
    const auto abortTracks = [&] {
        for (Lane &lane : lanes)
            for (Lane::Route &route : lane.routes)
                route.track->abort();
    };
    for (Lane &lane : lanes)
        readers.emplace_back([&, &lane = lane] {
            try {
                read(lane, muxer.get(), &lane == &lanes.front() || lane.clips.front() == coverClip ? cover : -1, coverClip);
                for (Lane::Route &route : lane.routes)
                    route.track->join();
            } catch (const std::exception &e) {
                shared.fail(e.what());
            } catch (const Cancelled &) {
            }
            std::lock_guard lock(doneMutex);
            --running;
            doneCv.notify_all();
        });

    const auto report = [&](bool last) {
        if (!callback)
            return;
        XvProgress p;
        const double elapsed = std::max(0.001, std::chrono::duration<double>(Clock::now() - start).count());
        p.position = shared.position;
        p.pass = pass;
        p.passes = passes;
        p.speed = p.position / elapsed;
        p.framesPerSecond = hasVideo ? double(shared.frames) / elapsed : 0;
        p.bytes = muxer ? muxer->bytes() : 0;
        p.fraction = -1;
        if (duration > 0) {
            const double done = last ? 1 : std::clamp(p.position / duration, 0.0, 1.0);
            p.fraction = (pass - 1 + done) / passes;
            if (p.speed > 0)
                p.remaining = std::max(0.0, duration - p.position) / p.speed + duration / p.speed * (passes - pass);
        } else if (last && writes) {
            p.fraction = 1;
        }
        callback(p);
    };
    {
        std::unique_lock lock(doneMutex);
        while (!doneCv.wait_for(lock, 200ms, [&] { return running == 0; })) {
            lock.unlock();
            if (shared.abort) {
                abortTracks();
                shared.setPaused(false);
            } else {
                report(false);
            }
            lock.lock();
        }
    }
    for (std::thread &t : readers)
        t.join();
    if (shared.abort)
        abortTracks();
    lanes.clear(); // ends the threads of the tracks
    if (shared.abort)
        throw Cancelled();
    if (muxer) {
        if (shared.stop)
            muxer->endChapters(shared.position);
        muxer->finish();
    }
    report(true);
    clips.clear();
}

// What is recorded has to be encoded as fast as it comes
void XvTranscoder::Impl::adaptToDevices()
{
    if (std::none_of(clips.begin(), clips.end(), [](const auto &c) { return c->source->info().live; }))
        return;
    XvVideoSettings &v = settings.video;
    for (const auto &clip : clips)
        if (v.encoder == XvCopy && clip->video >= 0 && clip->source->info().live
            && !container->videoEncoders.empty()
            && (clip->source->stream(clip->video)->codecpar->codec_id == AV_CODEC_ID_RAWVIDEO
                || clip->source->stream(clip->video)->codecpar->codec_id == AV_CODEC_ID_WRAPPED_AVFRAME)) {
            v.encoder = container->videoEncoders.front();
            shared.warn("The pictures come uncompressed and would need hundreds of megabytes per second. They were encoded with " + v.encoder + ".");
        }
    if (v.speed.empty())
        v.speed = v.encoder == "libx264" || v.encoder == "libx265" ? "veryfast" : v.encoder == "libsvtav1" ? "10" : "";
}

XvResult XvTranscoder::Impl::run(const std::function<void(const XvProgress &)> &callback)
{
    initFFmpeg();
    const auto failed = [this](const std::string &message) {
        shared.fail(message);
        return XvResult::Failed;
    };
    try {
        check();
        openClips();
        adaptToDevices();
        resolveCopies();
        const XvEncoderInfo *encoder = XvCatalog::encoder(settings.video.encoder);
        const bool video = std::any_of(clips.begin(), clips.end(), [](const auto &c) { return c->video >= 0; });
        const bool twoPass = video && settings.video.twoPass && settings.video.rateControl == XvRateControl::Bitrate && encoder && encoder->twoPass;
        // A live stream would be another one the second time
        const bool live = duration <= 0 && std::any_of(clips.begin(), clips.end(), [](const auto &c) {
            return c->source->info().backend == XvBackend::LibVlc || c->input->url.find("://") != std::string::npos;
        });
        if (twoPass && live)
            shared.warn("The length of the source is not known, so it was encoded in one pass.");
        const int passes = twoPass && !live ? 2 : 1;
        for (int pass = 1; pass <= passes; ++pass)
            runPass(pass, passes, callback);
        return XvResult::Done;
    } catch (const std::exception &e) {
        clips.clear();
        return failed(e.what());
    } catch (const Cancelled &) {
        clips.clear();
        if (!cancelled)
            return failed("The conversion was interrupted");
        return XvResult::Cancelled;
    }
}

XvTranscoder::XvTranscoder(XvJob job) : d(std::make_unique<Impl>(std::move(job))) {}
XvTranscoder::~XvTranscoder() = default;

XvResult XvTranscoder::run(const std::function<void(const XvProgress &)> &progress, const std::function<void(const XvImage &)> &picture)
{
    d->shared.picture = picture;
    return d->run(progress);
}

void XvTranscoder::cancel()
{
    d->cancelled = true;
    d->shared.abort = true;
    d->shared.setPaused(false);
}

void XvTranscoder::finish()
{
    if (!d->shared.keepable)
        return cancel();
    d->shared.stop = true;
    d->shared.setPaused(false);
}

void XvTranscoder::setPaused(bool paused)
{
    d->shared.setPaused(paused);
}

std::string XvTranscoder::error() const
{
    std::lock_guard lock(d->shared.mutex);
    return d->shared.error;
}

std::vector<std::string> XvTranscoder::warnings() const
{
    std::lock_guard lock(d->shared.mutex);
    return d->shared.warnings;
}
