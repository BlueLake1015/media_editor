#include "XvVideoChain.h"

#include <algorithm>
#include <cmath>

namespace xv {

static bool isHdr(AVColorTransferCharacteristic t)
{
    return t == AVCOL_TRC_SMPTE2084 || t == AVCOL_TRC_ARIB_STD_B67;
}

// Many files do not tell their colours; then the size does
static AVColorSpace matrixOf(AVColorSpace known, int height)
{
    if (known != AVCOL_SPC_UNSPECIFIED && known != AVCOL_SPC_RGB && known != AVCOL_SPC_RESERVED)
        return known;
    return height >= 720 ? AVCOL_SPC_BT709 : height == 576 || height == 288 ? AVCOL_SPC_BT470BG : AVCOL_SPC_SMPTE170M;
}

static const char *matrixName(AVColorSpace matrix)
{
    switch (matrix) {
    case AVCOL_SPC_BT709: return "bt709";
    case AVCOL_SPC_BT470BG:
    case AVCOL_SPC_SMPTE170M: return "smpte170m";
    case AVCOL_SPC_SMPTE240M: return "smpte240m";
    case AVCOL_SPC_FCC: return "fcc";
    case AVCOL_SPC_BT2020_NCL:
    case AVCOL_SPC_BT2020_CL: return "bt2020";
    default: return nullptr;
    }
}

// The scaler refuses pictures whose colours are marked with values that mean nothing
static AVColorPrimaries known(AVColorPrimaries p)
{
    return av_color_primaries_name(p) && p != AVCOL_PRI_RESERVED0 && p != AVCOL_PRI_RESERVED ? p : AVCOL_PRI_UNSPECIFIED;
}

static AVColorTransferCharacteristic known(AVColorTransferCharacteristic t)
{
    return av_color_transfer_name(t) && t != AVCOL_TRC_RESERVED0 && t != AVCOL_TRC_RESERVED ? t : AVCOL_TRC_UNSPECIFIED;
}

Geometry planPicture(int width, int height, double pixelAspect, const XvEdit &edit, const XvVideoSettings &video, AVPixelFormat format)
{
    const AVPixFmtDescriptor *d = av_pix_fmt_desc_get(format);
    int alignX = d ? 1 << d->log2_chroma_w : 2, alignY = d ? 1 << d->log2_chroma_h : 2;
    if (video.encoder == "cfhd")
        alignX = 16; // of the encoder
    else if (video.encoder == "libkvazaar")
        alignX = alignY = 8;
    else if (video.encoder == "rv10" || video.encoder == "rv20" || video.encoder == "roqvideo")
        alignX = alignY = 16;
    XvSize size = edit.size.isSet() ? edit.size : video.size;
    if (video.displayAspect > 0 && edit.size.isSet()) // the size of a DVD is fixed, only the fit can change
        size = {video.size.width, video.size.height, edit.size.fit, true};
    return planGeometry(width, height, pixelAspect, edit.crop, size, video.displayAspect, alignX, alignY);
}

Colour planColour(const AVFrame *source, const VideoFormat &target, const std::string &encoder)
{
    Colour c;
    if (isRgb(target.format)) {
        c.range = AVCOL_RANGE_JPEG;
        c.matrix = AVCOL_SPC_RGB;
        return c;
    }
    c.range = encoder == "mjpeg" ? AVCOL_RANGE_JPEG : AVCOL_RANGE_MPEG;
    if (encoder == "ffv1" || encoder == "ffvhuff") // exact copies
        c.range = source->color_range == AVCOL_RANGE_JPEG ? AVCOL_RANGE_JPEG : AVCOL_RANGE_MPEG;
    if (isHdr(source->color_trc)) {
        if (bitDepth(target.format) > 8) {
            c.primaries = known(source->color_primaries);
            c.transfer = source->color_trc;
            c.matrix = matrixOf(source->colorspace, target.height);
        } else { // is converted
            c.primaries = AVCOL_PRI_BT709;
            c.transfer = AVCOL_TRC_BT709;
            c.matrix = AVCOL_SPC_BT709;
        }
        return c;
    }
    c.primaries = known(source->color_primaries);
    c.transfer = known(source->color_trc);
    c.matrix = isRgb(AVPixelFormat(source->format)) ? matrixOf(AVCOL_SPC_UNSPECIFIED, target.height) : matrixOf(source->colorspace, source->height);
    if (!matrixName(c.matrix)) // YCgCo and others that the scaler cannot write
        c.matrix = matrixOf(AVCOL_SPC_UNSPECIFIED, target.height);
    if (c.primaries == AVCOL_PRI_UNSPECIFIED)
        c.primaries = c.matrix == AVCOL_SPC_BT709 ? AVCOL_PRI_BT709 : c.matrix == AVCOL_SPC_BT470BG ? AVCOL_PRI_BT470BG : AVCOL_PRI_SMPTE170M;
    if (c.transfer == AVCOL_TRC_UNSPECIFIED)
        c.transfer = c.matrix == AVCOL_SPC_BT709 ? AVCOL_TRC_BT709 : AVCOL_TRC_SMPTE170M;
    return c;
}

XvVideoSettings fixedFormat(XvVideoSettings s, double sourceRate)
{
    const auto isSize = [&](std::initializer_list<std::pair<int, int>> sizes) {
        return s.size.fit != XvFit::Fit && std::find(sizes.begin(), sizes.end(), std::pair(s.size.width, s.size.height)) != sizes.end();
    };
    if (s.encoder == "h263" && !isSize({{128, 96}, {176, 144}, {352, 288}, {704, 576}, {1408, 1152}})) {
        s.size = {352, 288, XvFit::Pad, true};
        s.displayAspect = 4.0 / 3;
    } else if (s.encoder == "h261" && !isSize({{176, 144}, {352, 288}})) {
        s.size = {352, 288, XvFit::Pad, true};
        s.displayAspect = 4.0 / 3;
    } else if (s.encoder == "dvvideo" && !isSize({{720, 576}, {720, 480}})) {
        const double rate = s.frameRate > 0 ? s.frameRate : sourceRate;
        const bool pal = std::abs(rate - 25) < 0.5 || std::abs(rate - 50) < 0.5;
        s.size = {720, pal ? 576 : 480, XvFit::Pad, true};
        s.displayAspect = 4.0 / 3;
        s.frameRate = pal ? 25 : 30000.0 / 1001;
        s.pixelFormat = pal ? "yuv420p" : "yuv411p";
    }
    return s;
}

VideoChain::VideoChain(const XvEdit &edit, const XvVideoSettings &settings, const VideoTarget &target, const Source::Picture &source)
    : m_edit(edit), m_settings(settings), m_target(target), m_source(source)
{
}

std::string VideoChain::describe(const AVFrame *frame) const
{
    const VideoFormat &out = m_target.format;
    std::string filters;
    const auto add = [&](const std::string &f) { filters += (filters.empty() ? "" : ",") + f; };

    const bool interlaced = m_source.interlaced || (frame->flags & AV_FRAME_FLAG_INTERLACED);
    if (m_target.allFrames && (m_settings.deinterlace == XvDeinterlace::On || (m_settings.deinterlace == XvDeinterlace::Auto && interlaced)))
        add(m_settings.deinterlace == XvDeinterlace::On ? "bwdif=mode=send_frame:deint=all" : "bwdif=mode=send_frame:deint=interlaced");

    int width = frame->width, height = frame->height;
    AVRational aspect = m_source.pixelAspect;
    if (m_source.orientation.flip)
        add("hflip");
    if (m_source.orientation.turn == 90)
        add("transpose=clock");
    else if (m_source.orientation.turn == 270)
        add("transpose=cclock");
    else if (m_source.orientation.turn == 180)
        add("hflip,vflip");
    if (m_source.orientation.turn % 180) {
        std::swap(width, height);
        aspect = av_inv_q(aspect);
    }

    // The geometry was planned for the first clip. Others get into the same frame.
    Geometry g = planPicture(width, height, av_q2d(aspect), m_edit, m_settings, out.format);
    if (g.width != out.width || g.height != out.height) {
        XvSize size{out.width, out.height, XvFit::Pad, true};
        if (m_edit.size.isSet() && m_edit.size.fit != XvFit::Fit)
            size.fit = m_edit.size.fit;
        else if (m_settings.size.isSet() && m_settings.size.fit != XvFit::Fit)
            size.fit = m_settings.size.fit;
        // As the size is already aligned, this only concerns the position
        const AVPixFmtDescriptor *d = av_pix_fmt_desc_get(out.format);
        g = planGeometry(width, height, av_q2d(aspect), m_edit.crop, size, av_q2d(out.pixelAspect) * out.width / out.height,
                         1 << d->log2_chroma_w, 1 << d->log2_chroma_h);
    }
    const bool cropped = g.cropWidth != width || g.cropHeight != height;
    if (cropped)
        add("crop=" + std::to_string(g.cropWidth) + ":" + std::to_string(g.cropHeight) + ":" + std::to_string(g.cropX) + ":"
            + std::to_string(g.cropY) + ":exact=1");

    const auto sourceFormat = AVPixelFormat(frame->format);
    const bool toneMap = isHdr(frame->color_trc) && !isHdr(out.colour.transfer);
    const bool toRgb = isRgb(out.format);
    AVColorSpace matrix = matrixOf(frame->colorspace, frame->height);
    if (!isRgb(sourceFormat) && !toneMap && !matrixName(matrix)) { // the scaler cannot read it
        const bool convert = matrix == AVCOL_SPC_YCGCO && avfilter_get_by_name("zscale");
        matrix = matrixOf(AVCOL_SPC_UNSPECIFIED, frame->height);
        if (convert)
            add(std::string("zscale=min=ycgco:m=") + (matrix == AVCOL_SPC_BT709 ? "709" : matrix == AVCOL_SPC_BT470BG ? "470bg" : "170m"));
    }
    std::string scale = "scale=" + std::to_string(g.scaleWidth) + ":" + std::to_string(g.scaleHeight) + ":flags=lanczos+accurate_rnd+full_chroma_int";
    if (toneMap && avfilter_get_by_name("zscale") && avfilter_get_by_name("tonemap")) {
        const std::string transfer = frame->color_trc == AVCOL_TRC_SMPTE2084 ? "smpte2084" : "arib-std-b67";
        add("scale=" + std::to_string(g.scaleWidth) + ":" + std::to_string(g.scaleHeight) + ":flags=lanczos"); // first, it saves time
        add("zscale=tin=" + transfer + ":min=bt2020nc:pin=bt2020:rin=" + (frame->color_range == AVCOL_RANGE_JPEG ? "full" : "limited")
            + ":t=linear:npl=203,format=gbrpf32le,zscale=p=bt709,tonemap=tonemap=mobius:desat=0,zscale=t=bt709:m=bt709:r=limited,format=yuv444p");
        scale = "scale=in_color_matrix=bt709:in_range=tv:out_range=" + std::string(toRgb || out.colour.range == AVCOL_RANGE_JPEG ? "pc" : "tv");
        if (!toRgb)
            scale += ":out_color_matrix=bt709";
        add(scale);
    } else {
        if (!isRgb(sourceFormat))
            scale += std::string(":in_color_matrix=") + matrixName(matrix);
        if (!toRgb) {
            if (const char *name = matrixName(out.colour.matrix))
                scale += std::string(":out_color_matrix=") + name;
            scale += out.colour.range == AVCOL_RANGE_JPEG ? ":out_range=pc" : ":out_range=tv";
        }
        // Not touching the picture keeps lossless formats exact
        if (g.scaleWidth != g.cropWidth || g.scaleHeight != g.cropHeight || sourceFormat != out.format
            || (!toRgb && (frame->color_range == AVCOL_RANGE_JPEG) != (out.colour.range == AVCOL_RANGE_JPEG))
            || (!toRgb && matrix != out.colour.matrix))
            add(scale);
    }
    const char *formatName = av_get_pix_fmt_name(out.format);
    if (!m_target.palette)
        add(std::string("format=") + formatName);
    if (g.scaleWidth != out.width || g.scaleHeight != out.height)
        add("pad=" + std::to_string(out.width) + ":" + std::to_string(out.height) + ":" + std::to_string(g.padX) + ":" + std::to_string(g.padY)
            + ":black");
    if (m_target.allFrames)
        add("fps=" + std::to_string(out.frameRate.num) + "/" + std::to_string(out.frameRate.den)
            + ":start_time=" + number(double(m_next) * out.frameRate.den / out.frameRate.num)
            // Normally the nearest picture, which forgives inexact times. With much fewer pictures than
            // before that would be one from later on.
            + (av_q2d(m_source.frameRate) > 1.3 * av_q2d(out.frameRate) ? ":round=up" : ""));
    if (filters.empty())
        add("null");

    std::string graph = "[in]" + filters;
    if (m_edit.logo.isSet()) {
        const XvLogo &logo = m_edit.logo;
        const double size = std::clamp(logo.width, 0.005, 1.0);
        // The width is a part of what is seen, also if the pixels are not square
        const int logoWidth = std::max(2, int(std::lround(out.width * size)));
        graph += "[video];[logo]format=rgba,scale=" + std::to_string(logoWidth) + ":'max(1,round(" + std::to_string(logoWidth) + "*ih/iw*"
            + number(av_q2d(out.pixelAspect)) + "))':flags=lanczos,format=rgba,colorchannelmixer=aa=" + number(std::clamp(logo.opacity, 0.0, 1.0))
            + "[mark];[video][mark]overlay=x='(W-w)*" + number(std::clamp(logo.x, 0.0, 1.0)) + "':y='(H-h)*" + number(std::clamp(logo.y, 0.0, 1.0))
            + "':format=auto:eof_action=repeat:eval=init";
        if (!m_target.palette)
            graph += std::string(",format=") + formatName;
    }
    if (m_target.palette) // one palette per picture needs no memory for the whole video
        graph += ",split[a][b];[a]palettegen=stats_mode=single[p];[b][p]paletteuse=new=1:dither=sierra2_4a";
    return graph + ",setsar=" + std::to_string(out.pixelAspect.num) + "/" + std::to_string(out.pixelAspect.den) + "[out]";
}

void VideoChain::build(const AVFrame *frame)
{
    const std::string description = describe(frame);
    log(LogLevel::Info, "Filters: " + description);
    m_graph.reset(avfilter_graph_alloc());
    AVFilterGraph *graph = m_graph.get();

    // A source of frames: format, size and clock
    const auto makeInput = [&](const char *name, const AVFrame *f, AVRational timeBase, AVRational aspect) {
        AVFilterContext *context = avfilter_graph_alloc_filter(graph, avfilter_get_by_name("buffer"), name);
        AVBufferSrcParameters *p = av_buffersrc_parameters_alloc();
        if (!context || !p)
            throw std::bad_alloc();
        p->format = f->format;
        p->width = f->width;
        p->height = f->height;
        p->time_base = timeBase;
        p->sample_aspect_ratio = aspect;
#if LIBAVFILTER_VERSION_INT >= AV_VERSION_INT(10, 0, 100)
        p->color_space = f->colorspace;
        p->color_range = f->color_range;
#endif
        const int error = av_buffersrc_parameters_set(context, p);
        av_free(p);
        check(error, "Filter input");
        check(avfilter_init_str(context, nullptr), "Filter input");
        return context;
    };
    m_input = makeInput("source", frame, m_source.timeBase, m_source.pixelAspect);
    FramePtr logo;
    AVFilterContext *logoInput = nullptr;
    if (m_edit.logo.isSet()) {
        logo = loadPicture(m_edit.logo.path);
        logoInput = makeInput("logo", logo.get(), {1, 1}, {1, 1});
    }
    m_output = nullptr;
    check(avfilter_graph_create_filter(&m_output, avfilter_get_by_name("buffersink"), "result", nullptr, nullptr, graph), "Filter output");

    AVFilterInOut *starts = nullptr, *ends = nullptr;
    const auto addPort = [](AVFilterInOut **list, const char *name, AVFilterContext *context) {
        AVFilterInOut *port = avfilter_inout_alloc();
        port->name = av_strdup(name);
        port->filter_ctx = context;
        port->next = *list;
        *list = port;
    };
    addPort(&starts, "in", m_input);
    if (logoInput)
        addPort(&starts, "logo", logoInput);
    addPort(&ends, "out", m_output);
    int error = avfilter_graph_parse_ptr(graph, description.c_str(), &ends, &starts, nullptr);
    avfilter_inout_free(&starts);
    avfilter_inout_free(&ends);
    if (error >= 0)
        error = avfilter_graph_config(graph, nullptr);
    check(error, "The video cannot be converted (" + description + ")");
    if (logoInput) {
        logo->pts = 0;
        check(av_buffersrc_add_frame(logoInput, logo.get()), "Logo");
        check(av_buffersrc_add_frame(logoInput, nullptr), "Logo");
    }
    m_width = frame->width;
    m_height = frame->height;
    m_format = frame->format;
    m_matrix = frame->colorspace;
    m_range = frame->color_range;
}

void VideoChain::finish()
{
    check(av_buffersrc_close(m_input, m_end, 0), "Filter");
}

void VideoChain::drain()
{
    finish();
    for (;;) {
        FramePtr f = makeFrame();
        if (!take(f.get()))
            break;
        m_waiting.push_back(std::move(f));
    }
}

void VideoChain::push(AVFrame *frame)
{
    if (!frame) {
        if (m_graph)
            finish();
        return;
    }
    frame->color_primaries = known(frame->color_primaries);
    frame->color_trc = known(frame->color_trc);
    if (!m_graph) {
        build(frame);
    } else if (frame->width != m_width || frame->height != m_height || frame->format != m_format || frame->colorspace != m_matrix
               || frame->color_range != m_range) {
        drain();
        build(frame);
    }
    frame->sample_aspect_ratio = m_source.pixelAspect;
    // Not every file tells how long a picture is shown. Without that the last one would be lost.
    if (frame->pts != AV_NOPTS_VALUE)
        m_end = std::max(m_end, frame->pts + std::max(frame->duration, av_rescale_q(1, av_inv_q(m_source.frameRate), m_source.timeBase)));
    check(av_buffersrc_add_frame(m_input, frame), "Filter");
}

bool VideoChain::pull(AVFrame *frame)
{
    if (!m_waiting.empty()) {
        av_frame_move_ref(frame, m_waiting.front().get());
        m_waiting.erase(m_waiting.begin());
        return true;
    }
    return m_graph && take(frame);
}

bool VideoChain::take(AVFrame *frame)
{
    const int error = av_buffersink_get_frame(m_output, frame);
    if (error == AVERROR(EAGAIN) || error == AVERROR_EOF)
        return false;
    check(error, "Filter");
    if (m_target.allFrames && frame->pts != AV_NOPTS_VALUE) {
        frame->pts = av_rescale_q(frame->pts, av_buffersink_get_time_base(m_output), av_inv_q(m_target.format.frameRate));
        m_next = frame->pts + 1;
    }
    frame->pict_type = AV_PICTURE_TYPE_NONE; // the encoder decides itself
    frame->flags &= ~(AV_FRAME_FLAG_INTERLACED | AV_FRAME_FLAG_KEY);
    const Colour &c = m_target.format.colour;
    frame->color_primaries = c.primaries;
    frame->color_trc = c.transfer;
    frame->colorspace = c.matrix;
    frame->color_range = c.range;
    return true;
}

XvImage toImage(const AVFrame *frame, double pixelAspect, int maxWidth)
{
    XvImage image;
    image.pixelAspect = pixelAspect;
    image.width = std::min(frame->width, maxWidth);
    image.height = std::max(1, int(int64_t(frame->height) * image.width / frame->width));
    SwsContext *sws = sws_getContext(frame->width, frame->height, AVPixelFormat(frame->format), image.width, image.height, AV_PIX_FMT_RGB0,
                                     SWS_FAST_BILINEAR, nullptr, nullptr, nullptr);
    if (!sws)
        return {};
    const int *matrix = sws_getCoefficients(frame->colorspace == AVCOL_SPC_BT709 ? SWS_CS_ITU709 : SWS_CS_ITU601);
    sws_setColorspaceDetails(sws, matrix, frame->color_range == AVCOL_RANGE_JPEG, sws_getCoefficients(SWS_CS_DEFAULT), 1, 0, 1 << 16, 1 << 16);
    image.rgba.resize(size_t(image.width) * size_t(image.height) * 4);
    uint8_t *const to[4] = {image.rgba.data()};
    const int rows[4] = {image.width * 4};
    sws_scale(sws, frame->data, frame->linesize, 0, frame->height, to, rows);
    sws_freeContext(sws);
    for (size_t i = 3; i < image.rgba.size(); i += 4)
        image.rgba[i] = 255;
    return image;
}

FramePtr loadPicture(const std::string &path)
{
    const std::atomic<bool> abort{false};
    try {
        Source source(path, XvBackend::FFmpeg, abort);
        int track = -1;
        for (const XvTrack &t : source.info().tracks)
            if (t.type == XvTrackType::Video && track < 0)
                track = t.index;
        if (track < 0)
            throw Error("it contains no picture");
        const CodecContextPtr decoder = source.openDecoder(track);
        const PacketPtr packet = makePacket();
        FramePtr frame = makeFrame();
        while (source.read(packet.get())) {
            if (packet->stream_index == track && avcodec_send_packet(decoder.get(), packet.get()) >= 0
                && avcodec_receive_frame(decoder.get(), frame.get()) >= 0)
                return frame;
            av_packet_unref(packet.get());
        }
        avcodec_send_packet(decoder.get(), nullptr);
        if (avcodec_receive_frame(decoder.get(), frame.get()) >= 0)
            return frame;
        throw Error("it cannot be decoded");
    } catch (const Error &e) {
        throw Error("The logo " + path + " cannot be used: " + e.what());
    }
}

} // namespace xv
