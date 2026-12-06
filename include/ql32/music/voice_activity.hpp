#pragma once

#include <array>
#include <cstdint>

namespace ql32::music {

// Peak tracker levels for one rendered block, before master volume.
struct VoiceActivity {
    using Levels = std::array<std::uint8_t, 4>;
    std::uint8_t count = 0;
    Levels levels{};
};

} // namespace ql32::music
