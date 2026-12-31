#pragma once

#include "XvEncoder.h"
#include "XvFFmpeg.h"
#include "XvGeometry.h"
#include "XvMedia/XvPreview.h"
#include "XvMedia/XvSettings.h"
#include "XvSource.h"

namespace xv {

// What a source picture has to become. The same for all clips of a joined video.
struct VideoTarget {
    VideoFormat format;
    XvDeinterlace deinterlace = XvDeinterlace::Auto;
    bool palette = false;    // GIF
    bool allFrames = true;   // false: single pictures for the preview
};

// The size of the result and its colours, from the source and all settings.
Geometry planPicture(int width, int height, double pixelAspect, const XvEdit &edit, const XvVideoSettings &video, AVPixelFormat format);
// DV and H.263 only exist in a few sizes. Takes the one that suits the source.
XvVideoSettings fixedFormat(XvVideoSettings settings, double sourceRate);
Colour planColour(const AVFrame *source, const VideoFormat &target, const std::string &encoder);

// Turning, deinterlacing, tone mapping, cropping, scaling, padding, frame rate and logo with
// libavfilter. If the frames of the source change on the way, the filters are made anew.
class VideoChain {
public:
    VideoChain(const XvEdit &edit, const XvVideoSettings &settings, const VideoTarget &target, const Source::Picture &source);

    void push(AVFrame *frame); // nullptr: the end
    // Finished pictures. Their pts counts frames from the beginning of the clip.
    bool pull(AVFrame *frame);

private:
    void build(const AVFrame *frame);
    std::string describe(const AVFrame *frame) const;
    void finish();
    void drain();
    bool take(AVFrame *frame);

    XvEdit m_edit;
    XvVideoSettings m_settings;
    VideoTarget m_target;
    Source::Picture m_source;

    FilterGraphPtr m_graph;
    AVFilterContext *m_input = nullptr, *m_output = nullptr;
    int m_width = 0, m_height = 0, m_format = -1;
    AVColorSpace m_matrix = AVCOL_SPC_UNSPECIFIED;
    AVColorRange m_range = AVCOL_RANGE_UNSPECIFIED;
    int64_t m_next = 0; // number of the next frame
    int64_t m_end = AV_NOPTS_VALUE; // of the last picture, in the time base of the source
    std::vector<FramePtr> m_waiting; // from filters that were replaced
};

// Any picture file as one frame
// For showing it, at most this wide
XvImage toImage(const AVFrame *frame, double pixelAspect, int maxWidth);

FramePtr loadPicture(const std::string &path);

} // namespace xv
