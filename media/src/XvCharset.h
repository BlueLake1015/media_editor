#pragma once

#include "XvMedia/XvCatalog.h"

#include <cstdint>
#include <string>
#include <vector>

namespace xv {

// Encodings of text that are older than UTF-8, as far as this computer knows them
std::vector<XvChoice> textEncodings();

bool isUtf8(const uint8_t *text, int size);
// Characters that the encoding does not have become U+FFFD. Throws if there is no such encoding.
std::string toUtf8(const std::string &encoding, const uint8_t *text, int size);

} // namespace xv
