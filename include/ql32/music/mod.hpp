#pragma once

#include "ql32/music/mixer.hpp"

namespace ql32::music {

// Initial four-channel ProTracker renderer. The caller controls where the
// complete file resides, including external RAM on embedded targets.
class ModSource final : public AudioSource {
public:
    using File = std::unique_ptr<std::uint8_t[], void (*)(std::uint8_t*)>;
    static constexpr std::size_t HeaderBytes = 1084;
    static constexpr std::size_t MaximumFileBytes = 512 * 1024;

    static bool hasSignature(const std::uint8_t* signature) noexcept;
    ModSource(File file, std::size_t size, std::uint32_t sampleRate = 22050);

    ModSource(const ModSource&) = delete;
    ModSource& operator=(const ModSource&) = delete;

    void render(std::int16_t* samples, std::size_t count) noexcept override;
    bool playing() const noexcept override { return active_; }
    std::uint32_t positionMs() const noexcept override;
    std::string title() const override;

private:
    struct Instrument {
        std::size_t offset = 0;
        std::uint32_t length = 0;
        std::uint32_t loopStart = 0;
        std::uint32_t loopLength = 0;
        std::uint8_t volume = 0;
        std::uint8_t fineTune = 0;
    };

    struct Voice {
        const Instrument* selected = nullptr;
        const Instrument* playing = nullptr;
        std::uint32_t position = 0;
        std::uint32_t step = 0;
        std::uint8_t volume = 0;
    };

    void startRow() noexcept;
    std::int32_t mixVoice(Voice& voice) const noexcept;
    void advanceTick() noexcept;

    File file_;
    std::array<Instrument, 31> instruments_{};
    std::array<Voice, 4> voices_{};
    std::uint32_t sampleRate_;
    std::uint64_t rendered_ = 0;
    std::uint32_t tickSamplesLeft_;
    std::uint8_t order_ = 0;
    std::uint8_t row_ = 0;
    std::uint8_t nextOrder_ = 0;
    std::uint8_t nextRow_ = 0;
    std::uint8_t tick_ = 0;
    std::uint8_t speed_ = 6;
    std::uint8_t tempo_ = 125;
    std::uint8_t pendingTempo_ = 0;
    bool active_ = true;
};

} // namespace ql32::music
