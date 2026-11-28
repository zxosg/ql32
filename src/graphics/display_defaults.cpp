#include "ql32/graphics/display_defaults.hpp"

#include "ql32/graphics/windowed_service.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <vector>

namespace ql32::graphics {

DisplayDefaults DisplayDefaults::factory() {
    DisplayDefaults values;
    for (std::size_t index = 0; index < paletteEntries; ++index)
        values.palette[index] = WindowedService::defaultPaletteColor(
            static_cast<std::uint16_t>(index));
    return values;
}

namespace {

bool parseNumber(const std::string& token, unsigned long maximum, unsigned long& out) {
    if (token.empty() || token.size() > 4) return false;
    for (const char c : token)
        if (!std::isdigit(static_cast<unsigned char>(c))) return false;
    out = std::strtoul(token.c_str(), nullptr, 10);
    return out <= maximum;
}

bool parseHexColor(std::string token, RgbColor& out) {
    if (!token.empty() && (token[0] == '#' || token[0] == '$')) token.erase(0, 1);
    if (token.size() != 6) return false;
    for (const char c : token)
        if (!std::isxdigit(static_cast<unsigned char>(c))) return false;
    const unsigned long value = std::strtoul(token.c_str(), nullptr, 16);
    out = {static_cast<std::uint8_t>(value >> 16), static_cast<std::uint8_t>(value >> 8),
           static_cast<std::uint8_t>(value)};
    return true;
}

} // namespace

DisplayDefaultsParse parseDisplayDefaults(const std::string& text) {
    DisplayDefaultsParse result;
    result.values = DisplayDefaults::factory();
    const auto reject = [&](unsigned line, const char* message) {
        if (result.rejected++ == 0)
            result.firstError = "line " + std::to_string(line) + ": " + message;
    };
    if (text.size() > DisplayDefaults::maximumFileBytes) {
        reject(1, "file too large");
        return result;
    }
    DisplayDefaults parsed = result.values;
    std::istringstream input(text);
    std::string line;
    unsigned number = 0;
    while (std::getline(input, line)) {
        ++number;
        const auto comment = line.find_first_of("';");
        if (comment != std::string::npos) line.erase(comment);
        std::istringstream words(line);
        std::string key;
        if (!(words >> key)) continue;
        std::transform(key.begin(), key.end(), key.begin(),
                       [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        std::string first, second, extra;
        words >> first >> second >> extra;
        unsigned long value = 0;
        if (key == "INK" || key == "PAPER") {
            if (!extra.empty() || !second.empty() ||
                !parseNumber(first, DisplayDefaults::paletteEntries - 1, value))
                reject(number, "INK/PAPER need one index 0..15");
            else (key == "INK" ? parsed.ink : parsed.paper) = static_cast<ColorIndex>(value);
        } else if (key == "BRIGHTNESS") {
            if (!extra.empty() || !second.empty() || !parseNumber(first, 255, value))
                reject(number, "BRIGHTNESS needs 0..255");
            else parsed.brightness = static_cast<std::uint8_t>(value);
        } else if (key == "PALETTE") {
            RgbColor color;
            if (!extra.empty() ||
                !parseNumber(first, DisplayDefaults::paletteEntries - 1, value) ||
                !parseHexColor(second, color))
                reject(number, "PALETTE needs index 0..15 and RRGGBB");
            else parsed.palette[value] = color;
        } else {
            reject(number, "unknown key");
        }
    }
    if (parsed.ink == parsed.paper) {
        reject(number, "INK and PAPER must differ");
        parsed.ink = result.values.ink;
        parsed.paper = result.values.paper;
    }
    result.values = parsed;
    return result;
}

std::string formatDisplayDefaults(const DisplayDefaults& values) {
    std::string text = "' QL/32 display defaults (DEFAULTS SAVE)\n";
    text += "INK " + std::to_string(values.ink) + "\n";
    text += "PAPER " + std::to_string(values.paper) + "\n";
    text += "BRIGHTNESS " + std::to_string(values.brightness) + "\n";
    for (std::size_t index = 0; index < values.palette.size(); ++index) {
        char line[32];
        const auto& color = values.palette[index];
        std::snprintf(line, sizeof(line), "PALETTE %u %02X%02X%02X\n",
                      static_cast<unsigned>(index), color.red, color.green, color.blue);
        text += line;
    }
    return text;
}

void applyDisplayWideDefaults(Service& graphics, SessionId session,
                              const DisplayDefaults& values) {
    graphics.setPaletteColors(session, 0, std::vector<RgbColor>(
        values.palette.begin(), values.palette.end()));
    if (graphics.backlightLevel() >= 0) graphics.setBacklightLevel(values.brightness);
}

} // namespace ql32::graphics
