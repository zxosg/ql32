#pragma once

#include "ql32/music/mixer.hpp"

#include <array>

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
    VoiceActivity voiceActivity() const noexcept override { return activity_; }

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
        const Instrument* triggered = nullptr;
        const Instrument* delayedInstrument = nullptr;
        std::uint32_t position = 0;
        std::uint32_t step = 0;
        std::uint8_t volume = 0;
        unsigned period = 0;
        unsigned target = 0;
        unsigned effect = 0;
        unsigned parameter = 0;
        unsigned portamento = 0;
        unsigned vibrato = 0;
        unsigned vibratoPhase = 0;
        unsigned delayedPeriod = 0;
        unsigned loopRow = 0;
        unsigned loopCount = 0;
        bool delayedVolume = false;
    };

    void trigger(Voice& voice, const Instrument* instrument, unsigned period,
                 std::uint32_t position) noexcept;
    void updateStep(Voice& voice, unsigned period) noexcept;
    void applyTickEffects() noexcept;
    void startRow() noexcept;
    std::int32_t mixVoice(Voice& voice) const noexcept;
    void advanceTick() noexcept;

    File file_;
    std::array<Instrument, 31> instruments_{};
    std::array<Voice, 4> voices_{};
    VoiceActivity activity_{4, {}};
    std::uint32_t sampleRate_;
    std::uint64_t rendered_ = 0;
    std::uint32_t tickSamplesLeft_;
    unsigned order_ = 0;
    unsigned row_ = 0;
    unsigned nextOrder_ = 0;
    unsigned nextRow_ = 0;
    unsigned tick_ = 0;
    unsigned speed_ = 6;
    unsigned tempo_ = 125;
    unsigned pendingTempo_ = 0;
    unsigned patternDelay_ = 0;
    bool active_ = true;
};

} // namespace ql32::music
