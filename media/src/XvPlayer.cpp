#include "XvMedia/XvPlayer.h"

#include "XvFFmpeg.h"
#include "XvMidi.h"
#include "XvVlcBridge.h"

#ifdef XV_HAVE_LIBVLC

#include "XvVlc.h"

#include <mutex>
#include <thread>

using namespace xv;

namespace {

struct InstanceRelease {
    void operator()(libvlc_instance_t *i) const { libvlc_release(i); }
};

// A MIDI file as libVLC reads it
struct Notes {
    std::string path;
    std::mutex mutex;
    std::string error;

    static int open(void *self, void **reader, uint64_t *size)
    {
        auto *notes = static_cast<Notes *>(self);
        try {
            auto r = std::make_unique<MidiReader>(notes->path);
            uint8_t start[64];
            if (r->read(start, sizeof start) < 0 || r->read(start, sizeof start) < 0) // is an error now and not later
                throw Error(r->error());
            r->seek(0);
            *size = uint64_t(r->size());
            *reader = r.release();
            return 0;
        } catch (const std::exception &e) {
            std::lock_guard lock(notes->mutex);
            notes->error = e.what();
            return -1;
        }
    }
    static ssize_t read(void *reader, unsigned char *buffer, size_t size)
    {
        return static_cast<MidiReader *>(reader)->read(buffer, int(std::min(size, size_t(1) << 16)));
    }
    static int seek(void *reader, uint64_t offset)
    {
        static_cast<MidiReader *>(reader)->seek(int64_t(offset));
        return 0;
    }
    static void close(void *reader) { delete static_cast<MidiReader *>(reader); }
};

} // namespace

struct XvPlayer::Impl {
    std::unique_ptr<libvlc_instance_t, InstanceRelease> vlc;
    std::string url;
    std::unique_ptr<Notes> notes; // of a MIDI file
    PlayerPtr player;
    std::thread closer;
    double start = 0, length = 0;
    int volume = 100;
    std::string error;

    // libVLC waits until its threads have ended, which the program should not
    void close()
    {
        if (closer.joinable())
            closer.join();
        if (player)
            closer = std::thread([p = std::move(player), n = std::move(notes)]() mutable {
                libvlc_media_player_stop(p.get());
                p.reset();
            });
    }
};

XvPlayer::XvPlayer(std::vector<std::string> options) : d(std::make_unique<Impl>())
{
    std::vector<const char *> arguments{"--ignore-config", "--quiet", "--no-interact", "--no-video", "--no-spu"};
    for (const std::string &o : options)
        arguments.push_back(o.c_str());
    d->vlc.reset(libvlc_new(int(arguments.size()), arguments.data()));
    initFFmpeg(); // libVLC can have replaced its log
}

XvPlayer::~XvPlayer()
{
    d->close();
    if (d->closer.joinable())
        d->closer.join();
}

void XvPlayer::open(const std::string &url)
{
    d->close();
    d->url = url;
    d->start = d->length = 0;
    d->error.clear();
}

void XvPlayer::play()
{
    if (d->player && libvlc_media_player_get_state(d->player.get()) == libvlc_Paused) {
        libvlc_media_player_set_pause(d->player.get(), 0);
        return;
    }
    if (state() == State::Playing || d->url.empty())
        return;
    d->close();
    d->error.clear();
    if (!d->vlc) {
        d->error = "libVLC does not start. Are its plugins there?";
        return;
    }
    MediaPtr media;
    if (const std::string path = pathOrUrl(d->url); isMidi(path)) {
        d->notes = std::make_unique<Notes>();
        d->notes->path = path;
        media.reset(libvlc_media_new_callbacks(d->vlc.get(), Notes::open, Notes::read, Notes::seek, Notes::close, d->notes.get()));
    } else {
        media = makeMedia(d->vlc.get(), isDisc(d->url) ? discUrl(d->url) : d->url);
    }
    if (media && d->start > 0)
        libvlc_media_add_option(media.get(), (":start-time=" + number(d->start)).c_str());
    if (media)
        d->player.reset(libvlc_media_player_new_from_media(media.get()));
    if (!d->player || libvlc_media_player_play(d->player.get()) != 0) {
        d->player.reset();
        d->error = "libVLC cannot play this";
        return;
    }
    libvlc_audio_set_volume(d->player.get(), d->volume);
}

void XvPlayer::pause()
{
    if (d->player)
        libvlc_media_player_set_pause(d->player.get(), 1);
}

void XvPlayer::stop()
{
    d->close();
    d->start = 0;
}

void XvPlayer::seek(double seconds)
{
    d->start = std::max(0.0, seconds);
    if (d->player)
        libvlc_media_player_set_time(d->player.get(), libvlc_time_t(d->start * 1000));
}

void XvPlayer::setVolume(int percent)
{
    d->volume = percent;
    if (d->player)
        libvlc_audio_set_volume(d->player.get(), percent);
}

XvPlayer::State XvPlayer::state()
{
    if (!d->error.empty())
        return State::Failed;
    if (!d->player)
        return State::Stopped;
    libvlc_state_t now = libvlc_media_player_get_state(d->player.get());
    if (now == libvlc_Ended) { // libVLC also says so if there was nothing that it can play
        const MediaPtr media(libvlc_media_player_get_media(d->player.get()));
        libvlc_media_stats_t stats{};
        if (media && libvlc_media_get_stats(media.get(), &stats) && stats.i_decoded_audio == 0)
            now = libvlc_Error;
    }
    switch (now) {
    case libvlc_Paused: return State::Paused;
    case libvlc_Error:
        if (d->notes) {
            std::lock_guard lock(d->notes->mutex);
            d->error = d->notes->error;
        }
        if (d->error.empty())
            d->error = "libVLC cannot play this";
        d->close();
        return State::Failed;
    case libvlc_Ended:
    case libvlc_Stopped:
        stop();
        return State::Stopped;
    default: return State::Playing; // or it is just beginning
    }
}

double XvPlayer::position()
{
    // Negative as long as nothing has been heard
    const auto time = d->player ? libvlc_media_player_get_time(d->player.get()) : -1;
    return time > 0 ? double(time) / 1000 : d->start;
}

double XvPlayer::duration()
{
    if (d->player)
        if (const auto length = libvlc_media_player_get_length(d->player.get()); length > 0)
            d->length = double(length) / 1000;
    return d->length;
}

std::string XvPlayer::error() const { return d->error; }

#else // without libVLC

struct XvPlayer::Impl {
    bool tried = false;
};
XvPlayer::XvPlayer(std::vector<std::string>) : d(std::make_unique<Impl>()) {}
XvPlayer::~XvPlayer() = default;
void XvPlayer::open(const std::string &) { d->tried = false; }
void XvPlayer::play() { d->tried = true; }
void XvPlayer::pause() {}
void XvPlayer::stop() {}
void XvPlayer::seek(double) {}
void XvPlayer::setVolume(int) {}
XvPlayer::State XvPlayer::state() { return d->tried ? State::Failed : State::Stopped; }
double XvPlayer::position() { return 0; }
double XvPlayer::duration() { return 0; }
std::string XvPlayer::error() const { return "This version was built without libVLC and cannot play"; }

#endif
