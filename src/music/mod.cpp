// Playback effects adapted from PatiSonic (Omega / Patisoners).
// See THIRD_PARTY_NOTICES.md.

#include "ql32/music/mod.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <utility>

namespace ql32::music {
namespace {
constexpr std::size_t PatternBytes = 1024;
constexpr unsigned FractionBits = 12;
constexpr std::uint32_t SampleUnit = 1u << FractionBits;
// PAL ProTracker rate multipliers scaled by 4096, ordered by the finetune nibble.
constexpr std::uint16_t FineTune[] = {
    4096, 4126, 4156, 4186, 4216, 4247, 4277, 4308,
    3866, 3894, 3922, 3951, 3979, 4008, 4037, 4067
};

unsigned bigEndianWord(const std::uint8_t* bytes) noexcept {
    return static_cast<unsigned>(bytes[0]) * 256 + bytes[1];
}

unsigned instrumentNumber(const std::uint8_t* event) noexcept {
    return (event[0] & 0xf0) | (event[2] >> 4);
}
} // namespace

bool ModSource::hasSignature(const std::uint8_t* signature) noexcept {
    return std::memcmp(signature, "M.K.", 4) == 0;
}

ModSource::ModSource(File file, std::size_t size, std::uint32_t sampleRate)
    : file_(std::move(file)), sampleRate_(sampleRate), tickSamplesLeft_(sampleRate / 50) {
    if (!file_ || size < HeaderBytes || size > MaximumFileBytes ||
        sampleRate < 8000 || sampleRate > 48000 || !hasSignature(file_.get() + 1080))
        throw std::runtime_error("invalid or unsupported four-channel MOD");

    const auto* data = file_.get();
    const auto orders = data[950];
    if (orders == 0 || orders > 128) throw std::runtime_error("invalid MOD order count");
    const auto lastPattern = *std::max_element(data + 952, data + 952 + orders);
    if (lastPattern >= 128) throw std::runtime_error("invalid MOD pattern index");

    std::size_t sampleOffset = HeaderBytes + (lastPattern + 1) * PatternBytes;
    if (sampleOffset > size) throw std::runtime_error("truncated MOD patterns");
    for (std::size_t i = HeaderBytes; i < sampleOffset; i += 4) {
        const auto* event = data + i;
        const auto period = ((event[0] & 0x0f) << 8) | event[1];
        if (instrumentNumber(event) > instruments_.size() || (period && period < 28))
            throw std::runtime_error("invalid MOD pattern event");
    }

    for (std::size_t i = 0; i < instruments_.size(); ++i) {
        const auto* header = data + 20 + i * 30;
        auto& instrument = instruments_[i];
        instrument.offset = sampleOffset;
        instrument.length = 2 * bigEndianWord(header + 22);
        instrument.fineTune = header[24] & 15;
        instrument.volume = std::min<unsigned>(header[25], 64);
        instrument.loopStart = 2 * bigEndianWord(header + 26);
        instrument.loopLength = 2 * bigEndianWord(header + 28);
        if (instrument.loopLength <= 2) instrument.loopLength = 0;
        // Real files often declare more sample data than they contain.
        instrument.length = std::min<std::size_t>(instrument.length, size - sampleOffset);
        if (instrument.loopLength && instrument.loopStart >= instrument.length)
            instrument.loopLength = 0;
        else if (instrument.loopLength) {
            instrument.loopLength = std::min(instrument.loopLength,
                                             instrument.length - instrument.loopStart);
            if (instrument.loopLength <= 2) instrument.loopLength = 0;
        }
        sampleOffset += instrument.length;
    }

    startRow();
}

void ModSource::trigger(Voice& voice, const Instrument* instrument, unsigned period,
                        std::uint32_t position) noexcept {
    if (!instrument || !period) return;
    voice.period = period;
    voice.vibratoPhase = 0;
    voice.triggered = instrument;
    voice.position = position;
    voice.playing = (position >> FractionBits) < instrument->length ? instrument : nullptr;
    updateStep(voice, period);
}

void ModSource::updateStep(Voice& voice, unsigned period) noexcept {
    if (voice.playing && period)
        voice.step = static_cast<std::uint64_t>(3546895) * FineTune[voice.playing->fineTune] /
                     (period * sampleRate_);
}

void ModSource::applyTickEffects() noexcept {
    static constexpr std::uint16_t semitone[16] = {
        4096,3866,3649,3444,3251,3069,2896,2734,
        2580,2435,2299,2170,2048,1933,1825,1722
    };
    static constexpr std::uint8_t sine[32] = {
        0,24,49,74,97,120,141,161,180,197,212,224,235,244,250,253,
        255,253,250,244,235,224,212,197,180,161,141,120,97,74,49,24
    };
    for (auto& voice : voices_) {
        const unsigned parameter = voice.parameter;
        if (voice.effect == 0xE) {
            const unsigned sub = parameter >> 4;
            const unsigned value = parameter & 15;
            if (sub == 0xD && tick_ == value && value && voice.delayedPeriod) {
                if (voice.delayedVolume && voice.delayedInstrument)
                    voice.volume = voice.delayedInstrument->volume;
                trigger(voice, voice.delayedInstrument, voice.delayedPeriod, 0);
                voice.delayedPeriod = 0;
            } else if (sub == 0xC && tick_ == value) {
                voice.volume = 0;
            } else if (sub == 9 && value && tick_ % value == 0) {
                // Retrigger the last sounding instrument, even if it has ended.
                const unsigned phase = voice.vibratoPhase;
                trigger(voice, voice.triggered, voice.period, 0);
                voice.vibratoPhase = phase;
            }
        }
        if (voice.effect == 0xA || voice.effect == 5 || voice.effect == 6) {
            const int up = parameter >> 4;
            const int down = parameter & 15;
            const int volume = voice.volume + (up ? up : -down);
            voice.volume = static_cast<std::uint8_t>(std::clamp(volume, 0, 64));
        }
        if (!voice.period) continue;
        if (voice.effect == 1 && voice.period >= 113)
            voice.period -= std::min(parameter, voice.period - 113);
        else if (voice.effect == 2 && voice.period < 856)
            voice.period = std::min<unsigned>(voice.period + parameter, 856);
        else if ((voice.effect == 3 || voice.effect == 5) && voice.target) {
            if (voice.period < voice.target) voice.period = std::min<unsigned>(voice.period + voice.portamento, voice.target);
            else if (voice.period > voice.target)
                voice.period -= std::min<unsigned>(voice.period - voice.target, voice.portamento);
        }
        unsigned period = voice.period;
        if (!voice.effect && parameter) {
            const unsigned phase = tick_ % 3;
            const unsigned note = phase == 1 ? parameter >> 4 : phase == 2 ? parameter & 15 : 0;
            period = std::max(1u, (period * semitone[note] + 2048) >> 12);
        } else if (voice.effect == 4 || voice.effect == 6) {
            const unsigned offset = (sine[voice.vibratoPhase & 31] * (voice.vibrato & 15)) >> 7;
            period = voice.vibratoPhase & 32 ?
                period - std::min(offset, period - 1) : period + offset;
            voice.vibratoPhase = (voice.vibratoPhase + (voice.vibrato >> 4)) & 63;
        }
        updateStep(voice, period);
    }
}

void ModSource::startRow() noexcept {
    const auto* data = file_.get();
    if (order_ >= data[950]) {
        active_ = false;
        return;
    }
    const auto* event = data + HeaderBytes + data[952 + order_] * PatternBytes + row_ * 16;
    nextOrder_ = order_;
    nextRow_ = row_ + 1;
    if (nextRow_ == 64) {
        ++nextOrder_;
        nextRow_ = 0;
    }

    patternDelay_ = 0;
    int loopRow = -1;
    int jumpOrder = -1;
    int breakRow = -1;
    for (auto& voice : voices_) {
        const unsigned instrument = instrumentNumber(event);
        const unsigned period = ((event[0] & 15) << 8) | event[1];
        const unsigned effect = event[2] & 15;
        const unsigned parameter = event[3];
        event += 4;
        voice.effect = effect;
        voice.parameter = parameter;
        if (effect == 3 && parameter) voice.portamento = parameter;
        if (effect == 4) {
            if (parameter & 0xF0) voice.vibrato = (voice.vibrato & 15) | (parameter & 0xF0);
            if (parameter & 15) voice.vibrato = (voice.vibrato & 0xF0) | (parameter & 15);
        }
        voice.delayedPeriod = 0;
        const bool delay = effect == 0xE && (parameter >> 4) == 0xD && (parameter & 15);
        if (instrument) {
            voice.selected = &instruments_[instrument - 1];
            if (!delay) voice.volume = voice.selected->volume;
        }
        if (delay) {
            voice.delayedInstrument = voice.selected;
            voice.delayedPeriod = period;
            voice.delayedVolume = instrument != 0;
        } else if (period && (effect == 3 || effect == 5)) {
            voice.target = period;
        } else if (period && voice.selected) {
            const std::uint32_t position = effect == 9 ? parameter * 256 * SampleUnit : 0;
            trigger(voice, voice.selected, period, position);
        }

        updateStep(voice, voice.period);

        switch (effect) {
        case 0xB:
            jumpOrder = parameter;
            breakRow = -1;
            break;
        case 0xC:
            voice.volume = std::uint8_t(std::min<unsigned>(parameter, 64));
            break;
        case 0xD:
            breakRow = std::min<unsigned>((parameter >> 4) * 10 + (parameter & 15), 63);
            break;
        case 0xE: {
            const unsigned value = parameter & 15;
            switch (parameter >> 4) {
            case 1:
                if (voice.period >= 113) voice.period = voice.period > 113 + value ? voice.period - value : 113;
                updateStep(voice, voice.period);
                break;
            case 2:
                if (voice.period && voice.period <= 856) voice.period = std::min<unsigned>(voice.period + value, 856);
                updateStep(voice, voice.period);
                break;
            case 6:
                if (!value) voice.loopRow = row_;
                else {
                    if (!voice.loopCount) voice.loopCount = value + 1;
                    if (--voice.loopCount) loopRow = voice.loopRow;
                }
                break;
            case 0xA:
                voice.volume = std::uint8_t(std::min<unsigned>(voice.volume + value, 64));
                break;
            case 0xB:
                voice.volume = std::uint8_t(voice.volume > value ? voice.volume - value : 0);
                break;
            case 0xC:
                if (!value) voice.volume = 0;
                break;
            case 0xE:
                if (!patternDelay_) patternDelay_ = value;
                break;
            }
            break;
        }
        case 0xF:
            if (parameter >= 32)
                pendingTempo_ = parameter;
            else if (parameter)
                speed_ = parameter;
            break;
        }
    }

    if (jumpOrder >= 0 || breakRow >= 0) {
        nextOrder_ = jumpOrder >= 0 ? unsigned(jumpOrder) : order_ + 1;
        nextRow_ = breakRow >= 0 ? unsigned(breakRow) : 0;
    } else if (loopRow >= 0) {
        nextOrder_ = order_;
        nextRow_ = unsigned(loopRow);
    }
}

std::int32_t ModSource::mixVoice(Voice& voice) const noexcept {
    if (!voice.playing)
        return 0;
    const Instrument& instrument = *voice.playing;
    const unsigned value = file_.get()[instrument.offset + (voice.position >> FractionBits)];
    const int signedSample = value < 128 ? int(value) : int(value) - 256;
    voice.position += voice.step;
    if (instrument.loopLength) {
        const std::uint32_t loopEnd = (instrument.loopStart + instrument.loopLength) * SampleUnit;
        if (voice.position >= loopEnd) {
            const auto loopLength = instrument.loopLength * SampleUnit;
            const auto overshoot = voice.position - loopEnd;
            voice.position = instrument.loopStart * SampleUnit +
                (overshoot < loopLength ? overshoot : overshoot % loopLength);
        }
    } else if ((voice.position >> FractionBits) >= instrument.length) {
        voice.playing = nullptr;
    }
    return signedSample * voice.volume;
}

void ModSource::advanceTick() noexcept {
    if (--tickSamplesLeft_ != 0)
        return;
    if (pendingTempo_) {
        tempo_ = pendingTempo_;
        pendingTempo_ = 0;
    }
    tickSamplesLeft_ = 5 * sampleRate_ / (2 * tempo_);
    if (++tick_ < speed_) {
        applyTickEffects();
        return;
    }
    tick_ = 0;
    if (patternDelay_) {
        --patternDelay_;
        return;
    }
    if (order_ != nextOrder_) {
        for (auto& voice : voices_)
            voice.loopRow = voice.loopCount = 0;
    }
    order_ = nextOrder_;
    row_ = nextRow_;
    startRow();
}

void ModSource::render(std::int16_t* samples, std::size_t count) noexcept {
    VoiceActivity::Levels peaks{};
    while (count && active_) {
        std::int32_t mixed = 0;
        for (std::size_t i = 0; i < voices_.size(); ++i) {
            auto& voice = voices_[i];
            if (voice.playing) peaks[i] = std::max(peaks[i], voice.volume);
            mixed += mixVoice(voice);
        }
        *samples++ = static_cast<std::int16_t>(mixed);
        ++rendered_;
        --count;
        advanceTick();
    }
    std::fill_n(samples, count, 0);
    for (std::size_t i = 0; i < peaks.size(); ++i)
        activity_.levels[i] = (peaks[i] * 15 + 32) / 64;
}

std::uint32_t ModSource::positionMs() const noexcept {
    return static_cast<std::uint32_t>(std::min<std::uint64_t>(
        rendered_ * 1000 / sampleRate_, std::numeric_limits<std::uint32_t>::max()));
}

std::string ModSource::title() const {
    std::string result;
    for (std::size_t i = 0; i < 20 && file_[i]; ++i) {
        const auto c = file_[i];
        result.push_back(c >= 32 && c < 127 ? static_cast<char>(c) : ' ');
    }
    const auto end = result.find_last_not_of(' ');
    result.erase(end == std::string::npos ? 0 : end + 1);
    return result;
}

} // namespace ql32::music
