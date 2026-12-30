#include "XvAudioChain.h"

#include <algorithm>
#include <cmath>

namespace xv {

AudioChain::AudioChain(const AVCodecContext *encoder)
    : m_encoder(encoder), m_rate(encoder->sample_rate),
      m_fifo(av_audio_fifo_alloc(encoder->sample_fmt, encoder->ch_layout.nb_channels, encoder->sample_rate))
{
    if (!m_fifo)
        throw std::bad_alloc();
}

void AudioChain::beginClip(double offset)
{
    m_offset = offset;
    m_clipStarts = true;
    padTo(offset);
}

void AudioChain::build(const AVFrame *frame, AVRational timeBase)
{
    m_graph.reset(avfilter_graph_alloc());
    char layout[64] = {}, wanted[64] = {};
    AVChannelLayout input{};
    // Files that only tell the number of channels
    if (frame->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC)
        av_channel_layout_default(&input, frame->ch_layout.nb_channels);
    else
        check(av_channel_layout_copy(&input, &frame->ch_layout), "Audio filter");
    av_channel_layout_describe(&input, layout, sizeof layout);
    av_channel_layout_uninit(&input);
    av_channel_layout_describe(&m_encoder->ch_layout, wanted, sizeof wanted);

    const std::string source = "sample_rate=" + std::to_string(frame->sample_rate)
        + ":sample_fmt=" + av_get_sample_fmt_name(AVSampleFormat(frame->format)) + ":channel_layout=" + layout
        + ":time_base=" + std::to_string(timeBase.num) + "/" + std::to_string(timeBase.den);
    const std::string format = std::string("sample_fmts=") + av_get_sample_fmt_name(m_encoder->sample_fmt)
        + ":sample_rates=" + std::to_string(m_rate) + ":channel_layouts=" + wanted;
    AVFilterContext *convert = nullptr;
    const auto make = [&](AVFilterContext **context, const char *filter, const char *arguments) {
        check(avfilter_graph_create_filter(context, avfilter_get_by_name(filter), filter, arguments, nullptr, m_graph.get()), "Audio filter");
    };
    make(&m_input, "abuffer", source.c_str());
    make(&convert, "aformat", format.c_str());
    make(&m_output, "abuffersink", nullptr);
    check(avfilter_link(m_input, 0, convert, 0), "Audio filter");
    check(avfilter_link(convert, 0, m_output, 0), "Audio filter");
    check(avfilter_graph_config(m_graph.get(), nullptr), "The sound cannot be converted (" + source + " to " + format + ")");

    m_format = makeFrame();
    m_format->format = frame->format;
    m_format->sample_rate = frame->sample_rate;
    check(av_channel_layout_copy(&m_format->ch_layout, &frame->ch_layout), "Audio filter");
}

void AudioChain::push(AVFrame *frame, AVRational timeBase)
{
    if (m_graph && (frame->format != m_format->format || frame->sample_rate != m_format->sample_rate
                    || av_channel_layout_compare(&frame->ch_layout, &m_format->ch_layout) != 0))
        endClip();
    if (!m_graph)
        build(frame, timeBase);
    if (frame->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC)
        av_channel_layout_default(&frame->ch_layout, frame->ch_layout.nb_channels);
    check(av_buffersrc_add_frame(m_input, frame), "Audio filter");
    collect();
}

void AudioChain::endClip()
{
    if (!m_graph)
        return;
    check(av_buffersrc_add_frame(m_input, nullptr), "Audio filter");
    collect();
    m_graph.reset();
}

void AudioChain::collect()
{
    const FramePtr frame = makeFrame();
    for (;;) {
        const int error = av_buffersink_get_frame(m_output, frame.get());
        if (error == AVERROR(EAGAIN) || error == AVERROR_EOF)
            return;
        check(error, "Audio filter");

        int skip = 0;
        if (frame->pts != AV_NOPTS_VALUE) {
            const int64_t start = std::llround(m_offset * m_rate) + av_rescale_q(frame->pts, av_buffersink_get_time_base(m_output), {1, m_rate});
            const int64_t gap = start - m_written;
            // Times are often rounded to milliseconds: only correct what could be noticed
            const int64_t tolerance = m_clipStarts ? 0 : m_rate / 20;
            if (gap > tolerance)
                addSilence(gap);
            else if (gap < -tolerance)
                skip = int(std::min<int64_t>(-gap, frame->nb_samples));
        }
        if (skip < frame->nb_samples) {
            uint8_t *data[AV_NUM_DATA_POINTERS] = {};
            const bool planar = av_sample_fmt_is_planar(m_encoder->sample_fmt);
            const int channels = m_encoder->ch_layout.nb_channels;
            const int step = av_get_bytes_per_sample(m_encoder->sample_fmt) * (planar ? 1 : channels);
            for (int i = 0; i < (planar ? channels : 1); ++i)
                data[i] = frame->extended_data[i] + skip * step;
            const int samples = frame->nb_samples - skip;
            if (av_audio_fifo_write(m_fifo.get(), reinterpret_cast<void **>(data), samples) < samples)
                throw std::bad_alloc();
            m_written += samples;
            m_clipStarts = false;
        }
        av_frame_unref(frame.get());
    }
}

void AudioChain::addSilence(int64_t samples)
{
    while (samples > 0) {
        const FramePtr silence = makeFrame();
        silence->format = m_encoder->sample_fmt;
        silence->nb_samples = int(std::min<int64_t>(samples, m_rate));
        check(av_channel_layout_copy(&silence->ch_layout, &m_encoder->ch_layout), "Silence");
        check(av_frame_get_buffer(silence.get(), 0), "Silence");
        av_samples_set_silence(silence->extended_data, 0, silence->nb_samples, m_encoder->ch_layout.nb_channels, m_encoder->sample_fmt);
        if (av_audio_fifo_write(m_fifo.get(), reinterpret_cast<void **>(silence->extended_data), silence->nb_samples) < silence->nb_samples)
            throw std::bad_alloc();
        m_written += silence->nb_samples;
        samples -= silence->nb_samples;
    }
}

void AudioChain::padTo(double seconds)
{
    addSilence(std::llround(seconds * m_rate) - m_written);
}

bool AudioChain::pull(AVFrame *frame, bool last)
{
    const int wanted = m_encoder->frame_size > 0 ? m_encoder->frame_size : 4096;
    const int available = av_audio_fifo_size(m_fifo.get());
    if (available <= 0 || (available < wanted && !last))
        return false;
    av_frame_unref(frame);
    frame->nb_samples = std::min(wanted, available);
    frame->format = m_encoder->sample_fmt;
    frame->sample_rate = m_rate;
    check(av_channel_layout_copy(&frame->ch_layout, &m_encoder->ch_layout), "Audio");
    check(av_frame_get_buffer(frame, 0), "Audio");
    if (av_audio_fifo_read(m_fifo.get(), reinterpret_cast<void **>(frame->extended_data), frame->nb_samples) < frame->nb_samples)
        throw Error("Audio buffer");
    frame->pts = m_read;
    m_read += frame->nb_samples;
    return true;
}

} // namespace xv
