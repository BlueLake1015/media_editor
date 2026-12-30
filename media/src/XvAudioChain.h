#pragma once

#include "XvFFmpeg.h"

namespace xv {

// Brings decoded sound of any format into that of the encoder and into one line without gaps:
// silence where nothing was, nothing twice. Joined clips follow each other here.
class AudioChain {
public:
    explicit AudioChain(const AVCodecContext *encoder);

    void beginClip(double offset); // where the clip starts in the result, in seconds
    // The pts counts from the beginning of the clip.
    void push(AVFrame *frame, AVRational timeBase);
    void endClip();
    void padTo(double seconds); // with silence

    // A frame of the size that the encoder wants. With `last` also what is left.
    bool pull(AVFrame *frame, bool last);
    double end() const { return double(m_written) / m_rate; } // seconds in the result

private:
    void build(const AVFrame *frame, AVRational timeBase);
    void collect();
    void addSilence(int64_t samples);

    const AVCodecContext *m_encoder;
    const int m_rate;
    FifoPtr m_fifo;
    int64_t m_written = 0, m_read = 0; // samples
    double m_offset = 0;
    bool m_clipStarts = true;

    FilterGraphPtr m_graph;
    AVFilterContext *m_input = nullptr, *m_output = nullptr;
    FramePtr m_format; // properties of the frames that the filters are made for
};

} // namespace xv
