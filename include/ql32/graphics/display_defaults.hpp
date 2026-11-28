#pragma once

#include "ql32/graphics/service.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace ql32::graphics {

// Display and console defaults (DEFAULTS command). A fixed record of about
// 60 bytes; the user file only overrides what it names.
struct DisplayDefaults {
    static constexpr std::size_t paletteEntries = 16;
    static constexpr std::size_t maximumFileBytes = 2048;
    static constexpr const char* fileName = "ql32.cfg";

    ColorIndex ink = 7;
    ColorIndex paper = 0;
    std::uint8_t brightness = 255;
    std::array<RgbColor, paletteEntries> palette{};

    static DisplayDefaults factory();
};

struct DisplayDefaultsParse {
    DisplayDefaults values;
    unsigned rejected = 0;
    std::string firstError; // "line N: message" for the first rejected line
};

// Applies the user text over the factory table. Oversize input is ignored
// entirely (factory values, one error). Bad lines are skipped.
DisplayDefaultsParse parseDisplayDefaults(const std::string& text);
std::string formatDisplayDefaults(const DisplayDefaults& values);

// Applies palette (first `paletteSize` entries) and brightness display-wide.
// Brightness is ignored when the display has no adjustable backlight.
void applyDisplayWideDefaults(Service& graphics, SessionId session,
                              const DisplayDefaults& values);

} // namespace ql32::graphics
