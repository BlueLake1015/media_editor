#include "XvMedia/XvPreview.h"

#include "XvSource.h"
#include "XvVideoChain.h"

#include <algorithm>
#include <cmath>
#include <utility>

using namespace xv;

class XvPreview::Impl {
public:
    void open(const std::string &url, XvBackend backend)
    {
        source = std::make_unique<Source>(url, backend, abort);
        const XvTrack *video = source->info().best(XvTrackType::Video);
        if (!video)
            for (const XvTrack &t : source->info().tracks)
                if (t.type == XvTrackType::Video && t.decodable)
                    video = &t; // a cover is better than nothing
        track = video ? video->index : -1;
        if (track >= 0)
            decoder = source->openDecoder(track);
    }

    // Of a device. Those that have waited since the last time are skipped.
    const AVFrame *newestFrame()
    {
        const PacketPtr packet = makePacket();
        FramePtr next = makeFrame();
        while (source->read(packet.get())) {
            const bool fresh = source->age() < 0.1;
            if (packet->stream_index == track)
                avcodec_send_packet(decoder.get(), packet.get());
            av_packet_unref(packet.get());
            bool found = false;
            while (avcodec_receive_frame(decoder.get(), next.get()) >= 0) {
                frame = std::exchange(next, makeFrame());
                found = true;
            }
            if (found && fresh)
                return frame.get();
        }
        throw Error(source->broken().empty() ? "The device delivers no picture" : "The device delivers no picture: " + source->broken());
    }

    // The picture that is seen at this time
    const AVFrame *frameAt(double seconds)
    {
        if (track < 0)
            throw Error("This file has no video");
        if (source->info().live)
            return newestFrame();
        if (frame && std::abs(seconds - time) < 1e-6)
            return frame.get();
        const AVRational timeBase = source->stream(track)->time_base;
        if (seconds > 0 || frame) {
            source->seek(std::max(0.0, seconds));
            if (source->info().backend == XvBackend::LibVlc)
                decoder = source->openDecoder(track); // it has been opened again
            else
                avcodec_flush_buffers(decoder.get());
        }
        FramePtr best, next = makeFrame();
        const PacketPtr packet = makePacket();
        bool more = true;
        while (more) {
            more = source->read(packet.get());
            if (more && packet->stream_index != track) {
                av_packet_unref(packet.get());
                continue;
            }
            avcodec_send_packet(decoder.get(), more ? packet.get() : nullptr);
            av_packet_unref(packet.get());
            while (avcodec_receive_frame(decoder.get(), next.get()) >= 0) {
                const int64_t pts = next->best_effort_timestamp;
                const bool late = pts != AV_NOPTS_VALUE && double(pts) * av_q2d(timeBase) > seconds + 1e-3;
                if (!best || !late)
                    best = std::exchange(next, makeFrame());
                if (late) {
                    more = false;
                    break;
                }
            }
        }
        if (!best)
            throw Error("There is no picture at this time");
        frame = std::move(best);
        time = seconds;
        return frame.get();
    }

    XvImage render(const AVFrame *input, const XvEdit &edit, const XvVideoSettings &settings, const VideoFormat &size)
    {
        VideoTarget target;
        target.format = size;
        target.format.format = AV_PIX_FMT_RGB0;
        target.format.colour = planColour(input, target.format, "");
        target.allFrames = false;
        Source::Picture picture = source->picture(track);
        picture.pixelAspect = aspectOf(input);
        VideoChain chain(edit, settings, target, picture);
        const FramePtr copy(av_frame_clone(input));
        chain.push(copy.get());
        chain.push(nullptr);
        const FramePtr out = makeFrame();
        if (!chain.pull(out.get()))
            throw Error("The preview cannot be made");
        XvImage image;
        image.width = out->width;
        image.height = out->height;
        image.pixelAspect = av_q2d(size.pixelAspect);
        image.rgba.resize(size_t(out->width) * size_t(out->height) * 4);
        const int row = out->width * 4;
        for (int y = 0; y < out->height; ++y)
            std::copy_n(out->data[0] + y * out->linesize[0], row, image.rgba.data() + size_t(y) * size_t(row));
        for (size_t i = 3; i < image.rgba.size(); i += 4)
            image.rgba[i] = 255;
        return image;
    }

    AVRational aspectOf(const AVFrame *f) const
    {
        AVRational a = f->sample_aspect_ratio.num > 0 ? f->sample_aspect_ratio
                                                      : av_guess_sample_aspect_ratio(source->format(), source->stream(track), nullptr);
        return a.num > 0 && a.den > 0 ? a : AVRational{1, 1};
    }

    std::atomic<bool> abort{false};
    std::unique_ptr<Source> source;
    CodecContextPtr decoder;
    int track = -1;
    FramePtr frame;
    double time = 0;
    std::string error;
    XvMediaInfo none;
};

XvPreview::XvPreview() : d(std::make_unique<Impl>()) {}
XvPreview::~XvPreview() = default;

template <class Work>
static auto guarded(std::string &error, Work work) -> decltype(work())
{
    try {
        error.clear();
        return work();
    } catch (const std::exception &e) {
        error = e.what();
    } catch (const Cancelled &) {
        error = "Cancelled";
    }
    return {};
}

bool XvPreview::open(const std::string &url, XvBackend backend)
{
    close();
    return guarded(d->error, [&] {
        d->open(url, backend);
        return true;
    });
}

void XvPreview::close()
{
    d->decoder.reset();
    d->frame.reset();
    d->source.reset();
    d->track = -1;
}

void XvPreview::abort() { d->abort = true; }

const XvMediaInfo &XvPreview::info() const
{
    return d->source ? d->source->info() : d->none;
}

XvImage XvPreview::source(double seconds, int maxWidth, int maxHeight)
{
    return guarded(d->error, [&] {
        if (!d->source)
            throw Error("No file is open");
        const AVFrame *frame = d->frameAt(seconds);
        const XvTrack &t = d->source->info().tracks[size_t(d->track)];
        const bool turned = d->source->orientation(d->track).turn % 180;
        VideoFormat size;
        size.width = turned ? frame->height : frame->width;
        size.height = turned ? frame->width : frame->height;
        const AVRational aspect = d->aspectOf(frame);
        size.pixelAspect = turned ? av_inv_q(aspect) : aspect;
        double scale = 1;
        if (maxWidth > 0)
            scale = std::min(scale, maxWidth / (size.width * t.pixelAspect));
        if (maxHeight > 0)
            scale = std::min(scale, double(maxHeight) / size.height);
        XvVideoSettings settings;
        settings.deinterlace = XvDeinterlace::Off;
        if (scale < 1) {
            size.width = std::max(1, int(std::lround(size.width * t.pixelAspect * scale)));
            size.height = std::max(1, int(std::lround(size.height * scale)));
            size.pixelAspect = {1, 1};
        }
        settings.size = {size.width, size.height, XvFit::Stretch, true};
        settings.displayAspect = av_q2d(size.pixelAspect) * size.width / size.height;
        return d->render(frame, {}, settings, size);
    });
}

XvImage XvPreview::result(double seconds, const XvEdit &edit, const XvOutputSettings &output)
{
    return guarded(d->error, [&] {
        if (!d->source)
            throw Error("No file is open");
        const AVFrame *frame = d->frameAt(seconds);
        const XvTrack &t = d->source->info().tracks[size_t(d->track)];
        const XvPictureSize result = XvResultSize(t, edit, output);
        VideoFormat size;
        size.width = result.width;
        size.height = result.height;
        size.pixelAspect = av_d2q(result.pixelAspect, 1000);
        return d->render(frame, edit, fixedFormat(output.video, t.frameRate), size);
    });
}

std::string XvPreview::error() const
{
    return d->error;
}

XvPictureSize XvResultSize(const XvTrack &video, const XvEdit &edit, const XvOutputSettings &output)
{
    if (output.video.encoder == XvCopy || output.video.encoder == XvNone || video.width <= 0)
        return {video.width, video.height, video.pixelAspect};
    const XvVideoSettings settings = fixedFormat(output.video, video.frameRate);
    AVPixelFormat format = AV_PIX_FMT_YUV420P;
    try {
        format = choosePixelFormat(settings, av_get_pix_fmt(video.pixelFormat.c_str()));
    } catch (const std::exception &) { // the job will tell
    }
    const Geometry g = planPicture(video.width, video.height, video.pixelAspect, edit, settings, format);
    return {g.width, g.height, g.pixelAspect};
}
