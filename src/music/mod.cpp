#include "ql32/music/mod.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <optional>
#include <stdexcept>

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
        else if (instrument.loopLength)
            instrument.loopLength = std::min(instrument.loopLength,
                                             instrument.length - instrument.loopStart);
        sampleOffset += instrument.length;
    }

    startRow();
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

    std::optional<unsigned> jumpOrder;
    std::optional<unsigned> breakRow;
    for (auto& voice : voices_) {
        const unsigned instrument = instrumentNumber(event);
        const unsigned period = ((event[0] & 15) << 8) | event[1];
        const unsigned effect = event[2] & 15;
        const unsigned parameter = event[3];
        event += 4;
        if (instrument) {
            voice.selected = &instruments_[instrument - 1];
            voice.volume = voice.selected->volume;
        }
        if (period && voice.selected) {
            voice.playing = voice.selected;
            voice.position = effect == 9 ? parameter * 256 * SampleUnit : 0;
            voice.step = static_cast<std::uint64_t>(3546895) * FineTune[voice.selected->fineTune] /
                         (period * sampleRate_);
            if (voice.position / SampleUnit >= voice.playing->length) voice.playing = nullptr;
        }

        switch (effect) {
        case 0xB:
            jumpOrder = parameter;
            // A position jump resets a break on an earlier channel.
            breakRow.reset();
            break;
        case 0xC:
            voice.volume = std::min(parameter, 64u);
            break;
        case 0xD:
            breakRow = std::min(63u, (parameter >> 4) * 10 + (parameter & 15));
            break;
        case 0xF:
            if (parameter >= 32) pendingTempo_ = parameter;
            else if (parameter) speed_ = parameter;
            break;
        }
    }
    if (jumpOrder || breakRow) {
        nextOrder_ = jumpOrder.value_or(order_ + 1);
        nextRow_ = breakRow.value_or(0);
    }
}

std::int32_t ModSource::mixVoice(Voice& voice) const noexcept {
    if (!voice.playing) return 0;
    const auto& instrument = *voice.playing;
    const auto value = file_[instrument.offset + voice.position / SampleUnit];
    const int signedSample = value < 128 ? value : static_cast<int>(value) - 256;
    voice.position += voice.step;
    if (instrument.loopLength) {
        const auto loopEnd = (instrument.loopStart + instrument.loopLength) * SampleUnit;
        if (voice.position >= loopEnd)
            voice.position = instrument.loopStart * SampleUnit +
                (voice.position - loopEnd) % (instrument.loopLength * SampleUnit);
    } else if (voice.position / SampleUnit >= instrument.length) {
        voice.playing = nullptr;
    }
    return signedSample * voice.volume;
}

void ModSource::advanceTick() noexcept {
    if (--tickSamplesLeft_ != 0) return;
    // Tempo takes effect after tick zero, even when that tick ends the row.
    if (pendingTempo_) {
        tempo_ = pendingTempo_;
        pendingTempo_ = 0;
    }
    tickSamplesLeft_ = 5 * sampleRate_ / (2 * tempo_);
    if (++tick_ < speed_) return;
    tick_ = 0;
    order_ = nextOrder_;
    row_ = nextRow_;
    startRow();
}

void ModSource::render(std::int16_t* samples, std::size_t count) noexcept {
    for (std::size_t i = 0; i < count; ++i) {
        std::int32_t mixed = 0;
        if (active_) {
            for (auto& voice : voices_) mixed += mixVoice(voice);
            ++rendered_;
            advanceTick();
        }
        samples[i] = static_cast<std::int16_t>(mixed);
    }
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
