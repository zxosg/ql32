// Compiled Sound Tracker playback adapted from PatiSonic.
// See THIRD_PARTY_NOTICES.md.

#include "ql32/music/stc.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace ql32::music {
namespace {
constexpr unsigned TickRate = 50;
constexpr unsigned ClockHz = 1773400;
constexpr unsigned HeaderBytes = 27;
constexpr unsigned SampleBytes = 99;
constexpr unsigned OrnamentBytes = 33;
constexpr unsigned PatternEntryBytes = 7;

// Sound Tracker tone periods, from PatiSonic's shared tracker tables.
constexpr std::uint16_t NoteSt[96] = {
    0x0EF8, 0x0E10, 0x0D60, 0x0C80, 0x0BD8, 0x0B28, 0x0A88, 0x09F0, 0x0960, 0x08E0, 0x0858, 0x07E0,
    0x077C, 0x0708, 0x06B0, 0x0640, 0x05EC, 0x0594, 0x0544, 0x04F8, 0x04B0, 0x0470, 0x042C, 0x03FD,
    0x03BE, 0x0384, 0x0358, 0x0320, 0x02F6, 0x02CA, 0x02A2, 0x027C, 0x0258, 0x0238, 0x0216, 0x01F8,
    0x01DF, 0x01C2, 0x01AC, 0x0190, 0x017B, 0x0165, 0x0151, 0x013E, 0x012C, 0x011C, 0x010A, 0x00FC,
    0x00EF, 0x00E1, 0x00D6, 0x00C8, 0x00BD, 0x00B2, 0x00A8, 0x009F, 0x0096, 0x008E, 0x0085, 0x007E,
    0x0077, 0x0070, 0x006B, 0x0064, 0x005E, 0x0059, 0x0054, 0x004F, 0x004B, 0x0047, 0x0042, 0x003F,
    0x003B, 0x0038, 0x0035, 0x0032, 0x002F, 0x002C, 0x002A, 0x0027, 0x0025, 0x0023, 0x0021, 0x001F,
    0x001D, 0x001C, 0x001A, 0x0019, 0x0017, 0x0016, 0x0015, 0x0013, 0x0012, 0x0011, 0x0010, 0x000F,
};

unsigned readWord(const std::uint8_t* data) noexcept {
    return data[0] | (static_cast<unsigned>(data[1]) << 8);
}

int signedByte(std::uint8_t value) noexcept {
    return value < 128 ? value : static_cast<int>(value) - 256;
}
} // namespace

bool StcSource::looksLikeStc(const std::uint8_t* data, std::size_t size) noexcept {
    if (!data || size < 128 || size > MaximumFileBytes || !data[0]) return false;
    const unsigned positions = readWord(data + 1);
    const unsigned ornaments = readWord(data + 3);
    const unsigned patterns = readWord(data + 5);
    if (positions < HeaderBytes + SampleBytes || positions >= ornaments || ornaments >= patterns ||
        patterns + PatternEntryBytes > size)
        return false;
    if ((positions - HeaderBytes) % SampleBytes || (patterns - ornaments) % OrnamentBytes)
        return false;
    const unsigned count = static_cast<unsigned>(data[positions]) + 1;
    if (1 + 2 * count > ornaments - positions) return false;
    for (unsigned pos = 0; pos < count; ++pos) {
        const unsigned id = data[positions + 1 + 2 * pos];
        if (!id || id >= 33) return false;
    }
    return true;
}

StcSource::StcSource(std::vector<std::uint8_t> file, std::uint32_t sampleRate)
    : file_(std::move(file)), sampleRate_(sampleRate), phase_(sampleRate) {
    const auto* data = file_.data();
    const auto size = file_.size();
    if (size < 128 || size > MaximumFileBytes || !data[0] ||
        sampleRate < 8000 || sampleRate > 48000)
        throw std::runtime_error("invalid compiled STC header");
    const unsigned positions = readWord(data + 1);
    const unsigned ornaments = readWord(data + 3);
    const unsigned patterns = readWord(data + 5);
    if (positions < HeaderBytes || positions >= ornaments || ornaments > patterns || patterns >= size)
        throw std::runtime_error("invalid STC table offsets");
    const unsigned count = static_cast<unsigned>(data[positions]) + 1;
    if (1 + 2 * count > ornaments - positions)
        throw std::runtime_error("truncated STC position table");

    for (unsigned offset = HeaderBytes; offset + SampleBytes <= positions; offset += SampleBytes) {
        if (data[offset] < samples_.size()) samples_[data[offset]] = data + offset;
    }
    for (unsigned offset = ornaments; offset + OrnamentBytes <= patterns; offset += OrnamentBytes) {
        if (data[offset] < ornaments_.size()) ornaments_[data[offset]] = data + offset;
    }
    auto streamStart = size;
    for (unsigned offset = patterns; offset + PatternEntryBytes <= streamStart;
         offset += PatternEntryBytes) {
        const unsigned id = data[offset];
        if (!id || id >= patterns_.size()) break;
        for (unsigned voice = 0; voice < 3; ++voice) {
            const unsigned start = readWord(data + offset + 1 + 2 * voice);
            if (start < offset + PatternEntryBytes || start >= size)
                throw std::runtime_error("invalid STC channel offset");
            if (start < streamStart) streamStart = start;
        }
        patterns_[id] = data + offset;
    }
    for (unsigned pos = 0; pos < count; ++pos) {
        const unsigned id = data[positions + 1 + 2 * pos];
        if (!id || id >= patterns_.size() || !patterns_[id])
            throw std::runtime_error("invalid STC pattern reference");
    }
    positions_ = positions;
    orderCount_ = count;
    ay_.reset(ClockHz, sampleRate_);
    loadPattern();
}

bool StcSource::loadPattern() noexcept {
    if (order_ >= orderCount_) return false;
    const std::uint8_t* position = file_.data() + positions_ + 1 + 2 * order_;
    const std::uint8_t* pattern = patterns_[position[0]];
    transpose_ = signedByte(position[1]);
    row_ = 0;
    for (unsigned i = 0; i < 3; ++i) {
        voices_[i].cursor = readWord(pattern + 1 + 2 * i);
        voices_[i].interval = voices_[i].skip = 0;
    }
    return true;
}

bool StcSource::readRow() noexcept {
    for (;;) {
        const Voice& first = voices_[0];
        if (row_ < 64) {
            if (first.skip) break;
            if (first.cursor >= file_.size()) return false;
            if (file_[first.cursor] != 255) break;
        }
        ++order_;
        if (!loadPattern()) return false;
    }
    for (auto& voice : voices_) {
        if (voice.skip) {
            --voice.skip;
            continue;
        }
        bool done = false;
        for (unsigned commands = 0; commands < 256 && voice.cursor < file_.size(); ++commands) {
            const unsigned cmd = file_[voice.cursor++];
            if (cmd <= 0x5f) {
                voice.note = cmd;
                voice.step = 0;
                voice.left = 32;
                done = true;
            } else if (cmd <= 0x6f) {
                voice.sample = cmd - 0x60;
            } else if (cmd <= 0x7f) {
                voice.ornament = cmd - 0x70;
                voice.envelope = false;
            } else if (cmd == 0x80 || cmd == 0x81) {
                if (cmd == 0x80) voice.left = 0;
                done = true;
            } else if (cmd <= 0x8e) {
                voice.ornament = 0;
                voice.envelope = cmd != 0x82;
                if (voice.envelope) {
                    if (voice.cursor >= file_.size()) break;
                    shape_ = static_cast<std::uint8_t>(cmd - 0x80);
                    envelopePeriod_ = file_[voice.cursor++];
                    shapeWritten_ = true;
                }
            } else {
                voice.interval = (cmd + 256 - 0xa1) & 255;
            }
            if (done) break;
        }
        if (!done) {
            return false;
        }
        voice.skip = voice.interval;
    }
    ++row_;
    return true;
}

bool StcSource::tick() noexcept {
    shapeWritten_ = false;
    if (!hold_) {
        if (!readRow()) return false;
        hold_ = file_[0];
    }
    --hold_;
    std::array<std::uint8_t, 14> regs{};
    regs[11] = envelopePeriod_;
    regs[13] = shape_;
    for (unsigned i = 0; i < 3; ++i) {
        Voice& voice = voices_[i];
        const std::uint8_t* sample = samples_[voice.sample];
        if (!sample || !voice.left) {
            regs[7] |= 9 << i;
            continue;
        }
        const std::uint8_t* step = sample + 1 + 3 * voice.step;
        const std::uint8_t* ornament = ornaments_[voice.ornament];
        int note = static_cast<int>(voice.note) + transpose_;
        if (ornament) note += signedByte(ornament[1 + voice.step]);
        note = std::clamp(note, 0, 95);
        const int offset = ((step[0] & 240) << 4) + step[2];
        const unsigned tone = (static_cast<int>(NoteSt[note]) + ((step[1] & 32) ? offset : -offset)) & 4095;
        regs[2 * i] = static_cast<std::uint8_t>(tone);
        regs[2 * i + 1] = static_cast<std::uint8_t>(tone >> 8);
        regs[8 + i] = (step[0] & 15) | (voice.envelope ? 16 : 0);
        if (step[1] & 64) regs[7] |= 1 << i;
        if (step[1] & 128) regs[7] |= 8 << i;
        else regs[6] = step[1] & 31;
        voice.step = (voice.step + 1) & 31;
        if (!--voice.left && sample[97] && sample[97] < 32) {
            voice.step = sample[97];
            const unsigned length = static_cast<unsigned>(sample[98]) + 1;
            voice.left = std::min(length, 32 - voice.step);
        }
    }
    ay_.writeRegisters(regs, shapeWritten_);
    return true;
}

void StcSource::render(std::int16_t* samples, std::size_t count) noexcept {
    ay_.clearVoiceActivity();
    while (count && active_) {
        if (phase_ >= sampleRate_) {
            phase_ -= sampleRate_;
            if (!tick()) {
                active_ = false;
                break;
            }
        }
        *samples++ = ay_.renderSample();
        phase_ += TickRate;
        --count;
    }
    std::fill_n(samples, count, 0);
}

} // namespace ql32::music
