// Ported to WinNative and DroidDeck by @maxjivi05 from Camille LaVey / the Eden Emulator Project (GPL-3.0-or-later).

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace lsfg {

// With keepBindings the translator's own binding numbers stay, for the caller to renumber.
bool translateDxbc(const uint8_t* bytecode, size_t size, std::vector<uint32_t>& outWords,
                   bool keepBindings = false);

}
