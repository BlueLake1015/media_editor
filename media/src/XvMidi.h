#pragma once

#include "XvMedia/XvMidi.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct _fluid_hashtable_t;
struct _fluid_synth_t;
struct _fluid_player_t;

namespace xv {

// .mid, .kar and .rmi, by their first bytes
bool isMidi(const std::string &path);

// Plays a MIDI file and hands out the sound like the content of a WAV file. The sound is made while it is
// read, about forty times faster than it sounds.
class MidiReader {
public:
    explicit MidiReader(const std::string &path);
    ~MidiReader();

    int read(uint8_t *buffer, int size); // bytes, 0 at the end, -1 if it does not work
    const std::string &error() const { return m_error; }
    void seek(int64_t position);         // byte
    int64_t size() const { return headerSize + m_frames * frameSize; }
    double duration() const { return double(m_frames) / rate; }
    // Lets the file begin at this time
    void restart(double seconds);

private:
    static constexpr int rate = 48000, frameSize = 4, headerSize = 44;
    static constexpr int step = rate / 10; // distance of m_ticks

    int make(uint8_t *buffer, int size);
    void measure();
    void open(bool silent);
    void begin(); // plays from the first note
    void close();
    void goTo(int64_t frame);
    void render();

    std::vector<uint8_t> m_file;
    std::vector<int> m_ticks; // position in the notes at every tenth of a second
    int64_t m_frames = 0;     // until the last note ends and has faded away
    int64_t m_first = 0;      // see restart()
    int64_t m_position = 0;   // of read(), in bytes
    int64_t m_rendered = -1;  // frame after the last one in m_sound
    std::vector<int16_t> m_sound;
    std::string m_error;
    _fluid_hashtable_t *m_settings = nullptr;
    _fluid_synth_t *m_synth = nullptr;
    _fluid_player_t *m_player = nullptr;
};

} // namespace xv
