#include "XvVlcBridge.h"

#include "XvFFmpeg.h"

#include <algorithm>
#include <fstream>

namespace fs = std::filesystem;

namespace xv {

static bool endsWith(const std::string &text, const std::string &end)
{
    return text.size() >= end.size()
        && std::equal(end.rbegin(), end.rend(), text.rbegin(), [](char a, char b) { return a == std::tolower((unsigned char)b); });
}

bool isDisc(const std::string &url)
{
    for (const char *scheme : {"dvd:", "dvdnav:", "dvdsimple:", "dvdread:", "bluray:", "cdda:", "vcd:"})
        if (url.rfind(scheme, 0) == 0)
            return true;
    if (url.find("://") != std::string::npos)
        return false;
    std::error_code ec;
    const fs::path path = toPath(url);
    return endsWith(url, ".iso") || fs::is_directory(path / "VIDEO_TS", ec) || fs::is_directory(path / "BDMV", ec)
        || (fs::is_directory(path, ec) && fs::exists(path / "VIDEO_TS.IFO", ec));
}

std::string pathOrUrl(const std::string &url)
{
    const size_t scheme = url.find("://");
    if ((url.rfind("file://", 0) != 0 && url.rfind("dvdsimple://", 0) != 0) || url.find("#!") != std::string::npos)
        return url;
    std::string path;
    for (size_t i = scheme + 3; i < url.size() && url[i] != '#'; ++i) {
        if (url[i] == '%' && i + 2 < url.size()) {
            path += char(std::strtol(url.substr(i + 1, 2).c_str(), nullptr, 16));
            i += 2;
        } else {
            path += url[i];
        }
    }
#ifdef _WIN32
    if (path.size() > 2 && path[0] == '/' && path[2] == ':')
        path.erase(0, 1);
    else if (!path.empty() && path[0] != '/')
        path = "//" + path; // a network share
#endif
    return path;
}

std::string discUrl(const std::string &url)
{
    if (url.find("://") != std::string::npos)
        return url;
    std::error_code ec;
    const fs::path path = fs::absolute(toPath(url), ec);
    bool bluray = fs::is_directory(path / "BDMV", ec);
    if (fs::is_regular_file(path, ec)) {
        // The image of a Blu-ray has the UDF file system only, that of a DVD ISO 9660 as well
        std::ifstream file(path, std::ios::binary);
        char id[5] = {};
        bluray = file.seekg(16 * 2048 + 1) && file.read(id, 5) && std::string(id, 5) != "CD001";
    }
    std::string out = bluray ? "bluray://" : "dvdsimple://";
    const std::u8string name = path.generic_u8string();
    if (name.empty() || name[0] != '/')
        out += '/'; // C:/...
    for (const char8_t c : name) {
        static const char hex[] = "0123456789ABCDEF";
        if (c > 0x20 && c < 0x7f && c != '%' && c != '#' && c != '?')
            out += char(c);
        else
            (out += '%') += {hex[c >> 4], hex[c & 15]};
    }
    return out;
}

} // namespace xv

#ifndef XV_HAVE_LIBVLC

namespace xv {
struct VlcBridge::Impl {};
VlcBridge::VlcBridge(const std::string &, double, bool, const std::atomic<bool> &) {}
VlcBridge::~VlcBridge() = default;
int VlcBridge::read(uint8_t *, int) { return 0; }
double VlcBridge::duration() const { return 0; }
bool VlcBridge::failed() const { return true; }
bool VlcBridge::available() { return false; }
std::string VlcBridge::version() { return {}; }
std::vector<XvEntry> VlcBridge::entries(const std::string &) { return {}; }
} // namespace xv

#else

#include <condition_variable>
#include <mutex>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#ifdef _MSC_VER // the headers of libVLC expect it
#include <BaseTsd.h>
typedef SSIZE_T ssize_t;
#endif
#else
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#endif
#include <vlc/vlc.h>

using namespace std::chrono_literals;

namespace xv {

namespace {

// One end of a pipe for us, the other one for the file output of libVLC
class Pipe {
public:
#ifdef _WIN32
    Pipe()
    {
        static std::atomic<int> counter{0};
        m_name = "/pipe/xvmedia-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(++counter);
        m_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        const std::string path = "\\\\.\\pipe\\" + m_name.substr(6);
        m_handle = CreateNamedPipeA(path.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                    PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 1 << 20, 1 << 20, 0, nullptr);
        if (m_handle == INVALID_HANDLE_VALUE)
            throw Error("Cannot create a pipe for libVLC");
    }
    ~Pipe()
    {
        closeReader();
        CloseHandle(m_event);
    }
    // Slashes: libVLC would take backslashes for escapes
    std::string output() const { return "access=file{no-append,no-format,overwrite},dst='//." + m_name + "'"; }
    void closeWriter() {} // libVLC has the only handle
    void closeReader()
    {
        if (m_handle != INVALID_HANDLE_VALUE)
            CloseHandle(m_handle);
        m_handle = INVALID_HANDLE_VALUE;
    }
    // `stop` is asked ten times a second. -1 if it ended the waiting.
    template <class Stop>
    int read(uint8_t *buffer, int size, Stop stop)
    {
        if (!m_connected) {
            OVERLAPPED o{};
            o.hEvent = m_event;
            if (!ConnectNamedPipe(m_handle, &o)) {
                const DWORD error = GetLastError();
                if (error == ERROR_IO_PENDING) {
                    if (!wait(o, stop))
                        return -1;
                } else if (error != ERROR_PIPE_CONNECTED) {
                    return 0;
                }
            }
            m_connected = true;
        }
        OVERLAPPED o{};
        o.hEvent = m_event;
        if (!ReadFile(m_handle, buffer, DWORD(size), nullptr, &o)) {
            if (GetLastError() != ERROR_IO_PENDING)
                return 0; // libVLC closed its end
            if (!wait(o, stop))
                return -1;
        }
        DWORD count = 0;
        return GetOverlappedResult(m_handle, &o, &count, FALSE) ? int(count) : 0;
    }

private:
    template <class Stop>
    bool wait(OVERLAPPED &o, Stop stop)
    {
        while (WaitForSingleObject(m_event, 100) == WAIT_TIMEOUT) {
            if (stop()) {
                DWORD count = 0;
                CancelIoEx(m_handle, &o);
                GetOverlappedResult(m_handle, &o, &count, TRUE);
                return false;
            }
        }
        return true;
    }
    std::string m_name;
    HANDLE m_handle = INVALID_HANDLE_VALUE, m_event = nullptr;
    bool m_connected = false;
#else
    Pipe()
    {
        if (pipe2(m_fd, O_CLOEXEC) != 0)
            throw Error("Cannot create a pipe for libVLC");
#ifdef F_SETPIPE_SZ
        fcntl(m_fd[0], F_SETPIPE_SZ, 1 << 20);
#endif
    }
    ~Pipe()
    {
        closeReader();
        closeWriter();
    }
    std::string output() const { return "access=fd,dst=" + std::to_string(m_fd[1]); } // libVLC duplicates it
    void closeWriter() { closeEnd(1); }
    void closeReader() { closeEnd(0); }
    template <class Stop>
    int read(uint8_t *buffer, int size, Stop stop)
    {
        for (;;) {
            pollfd p{m_fd[0], POLLIN, 0};
            const int ready = poll(&p, 1, 100);
            if (ready > 0)
                return int(std::max<ssize_t>(::read(m_fd[0], buffer, size_t(size)), 0));
            if (stop())
                return -1;
        }
    }

private:
    void closeEnd(int i)
    {
        if (m_fd[i] >= 0)
            ::close(m_fd[i]);
        m_fd[i] = -1;
    }
    int m_fd[2] = {-1, -1};
#endif
};

libvlc_instance_t *instance()
{
    // Loading the list of plugins is slow the first time, so one instance stays for good
    static libvlc_instance_t *const vlc = [] {
        const char *args[] = {"--ignore-config", "--quiet", "--no-interact", "--no-stats", "--no-osd", "--no-video-title-show",
                              "--sout-all", "--aout=dummy", "--vout=dummy"};
        return libvlc_new(int(std::size(args)), args);
    }();
    return vlc;
}

struct MediaRelease {
    void operator()(libvlc_media_t *m) const { libvlc_media_release(m); }
};
struct PlayerRelease {
    void operator()(libvlc_media_player_t *p) const { libvlc_media_player_release(p); }
};
using MediaPtr = std::unique_ptr<libvlc_media_t, MediaRelease>;
using PlayerPtr = std::unique_ptr<libvlc_media_player_t, PlayerRelease>;

std::string mrlOf(libvlc_media_t *media)
{
    char *mrl = libvlc_media_get_mrl(media);
    const std::string s = mrl ? mrl : "";
    libvlc_free(mrl);
    return s;
}

MediaPtr makeMedia(const std::string &url)
{
    if (url.find("://") != std::string::npos)
        return MediaPtr(libvlc_media_new_location(instance(), url.c_str()));
#ifdef _WIN32
    std::string path = url;
    std::replace(path.begin(), path.end(), '/', '\\');
#else
    std::error_code ec;
    const std::string path = fs::absolute(fs::path(url), ec).string();
#endif
    return MediaPtr(libvlc_media_new_path(instance(), path.c_str()));
}

// Runs a media player until the end or an error
class Runner {
public:
    explicit Runner(libvlc_media_t *media) : m_player(libvlc_media_player_new_from_media(media))
    {
        if (!m_player)
            throw Error("libVLC cannot play this");
        libvlc_event_manager_t *events = libvlc_media_player_event_manager(m_player.get());
        for (const libvlc_event_e e : {libvlc_MediaPlayerLengthChanged, libvlc_MediaPlayerEndReached, libvlc_MediaPlayerEncounteredError})
            libvlc_event_attach(events, e, onEvent, this);
    }
    ~Runner() { libvlc_media_player_stop(m_player.get()); }

    void play() { libvlc_media_player_play(m_player.get()); }
    void stop() { libvlc_media_player_stop(m_player.get()); }
    libvlc_media_player_t *player() const { return m_player.get(); }
    bool failed() const { return m_failed; }
    bool ended() const { return m_ended; }
    int64_t length() const { return m_length; } // ms

    void interrupt()
    {
        std::lock_guard lock(m_mutex);
        m_interrupted = true;
        m_cv.notify_all();
    }
    template <class Ready>
    void waitFor(Ready ready, std::chrono::milliseconds timeout = std::chrono::hours(100000))
    {
        std::unique_lock lock(m_mutex);
        m_cv.wait_for(lock, timeout, [&] { return m_interrupted || ready(); });
    }

private:
    static void onEvent(const libvlc_event_t *e, void *self)
    {
        auto *r = static_cast<Runner *>(self);
        std::lock_guard lock(r->m_mutex);
        if (e->type == libvlc_MediaPlayerLengthChanged) {
            r->m_length = std::max<int64_t>(e->u.media_player_length_changed.new_length, r->m_length);
            r->m_cv.notify_all();
            return;
        }
        r->m_failed = e->type == libvlc_MediaPlayerEncounteredError;
        r->m_ended = true;
        r->m_cv.notify_all();
    }
    PlayerPtr m_player;
    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::atomic<bool> m_ended{false}, m_failed{false};
    std::atomic<int64_t> m_length{0};
    bool m_interrupted = false;
};

} // namespace

struct VlcBridge::Impl {
    const Interrupt interrupt;
    bool decode;
    Pipe pipe;
    std::unique_ptr<Runner> runner;
    std::thread closer;
    std::atomic<bool> stopped{false};
};

VlcBridge::VlcBridge(const std::string &url, double startTime, bool decode, const Interrupt &interrupt)
{
    if (!instance())
        throw Error("libVLC does not start. Are its plugins there?");
    d.reset(new Impl{.interrupt = interrupt, .decode = decode, .pipe = {}, .runner = {}, .closer = {}});
    const MediaPtr media = makeMedia(isDisc(url) ? discUrl(url) : url);
    if (!media)
        throw Error("libVLC cannot open this");
    const std::string output = std::string(":sout=#") + (decode ? "transcode{vcodec=FFV1,acodec=s16l}:" : "")
        + "std{mux=avformat{mux=matroska}," + d->pipe.output() + "}";
    log(LogLevel::Info, "libVLC " + output);
    libvlc_media_add_option(media.get(), output.c_str());
    if (startTime > 0)
        libvlc_media_add_option(media.get(), (":start-time=" + number(startTime)).c_str());

    d->runner = std::make_unique<Runner>(media.get());
    d->runner->play();
    // The muxer writes its last data when the player is stopped; the pipe ends after that
    d->closer = std::thread([this] {
        d->runner->waitFor([this] { return d->runner->ended(); });
        d->runner->stop();
        d->pipe.closeWriter();
        d->stopped = true;
    });
}

VlcBridge::~VlcBridge()
{
    if (!d)
        return;
    d->pipe.closeReader(); // ends a write that libVLC waits for
    d->runner->interrupt();
    d->closer.join();
}

int VlcBridge::read(uint8_t *buffer, int size)
{
    // On Windows the pipe never ends if libVLC did not even get to opening it
    return d->pipe.read(buffer, size, [this] { return d->interrupt() || d->stopped; });
}

double VlcBridge::duration() const
{
    // It is told by another thread, sometimes after the first data
    d->runner->waitFor([this] { return d->runner->length() > 0 || d->runner->ended(); }, 1s);
    return double(d->runner->length()) / 1000;
}

bool VlcBridge::failed() const
{
    return d->runner->failed();
}

bool VlcBridge::available()
{
    return instance() != nullptr;
}

std::string VlcBridge::version()
{
    const std::string s = libvlc_get_version(); // "3.0.20 Vetinari"
    return s.substr(0, s.find(' '));
}

static std::vector<XvEntry> discTitles(const std::string &url)
{
    const std::string mrl = discUrl(url);
    const MediaPtr media = makeMedia(mrl);
    if (!media)
        return {};
    // The titles are only known while the disc plays. Standing still, a short one cannot end before
    // they have been asked for.
    libvlc_media_add_option(media.get(), ":start-paused");
    Runner runner(media.get());
    runner.play();
    std::vector<XvEntry> entries;
    libvlc_title_description_t **titles = nullptr;
    int count = 0;
    for (int i = 0; i < 200 && count <= 0 && !runner.ended(); ++i) {
        std::this_thread::sleep_for(50ms);
        count = libvlc_media_player_get_full_title_descriptions(runner.player(), &titles);
    }
    for (int i = 0; i < count; ++i) {
        const double duration = double(titles[i]->i_duration) / 1000;
        // Up to the end of the title, not of the disc
        const std::string number = std::to_string(i + 1);
        if (duration >= 1 || duration <= 0) // 0: unknown
            entries.push_back({mrl + "#" + number + "-" + number, "Title " + number, duration});
    }
    if (count > 0)
        libvlc_title_descriptions_release(titles, unsigned(count));
    return entries;
}

std::vector<XvEntry> VlcBridge::entries(const std::string &url)
{
    if (!instance() || (url.find("://") != std::string::npos && url.find('#') != std::string::npos))
        return {};
    if (isDisc(url))
        return discTitles(url);

    const MediaPtr media = makeMedia(url);
    if (!media)
        return {};
    libvlc_media_add_option(media.get(), ":sout=#dummy");
    Runner runner(media.get());
    runner.play();
    runner.waitFor([&] { return runner.ended(); }, 10s);

    std::vector<XvEntry> entries;
    if (libvlc_media_list_t *list = libvlc_media_subitems(media.get())) {
        libvlc_media_list_lock(list);
        for (int i = 0; i < libvlc_media_list_count(list); ++i) {
            const MediaPtr item(libvlc_media_list_item_at_index(list, i));
            char *title = libvlc_media_get_meta(item.get(), libvlc_meta_Title);
            entries.push_back({pathOrUrl(mrlOf(item.get())), title ? title : "", double(std::max<int64_t>(libvlc_media_get_duration(item.get()), 0)) / 1000});
            libvlc_free(title);
        }
        libvlc_media_list_unlock(list);
        libvlc_media_list_release(list);
    }
    return entries;
}

} // namespace xv

#endif
