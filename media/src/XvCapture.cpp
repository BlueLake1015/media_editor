#include "XvCapture.h"

#include "XvLoopback.h"

extern "C" {
#include <libavdevice/avdevice.h>
#include <libavutil/time.h>
}

#include <algorithm>
#include <cmath>
#include <cstdlib>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

namespace xv {

namespace {

constexpr char scheme[] = "capture://";
constexpr const char *kinds[] = {"screen", "camera", "microphone", "sound"};

std::string encode(const std::string &text)
{
    std::string out;
    for (const unsigned char c : text) {
        char hex[4];
        std::snprintf(hex, sizeof hex, "%%%02X", c);
        out += std::isalnum(c) ? std::string(1, char(c)) : std::string(hex);
    }
    return out;
}

std::string decode(const std::string &text)
{
    std::string out;
    for (size_t i = 0; i < text.size(); ++i)
        if (text[i] == '%' && i + 2 < text.size()) {
            out += char(std::strtol(text.substr(i + 1, 2).c_str(), nullptr, 16));
            i += 2;
        } else {
            out += text[i];
        }
    return out;
}

void registerDevices()
{
    static std::once_flag once;
    std::call_once(once, [] { avdevice_register_all(); });
    initFFmpeg();
}

// Cameras and microphones as FFmpeg lists them
std::vector<XvDevice> listed(const char *format, XvDeviceKind kind)
{
    registerDevices();
    std::vector<XvDevice> out;
    const AVInputFormat *input = av_find_input_format(format);
    AVDeviceInfoList *list = nullptr;
    if (!input || avdevice_list_input_sources(input, nullptr, nullptr, &list) < 0 || !list) {
        avdevice_free_list_devices(&list);
        return out;
    }
    const AVMediaType wanted = kind == XvDeviceKind::Camera ? AVMEDIA_TYPE_VIDEO : AVMEDIA_TYPE_AUDIO;
    for (int i = 0; i < list->nb_devices; ++i) {
        const AVDeviceInfo *d = list->devices[i];
        if (d->nb_media_types > 0 && std::find(d->media_types, d->media_types + d->nb_media_types, wanted) == d->media_types + d->nb_media_types)
            continue;
        XvDevice x;
        x.kind = kind;
        x.id = d->device_name ? d->device_name : "";
        x.name = d->device_description && *d->device_description ? d->device_description : x.id;
        if (i == list->default_device)
            out.insert(out.begin(), std::move(x));
        else
            out.push_back(std::move(x));
    }
    avdevice_free_list_devices(&list);
    return out;
}

#ifdef _WIN32

std::vector<XvDevice> screens(std::string &)
{
    std::vector<XvDevice> out;
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR monitor, HDC, LPRECT, LPARAM list) -> BOOL {
        MONITORINFO info{};
        info.cbSize = sizeof info;
        if (GetMonitorInfoW(monitor, &info)) {
            XvDevice x;
            const RECT &r = info.rcMonitor;
            x.x = r.left, x.y = r.top, x.width = r.right - r.left, x.height = r.bottom - r.top;
            auto *all = reinterpret_cast<std::vector<XvDevice> *>(list);
            all->insert(info.dwFlags & MONITORINFOF_PRIMARY ? all->begin() : all->end(), std::move(x));
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&out));
    return out;
}

#else

// From libXrandr, which is loaded only for this
struct XMonitor {
    unsigned long name;
    int primary, automatic, outputs, x, y, width, height, widthMm, heightMm;
    unsigned long *output;
};

std::vector<XvDevice> screens(std::string &problem)
{
    std::vector<XvDevice> out;
    const auto is = [](const char *name, const char *value) {
        const char *v = std::getenv(name);
        return v && (!*value || std::string(v) == value);
    };
    if (is("WAYLAND_DISPLAY", "") || is("XDG_SESSION_TYPE", "wayland")) {
        problem = "The screen can only be recorded in an X11 session. Log out and choose “Xorg” or “X11” when you log in again.";
        return out;
    }
    void *x11 = dlopen("libX11.so.6", RTLD_NOW), *randr = dlopen("libXrandr.so.2", RTLD_NOW);
    if (!x11 || !randr) {
        problem = "libX11 and libXrandr are needed to record the screen";
        return out;
    }
    const auto open = reinterpret_cast<void *(*)(const char *)>(dlsym(x11, "XOpenDisplay"));
    const auto close = reinterpret_cast<int (*)(void *)>(dlsym(x11, "XCloseDisplay"));
    const auto root = reinterpret_cast<unsigned long (*)(void *)>(dlsym(x11, "XDefaultRootWindow"));
    const auto monitors = reinterpret_cast<XMonitor *(*)(void *, unsigned long, int, int *)>(dlsym(randr, "XRRGetMonitors"));
    const auto release = reinterpret_cast<void (*)(XMonitor *)>(dlsym(randr, "XRRFreeMonitors"));
    void *display = open && close && root && monitors && release ? open(nullptr) : nullptr;
    if (!display) {
        problem = "There is no screen that could be recorded";
        return out;
    }
    int count = 0;
    if (XMonitor *list = monitors(display, root(display), 1, &count)) {
        for (int i = 0; i < count; ++i) {
            XvDevice x;
            x.x = list[i].x, x.y = list[i].y, x.width = list[i].width, x.height = list[i].height;
            out.insert(list[i].primary ? out.begin() : out.end(), std::move(x));
        }
        release(list);
    }
    close(display);
    return out;
}

// Cameras have more than one entry in /dev, of which only one delivers pictures
bool deliversPictures(const std::string &path)
{
    const int fd = ::open(path.c_str(), O_RDWR | O_NONBLOCK);
    if (fd < 0)
        return false;
    v4l2_capability c{};
    const bool known = ioctl(fd, VIDIOC_QUERYCAP, &c) >= 0;
    ::close(fd);
    const auto can = c.capabilities & V4L2_CAP_DEVICE_CAPS ? c.device_caps : c.capabilities;
    return known && (can & (V4L2_CAP_VIDEO_CAPTURE | V4L2_CAP_VIDEO_CAPTURE_MPLANE));
}

bool isMonitor(const std::string &id) { return id.size() > 8 && id.compare(id.size() - 8, 8, ".monitor") == 0; }

#endif

} // namespace

// ---- Time --------------------------------------------------------------------------

void LiveClock::start()
{
    std::lock_guard lock(m_mutex);
    m_start = av_gettime();
    if (!m_pauses.empty() && m_pauses.back().second == 0)
        m_pauses = {{m_start, 0}}; // begins with a pause
    else
        m_pauses.clear();
}

void LiveClock::setPaused(bool paused)
{
    std::lock_guard lock(m_mutex);
    const bool now = !m_pauses.empty() && m_pauses.back().second == 0;
    if (paused && !now)
        m_pauses.emplace_back(av_gettime(), 0);
    else if (!paused && now)
        m_pauses.back().second = av_gettime();
}

int64_t LiveClock::map(int64_t wall) const
{
    std::lock_guard lock(m_mutex);
    if (m_start == 0 || wall < m_start)
        return -1;
    int64_t time = wall - m_start;
    for (const auto &[begin, end] : m_pauses) {
        if (wall < begin)
            break;
        if (end == 0 || wall < end)
            return -1;
        time -= end - begin;
    }
    return time;
}

int64_t DeviceClock::wall(int64_t end, int64_t now)
{
    // Data can arrive late, but never early: the least delay is the true distance of the clocks
    const int64_t shift = now - end;
    constexpr int64_t noticeable = 80000;
    if (!m_known || shift < m_shift - noticeable) {
        m_known = true;
        m_shift = shift;
        m_least = INT64_MAX;
        m_since = now;
    }
    m_least = std::min(m_least, shift);
    if (now - m_since > 2 * int64_t(AV_TIME_BASE)) { // clocks drift apart, and devices lose data
        if (std::abs(m_least - m_shift) > noticeable)
            m_shift = m_least;
        m_least = INT64_MAX;
        m_since = now;
    }
    return end + m_shift;
}

// ---- Addresses ---------------------------------------------------------------------

CaptureRequest parseCapture(const std::string &url)
{
    CaptureRequest r;
    const std::string rest = url.substr(std::min(url.size(), sizeof scheme - 1));
    const size_t question = rest.find('?');
    const std::string kind = rest.substr(0, question);
    const auto known = std::find(std::begin(kinds), std::end(kinds), kind);
    if (known == std::end(kinds))
        throw Error("Unknown device: " + url);
    r.kind = XvDeviceKind(known - std::begin(kinds));
    for (size_t at = question; at != std::string::npos;) {
        const size_t next = rest.find('&', ++at);
        const std::string part = rest.substr(at, next == std::string::npos ? next : next - at);
        if (const size_t equals = part.find('='); equals != std::string::npos)
            r.values[part.substr(0, equals)] = decode(part.substr(equals + 1));
        at = next;
    }
    r.device = r.values["device"];
    return r;
}

std::vector<CaptureAttempt> captureAttempts(const CaptureRequest &r)
{
    registerDevices();
    const auto value = [&](const char *name, const char *otherwise) {
        const auto it = r.values.find(name);
        return it != r.values.end() && !it->second.empty() ? it->second : std::string(otherwise);
    };
    const std::string fps = value("fps", "30");
    if (r.device.rfind("lavfi:", 0) == 0) // pictures and sounds that FFmpeg makes itself, for tests
        return {{"lavfi", r.device.substr(6), {}}};
    const std::string size = value("width", "0") + "x" + value("height", "0");
    if (r.kind == XvDeviceKind::Screen) {
#ifdef _WIN32
        return {{"gdigrab", "desktop", {{"offset_x", value("x", "0")}, {"offset_y", value("y", "0")}, {"video_size", size}, {"framerate", fps}, {"draw_mouse", value("cursor", "1")}}}};
#else
        const char *display = std::getenv("DISPLAY");
        return {{"x11grab", std::string(display ? display : ":0") + "+" + value("x", "0") + "," + value("y", "0"),
                 {{"video_size", size}, {"framerate", fps}, {"draw_mouse", value("cursor", "1")}}}};
#endif
    }
    if (r.kind == XvDeviceKind::Camera) {
        // Large pictures often only come compressed. Some cameras refuse what they cannot do, others choose
        // something similar.
        std::vector<std::string> sizes;
        if (size != "0x0")
            sizes.push_back(size);
        else
            sizes = {"1920x1080", "1280x720"};
        std::vector<CaptureAttempt> list;
#ifdef _WIN32
        const std::string format = "dshow", url = "video=" + r.device;
        const std::vector<std::pair<std::string, std::string>> always = {{"rtbufsize", "200000000"}};
#else
        const std::string format = "video4linux2", url = r.device;
        const std::vector<std::pair<std::string, std::string>> always = {};
#endif
        const auto add = [&](std::vector<std::pair<std::string, std::string>> options, bool jpeg) {
            options.insert(options.end(), always.begin(), always.end());
#ifndef _WIN32
            if (jpeg)
                options.emplace_back("input_format", "mjpeg");
#endif
            list.push_back({format, url, std::move(options), jpeg ? AV_CODEC_ID_MJPEG : AV_CODEC_ID_NONE});
        };
        for (const std::string &s : sizes) {
            add({{"video_size", s}, {"framerate", fps}}, true);
            if (size != "0x0")
                add({{"video_size", s}, {"framerate", fps}}, false);
        }
        for (const std::string &s : sizes)
            add({{"video_size", s}}, false);
        add({}, false);
        return list;
    }
#ifdef _WIN32
    return {{"dshow", "audio=" + r.device, {{"audio_buffer_size", "50"}}}};
#else
    // Without this PulseAudio hands over two seconds at once
    return {{"pulse", r.device.empty() ? "default" : r.device, {{"sample_rate", "48000"}, {"channels", "2"}, {"fragment_size", "7680"}, {"name", "XvMediaEditor"}}}};
#endif
}

} // namespace xv

// ---- Public functions --------------------------------------------------------------

std::vector<XvDevice> XvDevices(XvDeviceKind kind, std::string *problem)
{
    std::vector<XvDevice> out;
    std::string why;
    if (kind == XvDeviceKind::Screen) {
        out = xv::screens(why);
        for (size_t i = 0; i < out.size(); ++i) {
            out[i].kind = XvDeviceKind::Screen;
            out[i].id = std::to_string(i + 1);
            out[i].name = "Screen " + out[i].id + " (" + std::to_string(out[i].width) + " × " + std::to_string(out[i].height) + ")";
        }
        if (out.size() > 1) {
            XvDevice all;
            int right = INT_MIN, bottom = INT_MIN;
            all.x = all.y = INT_MAX;
            for (const XvDevice &s : out) {
                all.x = std::min(all.x, s.x), all.y = std::min(all.y, s.y);
                right = std::max(right, s.x + s.width), bottom = std::max(bottom, s.y + s.height);
            }
            all.width = right - all.x, all.height = bottom - all.y;
            all.id = "all";
            all.name = "All screens (" + std::to_string(all.width) + " × " + std::to_string(all.height) + ")";
            out.push_back(std::move(all));
        }
        if (out.empty() && why.empty())
            why = "There is no screen that could be recorded";
    } else {
#ifdef _WIN32
        out = kind == XvDeviceKind::SystemSound ? xv::Loopback::devices() : xv::listed("dshow", kind);
#else
        out = xv::listed(kind == XvDeviceKind::Camera ? "video4linux2" : "pulse", kind);
        if (kind == XvDeviceKind::Camera)
            std::erase_if(out, [](const XvDevice &d) { return !xv::deliversPictures(d.id); });
        else
            std::erase_if(out, [&](const XvDevice &d) { return xv::isMonitor(d.id) != (kind == XvDeviceKind::SystemSound); });
#endif
        if (out.empty())
            why = kind == XvDeviceKind::Camera ? "No camera was found" : kind == XvDeviceKind::Microphone ? "No microphone was found" : "No sound output was found";
    }
    if (problem)
        *problem = why;
    return out;
}

std::string XvCaptureUrl(const XvDevice &device, const XvCaptureSettings &settings)
{
    std::string url = std::string(xv::scheme) + xv::kinds[int(device.kind)] + "?device=" + xv::encode(device.id);
    const auto add = [&](const char *name, const std::string &value) { url += std::string("&") + name + "=" + value; };
    if (device.kind == XvDeviceKind::Screen) {
        add("x", std::to_string(device.x));
        add("y", std::to_string(device.y));
        add("width", std::to_string(device.width));
        add("height", std::to_string(device.height));
        add("cursor", settings.cursor ? "1" : "0");
    } else if (device.kind == XvDeviceKind::Camera && settings.width > 0 && settings.height > 0) {
        add("width", std::to_string(settings.width));
        add("height", std::to_string(settings.height));
    }
    if (device.kind == XvDeviceKind::Screen || device.kind == XvDeviceKind::Camera)
        add("fps", xv::number(settings.frameRate));
    return url;
}

bool XvIsCapture(const std::string &url) { return url.rfind(xv::scheme, 0) == 0; }
