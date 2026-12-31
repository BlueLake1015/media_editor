#pragma once

#include "XvExport.h"

#include <string>

// A MIDI file contains notes instead of sound. FluidSynth plays them with the instruments of a sound
// bank (SoundFont, .sf2 or .sf3); everything else then treats the file like other music.

// Which sound bank is used from now on. Empty: the one that comes with the program, or that of the system
XV_API void XvSetSoundFont(const std::string &path);
XV_API std::string XvSoundFont(); // empty: none was found

XV_API bool XvIsSoundFont(const std::string &path);

// False and the reason if MIDI files cannot be opened
XV_API bool XvMidiWorks(std::string *reason = nullptr);
