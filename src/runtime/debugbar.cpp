#include "ql32/runtime/debugbar.hpp"

#include <cctype>
#include <cstdio>

namespace ql32::runtime::debugbar {
namespace {

enum Field { Free, Max, Blocks, Min, Task, Tasks, Uptime, Clock, CpuLoad, DiskAccess, Late, Music };

struct Keyword {
    const char* name;
    int field;
};

// Longer names precede their prefixes ("tasks" before "task").
constexpr Keyword kKeywords[] = {
    {"diskaccess", DiskAccess}, {"cpuload", CpuLoad}, {"blocks", Blocks}, {"uptime", Uptime},
    {"clock", Clock}, {"tasks", Tasks}, {"task", Task}, {"free", Free}, {"late", Late},
    {"music", Music}, {"max", Max}, {"min", Min},
};

bool matchesAt(const std::string& text, std::size_t pos, const char* name) {
    for (std::size_t i = 0; name[i] != '\0'; ++i) {
        if (pos + i >= text.size() ||
            std::tolower(static_cast<unsigned char>(text[pos + i])) != name[i])
            return false;
    }
    return true;
}

std::string hms(std::uint32_t seconds) {
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "%02u:%02u:%02u",
                  static_cast<unsigned>((seconds / 3600) % 100),
                  static_cast<unsigned>((seconds / 60) % 60), static_cast<unsigned>(seconds % 60));
    return buffer;
}

} // namespace

const Format& Format::defaultFormat() {
    static const Format format = [] {
        Format result;
        std::string error;
        parse(kDefaultFormat, result, error);
        return result;
    }();
    return format;
}

bool Format::parse(const std::string& text, Format& out, std::string& error) {
    if (text.size() > kMaxFormatLength) {
        error = "DEBUGBAR format longer than " + std::to_string(kMaxFormatLength) + " characters";
        return false;
    }
    Format result;
    result.text_ = text;
    std::string literal;
    auto flush = [&] {
        if (!literal.empty()) result.tokens_.push_back({-1, std::move(literal)});
        literal.clear();
    };
    for (std::size_t i = 0; i < text.size();) {
        if (text[i] != '%') {
            literal.push_back(text[i++]);
            continue;
        }
        if (i + 1 < text.size() && text[i + 1] == '%') {
            literal.push_back('%');
            i += 2;
            continue;
        }
        int field = -1;
        std::size_t length = 0;
        for (const auto& keyword : kKeywords) {
            if (matchesAt(text, i + 1, keyword.name)) {
                field = keyword.field;
                length = std::char_traits<char>::length(keyword.name);
                break;
            }
        }
        if (field < 0) {
            std::size_t end = i + 1;
            while (end < text.size() && std::isalnum(static_cast<unsigned char>(text[end]))) ++end;
            error = "unknown DEBUGBAR keyword " + text.substr(i, end - i);
            return false;
        }
        flush();
        result.tokens_.push_back({field, {}});
        i += 1 + length;
    }
    flush();
    out = std::move(result);
    return true;
}

std::string Format::render(const Sample& s) const {
    std::string line;
    for (const auto& token : tokens_) {
        switch (token.field) {
        case -1: line += token.literal; break;
        case Free: line += std::to_string(s.freeBytes / 1024) + "K"; break;
        case Max: line += std::to_string(s.largestBlockBytes / 1024) + "K"; break;
        case Blocks: line += std::to_string(s.blockCount); break;
        case Min: line += std::to_string(s.minFreeBytes / 1024) + "K"; break;
        case Task: line += std::to_string(s.focusedTaskNumber); break;
        case Tasks: line += std::to_string(s.taskCount); break;
        case Uptime: line += hms(s.uptimeSeconds); break;
        case Clock: line += s.secondsOfDay ? hms(*s.secondsOfDay) : "--:--:--"; break;
        case CpuLoad: line += std::to_string(s.cpuLoadPercent) + "%"; break;
        case DiskAccess:
            if (s.diskActiveJobs != 0) {
                line += "IO " + std::to_string(s.diskCompleted);
                if (s.diskTotal != 0) line += "/" + std::to_string(s.diskTotal);
            }
            break;
        case Music:
            if (s.musicTaskNumber != 0) line += "MUS:" + std::to_string(s.musicTaskNumber);
            break;
        case Late:
            if (s.lateBlocks != 0) line += "LATE:" + std::to_string(s.lateBlocks);
            break;
        }
    }
    return line;
}

} // namespace ql32::runtime::debugbar
