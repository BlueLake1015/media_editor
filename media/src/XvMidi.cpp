#include "XvMidi.h"

#include "XvFFmpeg.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <mutex>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace xv {

namespace fs = std::filesystem;

namespace {

using Settings = _fluid_hashtable_t;
using Synth = _fluid_synth_t;
using Player = _fluid_player_t;

// The part of FluidSynth 2.x (library version 3) that is used. It is loaded when the first MIDI file
// comes, so that everything else works without it.
struct FluidSynth {
    using Log = void (*)(int level, const char *message, void *data);
    Settings *(*new_fluid_settings)() = nullptr;
    void (*delete_fluid_settings)(Settings *) = nullptr;
    int (*fluid_settings_setnum)(Settings *, const char *, double) = nullptr;
    int (*fluid_settings_setint)(Settings *, const char *, int) = nullptr;
    int (*fluid_settings_setstr)(Settings *, const char *, const char *) = nullptr;
    Synth *(*new_fluid_synth)(Settings *) = nullptr;
    void (*delete_fluid_synth)(Synth *) = nullptr;
    int (*fluid_synth_sfload)(Synth *, const char *, int) = nullptr;
    int (*fluid_synth_write_float)(Synth *, int, void *, int, int, void *, int, int) = nullptr;
    int (*fluid_synth_system_reset)(Synth *) = nullptr;
    Player *(*new_fluid_player)(Synth *) = nullptr;
    void (*delete_fluid_player)(Player *) = nullptr;
    int (*fluid_player_add_mem)(Player *, const void *, size_t) = nullptr;
    int (*fluid_player_play)(Player *) = nullptr;
    int (*fluid_player_get_status)(Player *) = nullptr;
    int (*fluid_player_seek)(Player *, int) = nullptr;
    int (*fluid_player_get_current_tick)(Player *) = nullptr;
    int (*fluid_player_get_total_ticks)(Player *) = nullptr;
    Log (*fluid_set_log_function)(int, Log, void *) = nullptr;
    bool loaded = false;
};
constexpr int playing = 1; // FLUID_PLAYER_PLAYING

fs::path ownFolder() // of this library
{
#ifdef _WIN32
    HMODULE module = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<const wchar_t *>(&ownFolder), &module);
    wchar_t path[2048];
    const DWORD size = GetModuleFileNameW(module, path, DWORD(std::size(path)));
    return fs::path(std::wstring(path, size)).parent_path();
#else
    Dl_info info{};
    std::error_code ec;
    return dladdr(reinterpret_cast<const void *>(&ownFolder), &info) && info.dli_fname ? fs::absolute(info.dli_fname, ec).parent_path() : fs::path();
#endif
}

const FluidSynth &fluid()
{
    static const FluidSynth api = [] {
        FluidSynth f;
#ifdef _WIN32
        HMODULE library = LoadLibraryExW((ownFolder() / L"libfluidsynth-3.dll").c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        const auto find = [&](const char *name) { return reinterpret_cast<void *>(GetProcAddress(library, name)); };
#else
        void *library = dlopen("libfluidsynth.so.3", RTLD_NOW | RTLD_LOCAL);
        const auto find = [&](const char *name) { return dlsym(library, name); };
#endif
        if (!library)
            return f;
        f.loaded = true;
        const auto get = [&](auto &function, const char *name) {
            function = reinterpret_cast<std::remove_reference_t<decltype(function)>>(find(name));
            f.loaded = f.loaded && function;
        };
#define XV_GET(name) get(f.name, #name)
        XV_GET(new_fluid_settings);
        XV_GET(delete_fluid_settings);
        XV_GET(fluid_settings_setnum);
        XV_GET(fluid_settings_setint);
        XV_GET(fluid_settings_setstr);
        XV_GET(new_fluid_synth);
        XV_GET(delete_fluid_synth);
        XV_GET(fluid_synth_sfload);
        XV_GET(fluid_synth_write_float);
        XV_GET(fluid_synth_system_reset);
        XV_GET(new_fluid_player);
        XV_GET(delete_fluid_player);
        XV_GET(fluid_player_add_mem);
        XV_GET(fluid_player_play);
        XV_GET(fluid_player_get_status);
        XV_GET(fluid_player_seek);
        XV_GET(fluid_player_get_current_tick);
        XV_GET(fluid_player_get_total_ticks);
        XV_GET(fluid_set_log_function);
#undef XV_GET
        if (f.loaded)
            for (int level = 0; level < 5; ++level) // it writes to the console otherwise
                f.fluid_set_log_function(level, [](int l, const char *message, void *) { log(l < 2 ? LogLevel::Warning : LogLevel::Debug, std::string("FluidSynth: ") + message); }, nullptr);
        return f;
    }();
    return api;
}

std::mutex bankMutex;
std::string chosenBank;

std::string text(const fs::path &path)
{
    const std::u8string s = path.generic_u8string();
    return std::string(s.begin(), s.end());
}

std::string includedBank()
{
    std::error_code ec;
    for (const fs::path &folder : {ownFolder() / "soundfonts", ownFolder() / "../share/xvmediaeditor/soundfonts"}) {
        std::vector<fs::path> found;
        for (const auto &entry : fs::directory_iterator(folder, ec))
            if (const auto extension = entry.path().extension(); extension == ".sf2" || extension == ".sf3")
                found.push_back(entry.path());
        if (!found.empty())
            return text(*std::min_element(found.begin(), found.end()));
    }
    for (const char *path : {"/usr/share/sounds/sf2/default-GM.sf2", "/usr/share/sounds/sf3/default-GM.sf3", "/usr/share/soundfonts/default.sf2",
                             "/usr/share/sounds/sf2/FluidR3_GM.sf2", "/usr/share/soundfonts/FluidR3_GM.sf2"})
        if (fs::exists(path, ec))
            return path;
    return {};
}

void put(uint8_t *to, uint32_t value, int bytes)
{
    for (int i = 0; i < bytes; ++i)
        to[i] = uint8_t(value >> (8 * i));
}

// Loud passages get softer instead of being cut off
float limit(float x)
{
    const float a = std::abs(x);
    return a <= 0.8f ? x : std::copysign(0.8f + 0.2f * std::tanh((a - 0.8f) / 0.2f), x);
}

} // namespace

bool isMidi(const std::string &path)
{
    std::error_code ec;
    if (!fs::is_regular_file(toPath(path), ec))
        return false;
    char start[12] = {};
    std::ifstream(toPath(path), std::ios::binary).read(start, sizeof start);
    return std::memcmp(start, "MThd", 4) == 0 || (std::memcmp(start, "RIFF", 4) == 0 && std::memcmp(start + 8, "RMID", 4) == 0);
}

MidiReader::MidiReader(const std::string &path)
{
    if (std::string reason; !XvMidiWorks(&reason))
        throw Error(reason);
    std::ifstream in(toPath(path), std::ios::binary);
    m_file.assign(std::istreambuf_iterator<char>(in), {});
    static constexpr uint8_t mark[] = {'M', 'T', 'h', 'd'};
    m_file.erase(m_file.begin(), std::search(m_file.begin(), m_file.end(), std::begin(mark), std::end(mark))); // the frame of .rmi
    if (m_file.empty())
        throw Error("This is no MIDI file");
    measure();
}

MidiReader::~MidiReader() { close(); }

void MidiReader::open(bool silent)
{
    close();
    const FluidSynth &f = fluid();
    m_settings = f.new_fluid_settings();
    f.fluid_settings_setnum(m_settings, "synth.sample-rate", rate);
    f.fluid_settings_setnum(m_settings, "synth.gain", 0.4);
    f.fluid_settings_setint(m_settings, "synth.lock-memory", 0);
    f.fluid_settings_setint(m_settings, "synth.dynamic-sample-loading", 1); // only the instruments that are used
    f.fluid_settings_setstr(m_settings, "player.timing-source", "sample");
    if (silent) {
        f.fluid_settings_setint(m_settings, "synth.reverb.active", 0);
        f.fluid_settings_setint(m_settings, "synth.chorus.active", 0);
    }
    m_synth = f.new_fluid_synth(m_settings);
    if (!m_synth)
        throw Error("FluidSynth does not start");
    if (!silent) {
        const std::string bank = XvSoundFont();
        if (!XvIsSoundFont(bank) || f.fluid_synth_sfload(m_synth, bank.c_str(), 1) < 0)
            throw Error("This sound bank cannot be used: " + bank);
    }
    begin();
}

void MidiReader::begin()
{
    const FluidSynth &f = fluid();
    if (m_player)
        f.delete_fluid_player(m_player);
    m_player = f.new_fluid_player(m_synth);
    if (!m_player || f.fluid_player_add_mem(m_player, m_file.data(), m_file.size()) != 0 || f.fluid_player_play(m_player) != 0)
        throw Error("FluidSynth cannot play this");
}

void MidiReader::close()
{
    const FluidSynth &f = fluid();
    if (m_player)
        f.delete_fluid_player(m_player);
    if (m_synth)
        f.delete_fluid_synth(m_synth);
    if (m_settings)
        f.delete_fluid_settings(m_settings);
    m_player = nullptr;
    m_synth = nullptr;
    m_settings = nullptr;
    m_rendered = -1;
}

// Plays it without a sound bank, which takes almost no time as there is nothing to compute
void MidiReader::measure()
{
    open(true);
    const FluidSynth &f = fluid();
    float sound[2 * 480];
    for (int64_t i = 0; f.fluid_player_get_status(m_player) == playing && i < 24LL * 3600 * rate; i += 480) {
        const int tick = f.fluid_player_get_current_tick(m_player);
        if (i % step == 0)
            m_ticks.push_back(tick);
        m_frames = i;
        // After that it waits for the instruments to fade away
        if (i > 0 && tick >= f.fluid_player_get_total_ticks(m_player))
            break;
        f.fluid_synth_write_float(m_synth, 480, sound, 0, 2, sound, 1, 2);
    }
    close();
    if (m_frames <= 480)
        throw Error("This MIDI file is damaged or contains no notes");
    m_frames += 2 * rate;
}

void MidiReader::render()
{
    constexpr int count = 480;
    float sound[2 * count];
    fluid().fluid_synth_write_float(m_synth, count, sound, 0, 2, sound, 1, 2);
    m_sound.resize(2 * count);
    for (int i = 0; i < count; ++i) {
        // Some instruments sound on for half a minute; they fade out in the last second
        const float volume = std::clamp(float(m_frames - m_rendered - i) / rate, 0.0f, 1.0f);
        for (int c = 0; c < 2; ++c)
            m_sound[size_t(2 * i + c)] = int16_t(std::lround(limit(sound[2 * i + c]) * volume * 32767));
    }
    m_rendered += count;
}

// Makes the sound that contains this frame
void MidiReader::goTo(int64_t frame)
{
    const int64_t have = int64_t(m_sound.size()) / 2;
    if (m_rendered >= 0 && frame >= m_rendered - have && frame < m_rendered)
        return;
    if (m_rendered < 0 || frame < m_rendered || frame > m_rendered + 2 * rate) {
        if (m_rendered < 0) {
            open(false);
        } else { // the sound bank stays, which takes the longest
            fluid().fluid_synth_system_reset(m_synth);
            begin();
        }
        m_rendered = 0;
        m_sound.clear();
        if (frame > 2 * rate && !m_ticks.empty()) {
            render(); // the player reads the file now
            const size_t at = std::min(size_t(frame / step), m_ticks.size() - 1);
            fluid().fluid_player_seek(m_player, m_ticks[at]);
            m_rendered = int64_t(at) * step;
        }
    }
    while (frame >= m_rendered)
        render();
}

int MidiReader::read(uint8_t *buffer, int size)
{
    try {
        return make(buffer, size);
    } catch (const std::exception &e) {
        m_error = e.what();
        return -1;
    }
}

int MidiReader::make(uint8_t *buffer, int size)
{
    const int64_t frames = m_frames - m_first, end = headerSize + frames * frameSize;
    int done = 0;
    if (m_position < headerSize) {
        uint8_t header[headerSize] = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 2, 0};
        const auto bytes = uint32_t(std::min<int64_t>(frames * frameSize, UINT32_MAX - headerSize));
        put(header + 4, bytes + headerSize - 8, 4);
        put(header + 24, rate, 4);
        put(header + 28, rate * frameSize, 4);
        put(header + 32, frameSize, 2);
        put(header + 34, 16, 2);
        std::memcpy(header + 36, "data", 4);
        put(header + 40, bytes, 4);
        done = int(std::min<int64_t>(size, headerSize - m_position));
        std::memcpy(buffer, header + m_position, size_t(done));
        m_position += done;
        return done; // finding out what is in the file does not take the synthesizer
    }
    while (done < size && m_position < end) {
        const int64_t offset = m_position - headerSize, frame = m_first + offset / frameSize;
        goTo(frame);
        const int64_t start = m_rendered - int64_t(m_sound.size()) / 2;
        const size_t skip = size_t((frame - start) * frameSize + offset % frameSize);
        const auto part = size_t(std::min({int64_t(size - done), int64_t(m_sound.size() * sizeof(int16_t) - skip), end - m_position}));
        std::memcpy(buffer + done, reinterpret_cast<const uint8_t *>(m_sound.data()) + skip, part);
        done += int(part);
        m_position += int64_t(part);
    }
    return done;
}

void MidiReader::seek(int64_t position) { m_position = std::clamp<int64_t>(position, 0, size()); }

void MidiReader::restart(double seconds)
{
    m_first = std::clamp<int64_t>(std::llround(seconds * rate), 0, m_frames);
    m_position = 0;
}

} // namespace xv

void XvSetSoundFont(const std::string &path)
{
    std::lock_guard lock(xv::bankMutex);
    xv::chosenBank = path;
}

std::string XvSoundFont()
{
    static const std::string included = xv::includedBank();
    std::lock_guard lock(xv::bankMutex);
    std::error_code ec;
    return !xv::chosenBank.empty() && std::filesystem::exists(xv::toPath(xv::chosenBank), ec) ? xv::chosenBank : included;
}

bool XvIsSoundFont(const std::string &path)
{
    char start[12] = {};
    std::ifstream(xv::toPath(path), std::ios::binary).read(start, sizeof start);
    return std::memcmp(start, "RIFF", 4) == 0 && std::memcmp(start + 8, "sfbk", 4) == 0;
}

bool XvMidiWorks(std::string *reason)
{
    std::string why;
    if (!xv::fluid().loaded)
#ifdef _WIN32
        why = "MIDI files need FluidSynth (libfluidsynth-3.dll), which is missing";
#else
        why = "MIDI files need FluidSynth. On Debian and Ubuntu: sudo apt install libfluidsynth3";
#endif
    else if (XvSoundFont().empty())
        why = "MIDI files need a sound bank (SoundFont, .sf2 or .sf3), and none was found";
    if (reason)
        *reason = why;
    return why.empty();
}
