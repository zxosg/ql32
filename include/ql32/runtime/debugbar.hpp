#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace ql32::runtime::debugbar {

// QL/32-specific: user-defined debug bar layout. Keywords are written as
// `%name` (case-insensitive); `%%` is a literal percent sign.
//   %free %max %blocks %min   heap figures in KB
//   %task %tasks              focused task number / active task count
//   %uptime %clock            HH:MM:SS since boot / wall clock
//   %cpuload                  scheduler busy percentage
//   %diskaccess               "IO done/total" while a file job runs, else empty
//   %music                    "MUS:n" with the number of the task owning the music stream, else empty
//   %late                     "LATE:n" when music blocks were late, else empty
inline constexpr std::size_t kMaxFormatLength = 96;
inline constexpr const char* kDefaultFormat =
    "FREE:%free MAX:%max BLK:%blocks TASK:%task/%tasks %clock %diskaccess %music %late";

struct Sample {
    std::uint64_t freeBytes = 0;
    std::uint64_t largestBlockBytes = 0;
    std::uint64_t blockCount = 0;
    std::uint64_t minFreeBytes = 0;
    std::size_t focusedTaskNumber = 0;
    std::size_t taskCount = 0;
    std::uint32_t uptimeSeconds = 0;
    std::optional<std::uint32_t> secondsOfDay; // unset while the wall clock is unsynchronized
    unsigned cpuLoadPercent = 0;
    unsigned diskActiveJobs = 0;
    std::size_t diskCompleted = 0;
    std::size_t diskTotal = 0;
    unsigned lateBlocks = 0;
    std::size_t musicTaskNumber = 0;
};

class Format {
public:
    // Returns false and sets `error` when the text is not a valid layout.
    static const Format& defaultFormat();
    static bool parse(const std::string& text, Format& out, std::string& error);
    std::string render(const Sample& sample) const;
    const std::string& text() const noexcept { return text_; }

private:
    struct Token {
        int field; // -1 for literal text
        std::string literal;
    };
    std::string text_;
    std::vector<Token> tokens_;
};

// Measures the share of wall time spent running scheduler slices.
class CpuLoadMeter {
public:
    void addBusy(std::uint64_t micros) noexcept { busy_ += micros; }
    // Percentage since the previous call; the first call only starts the window.
    unsigned sample(std::uint64_t nowMicros) noexcept {
        if (started_ && nowMicros > last_) {
            const auto window = nowMicros - last_;
            percent_ = static_cast<unsigned>(busy_ >= window ? 100 : busy_ * 100 / window);
        }
        started_ = true;
        last_ = nowMicros;
        busy_ = 0;
        return percent_;
    }

private:
    std::uint64_t busy_ = 0;
    std::uint64_t last_ = 0;
    unsigned percent_ = 0;
    bool started_ = false;
};

} // namespace ql32::runtime::debugbar
