#pragma once

#include "ql32/music/ay38912.hpp"
#include "ql32/music/mixer.hpp"

#include <array>
#include <vector>

namespace ql32::music {

// Compiled Sound Tracker v1.x, with one AY chip.
class StcSource final : public AudioSource {
public:
    static constexpr std::size_t MaximumFileBytes = 65535;

    // STC has no signature: accepts only a header whose tables are consistent.
    static bool looksLikeStc(const std::uint8_t* data, std::size_t size) noexcept;
    explicit StcSource(std::vector<std::uint8_t> file, std::uint32_t sampleRate = 22050);
    StcSource(const StcSource&) = delete;
    StcSource& operator=(const StcSource&) = delete;

    void render(std::int16_t* samples, std::size_t count) noexcept override;
    bool playing() const noexcept override { return active_; }

    VoiceActivity voiceActivity() const noexcept override { return ay_.voiceActivity(); }

private:
    struct Voice {
        unsigned cursor = 0;
        unsigned skip = 0;
        unsigned interval = 0;
        unsigned sample = 0;
        unsigned ornament = 0;
        unsigned note = 0;
        unsigned step = 0;
        unsigned left = 0;
        bool envelope = false;
    };

    bool loadPattern() noexcept;
    bool readRow() noexcept;
    bool tick() noexcept;

    std::vector<std::uint8_t> file_;
    std::array<const std::uint8_t*, 16> samples_{};
    std::array<const std::uint8_t*, 16> ornaments_{};
    std::array<const std::uint8_t*, 33> patterns_{};
    Ay38912 ay_;
    std::array<Voice, 3> voices_{};
    std::uint32_t sampleRate_;
    std::uint32_t phase_;
    unsigned positions_ = 0;
    unsigned orderCount_ = 0;
    unsigned order_ = 0;
    unsigned row_ = 0;
    unsigned hold_ = 0;
    std::uint8_t shape_ = 0;
    std::uint8_t envelopePeriod_ = 0;
    int transpose_ = 0;
    bool shapeWritten_ = false;
    bool active_ = true;
};

} // namespace ql32::music
