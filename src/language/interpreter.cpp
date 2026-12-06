#include "ql32/version.hpp"
#include "ql32/interpreter.hpp"
#include "ql32/listing_format.hpp"
#include "ql32/runtime/file_ops.hpp"
#include "ql32/runtime/path_glob.hpp"
#include "bytecode.hpp"
#include "../vm/execution_state.hpp"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cstdio>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cctype>
#include <cstdint>
#include <deque>
#include <cstdlib>
#include <limits>
#include <memory>
#include <istream>
#include <iterator>
#include <ostream>
#include <sstream>
#include <stdexcept>
#include <cstring>
#include <string_view>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ql32 {
namespace {
using runtime::hasWildcard;
using runtime::wildcardMatch;
std::atomic<runtime::SessionId> nextInterpreterSessionId{1};

ui::DialogOptions pagerInputOptions() {
    ui::DialogOptions options;
    options.noTitle = true;
    options.hideButtons = true;
    options.keyInput = true;
    options.positionX = 1;
    options.positionY = 1;
    return options;
}

// Typed answer (Y + Enter), unlike the pager's single-key prompt.
ui::DialogOptions confirmInputOptions() {
    auto options = pagerInputOptions();
    options.keyInput = false;
    return options;
}

using detail::ArrayArgumentCandidate;
using detail::ForItemSpec;
using detail::Instruction;
using detail::InstructionSequence;
using detail::Op;
using detail::PrintSeparator;
using detail::SelectItemSpec;

enum class Kind : std::uint8_t {
    End, Newline, Number, String, Identifier, BuiltinCommand, BuiltinFunction,
    Print, At, Data, Read, Restore, Stop, If, Then, Else, EndKeyword, Go, Goto, Dim, Const, Option,
    Select, On, Remainder, Remark,
    For, To, Step, Next, Repeat, While, Until, Trap, Raise, Exit, Define, Procedure, Function, Local, Return,
    Plus, Minus, Ampersand, Star, Slash, Div, Mod, Power,
    Equal, NotEqual, Less, LessEqual, Greater, GreaterEqual,
    And, Or, Xor, Not,
    Semicolon, Comma, Exclamation, Backslash, Hash,
    LeftParen, RightParen, Colon
};

// Non-owning text. Token spellings live in the source, in static tables or in
// the token arena, so a token needs no heap block of its own.
class Text {
public:
    Text() = default;
    Text(const char* text) : data_(text), size_(static_cast<std::uint32_t>(std::strlen(text))) {}
    Text(const char* text, std::size_t size)
        : data_(text), size_(static_cast<std::uint32_t>(size)) {}
    Text(std::string_view text) : data_(text.data()), size_(static_cast<std::uint32_t>(text.size())) {}
    operator std::string_view() const { return {data_, size_}; }
    operator std::string() const { return std::string(data_, size_); }
    const char* data() const { return data_; }
    std::size_t size() const { return size_; }
    bool empty() const { return size_ == 0; }
    char back() const { return data_[size_ - 1]; }
    char front() const { return data_[0]; }
    const char* begin() const { return data_; }
    const char* end() const { return data_ + size_; }
    friend bool operator==(const Text& a, const Text& b) {
        return std::string_view(a) == std::string_view(b);
    }
    friend bool operator!=(const Text& a, const Text& b) { return !(a == b); }
    friend bool operator==(const Text& a, std::string_view b) { return std::string_view(a) == b; }
    friend bool operator!=(const Text& a, std::string_view b) { return !(a == b); }
    friend bool operator==(const Text& a, const char* b) { return std::string_view(a) == b; }
    friend bool operator!=(const Text& a, const char* b) { return !(a == b); }
    friend bool operator==(const Text& a, const std::string& b) { return std::string_view(a) == b; }
    friend bool operator!=(const Text& a, const std::string& b) { return !(a == b); }
    friend bool operator==(const std::string& a, const Text& b) { return b == a; }
    friend bool operator!=(const std::string& a, const Text& b) { return !(b == a); }
    friend std::string operator+(const std::string& a, const Text& b) {
        return a + std::string(b);
    }
    friend std::string operator+(const char* a, const Text& b) { return std::string(a) + std::string(b); }
    friend std::string operator+(const Text& a, const char* b) { return std::string(a) + b; }
    friend std::string operator+(const Text& a, const std::string& b) { return std::string(a) + b; }

private:
    const char* data_ = "";
    std::uint32_t size_ = 0;
};

// 16 bytes on the 32-bit targets. A Number token keeps its double in the arena
// and points `text` at the 8 raw bytes.
struct Token {
    Text text;
    Kind kind = Kind::End;
    std::uint16_t column16 = 1;
    int line = 1;

    Token() = default;
    Token(Kind kindValue, Text textValue, int lineValue, int columnValue)
        : text(textValue), kind(kindValue),
          column16(static_cast<std::uint16_t>(std::min(columnValue, 65535))),
          line(lineValue) {}
    int column() const { return column16; }
    double number() const {
        double value = 0;
        if (text.size() == sizeof value) std::memcpy(&value, text.data(), sizeof value);
        return value;
    }
};

// Append-only storage in small fixed blocks: no large contiguous allocation and
// stable addresses, so tokens can point into it.
class TokenArena {
public:
    const char* store(const void* bytes, std::size_t size) {
        if (size == 0) return "";
        if (size > kBlock / 4) {
            blocks_.push_back(std::make_unique<char[]>(size));
            std::memcpy(blocks_.back().get(), bytes, size);
            return blocks_.back().get();
        }
        if (blocks_.empty() || used_ + size > kBlock || !currentSmall_) {
            blocks_.push_back(std::make_unique<char[]>(kBlock));
            used_ = 0;
            currentSmall_ = true;
        }
        char* target = blocks_.back().get() + used_;
        std::memcpy(target, bytes, size);
        used_ += size;
        return target;
    }

private:
    static constexpr std::size_t kBlock = 1024;
    std::vector<std::unique_ptr<char[]>> blocks_;
    std::size_t used_ = 0;
    bool currentSmall_ = false;
};

struct TokenSpan {
    std::uint32_t start = 0;
    std::uint32_t length = 0;
};

struct TokenList {
    // Chunked: no token block needs one large contiguous allocation.
    std::deque<Token> items;
    std::unique_ptr<TokenArena> arena;
};

struct Keyword {
    std::string_view spelling;
    std::string_view mandatory;
    Kind kind;
    std::string_view canonical;
};

constexpr Keyword keywords[] = {
    {"PRINT", "PRINT", Kind::Print, "PRINT"}, {"AT", "AT", Kind::At, "AT"},
    {"DATA", "DATA", Kind::Data, "DATA"}, {"READ", "READ", Kind::Read, "READ"},
    {"RESTORE", "RESTORE", Kind::Restore, "RESTORE"},
    {"STOP", "STOP", Kind::Stop, "STOP"},
    {"DIM", "DIM", Kind::Dim, "DIM"},
    {"SELECT", "SEL", Kind::Select, "SELect"}, {"ON", "ON", Kind::On, "ON"},
    {"REMARK", "REM", Kind::Remark, "REMark"},
    {"GO", "GO", Kind::Go, "GO"}, {"GOTO", "GOTO", Kind::Goto, "GOTO"},
    {"REMAINDER", "REMAINDER", Kind::Remainder, "REMAINDER"},
    {"IF", "IF", Kind::If, "IF"}, {"THEN", "THEN", Kind::Then, "THEN"},
    {"ELSE", "ELSE", Kind::Else, "ELSE"}, {"END", "END", Kind::EndKeyword, "END"},
    {"FOR", "FOR", Kind::For, "FOR"}, {"TO", "TO", Kind::To, "TO"},
    {"STEP", "STEP", Kind::Step, "STEP"}, {"NEXT", "NEXT", Kind::Next, "NEXT"},
    {"WHILE", "WHILE", Kind::While, "WHILE"}, {"UNTIL", "UNTIL", Kind::Until, "UNTIL"},
    {"TRAP", "TRAP", Kind::Trap, "TRAP"}, {"RAISE", "RAISE", Kind::Raise, "RAISE"},
    {"REPEAT", "REP", Kind::Repeat, "REPeat"}, {"EXIT", "EXIT", Kind::Exit, "EXIT"},
    {"DEFINE", "DEF", Kind::Define, "DEFine"},
    {"PROCEDURE", "PROC", Kind::Procedure, "PROCedure"},
    {"FUNCTION", "FN", Kind::Function, "FuNction"},
    {"LOCAL", "LOC", Kind::Local, "LOCal"}, {"RETURN", "RET", Kind::Return, "RETurn"},
    {"CONST", "CONST", Kind::Const, "CONST"},
    {"OPTION", "OPTION", Kind::Option, "OPTION"},
    {"DIV", "DIV", Kind::Div, "DIV"}, {"MOD", "MOD", Kind::Mod, "MOD"},
    {"AND", "AND", Kind::And, "AND"}, {"OR", "OR", Kind::Or, "OR"},
    {"XOR", "XOR", Kind::Xor, "XOR"}, {"NOT", "NOT", Kind::Not, "NOT"}
};

constexpr std::string_view builtinCommands[] = {
    "WRITE", "CLOSE", "INPUT", "ALERT", "IPRINT", "BUSY", "DTEXT", "DEDIT", "DINT", "DFLOAT",
    "DCHOICE", "DCHECK", "DBUTTONS", "MCARD", "MENABLE", "GETNET", "DISNET",
    "INK", "PAPER", "OVER", "PALETTE", "PALROT", "PALSHIFT", "PALFADE", "IMAGEPALETTE",
    "FLASH", "PLOT", "LINE", "RECT", "CIRCLE", "TEXT", "GCOPY",
    "FONT", "GFONT", "UNLOADFONT",
    "CLS", "ROTATE", "WINDOW",
    "CLOSEWINDOW", "GUPDATE", "MODE", "TILE", "KILL", "EXEC", "MSGSEND", "TASKVIEW", "BLIT", "BLITRECT", "UNLOADIMAGE", "SAVEIMAGE", "SAVESCREEN", "SETPIXEL",
    "OUT", "POKE", "POKE_W", "POKE_L",
    "DEALLOC", "XFER", "PAUSE", "RANDOMIZE", "MUSIC", "BEEP", "VOLUME"
};

constexpr std::string_view builtinFunctions[] = {
    "INKEY", "INKEY$", "DIRINFO", "DIRINFO$", "TASK", "TASKRESULT", "ERR", "ERR$", "ERRX$", "LEN", "LEFT$", "RIGHT$",
    "MID$", "REPT$", "CODE", "ASC", "CHR$", "LOC", "UPPER$", "LOWER$",
    "STR$", "VAL", "EVAL", "EVAL$",
    "BAND", "BOR", "BXOR", "BNOT", "ROL", "ROR", "SRA", "SRL", "SLA", "SLL",
    "HEX$", "BIN$", "FREE", "SIN", "COS", "SQRT", "LN", "EXP", "ATAN", "INT", "OPEN", "READ$",
    "EOF", "FPOS", "FLEN", "IN", "ALLOC", "PEEK", "PEEK_W", "PEEK_L", "IOREAD", "IOWRITE",
    "CONFIRM", "DIALOG", "DINIT", "DGET", "DGET$", "MINIT", "MENU", "NETSTAT$",
    "NETADDR$", "NETSIGNAL", "NETTIME$", "GETCHANNEL", "GETTASK", "GWIDTH", "GHEIGHT", "GDEPTH",
    "GORIGINX", "GORIGINY", "GROTATION", "GPALETTESIZE", "GPALETTE$", "GX", "GY",
    "LOADFONT", "GETFONT", "LOADIMAGE", "IMAGEPALETTE", "IMAGECOLORS", "SYSINFO$", "CAPABILITY",
    "NEWIMAGE", "NEWMASK", "GGRAB", "GPIXEL", "IMAGEPIXEL", "IMAGEWIDTH", "IMAGEHEIGHT",
    "MASKFROM", "LOADMASK", "CLONEIMAGE",
    "RND", "RGB", "MODE", "CPUFREQ", "INSTR", "MIN", "MAX", "CLAMP", "TICKS", "TIMER", "BRIGHTNESS", "ARG$",
    "MSGRECV$", "MSGCOUNT", "MYTASK",
    "ABS", "SGN", "FILETYPE", "FSIZE", "FILENAME$", "FILEDIR$", "FILEEXT$", "FILEBASE$",
    "MUSIC.STATE", "MUSIC.POS", "MUSIC.LEN", "MUSIC.VOLUME", "MUSIC.TITLE$",
    "MUSIC.VOICES", "MUSIC.LEVEL"
};

constexpr std::string_view shellHelpCommands[] = {
    "HELP", "RUN", "LIST", "EDIT", "RENUMBER", "DIR", "CAT", "PAGER", "NEW", "LOAD", "SAVE", "DELETE", "RENAME", "COPY", "MOVE", "MKDIR", "RMDIR", "FORMAT",
    "CD", "REBOOT", "TASKS", "TASKCHANNELS", "KILL", "TASKVIEW", "WINDOWMODE", "MODE", "TASKRESULT", "LOGON",
    "LOGOFF", "SUSPEND", "RESUME", "SLICE", "PRIORITY", "DEBUG", "BREAK",
    "CLEARBREAK", "STEP", "NEXT", "CONTINUE", "DEBUG CONTINUE", "WHERE", "LOCALS", "GLOBALS",
    "STACK", "STATS", "WATCHES", "BREAKPOINTS", "WATCH", "UNWATCH", "EVAL",
    "DIAGNOSTICS", "TRACE", "DEBUGBAR", "DEFAULTS", "MUSIC", "VER"
};

template <typename Range>
void appendHelpNames(std::ostringstream& listing, const Range& names) {
    bool first = true;
    for (const auto& name : names) {
        if (!first) listing << ", ";
        listing << name;
        first = false;
    }
    listing << '\n';
}

std::string commandHelpListing() {
    std::ostringstream listing;
    listing << "Shell commands:\n";
    appendHelpNames(listing, shellHelpCommands);
    listing << "LIST [line [TO [end]]] lists all stored lines, one line, or an "
            << "inclusive range.\n"
            << "LIST [#ch,] PROC|FN [name] lists definition signatures or one "
            << "definition; LIST GLOBALS|LOCALS lists variables.\n"
            << "LIST FORMAT [n] sets or shows screen listing style: 0 raw, 1 indent, "
            << "2 colour, 3 both (QL/32-specific).\n"
            << "EDIT [lineNumber] opens a stored line; bare EDIT reopens the last "
            << "edited line or the first line. Up/Down selects adjacent lines; "
            << "Ctrl+Left/Right moves by word.\n"
            << "RENUMBER [start, step] renumbers the stored program (default 10, 10).\n";
    listing << "DELETE lineNumber1,... atomically deletes numbered program lines; "
            << "DELETE path$ removes a file; wildcards remove several (FORCE skips the prompt).\n"
            << "COPY src TO dst [FORCE], MOVE src TO dst [FORCE]: files or #channels; "
            << "FORCE overwrites. MKDIR dir creates a directory. RMDIR dir [FORCE] removes a directory (FORCE: recursive).\n"
            << "MIRROR #src TO #dst copies text and graphics commands to another channel; "
            << "MIRROR DELETE #dst, MIRROR LIST.\n";
    listing << "BASIC statements and commands:\n";
    bool first = true;
    for (const Keyword& keyword : keywords) {
        if (!first) listing << ", ";
        listing << keyword.canonical;
        first = false;
    }
    for (const std::string_view name : builtinCommands) {
        if (!first) listing << ", ";
        listing << name;
        first = false;
    }
    listing << '\n' << "Built-in functions:\n";
    appendHelpNames(listing, builtinFunctions);
    listing << "STOP returns a program to the prompt; CONTINUE resumes after STOP. "
            << "DEBUG CONTINUE resumes the attached debugger target.\n";
    listing << "Some commands require optional runtime services (storage, task control, "
            << "debugger, graphics, network, or system control).\n";
    return listing.str();
}

// CAT listing: directories first, then files; each group sorted
// case-insensitively with the exact name as a deterministic tie-break.
std::string catListing(std::deque<runtime::FileEntry> entries,
                       const runtime::StorageSpace& space) {
    const auto lower = [](const std::string& value) {
        std::string result = value;
        for (char& c : result) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return result;
    };
    // Names are unique, so the order is total and no stable-sort buffer is needed.
    std::sort(entries.begin(), entries.end(), [&](const auto& left, const auto& right) {
        if (left.isDirectory != right.isDirectory) return left.isDirectory;
        const std::string a = lower(left.name), b = lower(right.name);
        return a != b ? a < b : left.name < right.name;
    });
    std::size_t files = 0, directories = 0;
    std::uintmax_t bytes = 0;
    std::size_t nameWidth = 0, sizeWidth = 5;
    for (const auto& entry : entries) {
        nameWidth = std::max(nameWidth, entry.name.size() + (entry.isDirectory ? 1 : 0));
        if (entry.isDirectory) { ++directories; continue; }
        ++files;
        bytes += entry.size;
        sizeWidth = std::max(sizeWidth, std::to_string(entry.size).size());
    }
    const auto pad = [](const std::string& value, std::size_t width) {
        return std::string(width > value.size() ? width - value.size() : 0, ' ') + value;
    };
    std::string listing;
    listing.reserve(entries.size() * (nameWidth + sizeWidth + 2) + 256);
    for (const auto& entry : entries) {
        std::string name = entry.name + (entry.isDirectory ? "/" : "");
        name.resize(nameWidth, ' ');
        listing += name + " " +
            pad(entry.isDirectory ? "<DIR>" : std::to_string(entry.size), sizeWidth) + "\n";
    }
    listing += std::to_string(files) + " file(s), " + std::to_string(directories) +
        " dir(s), " + std::to_string(bytes) + " bytes\n";
    if (space.known) {
        const std::size_t width = std::max({std::to_string(space.total).size(),
            std::to_string(space.used).size(), std::to_string(space.free).size()});
        listing += "Total: " + pad(std::to_string(space.total), width) + " bytes\n";
        listing += "Used:  " + pad(std::to_string(space.used), width) + " bytes\n";
        listing += "Free:  " + pad(std::to_string(space.free), width) + " bytes\n";
    }
    return listing;
}

// End offset after at most `columns` visible characters; LIST FORMAT colour
// markup (two bytes) has no width and is never split.
std::size_t visibleLimit(const std::string& text, std::size_t from, std::size_t to,
                         std::size_t columns) {
    std::size_t at = from;
    for (std::size_t shown = 0; at < to && shown < columns; ++shown)
        at += text[at] == language::kListMarkup ? std::min<std::size_t>(2, to - at) : 1;
    return at;
}

std::size_t visibleLength(const std::string& text, std::size_t from, std::size_t to) {
    return language::stripListMarkup(std::string_view(text).substr(from, to - from)).size();
}

bool isListKeyword(std::string_view upper) {
    for (const auto& keyword : keywords) {
        if (upper.size() >= keyword.mandatory.size() && upper.size() <= keyword.spelling.size() &&
            keyword.spelling.substr(0, upper.size()) == upper &&
            keyword.kind != Kind::To && keyword.kind != Kind::Step && keyword.kind != Kind::Then &&
            keyword.kind != Kind::And && keyword.kind != Kind::Or && keyword.kind != Kind::Xor &&
            keyword.kind != Kind::Not && keyword.kind != Kind::Mod && keyword.kind != Kind::Div)
            return true;
    }
    return std::find(std::begin(builtinCommands), std::end(builtinCommands), upper) !=
           std::end(builtinCommands);
}

std::string wrapListingText(const std::string& text, std::size_t columns) {
    columns = std::max<std::size_t>(1, columns);
    std::string wrapped;
    wrapped.reserve(text.size() + text.size() / columns + 1);
    std::size_t lineStart = 0;
    while (lineStart < text.size()) {
        std::size_t lineEnd = text.find('\n', lineStart);
        if (lineEnd == std::string::npos) lineEnd = text.size();
        if (lineStart == lineEnd) {
            wrapped.push_back('\n');
        } else {
            std::size_t segmentStart = lineStart;
            while (segmentStart < lineEnd) {
                std::size_t segmentEnd = visibleLimit(text, segmentStart, lineEnd, columns);
                if (segmentEnd < lineEnd) {
                    const std::size_t space = text.rfind(' ', segmentEnd - 1);
                    if (space != std::string::npos && space >= segmentStart)
                        segmentEnd = space;
                }
                if (segmentEnd == segmentStart)
                    segmentEnd = visibleLimit(text, segmentStart, lineEnd, columns);
                wrapped.append(text, segmentStart, segmentEnd - segmentStart);
                wrapped.push_back('\n');
                segmentStart = segmentEnd;
                while (segmentStart < lineEnd && text[segmentStart] == ' ')
                    ++segmentStart;
            }
        }
        lineStart = lineEnd + (lineEnd < text.size() ? 1 : 0);
    }
    if (text.empty()) return {};
    if (text.back() != '\n' && (wrapped.empty() || wrapped.back() != '\n'))
        wrapped.push_back('\n');
    return wrapped;
}

bool isBuiltinCommandName(std::string_view name) {
    return std::find(std::begin(builtinCommands), std::end(builtinCommands), name) !=
           std::end(builtinCommands);
}

std::string uppercaseAscii(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) {
        return static_cast<char>(std::toupper(c));
    });
    return value;
}

bool isBuiltinFunctionName(std::string_view name) {
    return std::find(std::begin(builtinFunctions), std::end(builtinFunctions), name) !=
           std::end(builtinFunctions);
}

// Built-in key constants (same names and values as ql32.inc); resolved without INCLUDE.
bool builtinKeyConstant(std::string_view name, double& value) {
    const auto same = [name](std::string_view known) {
        if (name.size() != known.size()) return false;
        for (std::size_t i = 0; i < name.size(); ++i)
            if (std::toupper(static_cast<unsigned char>(name[i])) !=
                std::toupper(static_cast<unsigned char>(known[i])))
                return false;
        return true;
    };
    static constexpr std::string_view special[] = {
        "KKeyEnter", "KKeyEscape", "KKeyBackspace", "KKeyTab", "KKeyInsert", "KKeyDelete",
        "KKeyHome", "KKeyEnd", "KKeyPageUp", "KKeyPageDown", "KKeyLeft", "KKeyRight",
        "KKeyUp", "KKeyDown", "KKeyF1", "KKeyF2", "KKeyF3", "KKeyF4", "KKeyF5", "KKeyF6",
        "KKeyF7", "KKeyF8", "KKeyF9", "KKeyF10", "KKeyF11", "KKeyF12"};
    if (same("KKeySpace")) {
        value = 32;
        return true;
    }
    for (std::size_t i = 0; i < std::size(special); ++i) {
        if (same(special[i])) {
            value = 1114112.0 + static_cast<double>(i);
            return true;
        }
    }
    return false;
}

// Supervisor commands that stay ordinary identifiers elsewhere (a variable or a user
// definition of the same name wins). Returns the argument count or -1.
int softCommandArguments(const std::string& name) {
    const std::string upper = uppercaseAscii(name);
    if (upper == "SUSPEND" || upper == "RESUME" || upper == "SLICE" || upper == "WINDOWMODE" ||
        upper == "DEBUGBAR" || upper == "BRIGHTNESS" || upper == "DEFAULTS")
        return 1;
    return upper == "PRIORITY" ? 2 : -1;
}

// File commands usable as program statements (same names as the shell commands).
bool isFileVerb(const std::string& name) {
    const std::string u = uppercaseAscii(name);
    return u == "COPY" || u == "MOVE" || u == "DELETE" || u == "RMDIR" || u == "MKDIR" ||
           u == "DIR" || u == "CAT";
}

bool wordArgumentOf(const std::string& command, const std::string& word) {
    const std::string c = uppercaseAscii(command);
    const std::string w = uppercaseAscii(word);
    return (c == "WINDOWMODE" && (w == "ISOLATED" || w == "SHARED")) ||
           (c == "DEBUGBAR" && (w == "ON" || w == "OFF"));
}

bool isBuiltinName(const std::string& name) {
    return isBuiltinCommandName(name) || isBuiltinFunctionName(name);
}

std::pair<std::size_t, bool> builtinSignature(const Instruction& instruction) {
    if (instruction.name == "KILL" || instruction.name == "EXEC") return {1, false};
    if (instruction.name == "MSGSEND") return {2, false};
    if (instruction.name == "TASKVIEW") return {5, false};
    if (instruction.name == "TASK") return {1, instruction.expectsValue};
    if (instruction.name == "TASKRESULT") return {2, true};
    if (instruction.name == "RGB") return {3, true};
    if (instruction.name == "MODE") return {1, instruction.expectsValue};
    if (instruction.name == "IPRINT") return {1, false};
    if (instruction.name == "BUSY") return {1, false};
    if (instruction.name == "INKEY" || instruction.name == "INKEY$") return {0, true};
    if (instruction.name == "DIRINFO" || instruction.name == "DIRINFO$") return {2, true};
    if (instruction.name == "ERR") return {0, true};
    if (instruction.name == "ERR$") return {1, true};
    if (instruction.name == "ERRX$") return {0, true};
    if (instruction.name == "LEN") return {1, true};
    if (instruction.name == "CODE" || instruction.name == "ASC" ||
        instruction.name == "CHR$" || instruction.name == "UPPER$" ||
        instruction.name == "LOWER$" || instruction.name == "STR$") return {1, true};
    if (instruction.name == "LOC") return {2, true};
    if (instruction.name == "VAL" || instruction.name == "EVAL" ||
        instruction.name == "EVAL$") return {1, true};
    if (instruction.name == "LEFT$" || instruction.name == "RIGHT$") return {2, true};
    if (instruction.name == "MID$" || instruction.name == "REPT$") return {2, true};
    if (instruction.name == "BAND" || instruction.name == "BOR" ||
        instruction.name == "BXOR" || instruction.name == "ROL" ||
        instruction.name == "ROR" || instruction.name == "SRA" ||
        instruction.name == "SRL" || instruction.name == "SLA" ||
        instruction.name == "SLL") return {2, true};
    if (instruction.name == "BNOT" || instruction.name == "HEX$" ||
        instruction.name == "BIN$") return {1, true};
    if (instruction.name == "SIN" || instruction.name == "COS" ||
        instruction.name == "SQRT" || instruction.name == "LN" ||
        instruction.name == "EXP" || instruction.name == "ATAN" ||
        instruction.name == "INT" || instruction.name == "ABS" ||
        instruction.name == "SGN") return {1, true};
    if (instruction.name == "RND") return {0, true};
    if (instruction.name == "CPUFREQ") return {0, true};
    if (instruction.name == "INSTR") return {2, true};
    if (instruction.name == "FILETYPE" || instruction.name == "FSIZE" ||
        instruction.name == "FILENAME$" || instruction.name == "FILEDIR$" ||
        instruction.name == "FILEEXT$" || instruction.name == "FILEBASE$") return {1, true};
    if (instruction.name == "MIN" || instruction.name == "MAX") return {2, true};
    if (instruction.name == "CLAMP") return {3, true};
    if (instruction.name == "TICKS" || instruction.name == "TIMER" || instruction.name == "ARG$" ||
        instruction.name == "MSGRECV$" || instruction.name == "MSGCOUNT" || instruction.name == "MYTASK" ||
        (instruction.name == "BRIGHTNESS" && instruction.expectsValue) ||
        (instruction.name.str().rfind("MUSIC.", 0) == 0 && instruction.name != "MUSIC.LEVEL")) return {0, true};
    if (instruction.name == "MUSIC.LEVEL") return {1, true};
    if (instruction.name == "RANDOMIZE") return {1, false};
    if (instruction.name == "FREE") return {0, true};
    if (instruction.name == "GETCHANNEL") return {1, true};
    if (instruction.name == "GETTASK") return {1, true};
    if (instruction.name == "GETNET") return {2, false};
    if (instruction.name == "DISNET") return {0, false};
    if (instruction.name == "NETSTAT$" || instruction.name == "NETADDR$") return {0, true};
    if (instruction.name == "NETSIGNAL" || instruction.name == "NETTIME$") return {0, true};
    if (instruction.name == "ALERT") return {2, false};
    if (instruction.name == "CONFIRM") return {2, true};
    if (instruction.name == "OPEN") return {2, true};
    if (instruction.name == "IN" || instruction.name == "IOREAD" ||
        instruction.name == "IOWRITE") return {1, true};
    if (instruction.name == "ALLOC" || instruction.name == "PEEK" ||
        instruction.name == "PEEK_W" || instruction.name == "PEEK_L") return {1, true};
    if (instruction.name == "DEALLOC") return {1, false};
    if (instruction.name == "POKE_W" || instruction.name == "POKE_L") return {2, false};
    if (instruction.name == "READ$") return {1, true};
    if (instruction.name == "FPOS" || instruction.name == "FLEN") return {1, true};
    if (instruction.name == "EOF") return {0, true};
    if (instruction.name == "WRITE") return {2, false};
    if (instruction.name == "CLOSE") return {1, false};
    if (instruction.name == "DINIT") return {0, true};
    if (instruction.name == "MINIT") return {1, true};
    if (instruction.name == "DTEXT") return {2, false};
    if (instruction.name == "DEDIT" || instruction.name == "DCHECK") return {3, false};
    if (instruction.name == "DINT" || instruction.name == "DFLOAT") return {5, false};
    if (instruction.name == "DCHOICE") return {4, false};
    if (instruction.name == "DBUTTONS") return {3, false};
    if (instruction.name == "DIALOG" || instruction.name == "MENU") return {1, true};
    if (instruction.name == "DGET" || instruction.name == "DGET$") return {2, true};
    if (instruction.name == "MCARD") return {4, false};
    if (instruction.name == "MENABLE") return {3, false};
    if (instruction.name == "INK" || instruction.name == "PAPER") return {1, false};
    if (instruction.name == "OVER") return {1, false};
    if (instruction.name == "PALETTE") return {2, false};
    if (instruction.name == "PALROT") return {3, false};
    if (instruction.name == "PALSHIFT") return {4, false};
    if (instruction.name == "PALFADE") return {4, false};
    if (instruction.name == "PLOT") return {2, false};
    if (instruction.name == "LINE" || instruction.name == "RECT") return {4, false};
    if (instruction.name == "CIRCLE") return {3, false};
    if (instruction.name == "GCOPY") return {6, false};
    if (instruction.name == "TEXT") return {3, false};
    if (instruction.name == "FONT" || instruction.name == "GFONT") return {2, false};
    if (instruction.name == "UNLOADFONT") return {1, false};
    if (instruction.name == "LOADFONT") return {1, true};
    if (instruction.name == "GETFONT") return {2, true};
    if (instruction.name == "LOADIMAGE") return {1, true};
    if (instruction.name == "IMAGECOLORS") return {1, true};
    if (instruction.name == "IMAGEPALETTE") return {2, instruction.expectsValue};
    if (instruction.name == "SYSINFO$") return {1, true};
    if (instruction.name == "CAPABILITY") return {1, true};
    if (instruction.name == "UNLOADIMAGE") return {1, false};
    if (instruction.name == "SAVEIMAGE") return {3, false};
    if (instruction.name == "SETPIXEL") return {4, false};
    if (instruction.name == "NEWIMAGE") return {2, true};
    if (instruction.name == "NEWMASK" || instruction.name == "MASKFROM" ||
        instruction.name == "GPIXEL") return {2, true};
    if (instruction.name == "GGRAB") return {4, true};
    if (instruction.name == "IMAGEPIXEL") return {3, true};
    if (instruction.name == "IMAGEWIDTH" || instruction.name == "IMAGEHEIGHT" ||
        instruction.name == "LOADMASK") return {1, true};
    if (instruction.name == "BLIT") return {3, false};
    if (instruction.name == "BLITRECT") return {7, false};
    if (instruction.name == "SAVESCREEN") return {2, false};
    if (instruction.name == "CLONEIMAGE") return {1, true};
    if (instruction.name == "CLS") return {2, false};
    if (instruction.name == "ROTATE") return {1, false};
    if (instruction.name == "WINDOW") return {4, false};
    if (instruction.name == "CLOSEWINDOW") return {0, false};
    if (instruction.name == "TILE") return {0, false};
    if (instruction.name == "GUPDATE") return {0, false};
    if (instruction.name == "GWIDTH" || instruction.name == "GHEIGHT" ||
        instruction.name == "GORIGINX" || instruction.name == "GORIGINY" ||
        instruction.name == "GDEPTH" || instruction.name == "GROTATION" ||
        instruction.name == "GPALETTESIZE" || instruction.name == "GX" ||
        instruction.name == "GY") return {0, true};
    if (instruction.name == "GPALETTE$") return {1, true};
    return {0, false};
}

class Lexer {
public:
    explicit Lexer(std::string_view source) : source_(source) {}

    // Counts tokens without storing them so scan() can allocate the exact
    // contiguous block once. Geometric vector growth needs old and new buffers
    // at the same time and can never fit the CYD's largest free block.
    // `operations` receives the number of tokens that normally produce bytecode
    // (everything except separators and brackets), which tracks code size far
    // better than the raw token count.
    std::size_t countTokens(std::unordered_set<std::string>* functions = nullptr,
                            std::size_t* operations = nullptr) const {
        struct Counter {
            std::size_t count = 0;
            std::size_t operations = 0;
            std::unordered_set<std::string>* functions;
            Kind previous[2] = {Kind::End, Kind::End};
            void push_back(const Token& token) {
                ++count;
                switch (token.kind) {
                case Kind::Newline: case Kind::Colon: case Kind::Comma:
                case Kind::LeftParen: case Kind::RightParen: case Kind::Semicolon:
                case Kind::End: break;
                default: ++operations;
                }
                if (functions && previous[0] == Kind::Define && previous[1] == Kind::Function &&
                    token.kind == Kind::Identifier)
                    functions->insert(std::string(token.text));
                previous[0] = previous[1];
                previous[1] = token.kind;
            }
        } counter;
        counter.functions = functions;
        Lexer counting(source_);
        counting.counting_ = true;
        counting.scanInto(counter);
        if (operations) *operations = counter.operations;
        return counter.count;
    }

    // Streaming interface: appends the tokens of one source line (through its
    // Newline) and returns false once the End token has been appended.
    bool scanLine(std::deque<Token>& tokens, TokenArena* arena) {
        arena_ = arena;
        return scanLineInto(tokens);
    }

    TokenList scan(std::vector<TokenSpan>* spans = nullptr) {
        TokenList list;
        list.arena = std::make_unique<TokenArena>();
        arena_ = list.arena.get();
        spans_ = spans;
        scanInto(list.items);
        return list;
    }

private:
    template <typename Sink>
    void scanInto(Sink& tokens) {
        while (scanLineInto(tokens)) {}
    }

    template <typename Sink>
    bool scanLineInto(Sink& tokens) {
        while (!atEnd()) {
            const char c = peek();
            if (c == ' ' || c == '\t' || c == '\r') {
                advance();
            } else if (c == '\n') {
                emit(tokens, single(Kind::Newline));
                advance();
                ++line_;
                column_ = 1;
                lineStartOffset_ = offset_;
                return true;
            } else if (c == '\'') {
                skipComment();
            } else if (std::isdigit(static_cast<unsigned char>(c)) ||
                       (c == '.' && std::isdigit(static_cast<unsigned char>(peek(1))))) {
                emit(tokens, number());
            } else if (c == '&' && startsRadixLiteral()) {
                emit(tokens, radixNumber());
            } else if (c == '"') {
                emit(tokens, string());
            } else if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
                emit(tokens, identifier());
            } else {
                switch (c) {
                case '+': emit(tokens, single(Kind::Plus)); break;
                case '-': emit(tokens, single(Kind::Minus)); break;
                case '&': emit(tokens, single(Kind::Ampersand)); break;
                case '*': emit(tokens, single(Kind::Star)); break;
                case '/': emit(tokens, single(Kind::Slash)); break;
                case '^': emit(tokens, single(Kind::Power)); break;
                case '=': emit(tokens, single(Kind::Equal)); break;
                case '<':
                    if (peek(1) == '=') { emit(tokens, Token(Kind::LessEqual, "<=", line_, column_)); advance(); }
                    else if (peek(1) == '>') { emit(tokens, Token(Kind::NotEqual, "<>", line_, column_)); advance(); }
                    else emit(tokens, single(Kind::Less));
                    break;
                case '>':
                    if (peek(1) == '=') { emit(tokens, Token(Kind::GreaterEqual, ">=", line_, column_)); advance(); }
                    else emit(tokens, single(Kind::Greater));
                    break;
                case ';': emit(tokens, single(Kind::Semicolon)); break;
                case ',': emit(tokens, single(Kind::Comma)); break;
                case '!': emit(tokens, single(Kind::Exclamation)); break;
                case '\\': emit(tokens, single(Kind::Backslash)); break;
                case '#': emit(tokens, single(Kind::Hash)); break;
                case '(': emit(tokens, single(Kind::LeftParen)); break;
                case ')': emit(tokens, single(Kind::RightParen)); break;
                case ':': emit(tokens, single(Kind::Colon)); break;
                default: fail("unexpected character");
                }
                advance();
            }
        }
        emit(tokens, Token(Kind::End, "", line_, column_));
        return false;
    }

    std::string_view source_;
    TokenArena* arena_ = nullptr;
    bool counting_ = false;
    std::string scratch_;
    std::vector<TokenSpan>* spans_ = nullptr;
    std::size_t tokenStart_ = 0;
    std::size_t tokenLength_ = 0;
    std::size_t offset_ = 0;
    std::size_t lineStartOffset_ = 0;
    int line_ = 1;
    int column_ = 1;

    template <typename Sink>
    void emit(Sink& tokens, Token token) {
        tokens.push_back(token);
        if (spans_) spans_->push_back({static_cast<std::uint32_t>(tokenStart_),
                                       static_cast<std::uint32_t>(tokenLength_)});
        tokenStart_ = tokenLength_ = 0;
    }
    Text keep(std::string_view text) {
        // Text that is already spelled this way in the source needs no copy.
        if (tokenLength_ == text.size() && !text.empty() &&
            source_.compare(tokenStart_, text.size(), text) == 0)
            return Text(source_.data() + tokenStart_, text.size());
        if (counting_) {
            scratch_.assign(text);
            return Text(scratch_.data(), scratch_.size());
        }
        return arena_ ? Text(arena_->store(text.data(), text.size()), text.size()) : Text();
    }
    Text keepNumber(double value) {
        return arena_ ? Text(arena_->store(&value, sizeof value), sizeof value) : Text();
    }
    Token numberToken(double value, int column, std::size_t start) {
        tokenStart_ = start;
        tokenLength_ = offset_ - start;
        return Token(Kind::Number, keepNumber(value), line_, column);
    }
    bool atEnd() const { return offset_ >= source_.size(); }
    char peek(std::size_t ahead = 0) const {
        return offset_ + ahead < source_.size() ? source_[offset_ + ahead] : '\0';
    }
    void advance() { ++offset_; ++column_; }
    int reportedLine() const {
        std::size_t start = lineStartOffset_;
        while (start < source_.size() &&
               (source_[start] == ' ' || source_[start] == '\t' || source_[start] == '\r'))
            ++start;
        std::size_t end = start;
        while (end < source_.size() &&
               std::isdigit(static_cast<unsigned char>(source_[end])))
            ++end;
        if (end == start || end >= source_.size() ||
            (source_[end] != ' ' && source_[end] != '\t')) return line_;
        int number = 0;
        const auto parsed = std::from_chars(source_.data() + start, source_.data() + end,
                                            number);
        return parsed.ec == std::errc{} && number > 0 && number <= 32767 ? number : line_;
    }
    [[noreturn]] void fail(const char* message) const {
        throw runtime::Error(runtime::ErrorCode::Syntax,
            "line " + std::to_string(reportedLine()) + ", column " +
            std::to_string(column_) + ": " + message);
    }
    Token single(Kind kind) const {
        return Token(kind, Text(source_.data() + offset_, 1), line_, column_);
    }
    void skipComment() {
        while (!atEnd() && peek() != '\n') advance();
    }
    Token number() {
        const auto start = offset_;
        const int column = column_;
        bool dot = false;
        while (std::isdigit(static_cast<unsigned char>(peek())) || peek() == '.') {
            if (peek() == '.') {
                if (dot) fail("malformed number");
                dot = true;
            }
            advance();
        }
        if (peek() == 'e' || peek() == 'E') {
            advance();
            if (peek() == '+' || peek() == '-') advance();
            if (!std::isdigit(static_cast<unsigned char>(peek()))) fail("malformed exponent");
            while (std::isdigit(static_cast<unsigned char>(peek()))) advance();
        }
        const std::string text(source_.substr(start, offset_ - start));
        errno = 0;
        char* parsedEnd = nullptr;
        const double value = std::strtod(text.c_str(), &parsedEnd);
        if (errno == ERANGE || parsedEnd != text.c_str() + text.size() ||
            !std::isfinite(value))
            fail("invalid number");
        return numberToken(value, column, start);
    }
    // `&H1F` / `&B101` are literals only when every following alphanumeric
    // character is a digit of that base; otherwise `&` is concatenation (`a$&Hello$`).
    bool startsRadixLiteral() const {
        const char prefix = static_cast<char>(std::toupper(static_cast<unsigned char>(peek(1))));
        if (prefix != 'H' && prefix != 'B') return false;
        std::size_t i = 2;
        if (!std::isalnum(static_cast<unsigned char>(peek(i)))) return false;
        for (; std::isalnum(static_cast<unsigned char>(peek(i))); ++i) {
            const char ch = peek(i);
            const bool ok = prefix == 'H' ? std::isxdigit(static_cast<unsigned char>(ch)) != 0
                                          : ch == '0' || ch == '1';
            if (!ok) return false;
        }
        return true;
    }
    Token radixNumber() {
        const auto start = offset_;
        const int column = column_;
        advance();
        const char prefix = static_cast<char>(std::toupper(static_cast<unsigned char>(peek())));
        advance();
        const unsigned base = prefix == 'H' ? 16u : 2u;
        const auto digitValue = [](char c) -> unsigned {
            if (c >= '0' && c <= '9') return static_cast<unsigned>(c - '0');
            if (c >= 'A' && c <= 'F') return static_cast<unsigned>(c - 'A' + 10);
            if (c >= 'a' && c <= 'f') return static_cast<unsigned>(c - 'a' + 10);
            return 255u;
        };
        std::uint64_t value = 0;
        std::size_t digits = 0;
        while (!atEnd()) {
            const unsigned digit = digitValue(peek());
            if (digit >= base) break;
            if (value > (0xffffffffULL - digit) / base) fail("32-bit integer literal overflow");
            value = value * base + digit;
            ++digits;
            advance();
        }
        if (digits == 0) fail("radix prefix must be followed by digits");
        if (std::isalnum(static_cast<unsigned char>(peek())) || peek() == '_')
            fail("invalid digit in radix integer literal");
        return numberToken(static_cast<double>(value), column, start);
    }
    Token string() {
        const int column = column_;
        advance();
        std::string value;
        while (!atEnd()) {
            if (peek() == '"') {
                advance();
                if (peek() == '"') {
                    value.push_back('"');
                    advance();
                } else {
                    return Token(Kind::String, keep(value), line_, column);
                }
            } else if (peek() == '\n') {
                fail("newline in string literal");
            } else {
                value.push_back(peek());
                advance();
            }
        }
        fail("unterminated string literal");
    }
    Token identifier() {
        const auto start = offset_;
        const int column = column_;
        while (std::isalnum(static_cast<unsigned char>(peek())) || peek() == '_') advance();
        if (peek() == '%' || peek() == '$') advance();
        const std::size_t textLength = offset_ - start;
        std::string upper(source_.substr(start, textLength));
        tokenStart_ = start;
        tokenLength_ = textLength;
        for (char& c : upper) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        if ((upper == "MODE" || upper == "IMAGEPALETTE") && peek() == '(')
            return Token(Kind::BuiltinFunction, keep(upper), line_, column);
        if (upper == "TASK" || upper == "ERR" || upper == "ERR$" || upper == "ERRX$" ||
            (upper == "LOC" && peek() == '('))
            return Token(Kind::BuiltinFunction, keep(upper), line_, column);
        if (upper == "OFF" || upper == "AUTO")
            return Token(Kind::Identifier, keep(upper), line_, column);
        if (isBuiltinCommandName(upper))
            return Token(Kind::BuiltinCommand, keep(upper), line_, column);
        if (isBuiltinFunctionName(upper) &&
            (peek() == '(' ||
             (upper != "TICKS" && upper != "TIMER" && upper != "MIN" && upper != "MAX" &&
              upper != "CLAMP" && upper != "INSTR" && upper != "BRIGHTNESS" && upper != "ARG$" && upper != "MSGCOUNT" && upper != "MYTASK" &&
              upper != "ABS" && upper != "SGN" && upper != "FILETYPE" && upper != "FSIZE" && upper != "FILENAME$" &&
              upper != "FILEDIR$" && upper != "FILEEXT$" && upper != "FILEBASE$")))
            return Token(Kind::BuiltinFunction, keep(upper), line_, column);
        const Keyword* matched = nullptr;
        for (const Keyword& keyword : keywords) {
            std::size_t inputIndex = 0;
            bool subsequence = true;
            for (const char expected : keyword.spelling) {
                if (inputIndex < upper.size() && upper[inputIndex] == expected) ++inputIndex;
            }
            subsequence = inputIndex == upper.size();
            std::size_t mandatoryIndex = 0;
            bool containsMandatory = true;
            for (const char expected : upper) {
                if (mandatoryIndex < keyword.mandatory.size() &&
                    expected == keyword.mandatory[mandatoryIndex]) ++mandatoryIndex;
            }
            containsMandatory = mandatoryIndex == keyword.mandatory.size();
            if (subsequence && containsMandatory) {
                if (matched != nullptr)
                    fail("ambiguous keyword abbreviation");
                matched = &keyword;
            }
        }
        if (matched != nullptr && matched->spelling == "REMARK") {
            skipComment();
            tokenStart_ = tokenLength_ = 0;
            return Token(Kind::Newline, "", line_, column);
        }
        if (matched != nullptr)
            return Token(matched->kind, Text(matched->canonical), line_, column);
        return Token(Kind::Identifier, keep(upper), line_, column);
    }
};

std::string canonicalizeKeywords(const std::string& source) {
    std::vector<TokenSpan> spans;
    const TokenList list = Lexer(source).scan(&spans);
    std::string result;
    std::size_t copiedThrough = 0;
    for (std::size_t index = 0; index < list.items.size(); ++index) {
        const Token& token = list.items[index];
        const std::size_t sourceStart = spans[index].start;
        const std::size_t sourceLength = spans[index].length;
        if (sourceLength == 0 || sourceStart < copiedThrough) continue;
        if (token.kind == Kind::BuiltinCommand ||
            (token.kind == Kind::BuiltinFunction &&
             (token.text == "TASK" || token.text == "ERR" ||
              token.text == "ERR$" || token.text == "ERRX$"))) {
            result.append(source, copiedThrough, sourceStart - copiedThrough);
            result.append(token.text);
            copiedThrough = sourceStart + sourceLength;
            continue;
        }
        const auto keyword = std::find_if(std::begin(keywords), std::end(keywords),
            [&](const Keyword& candidate) {
                return candidate.kind == token.kind && candidate.kind != Kind::Remark;
            });
        if (keyword == std::end(keywords)) continue;
        result.append(source, copiedThrough, sourceStart - copiedThrough);
        result.append(keyword->canonical);
        copiedThrough = sourceStart + sourceLength;
    }
    result.append(source, copiedThrough, std::string::npos);
    return result;
}

std::string expandCompactEnd(const std::string& source) {
    const auto first = source.find_first_not_of(" \t\r");
    if (first == std::string::npos) return source;
    std::size_t end = first;
    while (end < source.size() &&
           (std::isalnum(static_cast<unsigned char>(source[end])) || source[end] == '$'))
        ++end;
    if (end < source.size() && source[end] != ' ' && source[end] != '\t' &&
        source[end] != '\r' && source[end] != ':')
        return source;

    std::string word = source.substr(first, end - first);
    std::transform(word.begin(), word.end(), word.begin(), [](unsigned char c) {
        return static_cast<char>(std::toupper(c));
    });
    const char* secondWord = nullptr;
    if (word == "ENDIF") secondWord = "IF";
    else if (word == "ENDSEL") secondWord = "SEL";
    else if (word == "ENDREP") secondWord = "REP";
    else if (word == "ENDFOR") secondWord = "FOR";
    else if (word == "ENDDEF") secondWord = "DEF";
    if (!secondWord) return source;

    std::string expanded;
    expanded.reserve(source.size() + 4);
    expanded.append(source, 0, first);
    expanded += "END ";
    expanded += secondWord;
    expanded.append(source, end, std::string::npos);
    return expanded;
}

struct ProgramDefinition {
    bool function = false;
    std::string name;
    std::string signature;
    int firstLine = 0;
    int lastLine = 0;
};

// Text scan of stored lines: DEFine PROCedure/FuNction ... END DEFine.
std::vector<ProgramDefinition> scanProgramDefinitions(const ProgramStore& program) {
    std::vector<ProgramDefinition> definitions;
    const auto nextWord = [](std::string_view text, std::size_t& pos) {
        while (pos < text.size() && std::isspace(static_cast<unsigned char>(text[pos]))) ++pos;
        const std::size_t begin = pos;
        while (pos < text.size() && !std::isspace(static_cast<unsigned char>(text[pos])) &&
               text[pos] != '(' && text[pos] != ':')
            ++pos;
        std::string word(text.substr(begin, pos - begin));
        std::transform(word.begin(), word.end(), word.begin(),
                       [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        return word;
    };
    bool open = false;
    int previous = 0;
    for (const auto& [number, body] : program) {
        std::size_t pos = 0;
        const std::string first = nextWord(body, pos);
        const std::string second = nextWord(body, pos);
        if (first == "DEFINE" && (second == "PROCEDURE" || second == "FUNCTION")) {
            if (open) definitions.back().lastLine = previous;
            ProgramDefinition definition;
            definition.function = second == "FUNCTION";
            definition.firstLine = number;
            definition.lastLine = number;
            const std::size_t begin = body.find_first_not_of(" \t", pos);
            definition.signature = begin == std::string::npos ? std::string{} :
                body.substr(begin);
            while (!definition.signature.empty() &&
                   std::isspace(static_cast<unsigned char>(definition.signature.back())))
                definition.signature.pop_back();
            const std::size_t nameEnd = definition.signature.find_first_of(" \t(");
            definition.name = definition.signature.substr(0, nameEnd);
            definitions.push_back(std::move(definition));
            open = true;
        } else if (first == "END" && second == "DEFINE" && open) {
            definitions.back().lastLine = number;
            open = false;
        }
        previous = number;
    }
    if (open) definitions.back().lastLine = previous;
    return definitions;
}

template <typename Values, typename Arrays>
void appendSortedVariables(std::ostringstream& listing, const Values& values,
                           const Arrays& arrays) {
    std::vector<std::string> names;
    names.reserve(values.size());
    for (const auto& entry : values) names.push_back(entry.first);
    std::sort(names.begin(), names.end());
    for (const auto& name : names) {
        listing << name << " = ";
        const auto& value = values.at(name);
        if (const auto* number = std::get_if<double>(&value)) listing << *number;
        else listing << '"' << std::get<std::string>(value) << '"';
        listing << '\n';
    }
    auto sortedArrays = arrays;
    std::sort(sortedArrays.begin(), sortedArrays.end(),
              [](const auto& left, const auto& right) { return left.first < right.first; });
    for (const auto& [name, dimensions] : sortedArrays) {
        listing << name << "(";
        for (std::size_t i = 0; i < dimensions.size(); ++i) {
            if (i != 0) listing << ",";
            listing << (dimensions[i] == 0 ? 0 : dimensions[i] - 1);
        }
        listing << ")\n";
    }
}

struct DefinitionInfo {
    std::size_t address = 0;
    bool function = false;
    std::vector<std::string> parameters;
    std::vector<std::string> locals;
    std::vector<std::size_t> parameterArrayRanks;
    std::size_t required = 0;
    std::vector<bool> refs;
    std::unordered_map<std::string, std::size_t> localArrays;
};

struct SourceTarget {
    std::size_t address = 0;
    std::vector<std::size_t> scopes;
    std::string ownerDefinition;
    int line = 1;
    int column = 1;
};

// Token source for the compiler. A lazy window lexes one line at a time and
// drops tokens the compiler can no longer revisit, so only the current line is
// resident. The eager form wraps a complete TokenList.
class TokenWindow {
public:
    explicit TokenWindow(TokenList list)
        : items_(std::move(list.items)), arena_(std::move(list.arena)), eof_(true) {}
    explicit TokenWindow(std::string_view source)
        : lexer_(source), arena_(std::make_unique<TokenArena>()) {}

    const Token& operator[](std::size_t index) {
        fill(index);
        return items_[index - base_];
    }
    bool has(std::size_t index) {
        fill(index);
        return index < base_ + items_.size();
    }
    std::size_t eagerSize() const { return base_ + items_.size(); }
    void release(std::size_t keepFrom) {
        while (base_ < keepFrom && !items_.empty()) {
            items_.pop_front();
            ++base_;
        }
    }

private:
    void fill(std::size_t index) {
        while (!eof_ && index >= base_ + items_.size())
            eof_ = !lexer_.scanLine(items_, arena_.get());
    }

    Lexer lexer_{std::string_view{}};
    std::deque<Token> items_;
    std::unique_ptr<TokenArena> arena_;
    std::size_t base_ = 0;
    bool eof_ = false;
};

class Compiler {
public:
    // Streams `source` line by line. `declared` lists DEFine FuNction names found
    // by the caller's counting pass.
    Compiler(std::string_view source, std::unordered_set<std::string> declared)
        : tokens_(source) {
        declaredFunctions_ = std::move(declared);
    }

    explicit Compiler(TokenList list,
                      const InstructionSequence* enclosing = nullptr)
        : tokens_(std::move(list)) {
        if (enclosing) {
            enclosingFunctions_ = enclosing->functions;
            code_.textPool = enclosing->textPool;
            arrays_ = enclosing->arrays;
            constants_ = enclosing->constants;
            for (const auto& [name, function] : enclosing->functions) {
                definitions_.emplace(name, DefinitionInfo{function.address,
                    function.function, function.parameters, function.locals,
                    std::vector<std::size_t>(function.parameters.size()),
                    function.required, function.refs});
                declaredFunctions_.insert(name);
            }
        }
        for (std::size_t i = 0; i + 2 < tokens_.eagerSize(); ++i) {
            if (tokens_[i].kind == Kind::Define && tokens_[i + 1].kind == Kind::Function &&
                tokens_[i + 2].kind == Kind::Identifier)
                declaredFunctions_.insert(tokens_[i + 2].text);
        }
    }

    InstructionSequence compile(bool tolerateUnresolvedCalls = false,
                                 bool tolerateIncompleteBlocks = false,
                                 bool tolerateUnresolvedSourceJumps = false) {
        detail::TextPoolScope textScope(code_.textPool);
        try {
            block(true);
            if (!check(Kind::End)) error(peek(), "unexpected block terminator");
        } catch (const std::runtime_error& error) {
            const std::string message = error.what();
            const bool incomplete = message.find("expected END IF") != std::string::npos ||
                message.find("expected END FOR") != std::string::npos ||
                message.find("expected END REPeat") != std::string::npos ||
                message.find("expected END DEFINE") != std::string::npos ||
                message.find("expected END SELECT") != std::string::npos ||
                message.find("SELECT requires at least one arm") != std::string::npos;
            if (!tolerateIncompleteBlocks || !incomplete || !check(Kind::End)) throw;
            return {};
        }
        resolveSourceJumps(tolerateUnresolvedSourceJumps);
        resolveDataRestores();
        resolveCalls(tolerateUnresolvedCalls);
        dropCompileOnlyMetadata();
        for (const auto& [name, definition] : definitions_) {
            code_.functions.emplace(name, detail::FunctionMetadata{
                definition.address, definition.function, definition.parameters,
                definition.locals, definition.required, definition.refs});
        }
        code_.arrays = arrays_;
        // Transfer the table: copying all include constants doubles preparation RAM.
        code_.constants = std::move(constants_);
        return std::move(code_);
    }

    // Statement-level check of a single stored line; name, jump, and block
    // resolution needs the whole program and is left to RUN.
    void checkLine() {
        detail::TextPoolScope textScope(code_.textPool);
        lineMode_ = true;
        block(true);
        if (!check(Kind::End)) error(peek(), "unexpected block terminator");
    }

    // EXEC fragments: one line of assignments, PRINT and command or procedure
    // calls (ADR-013). Blocks, jumps, definitions and declarations are rejected.
    InstructionSequence compileStatements() {
        detail::TextPoolScope textScope(code_.textPool);
        lineMode_ = true;
        bool any = false;
        while (!check(Kind::End)) {
            if (match(Kind::Colon)) continue;
            const bool allowed = check(Kind::Identifier) || check(Kind::Print) ||
                (check(Kind::BuiltinCommand) && peek().text != "EXEC" &&
                 peek().text != "KILL" && peek().text != "INPUT");
            if (!allowed)
                error(peek(), "EXEC accepts only assignments, PRINT and command or procedure calls");
            statement(false);
            any = true;
            if (!check(Kind::End) && !check(Kind::Colon))
                error(peek(), "expected end of statement");
        }
        if (!any) error(peek(), "EXEC requires a statement");
        resolveCalls(false);
        dropCompileOnlyMetadata();
        code_.functions = enclosingFunctions_;
        code_.arrays = arrays_;
        code_.constants = std::move(constants_);
        return std::move(code_);
    }

    InstructionSequence compileExpression() {
        detail::TextPoolScope textScope(code_.textPool);
        expression();
        if (!check(Kind::End)) error(peek(), "unexpected text after expression");
        resolveCalls(false);
        dropCompileOnlyMetadata();
        code_.functions = enclosingFunctions_;
        code_.arrays = arrays_;
        // Transfer the table: copying all include constants doubles preparation RAM.
        code_.constants = std::move(constants_);
        return std::move(code_);
    }

private:
    mutable TokenWindow tokens_;
    InstructionSequence code_;
    std::unordered_map<std::string, DefinitionInfo> definitions_;
    std::unordered_map<std::string, std::size_t> arrays_;
    std::unordered_map<std::string, Value> constants_;
    std::unordered_set<std::string> declaredFunctions_;
    std::unordered_map<std::string, detail::FunctionMetadata> enclosingFunctions_;
    std::unordered_map<int, SourceTarget> lineTargets_;
    std::unordered_map<std::string, SourceTarget> labels_;
    std::vector<std::size_t> controlScopes_;
    std::size_t nextControlScope_ = 1;
    std::size_t current_ = 0;
    struct LoopContext {
        std::size_t id;
        std::string name;
        std::size_t body;
        bool isFor;
        std::vector<std::size_t> nextInstructions;
        std::vector<std::size_t> exitInstructions;
        std::size_t selectDepth = 0;
    };
    std::size_t selectDepth_ = 0;
    std::vector<LoopContext> loops_;
    std::size_t nextLoopId_ = 1;
    bool inDefinition_ = false;
    bool lineMode_ = false;
    bool moduleCodeStarted_ = false;
    bool numericPrecisionDeclared_ = false;
    bool cpuFrequencyDeclared_ = false;
    int currentBasicLine_ = 0;
    std::string currentDefinitionName_;

    std::string scopedLabel(const std::string& name) const {
        return currentDefinitionName_ + "\x1f" + name;
    }
    SourceTarget currentSourceTarget(const Token& token) const {
        return {code_.size(), controlScopes_, currentDefinitionName_, token.line, token.column()};
    }
    void registerLineTarget(const Token& token) {
        const double number = token.number();
        if (!std::isfinite(number) || std::trunc(number) != number || number < 1 || number > 32767)
            error(token, "program line number must be in 1..32767");
        if (!lineTargets_.emplace(static_cast<int>(number), currentSourceTarget(token)).second)
            error(token, "duplicate program line number");
        currentBasicLine_ = static_cast<int>(number);
    }
    bool labelDeclaration() const {
        return check(Kind::Identifier) && tokens_.has(current_ + 1) &&
               tokens_[current_ + 1].kind == Kind::Colon;
    }
    void registerLabel() {
        const Token label = advance();
        advance(); // ':'
        if (!labels_.emplace(scopedLabel(label.text), currentSourceTarget(label)).second)
            error(label, "duplicate label");
    }
    void dropCompileOnlyMetadata() {
        for (Instruction& instruction : code_) instruction.dropCompileOnlyExtras();
    }
    void resolveSourceJumps(bool tolerateUnresolved) {
        for (Instruction& instruction : code_) {
            if (!instruction.sourceJump) continue;
            const SourceTarget* target = nullptr;
            if (instruction.targetIsLineNumber) {
                static const SourceTarget beginning{};
                if (instruction.sourceLineTarget() == 0) target = &beginning;
                else {
                    const auto found = lineTargets_.find(instruction.sourceLineTarget());
                    if (found != lineTargets_.end()) target = &found->second;
                }
            } else {
                const auto found = labels_.find(instruction.extra().ownerDefinition.get() + "\x1f" + instruction.name);
                if (found != labels_.end()) target = &found->second;
            }
            if (!target) {
                if (tolerateUnresolved) continue;
                error(instruction, instruction.targetIsLineNumber ?
                      "GOTO line number does not exist" : "GOTO label does not exist");
            }
            if (target->ownerDefinition != instruction.extra().ownerDefinition.get())
                error(instruction, "GOTO cannot cross a procedure or function boundary");
            if (target->scopes.size() != instruction.extra().jumpScopes.size() ||
                !std::equal(target->scopes.begin(), target->scopes.end(),
                            instruction.extra().jumpScopes.begin()))
                error(instruction, "GOTO cannot enter or leave a structured loop or SELECT block");
            instruction.target = target->address;
        }
    }
    void resolveDataRestores() {
        for (Instruction& instruction : code_) {
            if (instruction.op != Op::Restore) continue;
            if (instruction.targetIsLineNumber) {
                const bool hasNumberedData = std::any_of(code_.dataItems.begin(),
                    code_.dataItems.end(), [](const detail::DataItem& item) {
                        return item.basicLine != 0;
                    });
                if (!hasNumberedData)
                    error(instruction, "RESTORE line number requires numbered DATA lines");
                std::size_t item = 0;
                while (item < code_.dataItems.size() &&
                       (code_.dataItems[item].basicLine == 0 ||
                        code_.dataItems[item].basicLine < instruction.sourceLineTarget()))
                    ++item;
                instruction.target = item;
                continue;
            }
            if (instruction.name.empty()) continue;

            const auto label = labels_.find(
                instruction.extra().ownerDefinition.get() + "\x1f" + instruction.name);
            if (label == labels_.end())
                error(instruction, "RESTORE label does not exist");
            std::size_t item = 0;
            while (item < code_.dataItems.size() &&
                   code_.dataItems[item].address < label->second.address)
                ++item;
            instruction.target = item;
        }
    }

    std::size_t localArrayRank(const std::string& definitionName, const std::string& name) const {
        const auto definition = definitions_.find(definitionName);
        if (definition == definitions_.end()) return 0;
        const auto found = definition->second.localArrays.find(name);
        return found == definition->second.localArrays.end() ? 0 : found->second;
    }
    bool isCurrentLocalArray(const std::string& name) const {
        return localArrayRank(currentDefinitionName_, name) != 0;
    }

    bool isCurrentParameter(const std::string& name) const {
        const auto definition = definitions_.find(currentDefinitionName_);
        return definition != definitions_.end() &&
               std::find(definition->second.parameters.begin(),
                         definition->second.parameters.end(), name) !=
                   definition->second.parameters.end();
    }

    const Token& peek() const { return tokens_[current_]; }
    const Token& previous() const { return tokens_[current_ - 1]; }
    bool check(Kind kind) const { return peek().kind == kind; }
    bool match(Kind kind) {
        if (!check(kind)) return false;
        advance();
        return true;
    }
    const Token& advance() { if (!check(Kind::End)) ++current_; return previous(); }
    bool isLineNumber() const {
        return tokens_.has(current_ + 1) &&
               (tokens_[current_ + 1].kind == Kind::Trap ||
                tokens_[current_ + 1].kind == Kind::Raise ||
                tokens_[current_ + 1].kind == Kind::Print ||
                tokens_[current_ + 1].kind == Kind::At ||
                tokens_[current_ + 1].kind == Kind::Data ||
                tokens_[current_ + 1].kind == Kind::Read ||
                tokens_[current_ + 1].kind == Kind::Restore ||
                tokens_[current_ + 1].kind == Kind::Stop ||
                tokens_[current_ + 1].kind == Kind::If ||
                tokens_[current_ + 1].kind == Kind::Else ||
                tokens_[current_ + 1].kind == Kind::Const ||
                tokens_[current_ + 1].kind == Kind::Option ||
                tokens_[current_ + 1].kind == Kind::EndKeyword ||
                tokens_[current_ + 1].kind == Kind::For ||
                tokens_[current_ + 1].kind == Kind::Next ||
                tokens_[current_ + 1].kind == Kind::Repeat ||
                tokens_[current_ + 1].kind == Kind::Exit ||
                tokens_[current_ + 1].kind == Kind::Define ||
                tokens_[current_ + 1].kind == Kind::Dim ||
                tokens_[current_ + 1].kind == Kind::Select ||
                tokens_[current_ + 1].kind == Kind::Equal ||
                tokens_[current_ + 1].kind == Kind::Local ||
                tokens_[current_ + 1].kind == Kind::Go ||
                tokens_[current_ + 1].kind == Kind::Goto ||
                tokens_[current_ + 1].kind == Kind::BuiltinCommand ||
                (tokens_[current_ + 1].kind == Kind::BuiltinFunction &&
                 tokens_[current_ + 1].text == "TASK") ||
                tokens_[current_ + 1].kind == Kind::Return ||
                tokens_[current_ + 1].kind == Kind::Newline ||
                tokens_[current_ + 1].kind == Kind::End ||
                tokens_[current_ + 1].kind == Kind::Identifier);
    }
    // Names a keyword used where a name is required instead of a bare "expected ...".
    [[noreturn]] void nameError(const char* expected) const {
        const Token& token = peek();
        const std::string text(token.text);
        if (token.kind != Kind::Number && token.kind != Kind::String && !text.empty() &&
            std::isalpha(static_cast<unsigned char>(text[0]))) {
            const std::string message = "'" + text + "' is a reserved word and cannot be used as a name (" +
                                        expected + ")";
            error(token, message.c_str());
        }
        error(token, expected);
    }
    [[noreturn]] void error(const Token& token, const char* message) const {
        throw runtime::Error(runtime::ErrorCode::Syntax,
            "line " + std::to_string(currentBasicLine_ != 0 ? currentBasicLine_ : token.line) + ", column " +
            std::to_string(token.column()) + ": " + message);
    }
    [[noreturn]] void error(const Instruction& instruction, const char* message) const {
        throw runtime::Error(runtime::ErrorCode::Syntax,
            "line " + std::to_string(instruction.basicLine != 0 ? instruction.basicLine : instruction.line) + ", column " +
            std::to_string(instruction.column) + ": " + message);
    }
    void emit(Op op, const Token& token, Value value = 0.0, std::string name = {},
              PrintSeparator separator = PrintSeparator::None) {
        Instruction instruction{op, 0.0, std::move(name), token.line, token.column(), separator};
        if (const auto* text = std::get_if<std::string>(&value)) {
            instruction.name = *text;
            instruction.textLiteral = true;
        } else {
            instruction.setLiteral(std::get<double>(value));
        }
        code_.push_back(std::move(instruction));
    }
    void resolveCalls(bool tolerateUnresolvedCalls) {
        relinkArraySlices();
        std::unordered_map<std::string,
            std::pair<std::shared_ptr<const std::vector<std::string>>,
                      std::shared_ptr<const std::vector<std::string>>>> sharedNames;
        for (Instruction& instruction : code_) {
            if (instruction.op != Op::Call) continue;
            if (isBuiltinName(instruction.name) &&
                !(instruction.name == "BRIGHTNESS" && !instruction.expectsValue)) {
                const auto [arguments, returnsValue] = builtinSignature(instruction);
                if (instruction.channelArgument && instruction.argCount() == 0)
                    error(instruction, "channel selector is missing");
                const std::size_t passedArguments = instruction.argCount() -
                    static_cast<std::size_t>(instruction.channelArgument) -
                    instruction.optionCount();
                if (instruction.name == "INKEY" || instruction.name == "INKEY$") {
                    if (passedArguments > 1) error(instruction, "INKEY expects zero or one timeout");
                } else if (instruction.name == "FREE") {
                    if (passedArguments > 1)
                        error(instruction, "FREE accepts zero or one selector (0, 1, or 2)");
                } else if (instruction.name == "EOF") {
                    if (passedArguments > 1)
                        error(instruction, "EOF expects zero arguments or one channel");
                } else if (instruction.name == "RND") {
                    if (passedArguments > 2)
                        error(instruction, "RND expects zero, one, or two arguments");
                } else if (instruction.name == "GETCHANNEL") {
                    if (passedArguments < 1 || passedArguments > 2)
                        error(instruction, "GETCHANNEL expects one or two arguments");
                } else if (instruction.name == "GETTASK") {
                    if (passedArguments < 1 || passedArguments > 2)
                        error(instruction, "GETTASK expects one or two arguments");
                } else if (instruction.name == "OPEN") {
                    if (passedArguments < 1 || passedArguments > 20)
                        error(instruction, "OPEN expects a device and up to nineteen parameters");
                } else if (instruction.name == "IN") {
                    if (passedArguments < 1 || passedArguments > 2)
                        error(instruction, "IN expects a channel and optional register");
                } else if (instruction.name == "IOREAD" || instruction.name == "IOWRITE") {
                    if (passedArguments != 2 && passedArguments != 3)
                        error(instruction, "IOREAD/IOWRITE expects a channel, optional register, and buffer");
                } else if (instruction.name == "POKE") {
                    if (passedArguments < 2)
                        error(instruction, "POKE expects an address and one or more byte values");
                } else if (instruction.name == "OUT") {
                    if (passedArguments != 2 && passedArguments != 3)
                        error(instruction, "OUT expects a channel and value, optionally with a register");
                } else if (instruction.name == "XFER") {
                    if (!instruction.channelArgument || passedArguments != 4)
                        error(instruction, "XFER expects #channel, tx address/length, and rx address/length");
                } else if (instruction.name == "TASK") {
                    if (passedArguments < 1 || passedArguments > 3)
                        error(instruction, "TASK expects a filename, optional flags and optional argument string");
                } else if (instruction.name == "TASKVIEW") {
                    if (passedArguments != 5 && passedArguments != 7)
                        error(instruction, "TASKVIEW expects task ID, origin X/Y, canvas width/height, and optional offset X/Y");
                } else if (instruction.name == "MENABLE") {
                    if (passedArguments != 3)
                        error(instruction, "MENABLE expects menu handle, command ID, and enabled flag");
                } else if (instruction.name == "DINIT") {
                    if (passedArguments > 2)
                        error(instruction, "DINIT expects an optional title and options mask");
                } else if (instruction.name == "IPRINT") {
                    if (passedArguments < 1 || passedArguments > 3)
                        error(instruction, "IPRINT expects text, optional duration, and optional position");
                } else if (instruction.name == "BUSY") {
                    if (passedArguments > 2)
                        error(instruction, "BUSY expects text and an optional position, or OFF");
                } else if (instruction.name == "INSTR") {
                    if (passedArguments < 2 || passedArguments > 3)
                        error(instruction, "INSTR expects a string, a substring, and optional start");
                } else if (instruction.name == "MID$") {
                    if (passedArguments < 2 || passedArguments > 3)
                        error(instruction, "MID$ expects a string, start, and optional length");
                } else if (instruction.name == "GUPDATE") {
                    if (passedArguments > 2)
                        error(instruction, "GUPDATE accepts a mode or SKIP and a frame count");
                } else if (instruction.name == "MODE") {
                    if ((instruction.expectsValue && passedArguments != 1) ||
                        (!instruction.expectsValue &&
                         (passedArguments < 1 || passedArguments > 2)))
                        error(instruction, instruction.expectsValue ?
                            "MODE query expects one selector" :
                            "MODE expects a mode ID and optional options");
                } else if (instruction.name == "RECT") {
                    if (passedArguments < 4 || passedArguments > 5)
                        error(instruction, "RECT expects x, y, width, height, and optional fill flag");
                } else if (instruction.name == "GCOPY") {
                    if (passedArguments < 6 || passedArguments > 8)
                        error(instruction,
                            "GCOPY expects sx, sy, width, height, dx, dy, and optional op and fill flag");
                } else if (instruction.name == "CIRCLE") {
                    if (passedArguments < 3 || passedArguments > 4)
                        error(instruction, "CIRCLE expects x, y, radius, and optional fill flag");
                } else if (instruction.name == "LINE") {
                    if (passedArguments != 2 && passedArguments != 4)
                        error(instruction,
                            "LINE expects x,y, optional TO x,y, or four coordinates");
                } else if (instruction.name == "PALETTE") {
                    if (passedArguments < 2)
                        error(instruction, "PALETTE expects a start index and at least one RGB color");
                } else if (instruction.name == "PALROT") {
                    if (passedArguments != 3)
                        error(instruction, "PALROT expects start, count, and signed steps");
                } else if (instruction.name == "PALSHIFT") {
                    if (passedArguments != 4)
                        error(instruction, "PALSHIFT expects start, count, direction, and RGB color");
                } else if (instruction.name == "PALFADE") {
                    if (passedArguments != 4)
                        error(instruction, "PALFADE expects start, count, target RGB, and amount");
                } else if (instruction.name == "IMAGEPALETTE") {
                    if (instruction.expectsValue ? passedArguments != 2 :
                            (passedArguments < 1 || passedArguments > 3))
                        error(instruction, instruction.expectsValue ?
                            "IMAGEPALETTE() expects an image handle and a colour index" :
                            "IMAGEPALETTE expects an image handle and optional first index and count");
                } else if (instruction.name == "BLIT" || instruction.name == "BLITRECT") {
                    const auto& options = instruction.extra().parameters;
                    const std::size_t extras = (!options.empty() && options[0] == "MASK") +
                        (options.size() > 1);
                    const std::size_t base = instruction.name == "BLIT" ? 3 : 7;
                    if (passedArguments < base + extras || passedArguments > base + 1 + extras)
                        error(instruction, instruction.name == "BLIT" ?
                            "BLIT expects [MASK mask,] image handle, x, y, optional transparent index and optional FLIP n" :
                            "BLITRECT expects [MASK mask,] image handle, source x, y, width, height, destination x, y, optional transparent index and optional FLIP n");
                } else if (instruction.name == "CLONEIMAGE") {
                    if (passedArguments != 1) error(instruction, "CLONEIMAGE expects an image handle");
                } else if (instruction.name == "NEWIMAGE") {
                    if (passedArguments != 2 && passedArguments != 3)
                        error(instruction, "NEWIMAGE expects width, height and optional fill index");
                } else if (instruction.name == "GGRAB") {
                    if (passedArguments != 4 && passedArguments != 5)
                        error(instruction, "GGRAB expects x, y, width, height and optional image");
                } else if (instruction.name == "CLS") {
                    if (passedArguments != 0 && passedArguments != 2)
                        error(instruction, "CLS expects no colors or ink and paper colors");
                } else if (instruction.name != "IN" && instruction.name != "IOREAD" &&
                           instruction.name != "IOWRITE" && instruction.name != "POKE" &&
                           instruction.name != "OUT" && instruction.name != "XFER" &&
                           instruction.name != "EOF" &&
                           instruction.name != "TASKVIEW" && instruction.name != "DINIT" &&
                           instruction.name != "IPRINT" && instruction.name != "BUSY" &&
                           instruction.name != "PALETTE" &&
                           instruction.name != "PALROT" &&
                           instruction.name != "PALSHIFT" &&
                           instruction.name != "PALFADE" &&
                           instruction.name != "BLIT" && instruction.name != "BLITRECT" &&
                           instruction.name != "SAVESCREEN" &&
                           instruction.name != "IMAGEPALETTE" &&
                           instruction.name != "LINE" &&
                           instruction.name != "MODE" &&
                           passedArguments != arguments) {
                    error(instruction, "incorrect argument count");
                }
                if (instruction.expectsValue != returnsValue)
                    error(instruction, "built-in used in the wrong context");
                instruction.builtin = true;
                continue;
            }
            if (instruction.channelArgument)
                error(instruction, "channel selectors are only valid on built-in output commands");
            const auto found = definitions_.find(instruction.name);
            if (found == definitions_.end()) {
                if (instruction.expectsValue && !instruction.extra().ownerDefinition.empty()) {
                    const std::size_t rank =
                        localArrayRank(instruction.extra().ownerDefinition.get(), instruction.name);
                    if (rank != 0) {
                        if (instruction.argCount() != rank) error(instruction, "incorrect array rank");
                        instruction.op = Op::ArrayGet;
                        instruction.rank = rank;
                        continue;
                    }
                }
                const auto array = arrays_.find(instruction.name);
                if (instruction.expectsValue && array != arrays_.end()) {
                    if (instruction.argCount() != array->second)
                        error(instruction, "incorrect array rank");
                    instruction.op = Op::ArrayGet;
                    instruction.rank = array->second;
                    continue;
                }
                if (!instruction.expectsValue && isFileVerb(instruction.name)) {
                    instruction.name = uppercaseAscii(instruction.name);
                    instruction.builtin = true;
                    continue;
                }
                const int soft = instruction.expectsValue ? -1 : softCommandArguments(instruction.name);
                if (soft >= 0) {
                    if (instruction.argCount() != static_cast<std::size_t>(soft) &&
                        !(soft == 1 && instruction.argCount() == 2 &&
                          uppercaseAscii(instruction.name) == "DEFAULTS"))
                        error(instruction, "incorrect argument count");
                    instruction.name = uppercaseAscii(instruction.name);
                    instruction.builtin = true;
                    continue;
                }
                if (tolerateUnresolvedCalls) continue;
                if (!instruction.extra().ownerDefinition.empty()) {
                    const auto owner = definitions_.find(instruction.extra().ownerDefinition.get());
                    if (owner != definitions_.end() &&
                        std::find(owner->second.parameters.begin(), owner->second.parameters.end(),
                                  instruction.name) != owner->second.parameters.end())
                        continue;
                }
                error(instruction, "undefined procedure or function");
            }
            const DefinitionInfo& definition = found->second;
            if (instruction.expectsValue != definition.function)
                error(instruction, "procedure/function used in the wrong context");
            if (instruction.argCount() < definition.required ||
                instruction.argCount() > definition.parameters.size())
                error(instruction, "incorrect argument count");
            instruction.target = definition.address;
            auto& shared = sharedNames[instruction.name.str()];
            if (!shared.first) {
                shared.first = std::make_shared<const std::vector<std::string>>(definition.parameters);
                shared.second = std::make_shared<const std::vector<std::string>>(definition.locals);
            }
            // Calls to one procedure share a single copy of its name lists.
            if (!definition.parameters.empty())
                instruction.mutableExtra().parameters = detail::SharedNames(shared.first);
            if (!definition.locals.empty())
                instruction.mutableExtra().localNames = detail::SharedNames(shared.second);
            for (std::size_t i = 0; i < definition.refs.size() && i < instruction.argCount(); ++i) {
                if (!definition.refs[i]) continue;
                const auto& candidates = instruction.extra().arrayArgumentCandidates;
                const auto argument = std::find_if(candidates.begin(), candidates.end(),
                    [&](const ArrayArgumentCandidate& candidate) { return candidate.parameterIndex == i; });
                if (argument == candidates.end() || code_[argument->loadInstruction].op != Op::Load ||
                    arrays_.find(argument->name) != arrays_.end() ||
                    (!instruction.extra().ownerDefinition.empty() &&
                     localArrayRank(instruction.extra().ownerDefinition.get(), argument->name) != 0))
                    error(instruction, "REF parameter requires a scalar variable argument");
                const std::string& parameter = definition.parameters[i];
                const auto suffix = [](const std::string& name) {
                    return !name.empty() && (name.back() == '$' || name.back() == '%') ? name.back() : ' ';
                };
                if (suffix(parameter) != suffix(argument->name))
                    error(instruction, "REF argument type does not match parameter");
                code_[argument->loadInstruction].op = Op::PushVarRef;
            }
            for (const ArrayArgumentCandidate& argument : instruction.extra().arrayArgumentCandidates) {
                if (code_[argument.loadInstruction].op == Op::PushArrayView) {
                    std::size_t& viewRank =
                        definitions_[instruction.name].parameterArrayRanks[argument.parameterIndex];
                    if (viewRank != 0 && viewRank != 1)
                        error(instruction, "array parameter is called with inconsistent ranks");
                    viewRank = 1;
                    continue;
                }
                std::size_t argumentRank = 0;
                if (!instruction.extra().ownerDefinition.empty())
                    argumentRank = localArrayRank(instruction.extra().ownerDefinition.get(), argument.name);
                if (argumentRank == 0) {
                    const auto array = arrays_.find(argument.name);
                    if (array == arrays_.end()) continue;
                    argumentRank = array->second;
                }
                if (code_[argument.loadInstruction].op != Op::Load) continue;
                std::size_t& parameterRank =
                    definitions_[instruction.name].parameterArrayRanks[argument.parameterIndex];
                if (parameterRank != 0 && parameterRank != argumentRank)
                    error(instruction, "array parameter is called with inconsistent ranks");
                parameterRank = argumentRank;
                code_[argument.loadInstruction].op = Op::PushArrayRef;
            }
        }
        bool propagated = true;
        while (propagated) {
            propagated = false;
            for (Instruction& instruction : code_) {
                if (instruction.op != Op::Call || instruction.extra().ownerDefinition.empty()) continue;
                const auto caller = definitions_.find(instruction.extra().ownerDefinition.get());
                const auto callee = definitions_.find(instruction.name);
                if (caller == definitions_.end() || callee == definitions_.end()) continue;
                for (const ArrayArgumentCandidate& argument : instruction.extra().arrayArgumentCandidates) {
                    if (code_[argument.loadInstruction].op == Op::PushArrayView) continue;
                    const auto parameter = std::find(caller->second.parameters.begin(),
                                                     caller->second.parameters.end(), argument.name);
                    std::size_t rank = 0;
                    if (parameter != caller->second.parameters.end())
                        rank = caller->second.parameterArrayRanks[static_cast<std::size_t>(
                            parameter - caller->second.parameters.begin())];
                    else
                        rank = localArrayRank(instruction.extra().ownerDefinition.get(), argument.name);
                    if (rank == 0) continue;
                    std::size_t& targetRank =
                        definitions_[instruction.name].parameterArrayRanks[argument.parameterIndex];
                    if (targetRank != 0 && targetRank != rank)
                        error(instruction, "array parameter is called with inconsistent ranks");
                    if (targetRank == 0) {
                        targetRank = rank;
                        propagated = true;
                    }
                    code_[argument.loadInstruction].op = Op::PushArrayRef;
                }
            }
        }
        for (const Instruction& instruction : code_) {
            if (instruction.op != Op::Call) continue;
            const auto callee = definitions_.find(instruction.name);
            if (callee == definitions_.end()) continue;
            for (std::size_t i = 0; i < callee->second.parameterArrayRanks.size(); ++i) {
                if (callee->second.parameterArrayRanks[i] == 0) continue;
                const auto argument = std::find_if(instruction.extra().arrayArgumentCandidates.begin(),
                    instruction.extra().arrayArgumentCandidates.end(),
                    [&](const ArrayArgumentCandidate& candidate) {
                        return candidate.parameterIndex == i;
                    });
                if (argument == instruction.extra().arrayArgumentCandidates.end() ||
                    (code_[argument->loadInstruction].op != Op::PushArrayRef &&
                     code_[argument->loadInstruction].op != Op::PushArrayView))
                    error(instruction, "array argument required for array parameter");
            }
        }
        for (Instruction& instruction : code_) {
            if (instruction.op == Op::Call && !instruction.extra().ownerDefinition.empty()) {
                const auto owner = definitions_.find(instruction.extra().ownerDefinition.get());
                if (owner != definitions_.end()) {
                    const auto parameter = std::find(owner->second.parameters.begin(),
                                                     owner->second.parameters.end(), instruction.name);
                    if (parameter != owner->second.parameters.end()) {
                        const std::size_t index = static_cast<std::size_t>(
                            parameter - owner->second.parameters.begin());
                        const std::size_t rank = owner->second.parameterArrayRanks[index];
                        if (rank == 0) error(instruction, "array parameter has no array argument");
                        if (instruction.argCount() != rank)
                            throw std::runtime_error("line " + std::to_string(instruction.line) +
                                ", column " + std::to_string(instruction.column) +
                                ": incorrect array rank (indexes " +
                                std::to_string(instruction.argCount()) + ", rank " +
                                std::to_string(rank) + ")");
                        instruction.op = Op::ArrayGet;
                        instruction.rank = rank;
                        continue;
                    }
                }
            }
            if (instruction.op == Op::ArraySet && !instruction.extra().ownerDefinition.empty()) {
                const auto owner = definitions_.find(instruction.extra().ownerDefinition.get());
                if (owner != definitions_.end()) {
                    const auto parameter = std::find(owner->second.parameters.begin(),
                                                     owner->second.parameters.end(), instruction.name);
                    const auto localRank = owner->second.localArrays.find(instruction.name);
                    if (localRank != owner->second.localArrays.end()) {
                        instruction.rank = localRank->second;
                    } else if (parameter != owner->second.parameters.end()) {
                        const std::size_t index = static_cast<std::size_t>(
                            parameter - owner->second.parameters.begin());
                        instruction.rank = owner->second.parameterArrayRanks[index];
                        if (instruction.rank == 0)
                            error(instruction, "array parameter has no array argument");
                    }
                }
            }
        }
    }
    void block(bool moduleScope = false) {
        while (!check(Kind::End) && !check(Kind::Else) && !check(Kind::EndKeyword)) {
            tokens_.release(current_ == 0 ? 0 : current_ - 1);
            if (match(Kind::Newline) || match(Kind::Colon)) continue;
            if (check(Kind::Number) && isLineNumber()) {
                const Token lineNumber = advance();
                registerLineTarget(lineNumber);
                if (check(Kind::Newline) || check(Kind::Colon) || check(Kind::End) ||
                    check(Kind::Else) || check(Kind::EndKeyword)) continue;
            }
            if (labelDeclaration()) {
                registerLabel();
                if (check(Kind::Newline) || check(Kind::Colon) || check(Kind::End) ||
                    check(Kind::Else) || check(Kind::EndKeyword)) continue;
            }
            // Definitions (e.g. from an INCLUDE) do not end the CONST/OPTION preamble.
            const bool moduleDeclaration = moduleScope &&
                (check(Kind::Const) || check(Kind::Option) || check(Kind::Define));
            statement(moduleScope);
            if (moduleScope && !moduleDeclaration) moduleCodeStarted_ = true;
            if (!check(Kind::End) && !check(Kind::Newline) && !check(Kind::Colon) &&
                !check(Kind::Else) && !check(Kind::EndKeyword))
                error(peek(), "expected end of statement");
        }
    }
    void requireLineBreak() {
        if (!match(Kind::Newline) && !match(Kind::Colon))
            error(peek(), "expected end of line after block IF");
        while (match(Kind::Newline) || match(Kind::Colon)) {}
    }
    // Single-line IF body: statements to the end of the line or ELSE.
    void inlineStatements() {
        while (!check(Kind::Newline) && !check(Kind::End) && !check(Kind::Else)) {
            if (match(Kind::Colon)) continue;
            statement(false);
            if (!check(Kind::End) && !check(Kind::Newline) && !check(Kind::Colon) &&
                !check(Kind::Else))
                error(peek(), "expected end of statement");
        }
    }
    void blockIf() {
        const Token keyword = advance();
        expression();
        if (!match(Kind::Then)) error(peek(), "expected THEN");
        const std::size_t branch = code_.size();
        emit(Op::JumpIfFalse, keyword);
        if (!check(Kind::Newline) && !check(Kind::Colon) && !check(Kind::End)) {
            inlineStatements();
            if (match(Kind::Else)) {
                const Token elseToken = previous();
                const std::size_t skipElse = code_.size();
                emit(Op::Jump, elseToken);
                code_[branch].target = code_.size();
                inlineStatements();
                code_[skipElse].target = code_.size();
            } else {
                code_[branch].target = code_.size();
            }
            return;
        }
        requireLineBreak();
        block();
        if (match(Kind::Else)) {
            const Token elseToken = previous();
            const std::size_t skipElse = code_.size();
            emit(Op::Jump, elseToken);
            code_[branch].target = code_.size();
            if (check(Kind::If)) {
                blockIf();
            } else {
                requireLineBreak();
                block();
            }
            code_[skipElse].target = code_.size();
        } else {
            code_[branch].target = code_.size();
        }
        while (match(Kind::Newline) || match(Kind::Colon)) {}
        if (!match(Kind::EndKeyword)) error(peek(), "expected END IF");
        if (!match(Kind::If)) error(peek(), "expected IF after END");
        if (!check(Kind::Newline) && !check(Kind::Colon) && !check(Kind::End))
            error(peek(), "expected end of statement");
    }
    LoopContext& findLoop(const Token& nameToken) {
        for (auto loop = loops_.rbegin(); loop != loops_.rend(); ++loop)
            if (loop->name == nameToken.text) return *loop;
        error(nameToken, "loop name does not identify an open loop");
    }
    void emitForNext(const Token& keyword, const Token& nameToken, bool explicitNext = false) {
        LoopContext& loop = findLoop(nameToken);
        if (!loop.isFor) {
            Instruction instruction{Op::LoopNext, 0.0, std::string(nameToken.text), keyword.line, keyword.column()};
            instruction.target = loop.body;
            instruction.setLoopId(loop.id);
            instruction.rank = loop.selectDepth;
            code_.push_back(std::move(instruction));
            loop.nextInstructions.push_back(code_.size() - 1);
            return;
        }
        Instruction instruction{Op::ForNext, 0.0, std::string(nameToken.text), keyword.line, keyword.column()};
        instruction.target = loop.body;
        instruction.setLoopId(loop.id);
        instruction.rank = loop.selectDepth;
        instruction.explicitNext = explicitNext;
        code_.push_back(std::move(instruction));
        loop.nextInstructions.push_back(code_.size() - 1);
    }
    void emitExit(const Token& keyword, const Token& nameToken) {
        LoopContext& loop = findLoop(nameToken);
        Instruction instruction{Op::ExitLoop, 0.0, std::string(nameToken.text), keyword.line, keyword.column()};
        instruction.setLoopId(loop.id);
        instruction.rank = loop.selectDepth;
        code_.push_back(std::move(instruction));
        loop.exitInstructions.push_back(code_.size() - 1);
    }
    // `name(a TO b)` as a call argument passes a window onto a one-dimensional
    // array. Numeric parameters are accepted because string slices need `$`.
    bool arrayViewArgumentAhead() {
        if (!check(Kind::Identifier) || !tokens_.has(current_ + 1) ||
            tokens_[current_ + 1].kind != Kind::LeftParen)
            return false;
        const std::string& name = peek().text;
        const bool numericParameter = isCurrentParameter(name) && name.back() != '$';
        if (arrays_.find(name) == arrays_.end() && !isCurrentLocalArray(name) && !numericParameter)
            return false;
        int depth = 0;
        bool sawTo = false;
        for (std::size_t i = current_ + 1; tokens_.has(i); ++i) {
            const Kind kind = tokens_[i].kind;
            if (kind == Kind::LeftParen) {
                ++depth;
            } else if (kind == Kind::RightParen) {
                if (--depth != 0) continue;
                if (!sawTo || !tokens_.has(i + 1)) return false;
                const Kind next = tokens_[i + 1].kind;
                return next == Kind::Comma || next == Kind::RightParen ||
                       commandArgumentTerminatorAt(i + 1);
            } else if (depth == 1 && kind == Kind::To) {
                sawTo = true;
            } else if (kind == Kind::Newline || kind == Kind::End) {
                return false;
            }
        }
        return false;
    }
    std::string arrayViewArgument() {
        const Token name = advance();
        const Token open = advance();
        if (arrays_.count(name.text) && !isCurrentLocalArray(name.text) &&
            arrays_.at(name.text) != 1)
            error(name, "array view requires a one-dimensional array");
        if (isCurrentLocalArray(name.text) && localArrayRank(currentDefinitionName_, name.text) != 1)
            error(name, "array view requires a one-dimensional array");
        expression();
        if (!match(Kind::To)) error(peek(), "expected TO in array view");
        expression();
        if (!match(Kind::RightParen)) error(peek(), "expected ')' after array view");
        code_.push_back(Instruction{Op::PushArrayView, 0.0, std::string(name.text), open.line, open.column()});
        return std::string(name.text);
    }
    std::size_t callArguments(std::vector<ArrayArgumentCandidate>* arrayCandidates = nullptr) {
        if (!match(Kind::LeftParen)) error(peek(), "expected '(' before arguments");
        std::size_t count = 0;
        if (!check(Kind::RightParen)) {
            do {
                if (arrayViewArgumentAhead()) {
                    const std::string viewName = arrayViewArgument();
                    if (arrayCandidates) arrayCandidates->push_back({count, viewName, code_.size() - 1});
                    ++count;
                    continue;
                }
                const bool bareName = check(Kind::Identifier) && tokens_.has(current_ + 1) &&
                    (tokens_[current_ + 1].kind == Kind::Comma ||
                     tokens_[current_ + 1].kind == Kind::RightParen);
                const std::string candidateName = bareName ? peek().text : std::string{};
                const std::size_t expressionStart = code_.size();
                expression();
                if (arrayCandidates && bareName)
                    arrayCandidates->push_back({count, candidateName, expressionStart});
                ++count;
            } while (match(Kind::Comma));
        }
        if (!match(Kind::RightParen)) error(peek(), "expected ')' after arguments");
        return count;
    }
    bool commandArgumentTerminator() const {
        return check(Kind::Newline) || check(Kind::Colon) || check(Kind::End) ||
               check(Kind::EndKeyword);
    }
    std::size_t commandArguments(std::vector<ArrayArgumentCandidate>* arrayCandidates = nullptr) {
        std::size_t count = 0;
        if (commandArgumentTerminator()) return count;
        while (true) {
            if (arrayViewArgumentAhead()) {
                const std::string viewName = arrayViewArgument();
                if (arrayCandidates) arrayCandidates->push_back({count, viewName, code_.size() - 1});
                ++count;
                if (!match(Kind::Comma)) break;
                if (commandArgumentTerminator()) error(peek(), "expected argument after ','");
                continue;
            }
            const bool bareName = check(Kind::Identifier) && tokens_.has(current_ + 1) &&
                (tokens_[current_ + 1].kind == Kind::Comma ||
                 commandArgumentTerminatorAt(current_ + 1));
            const std::string candidateName = bareName ? peek().text : std::string{};
            const std::size_t expressionStart = code_.size();
            expression();
            if (arrayCandidates && bareName)
                arrayCandidates->push_back({count, candidateName, expressionStart});
            ++count;
            if (!match(Kind::Comma)) break;
            if (commandArgumentTerminator()) error(peek(), "expected argument after ','");
        }
        return count;
    }
    bool commandArgumentTerminatorAt(std::size_t index) const {
        const Kind kind = tokens_[index].kind;
        return kind == Kind::Newline || kind == Kind::Colon || kind == Kind::End ||
               kind == Kind::EndKeyword;
    }
    void emitCall(const Token& name, std::size_t arguments, bool expectsValue,
                  std::vector<ArrayArgumentCandidate> arrayCandidates = {},
                  bool channelArgument = false) {
        Instruction instruction{Op::Call, 0.0, std::string(name.text), name.line, name.column()};
        instruction.setArgCount(arguments + static_cast<std::size_t>(channelArgument));
        instruction.channelArgument = channelArgument;
        instruction.expectsValue = expectsValue;
        if (!arrayCandidates.empty() || !currentDefinitionName_.empty()) {
            instruction.mutableExtra().arrayArgumentCandidates = std::move(arrayCandidates);
            instruction.mutableExtra().ownerDefinition = currentDefinitionName_;
        }
        code_.push_back(std::move(instruction));
    }
    bool userDefinesProcedure(const std::string& name) const {
        return definitions_.find(name) != definitions_.end() ||
               definitions_.find(uppercaseAscii(name)) != definitions_.end();
    }
    void rejectKeyConstantName(const Token& name) {
        double ignored = 0.0;
        if (builtinKeyConstant(std::string_view(name.text), ignored) &&
            constants_.find(name.text) == constants_.end())
            error(name, "name is a reserved built-in key constant");
    }
    // `name(...) =` before the DIM is seen (definitions precede DIM): an array store.
    bool assignsToUndeclaredArray() const {
        if (definitions_.find(peek().text) != definitions_.end() || isBuiltinName(peek().text) ||
            declaredFunctions_.find(peek().text) != declaredFunctions_.end())
            return false;
        std::size_t i = current_ + 2;
        for (int depth = 1; tokens_.has(i); ++i) {
            const Kind kind = tokens_[i].kind;
            if (kind == Kind::End || kind == Kind::Newline) return false;
            if (kind == Kind::LeftParen) ++depth;
            if (kind == Kind::RightParen && --depth == 0) break;
        }
        return tokens_.has(i + 1) && tokens_[i + 1].kind == Kind::Equal;
    }
    void blockDim() {
        const Token keyword = advance();
        do {
            if (!check(Kind::Identifier)) nameError("expected array name after DIM");
            const Token name = advance();
            rejectKeyConstantName(name);
            if (constants_.find(name.text) != constants_.end())
                error(name, "cannot dimension a constant");
            if (arrays_.find(name.text) != arrays_.end()) error(name, "array is already dimensioned");
            const std::size_t rank = callArguments();
            if (rank == 0) error(name, "array needs at least one dimension");
            arrays_[name.text] = rank;
            Instruction instruction{Op::DimArray, 0.0, std::string(name.text), keyword.line, keyword.column()};
            instruction.rank = rank;
            code_.push_back(std::move(instruction));
        } while (match(Kind::Comma));
    }
    void selectArm() {
        while (!check(Kind::End) && !check(Kind::EndKeyword) && !check(Kind::Equal) &&
               !(check(Kind::Number) && isLineNumber() && tokens_.has(current_ + 1) &&
                 tokens_[current_ + 1].kind == Kind::Equal)) {
            if (match(Kind::Newline) || match(Kind::Colon)) continue;
            if (check(Kind::Number) && isLineNumber()) {
                const Token lineNumber = advance();
                registerLineTarget(lineNumber);
                if (check(Kind::Newline) || check(Kind::Colon) || check(Kind::End) ||
                    check(Kind::EndKeyword)) continue;
            }
            if (labelDeclaration()) {
                registerLabel();
                if (check(Kind::Newline) || check(Kind::Colon) || check(Kind::End)) continue;
            }
            statement();
            if (!check(Kind::End) && !check(Kind::Newline) && !check(Kind::Colon) &&
                !check(Kind::EndKeyword) && !check(Kind::Equal))
                error(peek(), "expected end of SELECT arm statement");
        }
    }
    void blockSelect() {
        const Token keyword = advance();
        if (!match(Kind::On)) error(peek(), "expected ON after SELECT");
        expression();
        Instruction begin{Op::SelectBegin, 0.0, {}, keyword.line, keyword.column()};
        code_.push_back(std::move(begin));
        controlScopes_.push_back(nextControlScope_++);
        ++selectDepth_;
        if (!match(Kind::Newline)) error(peek(), "expected end of line after SELECT ON");
        while (match(Kind::Newline)) {}

        std::vector<std::size_t> endJumps;
        bool hasRemainder = false;
        std::size_t remainderFalseJump = std::numeric_limits<std::size_t>::max();
        std::size_t armCount = 0;
        while (check(Kind::Equal) ||
               (check(Kind::Number) && isLineNumber() && tokens_.has(current_ + 1) &&
                tokens_[current_ + 1].kind == Kind::Equal)) {
            if (hasRemainder) error(peek(), "REMAINDER must be the final SELECT arm");
            if (check(Kind::Number) && isLineNumber()) advance();
            const Token armToken = peek();
            if (!match(Kind::Equal)) error(peek(), "expected '=' at SELECT arm");
            ++armCount;
            std::size_t falseJump = code_.size();
            if (match(Kind::Remainder)) {
                hasRemainder = true;
                Instruction remainder{Op::SelectRemainder, 0.0, {}, armToken.line, armToken.column()};
                code_.push_back(std::move(remainder));
                falseJump = code_.size();
                emit(Op::JumpIfFalse, armToken);
                remainderFalseJump = code_.size() - 1;
            } else {
                std::vector<SelectItemSpec> items;
                while (true) {
                    expression();
                    SelectItemSpec item;
                    if (match(Kind::To)) {
                        item.hasEnd = true;
                        expression();
                    }
                    items.push_back(item);
                    if (!match(Kind::Comma)) break;
                }
                Instruction compare{Op::SelectMatch, 0.0, {}, armToken.line, armToken.column()};
                compare.mutableExtra().selectItems = std::move(items);
                code_.push_back(std::move(compare));
                falseJump = code_.size();
                emit(Op::JumpIfFalse, armToken);
            }
            selectArm();
            Instruction skip{Op::Jump, 0.0, {}, armToken.line, armToken.column()};
            code_.push_back(std::move(skip));
            endJumps.push_back(code_.size() - 1);
            if (falseJump != code_.size() - 1 && !hasRemainder)
                code_[falseJump].target = code_.size();
            while (match(Kind::Newline) || match(Kind::Colon)) {}
        }
        if (armCount == 0) error(peek(), "SELECT requires at least one arm");
        if (!match(Kind::EndKeyword)) error(peek(), "expected END SELECT");
        if (!match(Kind::Select)) error(peek(), "expected SELECT after END");
        const std::size_t selectEnd = code_.size();
        Instruction finish{Op::SelectEnd, 0.0, {}, keyword.line, keyword.column()};
        code_.push_back(std::move(finish));
        if (remainderFalseJump != std::numeric_limits<std::size_t>::max())
            code_[remainderFalseJump].target = selectEnd;
        for (const std::size_t jump : endJumps) code_[jump].target = selectEnd;
        controlScopes_.pop_back();
        --selectDepth_;
        if (!check(Kind::Newline) && !check(Kind::Colon) && !check(Kind::End))
            error(peek(), "expected end of statement");
    }
    void blockDefinition() {
        if (inDefinition_) error(peek(), "nested definitions are not supported");
        const Token defineKeyword = advance();
        bool isFunction = false;
        if (match(Kind::Procedure)) {
            isFunction = false;
        } else if (match(Kind::Function)) {
            isFunction = true;
        } else {
            error(peek(), "expected PROCEDURE or FUNCTION after DEFINE");
        }
        if (!check(Kind::Identifier)) nameError("expected definition name");
        const Token name = advance();
        std::vector<std::string> parameters;
        struct ParameterDefault { std::size_t index; Token token; Value value; };
        std::vector<ParameterDefault> defaults;
        std::vector<bool> refs;
        if (match(Kind::LeftParen)) {
            if (!check(Kind::RightParen)) {
                do {
                    bool byReference = false;
                    if (check(Kind::Identifier) && tokens_.has(current_ + 1) &&
                        tokens_[current_ + 1].kind == Kind::Identifier) {
                        std::string word = peek().text;
                        for (char& ch : word) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
                        if (word == "REF") { advance(); byReference = true; }
                    }
                    if (!check(Kind::Identifier)) nameError("expected parameter name");
                    const Token parameter = advance();
                    refs.push_back(byReference);
                    rejectKeyConstantName(parameter);
                    if (constants_.find(parameter.text) != constants_.end())
                        error(parameter, "parameter name conflicts with a constant");
                    if (std::find(parameters.begin(), parameters.end(), parameter.text) != parameters.end())
                        error(parameter, "duplicate parameter name");
                    parameters.push_back(parameter.text);
                    if (byReference && check(Kind::Equal))
                        error(peek(), "REF parameter cannot have a default");
                    if (match(Kind::Equal)) {
                        const bool textParameter = !parameter.text.empty() &&
                                                   parameter.text.back() == '$';
                        const bool negative = !textParameter && match(Kind::Minus);
                        if (check(Kind::String) && textParameter) {
                            defaults.push_back({parameters.size() - 1, parameter,
                                                Value{std::string(advance().text)}});
                        } else if (check(Kind::Number) && !textParameter) {
                            const double number = advance().number();
                            defaults.push_back({parameters.size() - 1, parameter,
                                                Value{negative ? -number : number}});
                        } else {
                            error(peek(), "parameter default must be a literal matching the parameter type");
                        }
                    } else if (!defaults.empty()) {
                        error(parameter, "parameters after a default must also have defaults");
                    }
                } while (match(Kind::Comma));
            }
            if (!match(Kind::RightParen)) error(peek(), "expected ')' after parameters");
        }

        rejectKeyConstantName(name);
        if (definitions_.find(name.text) != definitions_.end() || isBuiltinName(name.text) ||
            constants_.find(name.text) != constants_.end())
            error(name, "duplicate or reserved definition name");
        const std::size_t skipIndex = code_.size();
        emit(Op::Jump, defineKeyword);
        DefinitionInfo definition;
        definition.address = code_.size();
        definition.function = isFunction;
        definition.parameters = parameters;
        definition.parameterArrayRanks.resize(parameters.size());
        definition.refs = refs;
        definition.required = defaults.empty() ? parameters.size() : defaults.front().index;
        definitions_.emplace(name.text, definition);
        for (const ParameterDefault& item : defaults) {
            const std::size_t guard = code_.size();
            emit(Op::DefaultParam, item.token);
            code_[guard].rank = item.index;
            emit(Op::Push, item.token, item.value);
            emit(Op::Store, item.token, 0.0, item.token.text);
            code_[guard].target = code_.size();
        }

        if (!match(Kind::Newline)) error(peek(), "expected end of line after definition header");
        while (match(Kind::Newline)) {}
        std::vector<std::string> locals;
        while (true) {
            std::size_t numberedLineStart = current_;
            int localBasicLine = 0;
            if (check(Kind::Number) && isLineNumber()) {
                const Token numberedLine = advance();
                localBasicLine = static_cast<int>(numberedLine.number());
                while (match(Kind::Newline)) {}
                if (!check(Kind::Local)) {
                    current_ = numberedLineStart;
                    break;
                }
            } else {
                while (match(Kind::Newline)) {}
                if (!check(Kind::Local)) break;
            }
            if (!match(Kind::Local)) break;
            if (localBasicLine != 0) currentBasicLine_ = localBasicLine;
            if (!check(Kind::Identifier)) nameError("expected local variable name");
            do {
                if (!check(Kind::Identifier)) nameError("expected local variable name");
                const Token local = advance();
                rejectKeyConstantName(local);
                if (constants_.find(local.text) != constants_.end())
                    error(local, "local name conflicts with a constant");
                if (std::find(parameters.begin(), parameters.end(), local.text) != parameters.end() ||
                    std::find(locals.begin(), locals.end(), local.text) != locals.end() ||
                    definitions_[name.text].localArrays.count(local.text))
                    error(local, "duplicate local or parameter name");
                if (check(Kind::LeftParen)) {
                    inDefinition_ = true;
                    currentDefinitionName_ = name.text;
                    const std::size_t rank = callArguments();
                    inDefinition_ = false;
                    currentDefinitionName_.clear();
                    if (rank == 0) error(local, "array needs at least one dimension");
                    definitions_[name.text].localArrays[local.text] = rank;
                    Instruction instruction{Op::LocalArray, 0.0, std::string(local.text), local.line, local.column()};
                    instruction.rank = rank;
                    code_.push_back(std::move(instruction));
                    continue;
                }
                locals.push_back(local.text);
            } while (match(Kind::Comma));
            if (!match(Kind::Newline)) error(peek(), "expected end of line after LOCAL");
            while (match(Kind::Newline)) {}
        }

        inDefinition_ = true;
        currentDefinitionName_ = name.text;
        block();
        inDefinition_ = false;
        currentDefinitionName_.clear();
        if (!match(Kind::EndKeyword)) error(peek(), "expected END DEFINE");
        if (!match(Kind::Define)) error(peek(), "expected DEFINE after END");
        if (check(Kind::Identifier)) {
            const Token endName = advance();
            if (endName.text != name.text) error(endName, "END DEFINE name does not match definition");
        }
        Instruction finish{isFunction ? Op::FunctionEnd : Op::Return,
                           0.0, std::string(name.text), defineKeyword.line, defineKeyword.column()};
        code_.push_back(std::move(finish));
        code_[skipIndex].target = code_.size();
        definitions_[name.text].locals = std::move(locals);
        if (!check(Kind::Newline) && !check(Kind::Colon) && !check(Kind::End))
            error(peek(), "expected end of statement");
    }
    void blockFor() {
        const Token keyword = advance();
        if (!check(Kind::Identifier)) nameError("expected numeric FOR variable");
        const Token variable = advance();
        rejectKeyConstantName(variable);
        if (constants_.find(variable.text) != constants_.end())
            error(variable, "cannot use a constant as a FOR variable");
        if (!variable.text.empty() && variable.text.back() == '$')
            error(variable, "FOR variable must be numeric");
        if (!match(Kind::Equal)) error(peek(), "expected '=' after FOR variable");

        std::vector<ForItemSpec> items;
        while (true) {
            expression();
            ForItemSpec item;
            if (match(Kind::To)) {
                item.hasEnd = true;
                expression();
                if (match(Kind::Step)) {
                    item.hasStep = true;
                    expression();
                }
            }
            items.push_back(item);
            if (!match(Kind::Comma)) break;
        }

        const std::size_t initIndex = code_.size();
        Instruction init{Op::ForInit, 0.0, std::string(variable.text), keyword.line, keyword.column()};
        init.setLoopId(nextLoopId_++);
        init.mutableExtra().forItems = std::move(items);
        code_.push_back(std::move(init));
        const std::size_t body = code_.size();
        controlScopes_.push_back(code_[initIndex].loopId());
        loops_.push_back({code_[initIndex].loopId(), variable.text, body, true, {}, {}});
        loops_.back().selectDepth = selectDepth_;

        if (match(Kind::Colon)) {
            // Inline bodies end at NEXT. Nested inline loops are deliberately excluded.
            while (!check(Kind::Next) && !check(Kind::End) && !check(Kind::Newline)) {
                if (match(Kind::Colon)) continue;
                if (check(Kind::For) || check(Kind::Repeat))
                    error(peek(), "nested inline loops are not supported");
                statement();
                if (!check(Kind::Next) && !check(Kind::Newline) && !check(Kind::End) &&
                    !match(Kind::Colon))
                    error(peek(), "expected ':' or NEXT in inline FOR");
            }
            if (!match(Kind::Next)) error(peek(), "expected NEXT for inline FOR");
            const Token nextToken = previous();
            if (!check(Kind::Identifier)) nameError("expected variable after NEXT");
            const Token nextVariable = advance();
            if (nextVariable.text != variable.text)
                error(nextVariable, "NEXT variable does not match FOR");
            emitForNext(nextToken, nextVariable);
            code_[initIndex].target = code_.size();
            for (const std::size_t index : loops_.back().nextInstructions)
                code_[index].exitTarget = code_.size();
            for (const std::size_t index : loops_.back().exitInstructions)
                code_[index].target = code_.size();
            loops_.pop_back();
            controlScopes_.pop_back();
            return;
        }

        if (!match(Kind::Newline)) error(peek(), "expected end of line or ':' after FOR header");
        while (match(Kind::Newline)) {}
        block();
        if (!match(Kind::EndKeyword)) error(peek(), "expected END FOR");
        if (!match(Kind::For)) error(peek(), "expected FOR after END");
        if (!check(Kind::Identifier)) nameError("expected variable after END FOR");
        const Token endVariable = advance();
        if (endVariable.text != variable.text)
            error(endVariable, "END FOR variable does not match FOR");
        emitForNext(endVariable, endVariable);
        code_[initIndex].target = code_.size();
        for (const std::size_t index : loops_.back().nextInstructions)
            code_[index].exitTarget = code_.size();
        for (const std::size_t index : loops_.back().exitInstructions)
            code_[index].target = code_.size();
        loops_.pop_back();
        controlScopes_.pop_back();
        if (!check(Kind::Newline) && !check(Kind::Colon) && !check(Kind::End))
            error(peek(), "expected end of statement");
    }
    void blockRepeat() {
        const Token keyword = advance();
        if (!check(Kind::Identifier)) nameError("expected REPeat loop name");
        const Token name = advance();
        const std::size_t loopId = nextLoopId_++;
        const std::size_t test = code_.size();
        const bool preTest = match(Kind::While);
        std::size_t branch = 0;
        if (preTest) {
            expression();
            branch = code_.size();
            emit(Op::JumpIfFalse, keyword);
        }
        const std::size_t body = code_.size();
        controlScopes_.push_back(loopId);
        loops_.push_back({loopId, name.text, preTest ? test : body, false, {}, {}});
        loops_.back().selectDepth = selectDepth_;

        if (preTest && check(Kind::Colon)) error(peek(), "conditional REPeat requires a block");
        if (match(Kind::Colon)) {
            while (!check(Kind::End) && !check(Kind::Newline)) {
                if (match(Kind::Colon)) continue;
                if (check(Kind::For) || check(Kind::Repeat))
                    error(peek(), "nested inline loops are not supported");
                statement();
                if (!check(Kind::End) && !check(Kind::Newline) && !match(Kind::Colon))
                    error(peek(), "expected ':' or end of line in inline REPeat");
            }
            Instruction jump{Op::Jump, 0.0, std::string(name.text), keyword.line, keyword.column()};
            jump.target = body;
            code_.push_back(std::move(jump));
            const std::size_t exit = code_.size();
            for (const std::size_t index : loops_.back().exitInstructions)
                code_[index].target = exit;
            loops_.pop_back();
            controlScopes_.pop_back();
            return;
        }

        if (!match(Kind::Newline)) error(peek(), "expected ':' or end of line after REPeat name");
        while (match(Kind::Newline)) {}
        block();
        if (!match(Kind::EndKeyword)) error(peek(), "expected END REPeat");
        if (!match(Kind::Repeat)) error(peek(), "expected REPeat after END");
        if (!check(Kind::Identifier)) nameError("expected name after END REPeat");
        const Token endName = advance();
        if (endName.text != name.text) error(endName, "END REPeat name does not match REPeat");
        const std::size_t tailTest = code_.size();
        const bool postTest = match(Kind::Until);
        const Token testToken = postTest ? previous() : keyword;
        if (preTest && postTest) error(testToken, "REPeat cannot combine WHILE and UNTIL");
        if (postTest) {
            expression();
            code_[tailTest].statementStart = true;
            code_[tailTest].basicLine = currentBasicLine_;
        }
        Instruction jump{postTest ? Op::JumpIfFalse : Op::Jump, 0.0, std::string(name.text),
                         testToken.line, testToken.column()};
        jump.basicLine = currentBasicLine_;
        jump.target = preTest ? test : body;
        code_.push_back(std::move(jump));
        const std::size_t exit = code_.size();
        if (preTest) code_[branch].target = exit;
        for (const std::size_t index : loops_.back().nextInstructions)
            code_[index].target = postTest ? tailTest : (preTest ? test : body);
        for (const std::size_t index : loops_.back().exitInstructions)
            code_[index].target = exit;
        loops_.pop_back();
        controlScopes_.pop_back();
        if (!check(Kind::Newline) && !check(Kind::Colon) && !check(Kind::End))
            error(peek(), "expected end of statement");
    }
    void gotoStatement() {
        const Token keyword = advance();
        if (keyword.kind == Kind::Go && !match(Kind::To))
            error(peek(), "expected TO after GO");
        Instruction jump{Op::Jump, 0.0, {}, keyword.line, keyword.column()};
        jump.sourceJump = true;
        jump.mutableExtra().jumpScopes = controlScopes_;
        jump.mutableExtra().ownerDefinition = currentDefinitionName_;
        if (check(Kind::Number)) {
            const Token target = advance();
            if (!std::isfinite(target.number()) || std::trunc(target.number()) != target.number() ||
                target.number() < 0 || target.number() > 32767)
                error(target, "GOTO target must be a line number in 0..32767");
            jump.targetIsLineNumber = true;
            jump.setSourceLineTarget(static_cast<int>(target.number()));
        } else if (check(Kind::Identifier)) {
            jump.name = advance().text;
        } else {
            error(peek(), "expected a line number or label after GOTO");
        }
        code_.push_back(std::move(jump));
    }
    void statement(bool moduleScope = false) {
        const std::size_t first = code_.size();
        const int basicLine = currentBasicLine_;
        statementBody(moduleScope);
        if (first < code_.size()) {
            code_[first].statementStart = true;
            for (std::size_t index = first; index < code_.size(); ++index)
                if (code_[index].basicLine == 0) code_[index].basicLine = basicLine;
        }
    }
    void statementBody(bool moduleScope) {
        if (match(Kind::Trap)) {
            const Token keyword = previous();
            if (check(Kind::Trap) || check(Kind::If) || check(Kind::For) ||
                check(Kind::Repeat) || check(Kind::Select) || check(Kind::Define) ||
                check(Kind::Dim) || check(Kind::Const) || check(Kind::Option) ||
                check(Kind::Data) || check(Kind::Local) || check(Kind::Return) ||
                check(Kind::Stop) || check(Kind::Next) || check(Kind::Exit) ||
                check(Kind::Go) || check(Kind::Goto) || check(Kind::EndKeyword) ||
                (check(Kind::BuiltinCommand) && peek().text == "KILL"))
                error(peek(), "TRAP requires one simple executable statement");
            const std::size_t begin = code_.size();
            emit(Op::TrapBegin, keyword);
            statementBody(false);
            emit(Op::TrapEnd, keyword);
            code_[begin].target = code_.size();
            return;
        }
        if (match(Kind::Raise)) {
            const Token keyword = previous();
            expression();
            emit(Op::Raise, keyword);
            return;
        }
        if (check(Kind::Option)) {
            const Token keyword = advance();
            if (!moduleScope || inDefinition_)
                error(keyword, "OPTION is only valid at module scope");
            if (moduleCodeStarted_)
                error(keyword, "OPTION declarations must precede executable code and definitions");
            if (!check(Kind::Identifier))
                error(peek(), "OPTION requires a supported option constant from ql32.inc");
            const Token optionValue = advance();
            const auto constant = constants_.find(optionValue.text);
            if (constant == constants_.end())
                error(optionValue, "OPTION value must be a declared constant");
            const auto* numericValue = std::get_if<double>(&constant->second);
            if (optionValue.text == "KOPTMATHSINGLE" && numericValue &&
                *numericValue == 1.0) {
                if (numericPrecisionDeclared_)
                    error(optionValue, "math precision OPTION may only be declared once");
                code_.numericPrecision = detail::NumericPrecision::Single;
                numericPrecisionDeclared_ = true;
            } else if (optionValue.text == "KOPTMATHDOUBLE" && numericValue &&
                       *numericValue == 0.0) {
                if (numericPrecisionDeclared_)
                    error(optionValue, "math precision OPTION may only be declared once");
                code_.numericPrecision = detail::NumericPrecision::Double;
                numericPrecisionDeclared_ = true;
            } else if ((optionValue.text == "KESPCPUFREQ80" && numericValue &&
                        *numericValue == 80.0) ||
                       (optionValue.text == "KESPCPUFREQ160" && numericValue &&
                        *numericValue == 160.0) ||
                       (optionValue.text == "KESPCPUFREQ240" && numericValue &&
                        *numericValue == 240.0)) {
                if (cpuFrequencyDeclared_)
                    error(optionValue, "CPU frequency OPTION may only be declared once");
                code_.cpuFrequencyMHz = static_cast<std::uint16_t>(*numericValue);
                cpuFrequencyDeclared_ = true;
            } else {
                error(optionValue, "unsupported OPTION constant");
            }
            return;
        }
        if (check(Kind::Const)) {
            const Token keyword = advance();
            if (!moduleScope || inDefinition_)
                error(keyword, "CONST is only valid in the module preamble");
            if (moduleCodeStarted_)
                error(keyword, "CONST declarations must precede definitions and executable code");
            if (!check(Kind::Identifier)) nameError("expected constant name");
            const Token name = advance();
            if (constants_.find(name.text) != constants_.end() ||
                definitions_.find(name.text) != definitions_.end() ||
                declaredFunctions_.find(name.text) != declaredFunctions_.end() ||
                arrays_.find(name.text) != arrays_.end() || isBuiltinName(name.text))
                error(name, "duplicate or reserved constant name");
            if (!match(Kind::Equal)) error(peek(), "expected '=' after constant name");

            bool negative = false;
            if (match(Kind::Minus)) negative = true;
            else match(Kind::Plus);
            Value value = 0.0;
            if (check(Kind::Number)) {
                const Token literal = advance();
                value = negative ? -literal.number() : literal.number();
            } else if (check(Kind::String) && !negative) {
                value = advance().text;
            } else {
                error(peek(), "CONST value must be a numeric or string literal");
            }
            constants_.emplace(name.text, std::move(value));
            return;
        }
        if (check(Kind::If)) { blockIf(); return; }
        if (match(Kind::Data)) {
            const Token keyword = previous();
            if (commandArgumentTerminator())
                error(keyword, "DATA requires at least one item");
            const std::size_t skipIndex = code_.size();
            code_.push_back({Op::Jump, 0.0, {}, keyword.line, keyword.column()});
            do {
                const std::size_t address = code_.size();
                expression();
                Instruction finish{Op::Return, 0.0, {}, keyword.line, keyword.column()};
                finish.expectsValue = true;
                code_.push_back(std::move(finish));
                code_.dataItems.push_back({address, currentBasicLine_});
                if (!match(Kind::Comma)) break;
                if (commandArgumentTerminator())
                    error(peek(), "expected DATA item after ','");
            } while (true);
            if (!commandArgumentTerminator())
                error(peek(), "expected end of statement after DATA items");
            code_[skipIndex].target = code_.size();
            return;
        }
        if (match(Kind::Read)) {
            const Token keyword = previous();
            if (commandArgumentTerminator())
                error(keyword, "READ requires one or more variable targets");
            while (true) {
                if (!check(Kind::Identifier))
                    error(peek(), "READ target must be a variable or array element");
                const Token target = advance();
                rejectKeyConstantName(target);
                if (constants_.find(target.text) != constants_.end() ||
                    isBuiltinName(target.text) || definitions_.find(target.text) != definitions_.end())
                    error(target, "READ target is not assignable");

                std::size_t rank = 0;
                if (check(Kind::LeftParen)) {
                    const auto array = arrays_.find(target.text);
                    const bool parameter = isCurrentParameter(target.text);
                    if (array == arrays_.end() && !parameter && !isCurrentLocalArray(target.text))
                        error(target, "READ array target must be dimensioned");
                    rank = callArguments();
                    if (rank == 0) error(target, "READ array target needs an index");
                    if (array != arrays_.end() && rank != array->second)
                        error(target, "incorrect array rank");
                    if (parameter) {
                        auto& definition = definitions_[currentDefinitionName_];
                        const auto found = std::find(definition.parameters.begin(),
                                                     definition.parameters.end(), target.text);
                        if (found != definition.parameters.end()) {
                            auto& parameterRank = definition.parameterArrayRanks[
                                static_cast<std::size_t>(found - definition.parameters.begin())];
                            if (parameterRank != 0 && parameterRank != rank)
                                error(target, "incorrect array parameter rank");
                            parameterRank = rank;
                        }
                    }
                }
                Instruction read{Op::Read, 0.0, std::string(target.text),
                                 keyword.line, keyword.column()};
                read.rank = rank;
                read.mutableExtra().ownerDefinition = currentDefinitionName_;
                code_.push_back(std::move(read));

                if (!match(Kind::Comma)) break;
                if (commandArgumentTerminator())
                    error(peek(), "expected READ target after ','");
            }
            if (!commandArgumentTerminator())
                error(peek(), "expected end of statement after READ targets");
            return;
        }
        if (match(Kind::Restore)) {
            const Token keyword = previous();
            Instruction restore{Op::Restore, 0.0, {}, keyword.line, keyword.column()};
            restore.mutableExtra().ownerDefinition = currentDefinitionName_;
            if (check(Kind::Number)) {
                const Token line = advance();
                if (!std::isfinite(line.number()) || std::trunc(line.number()) != line.number() ||
                    line.number() < 0 || line.number() > 32767)
                    error(line, "RESTORE line number must be an integer in 0..32767");
                restore.targetIsLineNumber = true;
                restore.setSourceLineTarget(static_cast<int>(line.number()));
            } else if (check(Kind::Identifier) && tokens_.has(current_ + 1) &&
                       commandArgumentTerminatorAt(current_ + 1)) {
                restore.name = advance().text;
            } else if (!commandArgumentTerminator()) {
                error(peek(), "RESTORE expects a line number or label");
            }
            if (!commandArgumentTerminator())
                error(peek(), "expected end of statement after RESTORE target");
            code_.push_back(std::move(restore));
            return;
        }
        if (match(Kind::Stop)) {
            const Token keyword = previous();
            if (!commandArgumentTerminator())
                error(peek(), "STOP takes no arguments");
            code_.push_back({Op::Stop, 0.0, {}, keyword.line, keyword.column()});
            return;
        }
        if (match(Kind::At)) {
            const Token keyword = previous();
            Instruction instruction{Op::At, 0.0, {}, keyword.line, keyword.column()};
            if (match(Kind::Hash)) {
                expression();
                instruction.channelArgument = true;
                if (!match(Kind::Comma)) error(peek(), "expected ',' after AT channel");
            }
            expression(); // row
            if (!match(Kind::Comma)) error(peek(), "expected ',' between AT row and column");
            expression(); // column
            if (!commandArgumentTerminator())
                error(peek(), "expected end of statement after AT position");
            code_.push_back(std::move(instruction));
            return;
        }
        if (check(Kind::Go) || check(Kind::Goto)) { gotoStatement(); return; }
        if (check(Kind::For)) { blockFor(); return; }
        if (check(Kind::Repeat)) { blockRepeat(); return; }
        if (check(Kind::Define)) { blockDefinition(); return; }
        if (check(Kind::Dim)) { blockDim(); return; }
        if (check(Kind::Select)) { blockSelect(); return; }
        if (match(Kind::Return)) {
            const Token keyword = previous();
            if (!inDefinition_ && !lineMode_) error(keyword, "RETURN is only valid inside a definition");
            const bool hasValue = !check(Kind::Newline) && !check(Kind::Colon) && !check(Kind::End);
            if (hasValue) expression();
            Instruction instruction{Op::Return, 0.0, {}, keyword.line, keyword.column()};
            instruction.expectsValue = hasValue;
            code_.push_back(std::move(instruction));
            return;
        }
        if (match(Kind::Local)) error(previous(), "LOCAL must follow a definition header");
        if (match(Kind::Hash)) {
            const Token marker = previous();
            expression();
            if (!check(Kind::Identifier) &&
                !check(Kind::At) &&
                !(check(Kind::BuiltinFunction) && peek().text == "IN") &&
                !(check(Kind::BuiltinCommand) && peek().text == "OUT"))
                error(peek(), "expected AT, IN, or OUT after channel handle");
            const Token operation = advance();
            const std::string operationName = uppercaseAscii(operation.text);
            Instruction instruction{Op::ChannelSeek, 0.0, operationName,
                                    marker.line, marker.column()};
            if (operationName == "AT") {
                expression();
                code_.push_back(std::move(instruction));
                return;
            }
            if (operationName == "IN") {
                expression();
                if (!match(Kind::Comma)) error(peek(), "expected ',' before input variable");
                if (!check(Kind::Identifier)) nameError("expected string variable after IN");
                const Token target = advance();
                if (target.text.empty() || target.text.back() != '$')
                    error(target, "binary IN target must be a string variable ending in '$'");
                instruction.op = Op::ChannelRead;
                instruction.mutableExtra().targetVariable = target.text;
            } else if (operationName == "OUT") {
                expression();
                if (!match(Kind::Comma)) error(peek(), "expected ',' before output length");
                expression();
                instruction.op = Op::ChannelWrite;
            } else {
                error(operation, "expected AT, IN, or OUT after channel handle");
            }
            code_.push_back(std::move(instruction));
            return;
        }
        if (match(Kind::Next)) {
            const Token keyword = previous();
            if (!check(Kind::Identifier)) nameError("expected variable after NEXT");
            const Token variable = advance();
            emitForNext(keyword, variable, true);
            return;
        }
        if (match(Kind::Exit)) {
            const Token keyword = previous();
            if (!check(Kind::Identifier)) nameError("expected loop name after EXIT");
            const Token name = advance();
            emitExit(keyword, name);
            return;
        }
        if (check(Kind::Identifier) && uppercaseAscii(peek().text) == "CHANNEL" &&
            tokens_.has(current_ + 1) && tokens_[current_ + 1].kind == Kind::Hash) {
            const Token name = advance();
            advance(); // selector marker
            expression();
            if (match(Kind::To)) {
                if (!match(Kind::Hash)) error(peek(), "expected destination '#channel' after TO");
                expression();
                emit(Op::ChannelRoute, name);
            } else {
                emit(Op::ChannelDefault, name);
            }
            return;
        }
        if (check(Kind::Identifier) && uppercaseAscii(peek().text) == "MIRROR" &&
            tokens_.has(current_ + 1)) {
            const Kind next = tokens_[current_ + 1].kind;
            const bool nextIsWord = next == Kind::Identifier || next == Kind::BuiltinCommand;
            const std::string word = nextIsWord ? uppercaseAscii(tokens_[current_ + 1].text) : "";
            if (next == Kind::Hash) {
                const Token name = advance();
                advance();
                expression();
                if (!match(Kind::To)) error(peek(), "expected TO after MIRROR #source");
                if (!match(Kind::Hash)) error(peek(), "expected destination '#channel' after TO");
                expression();
                emit(Op::ChannelMirror, name);
                return;
            }
            if (word == "DELETE" && tokens_.has(current_ + 2) &&
                tokens_[current_ + 2].kind == Kind::Hash) {
                const Token name = advance();
                advance();
                advance();
                expression();
                emit(Op::ChannelMirrorDelete, name);
                return;
            }
            if (word == "LIST") {
                const Token name = advance();
                advance();
                emit(Op::ChannelMirrorList, name);
                return;
            }
        }
        if (check(Kind::BuiltinCommand)) {
            const Token name = advance();
            if (check(Kind::LeftParen))
                error(peek(), "commands take arguments without call parentheses");
            if (name.text == "MUSIC") {
                if (!check(Kind::Identifier) && !check(Kind::BuiltinCommand) &&
                    !check(Kind::Stop))
                    error(peek(), "expected MUSIC subcommand");
                const Token subcommand = advance();
                const std::string action = uppercaseAscii(subcommand.text);
                detail::Op op;
                if (action == "PLAY") op = Op::MusicPlay;
                else if (action == "WAV") op = Op::MusicWav;
                else if (action == "TEST") op = Op::MusicTest;
                else if (action == "STOP") op = Op::MusicStop;
                else if (action == "PAUSE") op = Op::MusicPause;
                else if (action == "RESUME") op = Op::MusicResume;
                else if (action == "STATUS") op = Op::MusicStatus;
                else error(subcommand, "MUSIC expects PLAY, WAV, TEST, STOP, PAUSE, RESUME, or STATUS");
                Instruction music{op, 0.0, {}, name.line, name.column()};
                if (op == Op::MusicPlay || op == Op::MusicWav) {
                    if (commandArgumentTerminator()) error(name, "MUSIC PLAY and MUSIC WAV require a file path");
                    expression();
                    if (!commandArgumentTerminator())
                        error(peek(), "expected end of statement after MUSIC PLAY or WAV path");
                } else if (!commandArgumentTerminator()) {
                    error(peek(), "MUSIC subcommand takes no arguments");
                }
                code_.push_back(std::move(music));
                return;
            }
            if (name.text == "BEEP") {
                if (commandArgumentTerminator())
                    error(name, "BEEP requires a duration in milliseconds and a pitch in Hz");
                expression();
                if (!match(Kind::Comma)) error(peek(), "expected ',' and pitch after BEEP duration");
                expression();
                Instruction beep{Op::Beep, 0.0, {}, name.line, name.column()};
                beep.setArgCount(2);
                if (match(Kind::Comma)) {
                    expression();
                    beep.setArgCount(3);
                }
                if (!commandArgumentTerminator())
                    error(peek(), "expected end of statement after BEEP arguments");
                code_.push_back(std::move(beep));
                return;
            }
            if (name.text == "VOLUME") {
                if (commandArgumentTerminator())
                    error(name, "VOLUME requires a value from 0 through 255");
                expression();
                if (!commandArgumentTerminator())
                    error(peek(), "expected end of statement after VOLUME value");
                code_.push_back({Op::Volume, 0.0, {}, name.line, name.column()});
                return;
            }
            if (name.text == "PAUSE") {
                if (commandArgumentTerminator())
                    error(name, "PAUSE requires a delay in milliseconds");
                expression();
                if (!commandArgumentTerminator())
                    error(peek(), "expected end of statement after PAUSE delay");
                code_.push_back({Op::Pause, 0.0, {}, name.line, name.column()});
                return;
            }
            if (name.text == "INPUT") {
                Instruction input{Op::Input, 0.0, {}, name.line, name.column()};
                bool hasPromptChannel = false;
                const auto followedByInputSeparator = [&](std::size_t position,
                                                           bool channelAfterComma) {
                    std::size_t depth = 0;
                    for (std::size_t i = position; tokens_.has(i); ++i) {
                        const Kind kind = tokens_[i].kind;
                        if (kind == Kind::LeftParen) ++depth;
                        else if (kind == Kind::RightParen && depth != 0) --depth;
                        else if (depth == 0 && kind == Kind::Semicolon) return !channelAfterComma;
                        else if (depth == 0 && kind == Kind::Hash) return !channelAfterComma;
                        else if (depth == 0 && kind == Kind::Comma)
                            return channelAfterComma && tokens_.has(i + 1) &&
                                   tokens_[i + 1].kind == Kind::Hash;
                        else if (depth == 0 && (kind == Kind::Newline || kind == Kind::Colon ||
                                                kind == Kind::End)) return false;
                    }
                    return false;
                };
                if (match(Kind::Hash)) {
                    expression();
                    if (!match(Kind::Comma)) error(peek(), "expected ',' after INPUT channel");
                    if (followedByInputSeparator(current_, true)) {
                        // Full form: INPUT #prompt, "prompt", #read, variable
                        input.clearTarget = true;
                        input.expectsValue = true;
                        expression();
                        if (!match(Kind::Comma) || !match(Kind::Hash))
                            error(peek(), "expected ', #readChannel' after INPUT prompt");
                        expression();
                        if (!match(Kind::Comma))
                            error(peek(), "expected ',' before INPUT destination variable");
                        input.channelArgument = true;
                        hasPromptChannel = true;
                    } else {
                        input.channelArgument = true;
                    }
                } else if (check(Kind::String) ||
                           (check(Kind::Identifier) &&
                            followedByInputSeparator(current_, false))) {
                    expression();
                    input.expectsValue = true;
                    if (match(Kind::Hash)) {
                        expression();
                        input.channelArgument = true;
                    } else if (match(Kind::Semicolon)) {
                        // prompt followed by destination variable
                    }
                }
                if (!check(Kind::Identifier)) nameError("expected INPUT destination variable");
                do {
                    if (!check(Kind::Identifier))
                        error(peek(), "expected INPUT destination variable");
                    const Token target = advance();
                    rejectKeyConstantName(target);
                    input.mutableExtra().inputVariables.push_back(target.text);
                } while (match(Kind::Comma));
                input.name = input.extra().inputVariables[0];
                if (input.expectsValue && !hasPromptChannel) {
                    // The prompt channel is the standard output channel #1.
                    input.target = 1;
                }
                code_.push_back(std::move(input));
                return;
            }
            if (name.text == "GUPDATE") {
                if (check(Kind::Identifier) && uppercaseAscii(peek().text) == "SKIP") {
                    const Token skip = advance();
                    if (!match(Kind::Comma))
                        error(peek(), "expected ',' after GUPDATE SKIP");
                    emit(Op::Push, skip, std::string("SKIP"));
                    expression();
                    if (!commandArgumentTerminator())
                        error(peek(), "expected end of line after GUPDATE SKIP count");
                    emitCall(name, 2, false);
                    return;
                }
                const bool hasMode = !commandArgumentTerminator();
                if (hasMode) expression();
                if (!commandArgumentTerminator())
                    error(peek(), "expected end of line after GUPDATE mode");
                emitCall(name, hasMode ? 1 : 0, false);
                return;
            }
            if (name.text == "IPRINT") {
                std::vector<std::string> options;
                while (check(Kind::BuiltinCommand) &&
                       (peek().text == "INK" || peek().text == "PAPER" ||
                        peek().text == "FLASH")) {
                    const Token option = advance();
                    expression();
                    options.push_back(option.text);
                    if (!match(Kind::Comma))
                        error(peek(), "expected ',' after IPRINT style option");
                }
                const std::size_t arguments = commandArguments();
                if (arguments < 1 || arguments > 3)
                    error(name, "IPRINT expects text, optional duration, and optional position");
                emitCall(name, options.size() + arguments, false);
                code_.back().setOptionCount(options.size());
                code_.back().mutableExtra().parameters = std::move(options);
                return;
            }
            if (name.text == "BUSY") {
                if (check(Kind::Identifier) && peek().text == "OFF") {
                    advance();
                    if (!commandArgumentTerminator())
                        error(peek(), "expected end of line after BUSY OFF");
                    emitCall(name, 0, false);
                    return;
                }
                std::vector<std::string> options;
                while (check(Kind::BuiltinCommand) &&
                       (peek().text == "INK" || peek().text == "PAPER" ||
                        peek().text == "FLASH")) {
                    const Token option = advance();
                    expression();
                    options.push_back(option.text);
                    if (!match(Kind::Comma))
                        error(peek(), "expected ',' after BUSY style option");
                }
                const std::size_t arguments = commandArguments();
                if (arguments < 1 || arguments > 2)
                    error(name, "BUSY expects text and an optional position, or OFF");
                emitCall(name, options.size() + arguments, false);
                code_.back().setOptionCount(options.size());
                code_.back().mutableExtra().parameters = std::move(options);
                return;
            }
            if (name.text == "SAVEIMAGE" || name.text == "SAVESCREEN") {
                // SAVEIMAGE image, path$ [FORCE]; SAVESCREEN path$ [FORCE]
                const bool screen = name.text == "SAVESCREEN";
                if (!screen) {
                    expression();
                    if (!match(Kind::Comma)) error(peek(), "expected ',' after SAVEIMAGE handle");
                }
                expression();
                const bool force = check(Kind::Identifier) &&
                                   uppercaseAscii(peek().text) == "FORCE";
                if (force) advance();
                emit(Op::Push, name, force ? 1.0 : 0.0);
                if (!commandArgumentTerminator())
                    error(peek(), "expected end of statement after SAVEIMAGE arguments");
                emitCall(name, screen ? 2 : 3, false);
                return;
            }
            if (name.text == "LINE") {
                const bool hasChannelArgument = match(Kind::Hash);
                if (hasChannelArgument) {
                    expression();
                    if (!match(Kind::Comma))
                        error(peek(), "expected ',' after graphics channel selector");
                }
                const auto isToKeyword = [&]() {
                    return check(Kind::To);
                };
                std::size_t arguments = 0;
                std::string lineForm;
                if (isToKeyword()) {
                    advance();
                    expression();
                    if (!match(Kind::Comma))
                        error(peek(), "expected ',' between LINE coordinates");
                    expression();
                    arguments = 2;
                    lineForm = "TO";
                } else {
                    expression();
                    if (!match(Kind::Comma))
                        error(peek(), "expected ',' between LINE coordinates");
                    expression();
                    arguments = 2;
                    if (isToKeyword()) {
                        advance();
                        expression();
                        if (!match(Kind::Comma))
                            error(peek(), "expected ',' between LINE coordinates");
                        expression();
                        arguments = 4;
                        lineForm = "FROM_TO";
                    } else if (match(Kind::Comma)) {
                        expression();
                        if (!match(Kind::Comma))
                            error(peek(), "expected ',' between LINE coordinates");
                        expression();
                        arguments = 4;
                    } else {
                        lineForm = "MOVE";
                    }
                }
                if (!commandArgumentTerminator())
                    error(peek(), "expected end of statement after LINE coordinates");
                emitCall(name, arguments, false, {}, hasChannelArgument);
                code_.back().mutableExtra().parameters = {std::move(lineForm)};
                return;
            }
            const bool supportsChannelSelector =
                name.text == "INK" || name.text == "PAPER" || name.text == "OVER" ||
                name.text == "PLOT" ||
                name.text == "LINE" ||
                name.text == "RECT" || name.text == "CIRCLE" || name.text == "TEXT" ||
                name.text == "GCOPY" ||
                name.text == "BLIT" || name.text == "BLITRECT" ||
                name.text == "FONT" || name.text == "GFONT" ||
                name.text == "CLS" || name.text == "WINDOW" || name.text == "CLOSEWINDOW" ||
                name.text == "XFER";
            const bool isBlit = name.text == "BLIT" || name.text == "BLITRECT";
            const bool blitMask = isBlit && check(Kind::Identifier) &&
                uppercaseAscii(peek().text) == "MASK" && tokens_.has(current_ + 1) &&
                tokens_[current_ + 1].kind != Kind::Equal &&
                tokens_[current_ + 1].kind != Kind::Comma &&
                tokens_[current_ + 1].kind != Kind::LeftParen;
            if (blitMask) advance();
            const bool blitMap = name.text == "BLIT" && check(Kind::Identifier) &&
                uppercaseAscii(peek().text) == "MAP" && tokens_.has(current_ + 1) &&
                tokens_[current_ + 1].kind != Kind::Equal &&
                tokens_[current_ + 1].kind != Kind::Comma &&
                tokens_[current_ + 1].kind != Kind::LeftParen;
            if (blitMap) advance();
            const bool hasChannelArgument = supportsChannelSelector && match(Kind::Hash);
            if (hasChannelArgument) {
                expression();
                const bool commaAfterChannel = match(Kind::Comma);
                const bool channelOnlyCommand = name.text == "CLS" ||
                    name.text == "CLOSEWINDOW";
                if (!commaAfterChannel &&
                    !(channelOnlyCommand && commandArgumentTerminator()))
                    error(peek(), "expected ',' after graphics channel selector");
                if (channelOnlyCommand && commaAfterChannel && commandArgumentTerminator())
                    error(peek(), "unexpected ',' after graphics channel selector");
            }
            std::size_t arguments = commandArguments();
            const bool blitFlip = isBlit && check(Kind::Identifier) &&
                uppercaseAscii(peek().text) == "FLIP";
            if (blitFlip) {
                advance();
                expression();
                ++arguments;
            }
            emitCall(name, arguments, false, {}, hasChannelArgument);
            if (blitMap || blitMask || blitFlip)
                code_.back().mutableExtra().parameters = {std::string(
                    blitMask ? "MASK" : blitMap ? "MAP" : "-")};
            if (blitFlip) code_.back().mutableExtra().parameters.push_back("FLIP");
            return;
        }
        if (check(Kind::BuiltinFunction) && peek().text == "TASK" &&
            tokens_.has(current_ + 1) &&
            tokens_[current_ + 1].kind != Kind::LeftParen) {
            const Token name = advance();
            const std::size_t arguments = commandArguments();
            emitCall(name, arguments, false);
            return;
        }
        if (check(Kind::BuiltinFunction)) {
            const Token fn = peek();
            if (tokens_.has(current_ + 1) && tokens_[current_ + 1].kind == Kind::Equal)
                error(fn, ("'" + fn.text + "' is a built-in function and cannot be used as a variable name").c_str());
            error(fn, ("function call must be used as a value: '" + fn.text + "' is a built-in function").c_str());
        }
        if (startsStringSliceAssignment()) {
            stringSliceAssignment();
            return;
        }
        if (check(Kind::Identifier) && (arrays_.find(peek().text) != arrays_.end() || isCurrentParameter(peek().text) ||
                                        isCurrentLocalArray(peek().text) ||
                                        assignsToUndeclaredArray()) &&
            tokens_.has(current_ + 1) && tokens_[current_ + 1].kind == Kind::LeftParen) {
            const Token name = advance();
            const std::size_t rank = callArguments();
            if (!isCurrentLocalArray(name.text) && arrays_.find(name.text) != arrays_.end() &&
                rank != arrays_.at(name.text))
                error(name, "incorrect array rank");
            if (isCurrentLocalArray(name.text) && rank != localArrayRank(currentDefinitionName_, name.text))
                error(name, "incorrect array rank");
            if (!match(Kind::Equal)) error(peek(), "expected '=' after array index");
            expression();
            Instruction instruction{Op::ArraySet, 0.0, std::string(name.text), name.line, name.column()};
            instruction.rank = rank;
            instruction.mutableExtra().ownerDefinition = currentDefinitionName_;
            code_.push_back(std::move(instruction));
            return;
        }
        if (match(Kind::Print)) {
            const Token keyword = previous();
            emit(Op::PrintBegin, keyword);
            if (match(Kind::Hash)) {
                expression();
                emit(Op::PrintChannel, keyword);
                if (!match(Kind::Comma)) match(Kind::Semicolon);
            }
            while (check(Kind::BuiltinCommand) &&
                   (peek().text == "INK" || peek().text == "PAPER")) {
                const Token style = advance();
                expression();
                emit(Op::PrintStyle, style, 0.0, style.text);
                if (!match(Kind::Comma))
                    error(peek(), "expected ',' after PRINT color option");
            }
            if (check(Kind::Newline) || check(Kind::Colon) || check(Kind::End)) {
                emit(Op::PrintEnd, keyword);
                return;
            }
            PrintSeparator preceding = PrintSeparator::None;
            while (true) {
                expression();
                emit(Op::Print, keyword, 0.0, {}, preceding);
                if (!isPrintSeparator(peek().kind)) break;
                const Token separator = advance();
                preceding = separatorKind(separator.kind);
                if (check(Kind::Newline) || check(Kind::Colon) || check(Kind::End)) {
                    emit(Op::PrintSeparator, separator, 0.0, {}, preceding);
                    emit(Op::PrintCommit, keyword);
                    return;
                }
            }
            emit(Op::PrintEnd, keyword);
            return;
        }
        if (check(Kind::Identifier) && tokens_.has(current_ + 1) &&
            tokens_[current_ + 1].kind == Kind::Equal) {
            const Token name = advance();
            rejectKeyConstantName(name);
            if (constants_.find(name.text) != constants_.end())
                error(name, "cannot assign to a constant");
            advance();
            expression();
            emit(Op::Store, name, 0.0, name.text);
            return;
        }
        if (check(Kind::Identifier)) {
            const Token name = advance();
            if (check(Kind::LeftParen)) {
                if (isBuiltinFunctionName(name.text))
                    error(name, "function call must be used as a value");
                error(peek(), "procedure calls use command syntax without parentheses");
            }
            if (isFileVerb(name.text) && !userDefinesProcedure(name.text)) {
                const std::string verb = uppercaseAscii(name.text);
                const bool listing = verb == "DIR" || verb == "CAT";
                const bool transfer = verb == "COPY" || verb == "MOVE";
                std::size_t arguments = 1;
                if (listing && commandArgumentTerminator()) emit(Op::Push, name, std::string{});
                else expression();
                if (transfer) {
                    if (!match(Kind::To)) error(peek(), "expected TO after the source path");
                    expression();
                    arguments = 2;
                }
                if (!listing) {
                    const bool force = check(Kind::Identifier) &&
                                       uppercaseAscii(peek().text) == "FORCE";
                    if (force) advance();
                    emit(Op::Push, name, force ? 1.0 : 0.0);
                    ++arguments;
                }
                if (!commandArgumentTerminator())
                    error(peek(), "expected end of statement after file command arguments");
                Instruction call{Op::Call, 0.0, verb, name.line, name.column()};
                call.setArgCount(arguments);
                call.builtin = true;
                code_.push_back(std::move(call));
                return;
            }
            if (uppercaseAscii(name.text) == "DEFAULTS") {
                // DEFAULTS [FACTORY] [ALL | WINDOW] | SAVE [path$] | LOAD [path$]
                std::string words;
                while (check(Kind::Identifier) || check(Kind::BuiltinCommand)) {
                    const std::string word = uppercaseAscii(peek().text);
                    if (word != "ALL" && word != "WINDOW" && word != "FACTORY" && word != "SAVE" && word != "LOAD") break;
                    if (!words.empty()) words += ' ';
                    words += word;
                    advance();
                }
                emit(Op::Push, name, words);
                std::size_t arguments = 1;
                if (!commandArgumentTerminator()) {
                    expression();
                    ++arguments;
                }
                emitCall(name, arguments, false);
                return;
            }
            if (softCommandArguments(name.text) >= 0) {
                std::size_t arguments = 1;
                if ((check(Kind::Identifier) || check(Kind::On)) && wordArgumentOf(name.text, peek().text)) {
                    const Token word = advance();
                    emit(Op::Push, word, uppercaseAscii(word.text));
                } else {
                    arguments = commandArguments();
                }
                emitCall(name, arguments, false);
                return;
            }
            std::vector<ArrayArgumentCandidate> arrayCandidates;
            const std::size_t arguments = commandArguments(&arrayCandidates);
            emitCall(name, arguments, false, std::move(arrayCandidates));
            return;
        }
        if (lineMode_ && check(Kind::Equal)) {
            // A SELECT arm line; its enclosing SELECT is on another line.
            while (!check(Kind::End) && !check(Kind::Newline) && !check(Kind::Colon)) advance();
            return;
        }
        error(peek(), "expected assignment or PRINT");
    }
    static bool isPrintSeparator(Kind kind) {
        return kind == Kind::Semicolon || kind == Kind::Exclamation ||
               kind == Kind::Comma || kind == Kind::Backslash;
    }
    static PrintSeparator separatorKind(Kind kind) {
        switch (kind) {
        case Kind::Semicolon: return PrintSeparator::Semicolon;
        case Kind::Exclamation: return PrintSeparator::Exclamation;
        case Kind::Comma: return PrintSeparator::Comma;
        case Kind::Backslash: return PrintSeparator::Backslash;
        default: return PrintSeparator::None;
        }
    }
    void expression() { logicalOr(); }
    void logicalOr() {
        logicalAnd();
        while (match(Kind::Or) || match(Kind::Xor)) {
            const Token op = previous();
            if (op.kind == Kind::Or) shortCircuit(Op::OrJump, op, &Compiler::logicalAnd);
            else { logicalAnd(); emit(Op::Xor, op); }
        }
    }
    void logicalAnd() {
        logicalNot();
        while (match(Kind::And)) {
            const Token op = previous();
            shortCircuit(Op::AndJump, op, &Compiler::logicalNot);
        }
    }
    // The right operand runs only when the left one does not decide the result.
    void shortCircuit(Op jumpOp, const Token& op, void (Compiler::*right)()) {
        const std::size_t jump = code_.size();
        emit(jumpOp, op);
        (this->*right)();
        emit(Op::Truth, op);
        code_[jump].target = code_.size();
    }
    void logicalNot() {
        if (match(Kind::Not)) { const Token op = previous(); logicalNot(); emit(Op::Not, op); }
        else comparison();
    }
    void comparison() {
        additive();
        if (match(Kind::Equal) || match(Kind::NotEqual) || match(Kind::Less) ||
            match(Kind::LessEqual) || match(Kind::Greater) || match(Kind::GreaterEqual)) {
            const Token op = previous(); additive();
            Op instruction = Op::Equal;
            switch (op.kind) {
            case Kind::NotEqual: instruction = Op::NotEqual; break;
            case Kind::Less: instruction = Op::Less; break;
            case Kind::LessEqual: instruction = Op::LessEqual; break;
            case Kind::Greater: instruction = Op::Greater; break;
            case Kind::GreaterEqual: instruction = Op::GreaterEqual; break;
            default: break;
            }
            emit(instruction, op);
            if (check(Kind::Equal) || check(Kind::NotEqual) || check(Kind::Less) ||
                check(Kind::LessEqual) || check(Kind::Greater) || check(Kind::GreaterEqual))
                error(peek(), "chained comparisons are not supported");
        }
    }
    void additive() {
        term(); while (match(Kind::Plus) || match(Kind::Minus) || match(Kind::Ampersand)) {
            const Token op = previous(); term();
            emit(op.kind == Kind::Plus ? Op::Add : op.kind == Kind::Ampersand ? Op::Concat : Op::Subtract, op);
        }
    }
    void term() {
        power();
        while (match(Kind::Star) || match(Kind::Slash) || match(Kind::Div) || match(Kind::Mod)) {
            const Token op = previous(); power();
            Op instruction = Op::Multiply;
            if (op.kind == Kind::Slash) instruction = Op::Divide;
            else if (op.kind == Kind::Div) instruction = Op::IntegerDivide;
            else if (op.kind == Kind::Mod) instruction = Op::Modulo;
            emit(instruction, op);
        }
    }
    void power() {
        signedPrimary();
        while (match(Kind::Power)) {
            const Token op = previous(); signedPrimary(); emit(Op::Power, op);
        }
    }
    void signedPrimary() {
        if (match(Kind::Minus)) { const Token op = previous(); signedPrimary(); emit(Op::Negate, op); }
        else if (match(Kind::Plus)) signedPrimary();
        else primary();
    }
    bool startsStringSlice() const {
        if (!check(Kind::LeftParen)) return false;
        if (tokens_.has(current_ + 1) &&
            tokens_[current_ + 1].kind == Kind::RightParen) return true;
        std::size_t depth = 0;
        for (std::size_t i = current_ + 1; tokens_.has(i); ++i) {
            if (tokens_[i].kind == Kind::LeftParen) ++depth;
            else if (tokens_[i].kind == Kind::RightParen) {
                if (depth == 0) return false;
                --depth;
            } else if (tokens_[i].kind == Kind::To && depth == 0) {
                return true;
            } else if (tokens_[i].kind == Kind::End || tokens_[i].kind == Kind::Newline ||
                       tokens_[i].kind == Kind::Colon) {
                return false;
            }
        }
        return false;
    }
    // `s$(a TO b) = ...` and `s$() = ...` only; `s$(n) = ...` stays an array element.
    bool startsStringSliceAssignment() {
        if (!check(Kind::Identifier) || !tokens_.has(current_ + 1) ||
            tokens_[current_ + 1].kind != Kind::LeftParen)
            return false;
        const std::string& name = peek().text;
        if (name.empty() || name.back() != '$' || isBuiltinName(name) ||
            arrays_.find(name) != arrays_.end() || isCurrentLocalArray(name) ||
            declaredFunctions_.find(name) != declaredFunctions_.end())
            return false;
        const std::size_t saved = current_;
        ++current_;
        const bool slice = startsStringSlice();
        current_ = saved;
        if (!slice) return false;
        // Skip past the closing parenthesis: only an assignment qualifies.
        std::size_t i = current_ + 2;
        for (int depth = 1; tokens_.has(i); ++i) {
            const Kind kind = tokens_[i].kind;
            if (kind == Kind::LeftParen) ++depth;
            else if (kind == Kind::RightParen && --depth == 0) break;
        }
        return tokens_.has(i + 1) && tokens_[i + 1].kind == Kind::Equal;
    }
    void stringSliceAssignment() {
        const Token name = advance();
        rejectKeyConstantName(name);
        if (constants_.find(name.text) != constants_.end())
            error(name, "cannot assign to a constant");
        const Token open = advance();
        emit(Op::Load, name, 0.0, name.text);
        Instruction slice{Op::StringSliceSet, 0.0, {}, open.line, open.column()};
        if (!check(Kind::To) && !check(Kind::RightParen)) {
            expression();
            slice.sliceHasStart = true;
        }
        if (match(Kind::To)) {
            if (!check(Kind::RightParen)) {
                expression();
                slice.sliceHasEnd = true;
            }
        } else if (slice.sliceHasStart || !check(Kind::RightParen)) {
            error(peek(), "expected TO in string slice assignment");
        }
        if (!match(Kind::RightParen)) error(peek(), "expected ')' after string slice");
        if (!match(Kind::Equal)) error(peek(), "expected '=' after string slice");
        expression();
        code_.push_back(std::move(slice));
        emit(Op::Store, name, 0.0, name.text);
    }
    bool isCurrentLocal(const std::string& name) const {
        const auto definition = definitions_.find(currentDefinitionName_);
        return definition != definitions_.end() &&
               std::find(definition->second.locals.begin(), definition->second.locals.end(), name) !=
                   definition->second.locals.end();
    }
    void stringSlice(const Token& name) {
        const Token open = advance();
        const std::size_t loadIndex = code_.size();
        emit(Op::Load, name, 0.0, name.text);
        stringSliceSuffix(open);
        // A definition may precede the DIM of a global string array: `g$(i)` is then
        // re-linked as an element read once the array is known.
        if (!currentDefinitionName_.empty() && code_.back().sliceSingle &&
            !isCurrentParameter(name.text) && !isCurrentLocal(name.text))
            pendingSlices_.push_back({loadIndex, code_.size() - 1});
    }
    std::vector<std::pair<std::size_t, std::size_t>> pendingSlices_;
    void relinkArraySlices() {
        for (const auto& [load, slice] : pendingSlices_) {
            const auto array = arrays_.find(code_[load].name);
            if (array == arrays_.end() || array->second != 1) continue;
            code_[slice].op = Op::ArrayGet;
            code_[slice].name = code_[load].name;
            code_[slice].rank = 1;
            code_[load].op = Op::Jump;
            code_[load].target = load + 1;
        }
        pendingSlices_.clear();
    }
    void stringSliceSuffix(const Token& open) {
        Instruction slice{Op::StringSlice, 0.0, {}, open.line, open.column()};
        if (!check(Kind::To) && !check(Kind::RightParen)) {
            expression();
            slice.sliceHasStart = true;
        }
        if (match(Kind::To)) {
            if (!check(Kind::RightParen)) {
                expression();
                slice.sliceHasEnd = true;
            }
        } else if (slice.sliceHasStart) {
            // A single descriptor selects one character, like SuperBASIC's s$(n).
            slice.sliceSingle = true;
        }
        if (!match(Kind::RightParen)) error(peek(), "expected ')' after string slice");
        code_.push_back(std::move(slice));
    }
    void primary() {
        if (match(Kind::Number)) { const Token t = previous(); emit(Op::Push, t, t.number()); return; }
        if (match(Kind::String)) {
            const Token t = previous();
            emit(Op::Push, t, t.text);
            if (check(Kind::LeftParen)) stringSliceSuffix(advance());
            return;
        }
        if (match(Kind::Hash)) {
            const Token marker = previous();
            if (match(Kind::Number)) {
                const Token channel = previous();
                emit(Op::Push, channel, channel.number());
                return;
            }
            if (match(Kind::Identifier)) {
                const Token channel = previous();
                const auto constant = constants_.find(channel.text);
                if (constant != constants_.end()) emit(Op::Push, channel, constant->second);
                else emit(Op::Load, channel, 0.0, channel.text);
                return;
            }
            error(marker, "expected channel handle after '#'");
        }
        if (check(Kind::BuiltinCommand) && peek().text == "MUSIC") {
            const Token t = advance();
            const Token part = peek();
            const std::string action = uppercaseAscii(part.text);
            if (!(check(Kind::Identifier) || check(Kind::BuiltinCommand) ||
                  check(Kind::BuiltinFunction)) ||
                (action != "STATE" && action != "POS" && action != "LEN" &&
                 action != "VOLUME" && action != "TITLE$" && action != "VOICES" &&
                 action != "LEVEL"))
                error(part, "expected MUSIC STATE, POS, LEN, VOLUME, TITLE$, VOICES, or LEVEL in an expression");
            advance();
            const std::size_t argumentCount = callArguments();
            if (argumentCount != (action == "LEVEL" ? 1u : 0u))
                error(part, action == "LEVEL" ? "MUSIC LEVEL takes one voice number"
                                              : "MUSIC readback functions take empty parentheses");
            Instruction call{Op::Call, 0.0, "MUSIC." + action, t.line, t.column()};
            call.setArgCount(argumentCount);
            call.expectsValue = true;
            call.mutableExtra().ownerDefinition = currentDefinitionName_;
            code_.push_back(std::move(call));
            return;
        }
        if (match(Kind::BuiltinFunction)) {
            const Token t = previous();
            if (!check(Kind::LeftParen)) {
                if (t.text == "ERR" || t.text == "ERRX$") {
                    emitCall(t, 0, true);
                    return;
                }
                error(t, ("'" + t.text + "' is a built-in function and requires parentheses; it cannot be used as a variable name").c_str());
            }
            const std::size_t arguments = callArguments();
            emitCall(t, arguments, true);
            return;
        }
        if (match(Kind::Identifier)) {
            const Token t = previous();
            const auto constant = constants_.find(t.text);
            if (constant != constants_.end()) {
                emit(Op::Push, t, constant->second);
                return;
            }
            double keyValue = 0.0;
            if (builtinKeyConstant(std::string_view(t.text), keyValue)) {
                emit(Op::Push, t, keyValue);
                return;
            }
            if (declaredFunctions_.find(t.text) != declaredFunctions_.end() &&
                !check(Kind::LeftParen))
                error(t, "function call requires parentheses");
            const bool scalarStringSyntax = !isBuiltinName(t.text) && !t.text.empty() &&
                t.text.back() == '$' &&
                arrays_.find(t.text) == arrays_.end() && !isCurrentLocalArray(t.text) &&
                declaredFunctions_.find(t.text) == declaredFunctions_.end() &&
                check(Kind::LeftParen);
            if (scalarStringSyntax ||
                (!isBuiltinName(t.text) && !t.text.empty() && t.text.back() == '$' &&
                 startsStringSlice())) {
                stringSlice(t);
            } else if (check(Kind::LeftParen)) {
                if (declaredFunctions_.find(t.text) != declaredFunctions_.end()) {
                    std::vector<ArrayArgumentCandidate> arrayCandidates;
                    const std::size_t arguments = callArguments(&arrayCandidates);
                    emitCall(t, arguments, true, std::move(arrayCandidates));
                } else {
                    const std::size_t arguments = callArguments();
                    emitCall(t, arguments, true);
                }
            } else {
                emit(Op::Load, t, 0.0, t.text);
            }
            return;
        }
        if (match(Kind::LeftParen)) {
            expression();
            if (!match(Kind::RightParen)) error(peek(), "expected ')'");
            return;
        }
        error(peek(), "expected expression");
    }
};

std::string joinProgramLines(const ProgramStore& program) {
    std::string source;
    source.reserve(program.listingBytes());
    for (const auto& [number, body] : program) {
        source += std::to_string(number);
        source.push_back(' ');
        source += body;
        source.push_back('\n');
    }
    return source;
}

std::string trimSourceLine(std::string value) {
    const auto first = value.find_first_not_of(" \t\r");
    if (first == std::string::npos) return {};
    const auto last = value.find_last_not_of(" \t\r");
    return value.substr(first, last - first + 1);
}

bool isSourceComment(const std::string& line) {
    std::size_t start = line.find_first_not_of(" \t\r");
    if (start != std::string::npos && std::isdigit(static_cast<unsigned char>(line[start]))) {
        std::size_t afterNumber = start;
        while (afterNumber < line.size() &&
               std::isdigit(static_cast<unsigned char>(line[afterNumber]))) ++afterNumber;
        if (afterNumber < line.size() &&
            (line[afterNumber] == ' ' || line[afterNumber] == '\t'))
            start = line.find_first_not_of(" \t\r", afterNumber);
    }
    const std::string trimmed = start == std::string::npos ? std::string{} :
                                trimSourceLine(line.substr(start));
    if (trimmed.empty() || trimmed.front() == '\'') return true;
    if (trimmed.size() < 3) return false;
    return std::toupper(static_cast<unsigned char>(trimmed[0])) == 'R' &&
           std::toupper(static_cast<unsigned char>(trimmed[1])) == 'E' &&
           std::toupper(static_cast<unsigned char>(trimmed[2])) == 'M';
}

// Resolves an INCLUDE path. Relative paths follow the including file's device
// and directory; "DEV:/path" names a device explicitly. '..' never leaves the
// device root. With no device anywhere the result carries none, so storage
// uses its default device. QL/32-specific; SMSQ/E has no INCLUDE directive.
std::string normalizeIncludePath(const std::string& path, const std::string& parent,
                                 bool rooted = false) {
    if (path.empty()) throw std::runtime_error("INCLUDE path is empty");
    std::string drive;
    std::string rest;
    const std::size_t pathColon = path.find(':');
    if (pathColon != std::string::npos) {
        if (pathColon == 0)
            throw std::runtime_error("INCLUDE device name is empty");
        drive = path.substr(0, pathColon + 1);
        for (char& c : drive) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        rest = path.substr(pathColon + 1);
    } else if (path.front() == '/' || path.front() == '\\') {
        if (!rooted)
            throw std::runtime_error(
                "INCLUDE path must be relative or start with a device name such as FFS:/");
        rest = path;
    } else {
        const std::size_t parentColon = parent.find(':');
        if (parentColon != std::string::npos) {
            drive = parent.substr(0, parentColon + 1);
            rest = parent.substr(parentColon + 1);
        } else {
            rest = parent;
        }
        rest += "/" + path;
    }
    std::replace(rest.begin(), rest.end(), '\\', '/');
    std::vector<std::string> components;
    std::size_t start = 0;
    while (start <= rest.size()) {
        const std::size_t separator = rest.find('/', start);
        const std::string component = rest.substr(start,
            separator == std::string::npos ? std::string::npos : separator - start);
        if (!component.empty() && component != ".") {
            if (component == "..") {
                if (components.empty())
                    throw std::runtime_error("INCLUDE path escapes the storage root");
                components.pop_back();
            } else {
                components.push_back(component);
            }
        }
        if (separator == std::string::npos) break;
        start = separator + 1;
    }
    if (components.empty()) throw std::runtime_error("INCLUDE path is empty");
    std::string normalized = drive;
    if (!drive.empty()) normalized.push_back('/');
    bool first = true;
    for (const auto& component : components) {
        if (!first) normalized.push_back('/');
        normalized += component;
        first = false;
    }
    return normalized;
}

std::string includeParentOf(const std::string& normalizedPath) {
    const std::size_t slash = normalizedPath.find_last_of('/');
    if (slash == std::string::npos) {
        const std::size_t colon = normalizedPath.find(':');
        return colon == std::string::npos ? std::string{} : normalizedPath.substr(0, colon + 1);
    }
    return normalizedPath.substr(0, slash);
}

std::optional<std::string> includePathFromLine(const std::string& sourceLine,
                                               bool& recognized) {
    recognized = false;
    std::size_t position = sourceLine.find_first_not_of(" \t\r");
    if (position == std::string::npos) return std::nullopt;
    if (std::isdigit(static_cast<unsigned char>(sourceLine[position]))) {
        while (position < sourceLine.size() &&
               std::isdigit(static_cast<unsigned char>(sourceLine[position]))) ++position;
        if (position < sourceLine.size() &&
            (sourceLine[position] == ' ' || sourceLine[position] == '\t')) {
            while (position < sourceLine.size() &&
                   (sourceLine[position] == ' ' || sourceLine[position] == '\t')) ++position;
        } else {
            position = sourceLine.find_first_not_of(" \t\r");
        }
    }
    if (position == std::string::npos) return std::nullopt;
    constexpr char keyword[] = "INCLUDE";
    if (sourceLine.size() - position < sizeof(keyword) - 1) return std::nullopt;
    for (std::size_t i = 0; i < sizeof(keyword) - 1; ++i)
        if (std::toupper(static_cast<unsigned char>(sourceLine[position + i])) != keyword[i])
            return std::nullopt;
    position += sizeof(keyword) - 1;
    if (position < sourceLine.size() &&
        !std::isspace(static_cast<unsigned char>(sourceLine[position])))
        return std::nullopt;
    recognized = true;
    while (position < sourceLine.size() &&
           std::isspace(static_cast<unsigned char>(sourceLine[position]))) ++position;
    if (position >= sourceLine.size() || sourceLine[position] != '"')
        throw std::runtime_error("INCLUDE requires a quoted file path");
    ++position;
    std::string path;
    bool closed = false;
    while (position < sourceLine.size()) {
        if (sourceLine[position] == '"') {
            if (position + 1 < sourceLine.size() && sourceLine[position + 1] == '"') {
                path.push_back('"');
                position += 2;
            } else {
                ++position;
                closed = true;
                break;
            }
        } else {
            path.push_back(sourceLine[position++]);
        }
    }
    if (!closed || path.empty()) throw std::runtime_error("invalid INCLUDE file path");
    const std::string trailing = trimSourceLine(sourceLine.substr(position));
    if (!trailing.empty() && trailing.front() != '\'')
        throw std::runtime_error("unexpected text after INCLUDE file path");
    return path;
}

// CONST and OPTION lines are module declarations and do not close the INCLUDE preamble.
bool isPreambleDeclaration(const std::string& line) {
    const std::string text = trimSourceLine(line);
    for (const std::string_view word : {std::string_view("CONST"), std::string_view("OPTION")}) {
        if (text.size() <= word.size() || !std::isspace(static_cast<unsigned char>(text[word.size()])))
            continue;
        bool same = true;
        for (std::size_t i = 0; i < word.size(); ++i)
            same = same && std::toupper(static_cast<unsigned char>(text[i])) == word[i];
        if (same) return true;
    }
    return false;
}

std::string expandIncludesRecursive(const std::string& source,
                                    runtime::StorageService* storage,
                                    const std::string& parent,
                                    std::vector<std::string>& activePaths,
                                    std::vector<std::string>& includedPaths,
                                    std::size_t depth,
                                    std::size_t& expandedBytes) {
    constexpr std::size_t maxDepth = 16;
    constexpr std::size_t maxBytes = 64 * 1024;
    if (depth > maxDepth) throw std::runtime_error("INCLUDE nesting exceeds 16 files");

    std::string expanded;
    std::istringstream input(source);
    bool headerOpen = true;
    for (std::string line; std::getline(input, line);) {
        bool isInclude = false;
        const auto path = includePathFromLine(line, isInclude);
        if (isInclude) {
            if (!headerOpen)
                throw std::runtime_error("INCLUDE directives must appear before module code");
            if (!storage)
                throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                            "INCLUDE requires a storage service");
            const std::string normalizedPath = normalizeIncludePath(*path, parent);
            if (std::find(activePaths.begin(), activePaths.end(), normalizedPath) !=
                activePaths.end())
                throw std::runtime_error("INCLUDE cycle detected at " + normalizedPath);
            // Each file is expanded once per module (QL/32-specific, ADR-012).
            if (std::find(includedPaths.begin(), includedPaths.end(), normalizedPath) !=
                includedPaths.end())
                continue;
            includedPaths.push_back(normalizedPath);
            std::string contents;
            try {
                contents = storage->readText(normalizedPath);
            } catch (const runtime::ServiceError& error) {
                throw runtime::ServiceError(error.code(), "INCLUDE \"" + normalizedPath +
                                            "\": " + error.what());
            }
            const std::string includedParent = includeParentOf(normalizedPath);
            activePaths.push_back(normalizedPath);
            const std::string included = expandIncludesRecursive(contents, storage,
                includedParent, activePaths, includedPaths, depth + 1, expandedBytes);
            activePaths.pop_back();
            expanded += included;
            continue;
        }

        if (!trimSourceLine(line).empty() && !isSourceComment(line) && !isPreambleDeclaration(line))
            headerOpen = false;
        if (line.size() + 1 > maxBytes - expandedBytes)
            throw std::runtime_error("expanded source exceeds 64 KiB");
        expandedBytes += line.size() + 1;
        expanded += line;
        expanded.push_back('\n');
    }
    return expanded;
}

// Edit-time check of one line only: lexical and statement syntax. Cross-line
// rules (labels, procedure arity, block pairing) are reported when RUN compiles
// the whole program, so an edit never needs a whole-program copy or compile.
void validateProgramLine(int number, const std::string& body) {
    std::string source = std::to_string(number);
    source.push_back(' ');
    source += body;
    source.push_back('\n');
    std::string upper = source;
    std::transform(upper.begin(), upper.end(), upper.begin(),
        [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    if (upper.find("INCLUDE") != std::string::npos) {
        (void)Lexer(source).scan();
        return;
    }
    try {
        Compiler(Lexer(source).scan()).checkLine();
    } catch (const std::runtime_error& error) {
        const std::string_view message = error.what();
        for (const char* crossLine : {"unexpected block terminator", "expected END ",
                                      "LOCAL must follow a definition header",
                                      "loop name does not identify an open loop",
                                      "SELECT requires at least one arm"})
            if (message.find(crossLine) != std::string_view::npos) return;
        throw;
    }
}

} // namespace

Interpreter::Interpreter(std::shared_ptr<runtime::StorageService> storage,
                         std::shared_ptr<runtime::ChannelService> channels,
                         std::shared_ptr<ui::Service> ui,
                         std::shared_ptr<graphics::Service> graphics,
                         std::shared_ptr<runtime::NetworkService> network,
                         std::shared_ptr<runtime::MemoryService> memory,
                         std::shared_ptr<runtime::TaskControlService> taskControl,
                         runtime::TaskId taskId,
                         std::shared_ptr<runtime::SystemControlService> systemControl,
                         std::shared_ptr<runtime::CpuFrequencyService> cpuFrequency,
                         std::shared_ptr<runtime::DisplayModeService> displayModes,
                         std::shared_ptr<runtime::SystemInfoService> systemInfo,
                         std::shared_ptr<runtime::MusicService> music,
                         std::shared_ptr<runtime::ClockService> clock)
    : uiSession_(std::make_unique<detail::UISessionState>()),
    storage_(std::move(storage)), fontRegistry_(storage_), bitmapRegistry_(storage_),
    channels_(std::move(channels)), ui_(std::move(ui)),
      graphics_(std::move(graphics)), network_(std::move(network)),
      memory_(std::move(memory)),
      cpuFrequency_(std::move(cpuFrequency)),
      displayModes_(std::move(displayModes)),
      systemInfo_(systemInfo ? std::move(systemInfo) : runtime::makeHostSystemInfoService()),
      music_(std::move(music)),
      clock_(std::move(clock)),
      taskControl_(std::move(taskControl)),
      systemControl_(std::move(systemControl)),
      session_id_(nextInterpreterSessionId.fetch_add(1, std::memory_order_relaxed)),
      task_id_(taskId) {
    if (session_id_ == 0)
        session_id_ = nextInterpreterSessionId.fetch_add(1, std::memory_order_relaxed);
    if (channels_ && storage_) channels_->directoryStorage(storage_);
    randomState_ = (static_cast<std::uint64_t>(session_id_) *
                    0x9e3779b97f4a7c15ULL) ^
                   static_cast<std::uint64_t>(
                       std::chrono::steady_clock::now().time_since_epoch().count());
}

void Interpreter::setErrorContext(runtime::ErrorCode code, std::string detail) {
    hasTrappedDetail_ = false;
    if (graphics_) {
        try { graphics_->flushTextOutputBatches(session_id_); }
        catch (...) { /* Preserve the original runtime error. */ }
    }
    errorCode_ = code;
    errorDetail_ = std::move(detail);
}

void Interpreter::abortExecution() noexcept {
    if (ui_) ui_->cancelSession(session_id_);
    execution_.reset();
    stoppedExecution_.reset();
    pendingRunSource_.clear();
    pendingInteractiveTail_.clear();
    pendingLineEdit_.reset();
    clearPager();
    clearFileJob();
    closeExecutionChannels();
    requestedPauseDurationMs_ = 0;
    // A break must leave a visible prompt and silence: music is session-owned
    // output, and program-defined windows would hide the console.
    try {
        if (music_) music_->stopSession(task_id_ != 0 ? task_id_ : session_id_);
        if (graphics_) graphics_->resetWindows(session_id_);
    } catch (...) { /* Break must always return to the prompt. */ }
}

std::string Interpreter::takePendingRunSource() noexcept {
    return std::exchange(pendingRunSource_, std::string{});
}

std::string Interpreter::takePendingInteractiveTail() noexcept {
    return std::exchange(pendingInteractiveTail_, std::string{});
}

std::optional<InteractiveLineEdit> Interpreter::takePendingLineEdit() noexcept {
    return std::exchange(pendingLineEdit_, std::nullopt);
}

std::optional<InteractiveLineEdit> Interpreter::navigateProgramEdit(
    int currentLine, int direction) {
    if (direction != -1 && direction != 1) return std::nullopt;
    auto found = program().find(currentLine);
    if (found == program().end()) return std::nullopt;
    if (direction < 0) {
        if (found == program().begin()) return std::nullopt;
        --found;
    } else {
        ++found;
        if (found == program().end()) return std::nullopt;
    }
    lastEditedLine_ = found->first;
    return InteractiveLineEdit{
        std::to_string(found->first) +
            (found->second.empty() ? std::string{} : " " + std::string(found->second)),
        found->first};
}

bool Interpreter::hasPendingInteractivePager() const noexcept {
    return pendingPagerRequest_.has_value();
}

void Interpreter::clearPager() noexcept {
    pendingPagerRequest_.reset();
    pendingPagerOffset_ = 0;
    pendingPagerPageRows_ = 1;
    pendingPagerChannel_ = 0;
    pendingPagerMarkup_ = false;
    std::string{}.swap(pendingPagerText_);
}

void Interpreter::writePagerPage(std::ostream& output, std::size_t lineCount) {
    std::size_t end = pendingPagerOffset_;
    for (std::size_t line = 0; line < lineCount && end < pendingPagerText_.size(); ++line) {
        const std::size_t newline = pendingPagerText_.find('\n', end);
        end = newline == std::string::npos ? pendingPagerText_.size() : newline + 1;
    }
    if (end == pendingPagerOffset_) return;

    const std::string page = pendingPagerText_.substr(
        pendingPagerOffset_, end - pendingPagerOffset_);
    const runtime::ChannelId channel = resolveChannel(pendingPagerChannel_);
    const bool previousMarkup = listMarkup_;
    listMarkup_ = pendingPagerMarkup_;
    try {
        emitText(output, channel, page, false);
    } catch (...) {
        listMarkup_ = previousMarkup;
        throw;
    }
    listMarkup_ = previousMarkup;
    if (channel == 0 && page.find('\n') != std::string::npos) output_column_ = 0;
    output.flush();
    pendingPagerOffset_ = end;
}

ExecutionStatus Interpreter::resumeInteractivePager(std::ostream& output) {
    if (!pendingPagerRequest_) return ExecutionStatus::Completed;
    if (!ui_) {
        clearPager();
        return ExecutionStatus::Completed;
    }

    const auto result = ui_->poll(*pendingPagerRequest_);
    if (!result) return ExecutionStatus::Suspended;
    pendingPagerRequest_.reset();

    std::string action;
    if (result->kind == ui::ResultKind::Submitted && !result->fields.empty()) {
        if (const auto* submitted = std::get_if<std::string>(&result->fields.front()))
            action = *submitted;
    }
    std::transform(action.begin(), action.end(), action.begin(), [](unsigned char c) {
        return static_cast<char>(std::toupper(c));
    });
    const auto first = action.find_first_not_of(" \t\r\n");
    const auto last = action.find_last_not_of(" \t\r\n");
    action = first == std::string::npos ? std::string{} :
        action.substr(first, last - first + 1);

    if (result->kind == ui::ResultKind::Submitted && action != "Q" && action != "QUIT") {
        writePagerPage(output, action == "L" || action == "LINE" ? 1 : pendingPagerPageRows_);
        if (pendingPagerOffset_ < pendingPagerText_.size()) {
            pendingPagerRequest_ = ui_->beginInput(session_id_,
                "Enter=Page, L=Line, Q=Quit", pagerInputOptions());
            return ExecutionStatus::Suspended;
        }
    }

    clearPager();
    return pendingInteractiveTail_.empty() ? ExecutionStatus::Completed :
                                             ExecutionStatus::InteractivePending;
}

std::string Interpreter::normalizeStoragePath(const std::string& inputPath) const {
    std::string path = inputPath;
    std::string drive;
    const auto colon = path.find(':');
    if (colon != std::string::npos) {
        drive = path.substr(0, colon + 1);
        path.erase(0, colon + 1);
        while (!path.empty() && path.front() == '/') path.erase(path.begin());
    } else if (!path.empty() && path.front() != '/' && !current_directory_.empty()) {
        path = current_directory_ + "/" + path;
    }
    std::vector<std::string> parts;
    std::size_t start = 0;
    while (start <= path.size()) {
        const auto end = path.find('/', start);
        const auto component = path.substr(start, end == std::string::npos ? end : end - start);
        if (component.empty() || component == ".") {}
        else if (component == "..") {
            if (!parts.empty()) parts.pop_back();
            else if (drive.empty())
                throw runtime::ServiceError(runtime::ServiceErrorCode::InvalidPath,
                                            "storage path cannot escape the configured root");
        }
        else parts.push_back(component);
        if (end == std::string::npos) break;
        start = end + 1;
    }
    std::string result = drive;
    if (!drive.empty()) result += "/";
    for (const auto& part : parts) {
        if (!result.empty() && result.back() != '/') result += "/";
        result += part;
    }
    return result;
}

std::string Interpreter::directoryListing(const std::string& rawPath, bool catalog) {
    if (!storage_) throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                "storage service unavailable");
    std::string path;
    std::string pattern;
    if (!rawPath.empty()) {
        std::string raw = rawPath;
        const auto separator = raw.find_last_of("/:");
        const std::string leaf = separator == std::string::npos ? raw :
            raw.substr(separator + 1);
        if (hasWildcard(leaf)) {
            pattern = leaf;
            raw.erase(separator == std::string::npos ? 0 : separator + 1);
            if (raw.empty()) raw = ".";
        }
        path = normalizeStoragePath(raw);
    } else {
        path = current_directory_;
    }
    // Stream the directory through the bounded cursor; a std::vector of
    // every entry needs one large contiguous block on a fragmented heap.
    std::deque<runtime::FileEntry> entries;
    const auto accept = [&](const std::string& name, bool isDirectory,
                            std::uintmax_t size) {
        if (pattern.empty() || wildcardMatch(pattern, name))
            entries.push_back(runtime::FileEntry{name, size, isDirectory});
    };
    std::unique_ptr<runtime::DirectoryCursor> cursor;
    try {
        cursor = storage_->openDirectory(path);
    } catch (const runtime::Error& error) {
        if (error.code() != runtime::ErrorCode::UnsupportedOperation) throw;
    }
    if (cursor) {
        runtime::DirectoryEntry item;
        for (;;) {
            const auto result = cursor->next(item);
            if (result == runtime::DirectoryCursorResult::End) break;
            if (result == runtime::DirectoryCursorResult::Pending) continue;
            accept(item.name, item.metadata.directory,
                   static_cast<std::uintmax_t>(item.metadata.size));
        }
    } else {
        for (const auto& item : storage_->list(path))
            accept(item.name, item.isDirectory, item.size);
    }
    std::string listing;
    if (catalog) {
        listing = catListing(std::move(entries), storage_->space(path));
    } else {
        std::size_t bytes = 0;
        for (const auto& entry : entries) bytes += entry.name.size() + 2;
        listing.reserve(bytes);
        for (const auto& entry : entries)
            listing += entry.name + (entry.isDirectory ? "/" : "") + "\n";
    }
    return listing;
}

bool Interpreter::programFileCommand(const std::string& verb,
                                     const std::vector<std::string>& paths, bool force) {
    if (!storage_) throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                "storage service unavailable");
    if (!pendingFileJob_) {
        runtime::fileops::Plan plan;
        if (verb == "MKDIR") {
            runtime::fileops::makeDirectory(*storage_, normalizeStoragePath(paths[0]));
            return true;
        }
        if (verb == "DELETE") {
            plan = runtime::fileops::planDelete(*storage_, normalizeStoragePath(paths[0]), force);
        } else if (verb == "RMDIR") {
            plan = runtime::fileops::planRemoveDirectory(
                *storage_, normalizeStoragePath(paths[0]), current_directory_, force);
        } else {
            const std::string& destination = paths[1];
            const bool directoryHint = !destination.empty() &&
                (destination.back() == '/' || destination.back() == ':');
            plan = runtime::fileops::planTransfer(*storage_, normalizeStoragePath(paths[0]),
                normalizeStoragePath(destination), directoryHint, force, verb == "MOVE");
        }
        // Programs never prompt: what the shell would ask about needs FORCE.
        if (plan.needsConfirmation && !force)
            throw runtime::ServiceError(runtime::ServiceErrorCode::PermissionDenied,
                                        verb + " needs FORCE in a program");
        pendingFileJob_ = std::make_unique<runtime::fileops::Job>(*storage_, std::move(plan));
        fileJobFromProgram_ = true;
    }
    bool done = false;
    try {
        done = pendingFileJob_->run(std::chrono::milliseconds(20));
    } catch (...) {
        clearFileJob();
        throw;
    }
    if (done) clearFileJob();
    return done;
}

void Interpreter::clearFileJob() noexcept {
    pendingFileConfirm_.reset();
    pendingFileJob_.reset();
    fileJobFromProgram_ = false;
    fileJobOutput_ = nullptr;
}

void Interpreter::writeTextToChannel(std::ostream& output, runtime::ChannelId channel,
                                     std::string_view text) {
    channel = resolveChannel(channel);
    emitText(output, channel, std::string(text));
    if (channel == 0 && text.find('\n') != std::string_view::npos) output_column_ = 0;
}

void Interpreter::writeEndpoint(std::ostream& output, runtime::ChannelId endpoint,
                                const std::string& text) {
    if (listMarkup_ && text.find(language::kListMarkup) != std::string::npos) {
        writeMarkedEndpoint(output, endpoint, text);
        return;
    }
    if (endpoint == 0) {
        output << text;
    } else if (endpoint == 1) {
        if (graphics_) graphics_->writeText(session_id_, text);
        else output << text;
    } else {
        if (!channels_)
            throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                        "channel output unavailable");
        const auto opened = channels_->listOpen(session_id_);
        const auto info = std::find_if(opened.begin(), opened.end(),
            [&](const runtime::ChannelInfo& item) { return item.handle == endpoint; });
        if (info != opened.end() && info->type == runtime::ChannelType::Window) {
            if (!graphics_)
                throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                            "screen output is unavailable");
            graphics_->writeText(session_id_, endpoint, text);
        } else {
            channels_->write(session_id_, endpoint, text);
        }
    }
}

// True when text written to the endpoint is drawn in a graphics window.
bool Interpreter::isScreenEndpoint(runtime::ChannelId endpoint) {
    if (!graphics_ || endpoint == 0) return false;
    if (endpoint == 1) return true;
    if (!channels_) return false;
    const auto opened = channels_->listOpen(session_id_);
    const auto info = std::find_if(opened.begin(), opened.end(),
        [&](const runtime::ChannelInfo& item) { return item.handle == endpoint; });
    return info != opened.end() && info->type == runtime::ChannelType::Window;
}

// Plays LIST FORMAT colour markup as INK changes on a screen endpoint and
// restores the original ink; other endpoints receive the plain text.
void Interpreter::writeMarkedEndpoint(std::ostream& output, runtime::ChannelId endpoint,
                                      const std::string& text) {
    const bool screen = isScreenEndpoint(endpoint);
    const bool previousMarkup = listMarkup_;
    listMarkup_ = false;
    if (!screen) {
        try { writeEndpoint(output, endpoint, language::stripListMarkup(text)); }
        catch (...) { listMarkup_ = previousMarkup; throw; }
        listMarkup_ = previousMarkup;
        return;
    }
    const auto base = graphics_->inkColor(session_id_, endpoint);
    const auto restore = [&] { try { graphics_->setInk(session_id_, endpoint, base); } catch (...) {} };
    try {
        for (std::size_t at = 0; at < text.size();) {
            const std::size_t mark = text.find(language::kListMarkup, at);
            if (mark == std::string::npos || mark > at)
                writeEndpoint(output, endpoint, text.substr(at, mark == std::string::npos ?
                                                                 std::string::npos : mark - at));
            if (mark == std::string::npos) break;
            const char code = mark + 1 < text.size() ? text[mark + 1] : 'R';
            if (code >= '0' && code <= '7')
                graphics_->setInk(session_id_, endpoint, static_cast<graphics::ColorIndex>(code - '0'));
            else graphics_->setInk(session_id_, endpoint, base);
            at = mark + 2;
        }
    } catch (...) {
        restore();
        listMarkup_ = previousMarkup;
        throw;
    }
    restore();
    listMarkup_ = previousMarkup;
}

void Interpreter::emitText(std::ostream& output, runtime::ChannelId endpoint,
                           const std::string& text, bool mirror) {
    writeEndpoint(output, endpoint, text);
    if (mirror && !mirrors_.empty()) mirrorText(output, endpoint, text);
}

void Interpreter::mirrorText(std::ostream& output, runtime::ChannelId source,
                             const std::string& text) {
    const auto found = mirrors_.find(source);
    if (found == mirrors_.end() || emittingMirror_) return;
    emittingMirror_ = true;
    for (auto& mirror : found->second) {
        if (mirror.disabled) continue;
        try {
            if (!channelIsOpen(mirror.destination)) {
                mirror.disabled = true;
                mirror.failure = "target closed";
            } else if (mirror.destination > 1 && channels_) {
                const auto opened = channels_->listOpen(session_id_);
                const auto info = std::find_if(opened.begin(), opened.end(),
                    [&](const runtime::ChannelInfo& item) {
                        return item.handle == mirror.destination;
                    });
                if (info != opened.end() && info->type != runtime::ChannelType::Window)
                    mirror.dropped += channels_->writeNonBlocking(
                        session_id_, mirror.destination,
                        listMarkup_ ? language::stripListMarkup(text) : text);
                else
                    writeEndpoint(output, mirror.destination, text);
            } else {
                writeEndpoint(output, mirror.destination, text);
            }
        } catch (const std::exception& error) {
            mirror.disabled = true;
            mirror.failure = error.what();
        } catch (...) {
            mirror.disabled = true;
            mirror.failure = "write failed";
        }
    }
    emittingMirror_ = false;
}

void Interpreter::failMirror(runtime::ChannelId source, runtime::ChannelId destination,
                             const std::string& reason) {
    const auto found = mirrors_.find(source);
    if (found == mirrors_.end()) return;
    for (auto& mirror : found->second)
        if (mirror.destination == destination) {
            mirror.disabled = true;
            mirror.failure = reason;
        }
}

std::vector<runtime::ChannelId> Interpreter::graphicsMirrorTargets(
        runtime::ChannelId source) {
    std::vector<runtime::ChannelId> targets;
    const auto found = mirrors_.find(source);
    if (found == mirrors_.end() || emittingMirror_) return targets;
    std::vector<runtime::ChannelInfo> opened;
    if (channels_) opened = channels_->listOpen(session_id_);
    for (auto& mirror : found->second) {
        if (mirror.disabled) continue;
        const auto destination = mirror.destination;
        if (destination <= 1) { targets.push_back(destination); continue; }
        const auto info = std::find_if(opened.begin(), opened.end(),
            [&](const runtime::ChannelInfo& item) { return item.handle == destination; });
        if (info == opened.end()) {
            mirror.disabled = true;
            mirror.failure = "target closed";
        } else if (info->type == runtime::ChannelType::Window) {
            targets.push_back(destination);
        }
    }
    return targets;
}

void Interpreter::addMirror(runtime::ChannelId source, runtime::ChannelId destination) {
    const runtime::ChannelId from = resolveChannel(source);
    const runtime::ChannelId to = resolveChannel(destination);
    if (from == to)
        throw runtime::ServiceError(runtime::ServiceErrorCode::InvalidHandle,
                                    "a channel cannot mirror to itself");
    if (to > 1) {
        const auto opened = channels_ ? channels_->listOpen(session_id_)
                                      : std::vector<runtime::ChannelInfo>{};
        const auto info = std::find_if(opened.begin(), opened.end(),
            [&](const runtime::ChannelInfo& item) { return item.handle == to; });
        if (info == opened.end() ||
            (info->type != runtime::ChannelType::Window &&
             info->type != runtime::ChannelType::File &&
             info->type != runtime::ChannelType::Serial &&
             info->type != runtime::ChannelType::Null))
            throw runtime::ServiceError(runtime::ServiceErrorCode::InvalidHandle,
                                        "mirror target must be a text output channel");
    }
    // Mirrors apply to primary writes only, so a relation may not chain or loop.
    if (mirrors_.count(to))
        throw runtime::ServiceError(runtime::ServiceErrorCode::InvalidHandle,
                                    "mirror chains and cycles are not supported");
    for (const auto& entry : mirrors_)
        for (const auto& mirror : entry.second)
            if (mirror.destination == from)
                throw runtime::ServiceError(runtime::ServiceErrorCode::InvalidHandle,
                                            "mirror chains and cycles are not supported");
    auto& list = mirrors_[from];
    for (auto& mirror : list) {
        if (mirror.destination != to) continue;
        mirror = Mirror{to, false, 0, {}};
        return;
    }
    if (list.size() >= 4) {
        if (list.empty()) mirrors_.erase(from);
        throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                    "a channel can have at most 4 mirrors");
    }
    list.push_back(Mirror{to, false, 0, {}});
}

void Interpreter::deleteMirrors(runtime::ChannelId destination) {
    runtime::ChannelId target = destination;
    try { target = resolveChannel(destination); } catch (const runtime::ServiceError&) {}
    for (auto entry = mirrors_.begin(); entry != mirrors_.end();) {
        auto& list = entry->second;
        list.erase(std::remove_if(list.begin(), list.end(),
            [&](const Mirror& mirror) {
                return mirror.destination == target || mirror.destination == destination;
            }), list.end());
        if (list.empty()) entry = mirrors_.erase(entry);
        else ++entry;
    }
}

void Interpreter::removeMirrorsFor(runtime::ChannelId channel) {
    mirrors_.erase(channel);
    deleteMirrors(channel);
}

std::string Interpreter::mirrorListing() const {
    std::string listing;
    for (const auto& entry : mirrors_)
        for (const auto& mirror : entry.second) {
            listing += "MIRROR #" + std::to_string(entry.first) + " TO #" +
                       std::to_string(mirror.destination);
            if (mirror.dropped != 0)
                listing += " dropped " + std::to_string(mirror.dropped) + " bytes";
            if (mirror.disabled) listing += " DISABLED: " + mirror.failure;
            listing += "\n";
        }
    return listing.empty() ? "No mirrors\n" : listing;
}

ExecutionStatus Interpreter::startFileJob(runtime::fileops::Plan plan, std::ostream& output,
                                          const char* commandName) {
    clearFileJob();
    const bool confirm = plan.needsConfirmation;
    const std::string prompt = plan.confirmation;
    pendingFileJob_ = std::make_unique<runtime::fileops::Job>(*storage_, std::move(plan));
    if (confirm) {
        if (!ui_) {
            clearFileJob();
            throw std::runtime_error(std::string(commandName) +
                " needs confirmation but no interactive UI is available; add FORCE");
        }
        pendingFileConfirm_ = ui_->beginInput(session_id_, prompt, confirmInputOptions());
        return ExecutionStatus::Suspended;
    }
    fileJobLastProgress_ = std::chrono::steady_clock::now();
    return runFileJob(output);
}

ExecutionStatus Interpreter::runFileJob(std::ostream& output) {
    fileJobOutput_ = &output;
    bool done = false;
    try {
        done = pendingFileJob_->run(std::chrono::milliseconds(20));
    } catch (...) {
        clearFileJob();
        pendingInteractiveTail_.clear();
        throw;
    }
    if (!done) {
        // Long jobs report on a throttled cadence so the shell never looks frozen.
        const auto now = std::chrono::steady_clock::now();
        if (now - fileJobLastProgress_ >= std::chrono::milliseconds(1500)) {
            fileJobLastProgress_ = now;
            writeTextToChannel(output, default_output_channel_,
                               pendingFileJob_->progressText() + "...\n");
        }
        return ExecutionStatus::Yielded;
    }
    const auto& plan = pendingFileJob_->plan();
    if (plan.count() > 1 || plan.recursive)
        writeTextToChannel(output, default_output_channel_, pendingFileJob_->summary() + "\n");
    clearFileJob();
    return pendingInteractiveTail_.empty() ? ExecutionStatus::Completed :
                                             ExecutionStatus::InteractivePending;
}

ExecutionStatus Interpreter::resumeFileJob(std::ostream& output) {
    if (pendingFileConfirm_) {
        if (!ui_) {
            clearFileJob();
            return ExecutionStatus::Completed;
        }
        const auto result = ui_->poll(*pendingFileConfirm_);
        if (!result) return ExecutionStatus::Suspended;
        pendingFileConfirm_.reset();
        std::string answer;
        if (result->kind == ui::ResultKind::Submitted && !result->fields.empty()) {
            if (const auto* submitted = std::get_if<std::string>(&result->fields.front()))
                answer = *submitted;
        }
        const auto first = answer.find_first_not_of(" \t\r\n");
        const bool yes = first != std::string::npos &&
            std::toupper(static_cast<unsigned char>(answer[first])) == 'Y';
        if (!yes) {
            writeTextToChannel(output, default_output_channel_, "Cancelled\n");
            clearFileJob();
            return pendingInteractiveTail_.empty() ? ExecutionStatus::Completed :
                                                     ExecutionStatus::InteractivePending;
        }
    }
    fileJobLastProgress_ = std::chrono::steady_clock::now();
    return runFileJob(output);
}

void Interpreter::releaseGraphicsResources() noexcept {
    if (!graphics_) return;
    try {
        graphics_->closeSession(session_id_);
        for (const auto& [channel, selection] : fontRegistry_.textSelections())
            graphics_->setTextFont(session_id_, channel,
                &fontRegistry_.get(selection.handle), selection.style);
        for (const auto& [channel, selection] : fontRegistry_.graphicsSelections())
            graphics_->setGraphicsFont(session_id_, channel,
                &fontRegistry_.get(selection.handle), selection.style);
    } catch (...) {
        // Resource cleanup must not prevent an interactive session from
        // returning to its prompt.
    }
}

void Interpreter::discardGraphicsResources() noexcept {
    if (!graphics_) return;
    try {
        graphics_->discardSession(session_id_);
    } catch (...) {
        // Recovery cleanup must not prevent task cancellation or error handling.
    }
}

namespace {
class SpillHasher final : public runtime::TextStreamSink {
public:
    void write(std::string_view chunk) override { update(chunk.data(), chunk.size()); }
    void update(const void* data, std::size_t size) {
        const auto* bytes = static_cast<const unsigned char*>(data);
        for (std::size_t i = 0; i < size; ++i) {
            hash = (hash ^ bytes[i]) * 1099511628211ull;
            ++count;
        }
    }
    std::uint64_t hash = 1469598103934665603ull;
    std::uint64_t count = 0;
};

class ProgramListingSource final : public runtime::TextStreamSource {
public:
    explicit ProgramListingSource(const ProgramStore& program) : program_(program) {}
    void writeTo(runtime::TextStreamSink& sink) const override {
        char number[24];
        for (const auto& [line, body] : program_) {
            const auto converted = std::to_chars(number, number + sizeof(number), line);
            sink.write(std::string_view(number, static_cast<std::size_t>(converted.ptr - number)));
            if (!body.empty()) {
                sink.write(" ");
                sink.write(body);
            }
            sink.write("\n");
        }
    }

private:
    const ProgramStore& program_;
};
} // namespace

#if defined(QL32_SPILL_TIMING)
#if defined(ARDUINO) || defined(ESP_PLATFORM)
#include "esp_rom_sys.h"
#define QL32_SPILL_PRINTF esp_rom_printf
#else
#define QL32_SPILL_PRINTF std::printf
#endif
#define QL32_SPILL_T0() const auto spillT0 = std::chrono::steady_clock::now()
#define QL32_SPILL_LOG(what, bytes) QL32_SPILL_PRINTF("SPILLTIME %s bytes=%llu ms=%lld\n", what, static_cast<unsigned long long>(bytes), \
    static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - spillT0).count()))
#else
#define QL32_SPILL_T0() ((void)0)
#define QL32_SPILL_LOG(what, bytes) ((void)0)
#endif

bool Interpreter::spillProgramForRun() {
    QL32_SPILL_T0();
    if (programSpill_ || program_.empty() || !storage_ || !memory_) return false;
    const auto& policy = memory_->admissionPolicy();
    // The preferred volume (SD card) is only used when it is present, has room and accepts the write;
    // every failure falls back to the always-available base volume.
    std::vector<std::pair<std::string, bool>> volumes;
    if (!policy.programSpillPreferredPath.empty()) volumes.emplace_back(policy.programSpillPreferredPath, true);
    if (!policy.programSpillPath.empty() && policy.programSpillPath != policy.programSpillPreferredPath)
        volumes.emplace_back(policy.programSpillPath, false);
    if (volumes.empty()) return false;
    const auto slotName = [this](const std::string& base, int attempt) {
        std::string candidate = base + "-" + std::to_string(session_id_);
        if (attempt) candidate += "." + std::to_string(attempt);
        return candidate;
    };
    const auto hashFile = [this](const std::string& file) {
        auto reader = storage_->openRead(file);
        SpillHasher result;
        std::uint8_t buffer[256];
        std::uint64_t offset = 0;
        for (;;) {
            const std::size_t got = reader->readAt(offset, buffer, sizeof(buffer));
            if (got == 0) break;
            result.update(buffer, got);
            offset += got;
        }
        return result;
    };
    try {
        ProgramListingSource source(program_);
        SpillHasher expected;
        source.writeTo(expected);
        if (expected.count < policy.programSpillMinBytes) return false;
        // Existing files are never overwritten: after a reset the previous run's recovery files
        // still belong to the user. A leftover holding exactly this program, on either volume, is adopted.
        for (const auto& volume : volumes) {
            for (int attempt = 0; attempt < 16; ++attempt) {
                try {
                    const std::string candidate = slotName(volume.first, attempt);
                    // Slots fill in order, and every probe of a missing SPIFFS file costs ~200 ms.
                    if (!storage_->exists(candidate)) break;
                    if (!storage_->exists(candidate + ".meta")) continue;
                    const SpillHasher found = hashFile(candidate);
                    if (found.count != expected.count || found.hash != expected.hash) continue;
                    programSpill_ = ProgramSpill{candidate, expected.count, expected.hash};
                    program_.clear();
                    QL32_SPILL_LOG("adopt", expected.count);
                    return true;
                } catch (...) {
                    break;  // volume unavailable
                }
            }
        }
        for (const auto& volume : volumes) {
            std::string path;
            try {
                // A card's free-space query walks the FAT (about 2 s on a 3 GB card), so the preferred
                // volume is not asked: a full card fails the write below and falls back like any other failure.
                if (!volume.second) {
                    const auto space = storage_->space(volume.first);
                    if (space.known) {
                        const std::uint64_t usable = space.free > space.reserve ? space.free - space.reserve : 0;
                        if (usable < expected.count + 4096) continue;
                    }
                }
                // A sidecar without a recovery file protects no user data and is simply replaced.
                for (int attempt = 0; attempt < 16 && path.empty(); ++attempt) {
                    const std::string candidate = slotName(volume.first, attempt);
                    if (!storage_->exists(candidate)) path = candidate;
                }
                if (path.empty()) continue;
                storage_->writeTextStreamAtomic(path, source);
                // Verify by streaming the file back before the RAM copy is dropped.
                const SpillHasher actual = hashFile(path);
                if (actual.count != expected.count || actual.hash != expected.hash)
                    throw std::runtime_error("program spill verification failed");
                // The recovery file is plain numbered BASIC (LOAD-able); the sidecar records what it should be.
                storage_->writeText(path + ".meta", "Q32RECOVER1 session=" + std::to_string(session_id_) +
                                                        " bytes=" + std::to_string(expected.count) +
                                                        " fnv=" + std::to_string(expected.hash) + "\n");
                programSpill_ = ProgramSpill{path, expected.count, expected.hash};
                program_.clear();
                QL32_SPILL_LOG(volume.second ? "write+verify preferred" : "write+verify", expected.count);
                return true;
            } catch (...) {
                QL32_SPILL_LOG("volume failed", 0);
                if (!path.empty()) {
                    // The names were unused before this call, so both files are ours to drop.
                    try { if (storage_->exists(path)) storage_->remove(path); } catch (...) {}
                    try { if (storage_->exists(path + ".meta")) storage_->remove(path + ".meta"); } catch (...) {}
                }
            }
        }
    } catch (...) {
    }
    return false;
}

void Interpreter::discardProgramSpill() noexcept {
    if (!programSpill_) return;
    // Sidecar first: an interrupted discard then leaves a plain, LOAD-able recovery file, never an orphan sidecar.
    try { if (storage_->exists(programSpill_->path + ".meta")) storage_->remove(programSpill_->path + ".meta"); }
    catch (...) {}
    try { storage_->remove(programSpill_->path); } catch (...) {}
    programSpill_.reset();
}

ProgramStore& Interpreter::program() {
    if (!programSpill_) return program_;
    QL32_SPILL_T0();
    // Transactional streaming restore: nothing changes unless the whole file verifies.
    auto reader = storage_->openRead(programSpill_->path);
    ProgramStore restored;
    SpillHasher check;
    std::string pending;
    const auto addLine = [&restored](std::string_view line) {
        int number = 0;
        const auto parsed = std::from_chars(line.data(), line.data() + line.size(), number);
        if (parsed.ec != std::errc{}) return;
        std::string_view body(parsed.ptr, static_cast<std::size_t>(line.data() + line.size() - parsed.ptr));
        if (!body.empty() && body.front() == ' ') body.remove_prefix(1);
        restored.set(number, body);
    };
    std::uint8_t buffer[256];
    std::uint64_t offset = 0;
    for (;;) {
        const std::size_t got = reader->readAt(offset, buffer, sizeof(buffer));
        if (got == 0) break;
        offset += got;
        check.update(buffer, got);
        for (std::size_t i = 0; i < got; ++i) {
            if (buffer[i] == '\n') {
                addLine(pending);
                pending.clear();
            } else {
                pending.push_back(static_cast<char>(buffer[i]));
            }
        }
    }
    if (!pending.empty()) addLine(pending);
    if (check.count != programSpill_->bytes || check.hash != programSpill_->hash)
        throw std::runtime_error("program recovery file " + programSpill_->path +
                                 " is damaged; it was not removed");
    program_.swap(restored);
    QL32_SPILL_LOG("restore", check.count);
    discardProgramSpill();
    return program_;
}

Interpreter::~Interpreter() {
    // A still-spilled program is deliberately left on disk: it may be the only copy.
    if (ui_) ui_->cancelSession(session_id_);
    if (channels_) channels_->closeSession(session_id_);
    if (graphics_) graphics_->closeSession(session_id_);
}

std::vector<runtime::ChannelInfo> Interpreter::channelInventory() const {
    std::vector<runtime::ChannelInfo> result{
        {0, runtime::ChannelType::Console},
        {1, runtime::ChannelType::Window}
    };
    if (channels_) {
        auto opened = channels_->listOpen(session_id_);
        result.insert(result.end(), opened.begin(), opened.end());
    }
    std::sort(result.begin(), result.end(), [](const auto& left, const auto& right) {
        return left.handle < right.handle;
    });
    return result;
}

std::size_t Interpreter::openChannelCount() const {
    return channels_ ? channels_->listOpen(session_id_).size() : 0;
}

bool Interpreter::channelIsOpen(runtime::ChannelId channel) const {
    if (channel <= 1) return true;
    if (!channels_) return false;
    const auto open = channels_->listOpen(session_id_);
    return std::any_of(open.begin(), open.end(), [&](const runtime::ChannelInfo& entry) {
        return entry.handle == channel;
    });
}

runtime::ChannelId Interpreter::resolveChannel(runtime::ChannelId channel) const {
    if (!channelIsOpen(channel))
        throw runtime::ServiceError(runtime::ServiceErrorCode::InvalidHandle,
                                    "channel handle is not open for this session");
    const auto binding = channel_bindings_.find(channel);
    const runtime::ChannelId endpoint =
        binding == channel_bindings_.end() ? channel : binding->second;
    if (!channelIsOpen(endpoint))
        throw runtime::ServiceError(runtime::ServiceErrorCode::InvalidHandle,
                                    "bound channel endpoint is no longer open");
    return endpoint;
}

void Interpreter::setDefaultOutputChannel(runtime::ChannelId channel) {
    if (!channelIsOpen(channel))
        throw runtime::ServiceError(runtime::ServiceErrorCode::InvalidHandle,
                                    "default output channel is not open");
    default_output_channel_ = channel;
}

void Interpreter::bindChannel(runtime::ChannelId source,
                              runtime::ChannelId destination) {
    if (!channelIsOpen(source) || !channelIsOpen(destination))
        throw runtime::ServiceError(runtime::ServiceErrorCode::InvalidHandle,
                                    "channel binding endpoint is not open");
    if (source == destination) {
        channel_bindings_.erase(source);
        return;
    }
    const runtime::ChannelId endpoint = resolveChannel(destination);
    if (!channelIsOpen(endpoint))
        throw runtime::ServiceError(runtime::ServiceErrorCode::InvalidHandle,
                                    "bound channel endpoint is no longer open");
    if (endpoint == source) channel_bindings_.erase(source);
    else channel_bindings_[source] = endpoint;
}

void Interpreter::closeChannel(runtime::ChannelId channel) {
    if (channel < 2)
        throw runtime::ServiceError(runtime::ServiceErrorCode::InvalidHandle,
                                    "reserved channels cannot be closed yet");
    if (!channels_)
        throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                    "channel service unavailable");
    if (!channelIsOpen(channel))
        throw runtime::ServiceError(runtime::ServiceErrorCode::InvalidHandle,
                                    "channel is not open for this session");
    const auto opened = channels_->listOpen(session_id_);
    const auto endpoint = std::find_if(opened.begin(), opened.end(),
        [&](const runtime::ChannelInfo& item) { return item.handle == channel; });
    if (endpoint != opened.end() && endpoint->type == runtime::ChannelType::Window && graphics_)
        graphics_->closeWindow(session_id_, channel);
    fontRegistry_.clearChannel(channel);
    if (graphics_) graphics_->clearFontSelections(session_id_, channel);
    channels_->close(session_id_, channel);
    executionChannels_.erase(std::remove(executionChannels_.begin(),
        executionChannels_.end(), channel), executionChannels_.end());
    channel_bindings_.erase(channel);
    removeMirrorsFor(channel);
    for (auto binding = channel_bindings_.begin(); binding != channel_bindings_.end();) {
        if (binding->second == channel) binding = channel_bindings_.erase(binding);
        else ++binding;
    }
}

void Interpreter::closeExecutionChannels() noexcept {
    if (graphics_) {
        try { graphics_->flushTextOutputBatches(session_id_); }
        catch (...) { /* Cleanup must not replace the program's result or error. */ }
    }
    if (channels_) channels_->cancelPendingOperations(session_id_);
    if (ui_ && ui_->keyInput()) ui_->keyInput()->release(session_id_);
    if (persistentSessionResources_) return;
    if (!channels_) {
        executionChannels_.clear();
        return;
    }
    const auto channels = std::move(executionChannels_);
    executionChannels_.clear();
    for (auto channel = channels.rbegin(); channel != channels.rend(); ++channel) {
        try {
            if (channelIsOpen(*channel)) closeChannel(*channel);
        } catch (...) {
            // Cleanup must not replace the program's original result or error.
        }
    }
}

detail::InstructionSequence detail::compileSource(const std::string& source,
                                                  const runtime::MemoryService* memory) {
    Lexer lexer(source);
    std::unordered_set<std::string> declared;
    std::size_t operations = 0;
    const std::size_t tokenCount = lexer.countTokens(&declared, &operations);
    if (memory) {
        // The compile peak is the largest transient; a finished task's retained
        // last frame is rebuilt on demand, so release it first.
        memory->reclaim();
        // Tokens are streamed per line; bytecode and tables dominate the peak.
        // Calibrated on the CYD: ~58 B of peak heap per instruction, and
        // bytecode-producing tokens track instruction count better than all tokens.
        const std::uint64_t estimate = std::uint64_t{operations} * 60;
        if (const auto failure = memory->admissionFailure(
                "program of " + std::to_string(tokenCount) + " tokens", estimate, 2048))
            throw std::runtime_error(*failure + "; shorten the program");
    }
    Compiler compiler(source, std::move(declared));
    return compiler.compile();
}

detail::InstructionSequence detail::compileExpression(
    const std::string& source, const InstructionSequence& enclosing) {
    Compiler compiler(Lexer(source).scan(), &enclosing);
    return compiler.compileExpression();
}

detail::InstructionSequence detail::compileStatements(
    const std::string& source, const InstructionSequence& enclosing) {
    Compiler compiler(Lexer(source).scan(), &enclosing);
    return compiler.compileStatements();
}

std::string detail::expandIncludes(const std::string& source,
                                   runtime::StorageService* storage,
                                   const std::string& sourcePath) {
    std::vector<std::string> activePaths;
    std::string parent;
    if (!sourcePath.empty()) {
        const std::string normalized = normalizeIncludePath(sourcePath, {}, true);
        activePaths.push_back(normalized);
        parent = includeParentOf(normalized);
    }
    std::vector<std::string> includedPaths = activePaths;
    std::size_t expandedBytes = 0;
    return expandIncludesRecursive(source, storage, parent, activePaths, includedPaths, 0,
                                   expandedBytes);
}

void Interpreter::executeInteractive(const std::string& source, std::ostream& output) {
    auto status = executeInteractiveResumable(source, output);
    while (status == ExecutionStatus::WaitingTime || status == ExecutionStatus::Yielded) {
        if (status == ExecutionStatus::WaitingTime)
            std::this_thread::sleep_for(
                std::chrono::milliseconds(requestedPauseDurationMs_));
        status = resume(output);
    }
    if (status == ExecutionStatus::Suspended || status == ExecutionStatus::WaitingChannel ||
        status == ExecutionStatus::WaitingTime || status == ExecutionStatus::InteractivePending)
        throw std::runtime_error("execution suspended; use executeResumable() and resume()");
}

ExecutionStatus Interpreter::executeInteractiveResumable(
    const std::string& source, std::ostream& output, runtime::CancellationToken stop) {
    return executeInteractiveSlice(source, output,
        std::numeric_limits<std::size_t>::max(), stop);
}

ExecutionStatus Interpreter::executeInteractiveSlice(
    const std::string& source, std::ostream& output, std::size_t instructionBudget,
    runtime::CancellationToken stop) {
    if (instructionBudget == 0)
        throw std::invalid_argument("interactive instruction budget must be positive");
    auto trim = [](std::string value) {
        const auto first = value.find_first_not_of(" \t\r");
        if (first == std::string::npos) return std::string{};
        const auto last = value.find_last_not_of(" \t\r");
        return value.substr(first, last - first + 1);
    };
    auto command = [&](const std::string& line) {
        std::string value = trim(line);
        std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) {
            return static_cast<char>(std::toupper(c));
        });
        return value;
    };
    auto lineNumberEnd = [](const std::string& line) -> std::size_t {
        std::size_t i = 0;
        while (i < line.size() && line[i] >= '0' && line[i] <= '9') ++i;
        if (i == 0 || (i < line.size() && line[i] != ' ' && line[i] != '\t' && line[i] != '\r'))
            return 0;
        return i;
    };
    auto parseQuotedPath = [&](const std::string& text, const char* commandName) {
        if (text.empty() || text.front() != '"')
            throw std::runtime_error(std::string(commandName) + " requires a quoted relative path");
        std::string path;
        std::size_t i = 1;
        bool closed = false;
        while (i < text.size()) {
            if (text[i] == '"') {
                if (i + 1 < text.size() && text[i + 1] == '"') {
                    path.push_back('"');
                    i += 2;
                } else {
                    ++i;
                    closed = true;
                    break;
                }
            } else {
                path.push_back(text[i++]);
            }
        }
        if (!closed || !trim(text.substr(i)).empty())
            throw std::runtime_error("invalid quoted file command path");
        return path;
    };
    auto parsePathValue = [&](const std::string& text, const char* commandName) {
        const std::string value = trim(text);
        if (value.empty())
            throw std::runtime_error(std::string(commandName) + " requires a path");
        if (value.front() == '"') return parseQuotedPath(value, commandName);
        std::string name = value;
        std::transform(name.begin(), name.end(), name.begin(),
            [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        const auto found = variables_.find(name);
        if (found == variables_.end() || !std::holds_alternative<std::string>(found->second))
            throw std::runtime_error(std::string(commandName) +
                                     " path must be a quoted string or string variable");
        return std::get<std::string>(found->second);
    };
    auto commandPathValue = [&](const std::string& text, const char* commandName) {
        const std::string value = trim(text);
        if (value.empty()) throw std::runtime_error(std::string(commandName) + " requires a path");
        if (value.front() == '"') return parseQuotedPath(value, commandName);
        std::string name = value;
        std::transform(name.begin(), name.end(), name.begin(),
            [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        const auto found = variables_.find(name);
        if (found != variables_.end() && std::holds_alternative<std::string>(found->second))
            return std::get<std::string>(found->second);
        return value;
    };
    auto normalizePath = [&](const std::string& inputPath) {
        return normalizeStoragePath(inputPath);
    };
    auto splitRenamePaths = [&](const std::string& text) {
        bool quoted = false;
        std::size_t separator = std::string::npos;
        for (std::size_t i = 0; i < text.size(); ++i) {
            if (text[i] == '"') {
                if (quoted && i + 1 < text.size() && text[i + 1] == '"') {
                    ++i;
                    continue;
                }
                quoted = !quoted;
            } else if (text[i] == ',' && !quoted) {
                if (separator != std::string::npos)
                    throw std::runtime_error("RENAME requires exactly two paths");
                separator = i;
            }
        }
        if (separator == std::string::npos)
            throw std::runtime_error("RENAME requires source and destination paths");
        return std::pair<std::string, std::string>{
            parsePathValue(text.substr(0, separator), "RENAME"),
            parsePathValue(text.substr(separator + 1), "RENAME")};
    };
    // Splits on whitespace outside double quotes; quoted text stays in its token.
    auto splitCommandWords = [&](const std::string& text) {
        std::vector<std::string> words;
        std::string current;
        bool quoted = false;
        for (std::size_t i = 0; i < text.size(); ++i) {
            const char c = text[i];
            if (c == '"') {
                if (quoted && i + 1 < text.size() && text[i + 1] == '"') {
                    current += "\"\"";
                    ++i;
                    continue;
                }
                quoted = !quoted;
                current.push_back(c);
            } else if (!quoted && std::isspace(static_cast<unsigned char>(c))) {
                if (!current.empty()) words.push_back(std::move(current));
                current.clear();
            } else {
                current.push_back(c);
            }
        }
        if (quoted) throw std::runtime_error("unterminated quoted path");
        if (!current.empty()) words.push_back(std::move(current));
        return words;
    };
    auto takeForce = [&](std::vector<std::string>& words) {
        if (words.size() > 1 && uppercaseAscii(words.back()) == "FORCE") {
            words.pop_back();
            return true;
        }
        return false;
    };
    auto parseChannelSelector = [&](std::string selector, const char* commandName) {
        selector = trim(std::move(selector));
        if (selector.empty() || selector.front() != '#')
            throw std::runtime_error(std::string(commandName) + " channel must start with '#'");
        selector = trim(selector.substr(1));
        if (selector.empty())
            throw std::runtime_error(std::string(commandName) + " requires a channel handle after '#'");
        std::uint64_t channel = 0;
        const auto parsed = std::from_chars(selector.data(), selector.data() + selector.size(), channel);
        if (parsed.ec == std::errc{} && parsed.ptr == selector.data() + selector.size())
            return channel;
        std::transform(selector.begin(), selector.end(), selector.begin(),
            [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        const auto found = variables_.find(selector);
        if (found == variables_.end())
            throw std::runtime_error(std::string(commandName) +
                                     " channel must be an integer or numeric variable");
        const auto* number = std::get_if<double>(&found->second);
        if (!number || !std::isfinite(*number) || std::trunc(*number) != *number || *number < 0 ||
            *number > static_cast<double>(std::numeric_limits<std::uint64_t>::max()))
            throw std::runtime_error(std::string(commandName) +
                                     " channel handle must be a nonnegative integer");
        return static_cast<std::uint64_t>(*number);
    };
    auto writeChannelText = [&](std::uint64_t channel, const std::string& text) {
        writeTextToChannel(output, channel, text);
    };
    auto writeGeneratedListing = [&](std::uint64_t channel,
                                     const std::string& listing, bool markup = false) {
        struct MarkupScope {
            bool& flag; bool previous;
            MarkupScope(bool& f, bool on) : flag(f), previous(f) { flag = on; }
            ~MarkupScope() { flag = previous; }
        } markupScope(listMarkup_, markup);
        const runtime::ChannelId endpoint = resolveChannel(channel);
        if (!pagerEnabled_ || !ui_ || endpoint > 1) {
            writeChannelText(channel, listing);
            return false;
        }

        std::size_t columns = 80;
        std::size_t rows = 24;
        if (graphics_) {
            const auto info = graphics_->windowInfo(session_id_, endpoint);
            if (info.width != 0) columns = std::max<std::size_t>(1, info.width / 6);
            if (info.height != 0) rows = std::max<std::size_t>(1, info.height / 8);
        }
        // Avoid a second copy of a large listing when no line needs wrapping.
        bool needsWrap = false;
        for (std::size_t start = 0; start < listing.size() && !needsWrap;) {
            auto end = listing.find('\n', start);
            if (end == std::string::npos) end = listing.size();
            needsWrap = visibleLength(listing, start, end) > columns;
            start = end + 1;
        }
        std::string wrapped = needsWrap ? wrapListingText(listing, columns) : listing;
        const std::size_t totalRows = static_cast<std::size_t>(
            std::count(wrapped.begin(), wrapped.end(), '\n')) +
            (!wrapped.empty() && wrapped.back() != '\n' ? 1 : 0);
        const std::size_t pageRows = std::max<std::size_t>(1, rows > 1 ? rows - 1 : 1);
        if (totalRows <= pageRows) {
            writeChannelText(channel, wrapped);
            return false;
        }

        // Mirrors receive the whole listing once; only the display is paged.
        mirrorText(output, endpoint, listing);
        pendingPagerMarkup_ = markup;
        pendingPagerText_ = std::move(wrapped);
        pendingPagerOffset_ = 0;
        pendingPagerPageRows_ = pageRows;
        pendingPagerChannel_ = channel;
        if (graphics_) graphics_->beginPresentationBatch(session_id_);
        try {
            if (graphics_) graphics_->resetUpdateState(session_id_);
            writePagerPage(output, pageRows);
        } catch (...) {
            if (graphics_) graphics_->endPresentationBatch(session_id_);
            throw;
        }
        if (graphics_) graphics_->endPresentationBatch(session_id_);
        pendingPagerRequest_ = ui_->beginInput(session_id_,
            "Enter=Page, L=Line, Q=Quit", pagerInputOptions());
        return true;
    };
    // Debug snapshot when a DEBUG task is attached, otherwise the session variables.
    const auto variableListing = [&](bool globals) {
        std::ostringstream listing;
        using ArrayList = std::vector<std::pair<std::string, std::vector<std::size_t>>>;
        if (taskControl_ && debugTaskId_ != 0) {
            const auto snapshot = taskControl_->debugInspect(debugTaskId_);
            if (!snapshot) throw std::runtime_error("debug task is unavailable");
            if (globals) appendSortedVariables(listing, snapshot->globals, snapshot->arrays);
            else if (!snapshot->frames.empty())
                appendSortedVariables(listing, snapshot->frames.back().locals,
                                      snapshot->frames.back().arrays);
        } else if (globals) {
            appendSortedVariables(listing, variables_, ArrayList{});
        }
        return listing.str();
    };
    bool commandMode = false;
    std::istringstream probe(source);
    for (std::string line; std::getline(probe, line);) {
        const std::size_t numberEnd = lineNumberEnd(line);
        const std::string word = command(line);
        // DEFAULTS restores the factory display, including LIST FORMAT.
        if ((word == "DEFAULTS" || word.rfind("DEFAULTS ", 0) == 0) &&
            word.find("SAVE") == std::string::npos && word.find("LOAD") == std::string::npos &&
            word.find("WINDOW") == std::string::npos)
            listFormat_ = 0;
        if (numberEnd != 0 || word == "HELP" || word == "EDIT" ||
            word.rfind("EDIT ", 0) == 0 || word == "RENUMBER" ||
            word.rfind("RENUMBER ", 0) == 0 || word == "PAGER" ||
            word.rfind("PAGER ", 0) == 0 || word == "RUN" || word == "LIST" ||
            word.rfind("LIST ", 0) == 0 || word.rfind("LIST#", 0) == 0 ||
            word == "NEW" || word == "REBOOT" || word == "VER" ||
            word == "LOAD" || word.rfind("LOAD ", 0) == 0 || word == "SAVE" ||
            word.rfind("SAVE ", 0) == 0 || word == "DIR" ||
            word.rfind("DIR ", 0) == 0 || word.rfind("DIR#", 0) == 0 ||
            word == "CAT" || word.rfind("CAT ", 0) == 0 || word.rfind("CAT#", 0) == 0 ||
            word == "DELETE" || word.rfind("DELETE ", 0) == 0 ||
            word == "RENAME" || word.rfind("RENAME ", 0) == 0 ||
            word == "COPY" || word.rfind("COPY ", 0) == 0 ||
            word == "MOVE" || word.rfind("MOVE ", 0) == 0 ||
            word == "MKDIR" || word.rfind("MKDIR ", 0) == 0 ||
            word == "RMDIR" || word.rfind("RMDIR ", 0) == 0 ||
            word == "FORMAT" || word.rfind("FORMAT ", 0) == 0 ||
            word == "CD" || word.rfind("CD ", 0) == 0 ||
            word == "TASKS" || word.rfind("TASKS ", 0) == 0 ||
            word == "WINDOWMODE" || word.rfind("WINDOWMODE ", 0) == 0 ||
            word == "MODE" || word.rfind("MODE ", 0) == 0 ||
            word == "DEBUGBAR" || word.rfind("DEBUGBAR ", 0) == 0 ||
            word == "DEBUG" || word.rfind("DEBUG ", 0) == 0 ||
            word == "BREAK" || word.rfind("BREAK ", 0) == 0 ||
            word == "CLEARBREAK" || word.rfind("CLEARBREAK ", 0) == 0 ||
            word == "STEP" || word == "NEXT" || word == "CONTINUE" ||
            word == "WHERE" || word == "LOCALS" || word == "GLOBALS" ||
            word == "STACK" || word == "STATS" || word == "WATCHES" ||
            word == "BREAKPOINTS" || word == "DIAGNOSTICS RESET" ||
            word == "WATCH" || word.rfind("WATCH ", 0) == 0 ||
            word == "UNWATCH" || word.rfind("UNWATCH ", 0) == 0 ||
            word == "EVAL" || word.rfind("EVAL ", 0) == 0 ||
            word == "DIAGNOSTICS" || word.rfind("DIAGNOSTICS ", 0) == 0 ||
            word == "TRACE" || word.rfind("TRACE ", 0) == 0 ||
            word == "KILL" || word.rfind("KILL ", 0) == 0 ||
            word == "TASKRESULT" || word.rfind("TASKRESULT ", 0) == 0 ||
            word == "SUSPEND" || word.rfind("SUSPEND ", 0) == 0 ||
            word == "RESUME" || word.rfind("RESUME ", 0) == 0 ||
            word == "LOGOFF" || word.rfind("LOGOFF ", 0) == 0 ||
            word == "LOGON" || word.rfind("LOGON ", 0) == 0 ||
            word == "TASKCHANNELS" || word.rfind("TASKCHANNELS ", 0) == 0 ||
            word == "SLICE" || word.rfind("SLICE ", 0) == 0 ||
            word == "PRIORITY" || word.rfind("PRIORITY ", 0) == 0) {
            commandMode = true;
            break;
        }
    }
    if (!commandMode) {
        interactiveCommandExecution_ = true;
        try {
            const auto status = executeSlice(source, output, instructionBudget, stop);
            interactiveCommandExecution_ = false;
            return status;
        } catch (...) {
            interactiveCommandExecution_ = false;
            throw;
        }
    }

    std::istringstream input(source);
    auto preserveInteractiveTail = [&]() {
        pendingInteractiveTail_.assign(std::istreambuf_iterator<char>(input),
                                       std::istreambuf_iterator<char>());
    };
    for (std::string line; std::getline(input, line);) {
        const std::size_t numberEnd = lineNumberEnd(line);
        if (numberEnd != 0) {
            int number = 0;
            const auto parsed = std::from_chars(line.data(), line.data() + numberEnd, number);
            if (parsed.ec != std::errc{} || number < 1 || number > 32767)
                throw std::runtime_error("program line number must be in 1..32767");
            std::string body = canonicalizeKeywords(
                expandCompactEnd(trim(line.substr(numberEnd))));
            if (body.empty()) {
                program().erase(number);
            } else {
                validateProgramLine(number, body);
                program().set(number, body);
            }
            stoppedExecution_.reset();
            continue;
        }

        const std::string word = command(line);
        if (word.empty()) continue;
        const std::string normalizedLine = trim(line);
        if (word == "EDIT" || word.rfind("EDIT ", 0) == 0) {
            const std::string argument = trim(normalizedLine.substr(4));
            int lineNumber = 0;
            if (argument.empty()) {
                if (lastEditedLine_ && program().find(*lastEditedLine_) != program().end())
                    lineNumber = *lastEditedLine_;
                else if (!program().empty())
                    lineNumber = program().begin()->first;
                else
                    throw std::runtime_error("EDIT requires a stored program line");
            } else {
                const auto parsed = std::from_chars(argument.data(),
                    argument.data() + argument.size(), lineNumber);
                if (parsed.ec != std::errc{} ||
                    parsed.ptr != argument.data() + argument.size() ||
                    lineNumber < 1 || lineNumber > 32767)
                    throw std::runtime_error("EDIT requires a line number in 1..32767");
            }
            const auto line = program().find(lineNumber);
            if (line == program().end())
                throw std::runtime_error("EDIT line not found: " +
                                         std::to_string(lineNumber));
            lastEditedLine_ = lineNumber;
            pendingLineEdit_ = InteractiveLineEdit{
                std::to_string(lineNumber) +
                    (line->second.empty() ? std::string{} : " " + std::string(line->second)),
                lineNumber};
            preserveInteractiveTail();
            return ExecutionStatus::InteractivePending;
        } else if (word == "RENUMBER" || word.rfind("RENUMBER ", 0) == 0) {
            const std::string argument = trim(normalizedLine.substr(8));
            int first = 10;
            int step = 10;
            if (!argument.empty()) {
                const auto comma = argument.find(',');
                if (comma == std::string::npos ||
                    argument.find(',', comma + 1) != std::string::npos)
                    throw std::runtime_error("RENUMBER syntax is RENUMBER [start, step]");
                const std::string firstText = trim(argument.substr(0, comma));
                const std::string stepText = trim(argument.substr(comma + 1));
                const auto parseInteger = [](const std::string& text, int& value) {
                    if (text.empty()) return false;
                    const auto parsed = std::from_chars(text.data(),
                        text.data() + text.size(), value);
                    return parsed.ec == std::errc{} &&
                        parsed.ptr == text.data() + text.size();
                };
                if (!parseInteger(firstText, first) ||
                    !parseInteger(stepText, step))
                    throw std::runtime_error("RENUMBER requires integer start and step values");
            }
            if (first < 1 || first > 32767 || step < 1 || step > 32767)
                throw std::runtime_error("RENUMBER start and step must be in 1..32767");

            std::map<int, int> mapping;
            int next = first;
            for (const auto& [oldLine, unusedBody] : program()) {
                (void)unusedBody;
                if (next > 32767)
                    throw std::runtime_error("RENUMBER would exceed line 32767");
                mapping.emplace(oldLine, next);
                if (mapping.size() < program().size()) {
                    if (step > 32767 - next)
                        throw std::runtime_error("RENUMBER would exceed line 32767");
                    next += step;
                }
            }

            ProgramStore candidate;
            for (const auto& [oldLine, body] : program()) {
                std::string rewritten(body);
                std::vector<TokenSpan> spans;
                const TokenList list = Lexer(body).scan(&spans);
                const std::deque<Token>& tokens = list.items;
                struct Replacement {
                    std::size_t offset;
                    std::size_t length;
                    std::string text;
                };
                std::vector<Replacement> replacements;
                for (std::size_t i = 0; i < tokens.size(); ++i) {
                    std::size_t target = i + 1;
                    if (tokens[i].kind == Kind::Go && target < tokens.size() &&
                        tokens[target].kind == Kind::To)
                        ++target;
                    else if (tokens[i].kind != Kind::Goto &&
                             tokens[i].kind != Kind::Restore)
                        continue;
                    if (target >= tokens.size() || tokens[target].kind != Kind::Number ||
                        spans[target].length == 0)
                        continue;
                    const std::string_view digits = std::string_view(body).substr(
                        spans[target].start, spans[target].length);
                    if (!std::all_of(digits.begin(), digits.end(),
                            [](unsigned char c) { return std::isdigit(c); }))
                        continue;
                    int referencedLine = 0;
                    const auto parsed = std::from_chars(digits.data(),
                        digits.data() + digits.size(), referencedLine);
                    if (parsed.ec != std::errc{}) continue;
                    const auto mapped = mapping.find(referencedLine);
                    if (mapped != mapping.end())
                        replacements.push_back({spans[target].start,
                            spans[target].length, std::to_string(mapped->second)});
                    i = target;
                }
                for (auto replacement = replacements.rbegin();
                     replacement != replacements.rend(); ++replacement)
                    rewritten.replace(replacement->offset, replacement->length,
                                      replacement->text);
                candidate.set(mapping.at(oldLine), rewritten);
            }
            program().swap(candidate);
            if (lastEditedLine_) {
                const auto mapped = mapping.find(*lastEditedLine_);
                if (mapped == mapping.end()) lastEditedLine_.reset();
                else lastEditedLine_ = mapped->second;
            }
        } else if (word == "HELP") {
            if (writeGeneratedListing(default_output_channel_, commandHelpListing())) {
                preserveInteractiveTail();
                return ExecutionStatus::Suspended;
            }
        } else if (word == "PAGER" || word.rfind("PAGER ", 0) == 0) {
            const std::string argument = trim(normalizedLine.substr(5));
            if (argument.empty()) {
                writeChannelText(default_output_channel_, std::string("Pager is ") +
                    (pagerEnabled_ ? "ON\n" : "OFF\n"));
            } else if (command(argument) == "ON") {
                pagerEnabled_ = true;
                writeChannelText(default_output_channel_, "Pager enabled\n");
            } else if (command(argument) == "OFF") {
                pagerEnabled_ = false;
                writeChannelText(default_output_channel_, "Pager disabled\n");
            } else {
                throw std::runtime_error("PAGER syntax is PAGER ON or PAGER OFF");
            }
        } else if (word == "LIST FORMAT" || word.rfind("LIST FORMAT ", 0) == 0) {
            // QL/32-specific: per-session display transform for LIST on screen.
            const std::string argument = trim(normalizedLine.substr(11));
            if (argument.empty()) {
                writeChannelText(default_output_channel_, "LIST FORMAT " +
                    std::to_string(listFormat_) + "\n");
            } else {
                unsigned value = 0;
                const auto parsed = std::from_chars(argument.data(),
                    argument.data() + argument.size(), value);
                if (parsed.ec != std::errc{} || parsed.ptr != argument.data() + argument.size() ||
                    value > 3)
                    throw std::runtime_error(
                        "LIST FORMAT syntax is LIST FORMAT [0..3] (1 indent, 2 colour, 3 both)");
                listFormat_ = value;
            }
        } else if (word == "LIST" || word.rfind("LIST ", 0) == 0 ||
            word.rfind("LIST#", 0) == 0) {
            std::uint64_t channel = default_output_channel_;
            std::string selector = trim(normalizedLine.substr(4));
            std::transform(selector.begin(), selector.end(), selector.begin(),
                [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
            // "#ch" alone, or "#ch, rest"; returns the remaining text.
            const auto takeChannel = [&](const std::string& text) {
                const auto comma = text.find(',');
                channel = parseChannelSelector(
                    comma == std::string::npos ? text : trim(text.substr(0, comma)), "LIST");
                return comma == std::string::npos ? std::string{} :
                    trim(text.substr(comma + 1));
            };
            // LIST FORMAT applies to screen and console output only.
            const auto makeFormatter = [&](std::uint64_t target) {
                const runtime::ChannelId endpoint = resolveChannel(target);
                unsigned format = listFormat_;
                const bool screen = isScreenEndpoint(endpoint);
                if (endpoint > 1 && !screen) format = 0;
                if (!screen) format &= language::ListFormatIndent;
                unsigned paper = 0;
                if (screen && (format & language::ListFormatColour))
                    paper = graphics_->paperColor(session_id_, endpoint);
                return language::ListingFormatter(format, paper, isListKeyword);
            };
            const auto markupWanted = [&](std::uint64_t target) {
                return (listFormat_ & language::ListFormatColour) != 0 &&
                       isScreenEndpoint(resolveChannel(target));
            };
            std::string definitionKind;
            std::string definitionName;
            {
                std::string rest = selector;
                if (!rest.empty() && rest.front() == '#') rest = takeChannel(rest);
                const auto wordEnd = rest.find_first_of(" \t#");
                const std::string first = rest.substr(0, wordEnd);
                if (first == "GLOBALS" || first == "LOCALS" || first == "PROC" ||
                    first == "PROCEDURE" || first == "PROCEDURES" || first == "FN" ||
                    first == "FUNCTION" || first == "FUNCTIONS") {
                    definitionKind = first;
                    rest = wordEnd == std::string::npos ? std::string{} :
                        trim(rest.substr(wordEnd));
                    if (!rest.empty() && rest.front() == '#') rest = takeChannel(rest);
                    const auto channelPos = rest.find(" #");
                    if (channelPos != std::string::npos) {
                        takeChannel(trim(rest.substr(channelPos + 1)));
                        rest = trim(rest.substr(0, channelPos));
                    }
                    definitionName = rest;
                    selector.clear();
                } else if (!selector.empty() && selector.front() == '#') {
                    selector = rest;
                }
            }
            if (!definitionKind.empty()) {
                const bool variables = definitionKind == "GLOBALS" || definitionKind == "LOCALS";
                const bool function = definitionKind.front() == 'F';
                if (variables && !definitionName.empty())
                    throw std::runtime_error("LIST " + definitionKind + " takes no name");
                std::string listing;
                if (variables) {
                    listing = variableListing(definitionKind == "GLOBALS");
                } else {
                    const char* kindName = function ? "FUNCTION" : "PROCEDURE";
                    const auto definitions = scanProgramDefinitions(program());
                    if (definitionName.empty()) {
                        for (const auto& definition : definitions)
                            if (definition.function == function)
                                listing += definition.signature + "\n";
                    } else {
                        const ProgramDefinition* match = nullptr;
                        const ProgramDefinition* other = nullptr;
                        for (const auto& definition : definitions) {
                            std::string upper = definition.name;
                            std::transform(upper.begin(), upper.end(), upper.begin(),
                                [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
                            if (upper != definitionName) continue;
                            if (definition.function == function) { match = &definition; break; }
                            if (!other) other = &definition;
                        }
                        if (!match) {
                            throw std::runtime_error(std::string(kindName) + " " + definitionName +
                                (other ? std::string(" is a ") + (function ? "procedure" : "function") :
                                         std::string(" not found")));
                        }
                        auto formatter = makeFormatter(channel);
                        for (const auto& [number, body] : program())
                            listing += formatter.line(number, body,
                                number >= match->firstLine && number <= match->lastLine);
                    }
                }
                if (writeGeneratedListing(channel, listing, !variables && markupWanted(channel))) {
                    preserveInteractiveTail();
                    return ExecutionStatus::Suspended;
                }
            } else {
            if (selector.empty()) {
                // Whole program.
            } else if (selector.front() == '#') {
                channel = parseChannelSelector(selector, "LIST");
                selector.clear();
            } else {
                const auto channelPos = selector.find(" #");
                if (channelPos != std::string::npos) {
                    channel = parseChannelSelector(trim(selector.substr(channelPos + 1)),
                                                   "LIST");
                    selector = trim(selector.substr(0, channelPos));
                }
            }
            enum class RangeKind { All, Exact, From, Through, Between };
            RangeKind rangeKind = RangeKind::All;
            int rangeStart = 0;
            int rangeEnd = 32767;
            const auto parseLineNumber = [](const std::string& text, int& number) {
                if (text.empty()) return false;
                const auto parsed = std::from_chars(text.data(),
                    text.data() + text.size(), number);
                return parsed.ec == std::errc{} &&
                    parsed.ptr == text.data() + text.size() &&
                    number >= 1 && number <= 32767;
            };
            if (!selector.empty()) {
                const bool beginsWithTo = selector.rfind("TO ", 0) == 0;
                const bool endsWithTo = selector.size() >= 3 &&
                    selector.compare(selector.size() - 3, 3, " TO") == 0;
                const auto to = beginsWithTo ? std::size_t{0} :
                    (endsWithTo ? selector.size() - 3 : selector.find(" TO "));
                if (to != std::string::npos) {
                    const std::string left = beginsWithTo ? std::string{} :
                        trim(selector.substr(0, to));
                    const std::string right = endsWithTo ? std::string{} : trim(
                        selector.substr(beginsWithTo ? 3 : to + 4));
                    if (left.empty()) {
                        rangeKind = RangeKind::Through;
                        if (!parseLineNumber(right, rangeEnd))
                            throw std::runtime_error("LIST TO requires an end line in 1..32767");
                    } else {
                        if (!parseLineNumber(left, rangeStart))
                            throw std::runtime_error("LIST requires a start line in 1..32767");
                        if (right.empty()) rangeKind = RangeKind::From;
                        else {
                            rangeKind = RangeKind::Between;
                            if (!parseLineNumber(right, rangeEnd))
                                throw std::runtime_error("LIST requires an end line in 1..32767");
                        }
                    }
                } else {
                    const auto dash = selector.find('-');
                    if (dash == std::string::npos) {
                        rangeKind = RangeKind::Exact;
                        if (!parseLineNumber(selector, rangeStart))
                            throw std::runtime_error("LIST line must be in 1..32767");
                        rangeEnd = rangeStart;
                    } else {
                        rangeKind = RangeKind::Between;
                        if (!parseLineNumber(trim(selector.substr(0, dash)), rangeStart) ||
                            !parseLineNumber(trim(selector.substr(dash + 1)), rangeEnd))
                            throw std::runtime_error("LIST range syntax is LIST start-end");
                    }
                }
            }
            if (rangeKind == RangeKind::Between && rangeStart > rangeEnd)
                throw std::runtime_error("LIST range start must not exceed end");
            std::string listing;
            auto formatter = makeFormatter(channel);
            for (const auto& [number, body] : program()) {
                const bool skip = (rangeKind == RangeKind::Exact && number != rangeStart) ||
                    (rangeKind == RangeKind::From && number < rangeStart) ||
                    (rangeKind == RangeKind::Through && number > rangeEnd) ||
                    (rangeKind == RangeKind::Between &&
                     (number < rangeStart || number > rangeEnd));
                listing += formatter.line(number, body, !skip);
            }
            if (writeGeneratedListing(channel, listing, markupWanted(channel))) {
                preserveInteractiveTail();
                return ExecutionStatus::Suspended;
            }
            }
        } else if (word == "VER") {
            if (writeGeneratedListing(default_output_channel_,
                                      std::string("QL/32 ") + QL32_VERSION_STRING + QL32_VERSION_FEATURES + "\n")) {
                preserveInteractiveTail();
                return ExecutionStatus::Suspended;
            }
        } else if (word == "REBOOT") {
            if (!systemControl_)
                throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                            "system control service unavailable");
            writeChannelText(0, "Rebooting QL/32...\n");
            output.flush();
            systemControl_->reboot();
        } else if (word == "NEW") {
            discardProgramSpill();
            program_.clear();
            source_path_.clear();
            lastEditedLine_.reset();
            clear();
        } else if (word == "RUN") {
            clear();
            std::string programSource = joinProgramLines(program());
            if (taskControl_ && !programSource.empty()) {
                pendingRunSource_ = std::move(programSource);
                spillProgramAfterCompile_ = true;
                pendingInteractiveTail_.assign(std::istreambuf_iterator<char>(input),
                                               std::istreambuf_iterator<char>());
                return ExecutionStatus::RunPending;
            }
            const auto status = executeSlice(programSource, output, instructionBudget, stop);
            if (status != ExecutionStatus::Completed) return status;
        } else if (word == "LOAD" || word.rfind("LOAD ", 0) == 0) {
            if (!storage_) throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                        "storage service unavailable");
            const std::string argument = trim(normalizedLine.substr(4));
            const std::string path = normalizePath(parseQuotedPath(argument, "LOAD"));
            std::string contents = storage_->readText(path);
            ProgramStore candidate;
            enum class LoadFormat { Unknown, Numbered, Unnumbered };
            LoadFormat format = LoadFormat::Unknown;
            int nextAutomaticLine = 10;
            std::string fileLine;
            for (std::size_t cursor = 0; cursor < contents.size();) {
                const std::size_t lineEnd = std::min(contents.find('\n', cursor), contents.size());
                fileLine.assign(contents, cursor, lineEnd - cursor);
                cursor = lineEnd + 1;
                const std::string sourceLine = trim(fileLine);
                if (sourceLine.empty()) continue;
                const std::size_t storedNumberEnd = lineNumberEnd(fileLine);
                int number = 0;
                const bool numbered = storedNumberEnd != 0;
                const LoadFormat currentFormat = numbered ? LoadFormat::Numbered :
                                                            LoadFormat::Unnumbered;
                if (format != LoadFormat::Unknown && format != currentFormat)
                    throw std::runtime_error(
                        "LOAD cannot mix numbered and unnumbered source lines");
                format = currentFormat;

                std::string body;
                if (numbered) {
                    const auto parsed = std::from_chars(fileLine.data(),
                        fileLine.data() + storedNumberEnd, number);
                    if (parsed.ec != std::errc{} || number < 1 || number > 32767)
                        throw std::runtime_error("program line number must be in 1..32767");
                    body = canonicalizeKeywords(trim(fileLine.substr(storedNumberEnd)));
                } else {
                    if (nextAutomaticLine > 32767)
                        throw std::runtime_error(
                            "LOAD unnumbered source exceeds 3276 non-empty lines");
                    number = nextAutomaticLine;
                    nextAutomaticLine += 10;
                    body = canonicalizeKeywords(sourceLine);
                }
                if (body.empty()) candidate.erase(number);
                else candidate.set(number, body);
            }
            std::string().swap(contents);
            discardProgramSpill();
            program_.swap(candidate);
            source_path_ = path;
            stoppedExecution_.reset();
            lastEditedLine_.reset();
            clear();
        } else if (word == "SAVE" || word.rfind("SAVE ", 0) == 0) {
            if (!storage_) throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                        "storage service unavailable");
            const std::string argument = trim(normalizedLine.substr(4));
            const std::string path = normalizePath(parseQuotedPath(argument, "SAVE"));
            class ProgramSource final : public runtime::TextStreamSource {
            public:
                explicit ProgramSource(const ProgramStore& program)
                    : program_(program) {}

                void writeTo(runtime::TextStreamSink& sink) const override {
                    char numberBuffer[24];
                    for (const auto& [number, body] : program_) {
                        const auto converted = std::to_chars(
                            numberBuffer, numberBuffer + sizeof(numberBuffer), number);
                        if (converted.ec != std::errc{})
                            throw runtime::ServiceError(
                                runtime::ServiceErrorCode::IoError,
                                "storage: could not serialize BASIC line number");
                        sink.write(std::string_view(
                            numberBuffer, static_cast<std::size_t>(converted.ptr - numberBuffer)));
                        if (!body.empty()) {
                            sink.write(" ");
                            sink.write(body);
                        }
                        sink.write("\n");
                    }
                }

            private:
                const ProgramStore& program_;
            } source(program());
            runtime::EmergencyReserveLease reserve(memory_.get());
            storage_->writeTextStreamAtomic(path, source);
        } else if (word == "DELETE" || word.rfind("DELETE ", 0) == 0) {
            const std::string argument = trim(normalizedLine.substr(6));
            if (!argument.empty() &&
                (std::isdigit(static_cast<unsigned char>(argument.front())) ||
                 argument.front() == '-')) {
                std::vector<int> lineNumbers;
                std::size_t offset = 0;
                while (offset < argument.size()) {
                    while (offset < argument.size() &&
                           std::isspace(static_cast<unsigned char>(argument[offset])))
                        ++offset;
                    int number = 0;
                    const auto parsed = std::from_chars(argument.data() + offset,
                        argument.data() + argument.size(), number);
                    if (parsed.ec != std::errc{} || parsed.ptr == argument.data() + offset)
                        throw std::runtime_error("DELETE expects numbered program lines or a string path");
                    if (number < 1 || number > 32767)
                        throw std::runtime_error("program line number must be in 1..32767");
                    lineNumbers.push_back(number);
                    offset = static_cast<std::size_t>(parsed.ptr - argument.data());
                    while (offset < argument.size() &&
                           std::isspace(static_cast<unsigned char>(argument[offset])))
                        ++offset;
                    if (offset == argument.size()) break;
                    if (argument[offset] != ',')
                        throw std::runtime_error("DELETE line numbers must be comma-separated");
                    ++offset;
                    if (trim(argument.substr(offset)).empty())
                        throw std::runtime_error("DELETE requires a line number after ','");
                }

                std::sort(lineNumbers.begin(), lineNumbers.end());
                lineNumbers.erase(std::unique(lineNumbers.begin(), lineNumbers.end()),
                                  lineNumbers.end());
                for (const int number : lineNumbers) {
                    if (program().find(number) == program().end())
                        throw std::runtime_error("DELETE line not found: " +
                                                 std::to_string(number));
                }
                for (const int number : lineNumbers) program().erase(number);
                stoppedExecution_.reset();
            } else {
                if (!storage_)
                    throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                "storage service unavailable");
                auto words = splitCommandWords(argument);
                const bool force = takeForce(words);
                if (words.size() != 1)
                    throw std::runtime_error("DELETE syntax is DELETE path [FORCE]");
                const std::string path = normalizePath(commandPathValue(words[0], "DELETE"));
                const auto status = startFileJob(
                    runtime::fileops::planDelete(*storage_, path, force), output, "DELETE");
                if (status != ExecutionStatus::Completed) {
                    preserveInteractiveTail();
                    return status;
                }
            }
        } else if (word == "RENAME" || word.rfind("RENAME ", 0) == 0) {
            if (!storage_) throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                        "storage service unavailable");
            const auto renameWords = splitCommandWords(normalizedLine.substr(6));
            const auto paths = renameWords.size() == 3 && uppercaseAscii(renameWords[1]) == "TO" ?
                std::pair<std::string, std::string>{
                    parsePathValue(renameWords[0], "RENAME"),
                    parsePathValue(renameWords[2], "RENAME")} :
                splitRenamePaths(normalizedLine.substr(6));
            storage_->rename(normalizePath(paths.first), normalizePath(paths.second));
        } else if (word == "COPY" || word.rfind("COPY ", 0) == 0 ||
                   word == "MOVE" || word.rfind("MOVE ", 0) == 0) {
            const bool move = word.rfind("MOVE", 0) == 0;
            const char* commandName = move ? "MOVE" : "COPY";
            if (!storage_) throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                        "storage service unavailable");
            auto words = splitCommandWords(normalizedLine.substr(4));
            const bool force = takeForce(words);
            std::size_t toIndex = words.size();
            for (std::size_t i = 0; i < words.size(); ++i) {
                if (uppercaseAscii(words[i]) != "TO") continue;
                if (toIndex != words.size())
                    throw std::runtime_error(std::string(commandName) + " requires exactly one TO");
                toIndex = i;
            }
            if (toIndex != 1 || words.size() != 3)
                throw std::runtime_error(std::string(commandName) +
                                         " syntax is " + commandName + " source TO destination [FORCE]");
            const bool sourceChannel = words[0].front() == '#';
            const bool destinationChannel = words[2].front() == '#';
            if (move && (sourceChannel || destinationChannel))
                throw std::runtime_error("MOVE does not accept channels");
            const std::uint64_t sessionId = session_id_;
            auto makeSource = [&](const std::string& token) {
                const runtime::ChannelId channel = resolveChannel(
                    parseChannelSelector(token, commandName));
                if (!channels_)
                    throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                "channel service unavailable");
                // Keyboard lines come from the UI service; Ctrl-Z ends the stream
                // and Esc/cancel aborts. A serial source also watches the keyboard
                // for those two keys so it can be stopped locally.
                class UiLines {
                public:
                    enum class Event { None, Line, Cancelled };
                    UiLines(std::shared_ptr<ui::Service> ui, std::uint64_t session)
                        : ui_(std::move(ui)), session_(session) {}
                    ~UiLines() {
                        if (!request_) return;
                        try { ui_->cancel(*request_); } catch (...) {}
                    }
                    Event poll(std::string& line) {
                        if (!request_) request_ = ui_->beginInput(session_, {});
                        const auto result = ui_->poll(*request_);
                        if (!result) return Event::None;
                        request_.reset();
                        if (result->kind == ui::ResultKind::Cancelled) return Event::Cancelled;
                        line.clear();
                        if (!result->fields.empty())
                            if (const auto* text = std::get_if<std::string>(&result->fields.front()))
                                line = *text;
                        return Event::Line;
                    }
                private:
                    std::shared_ptr<ui::Service> ui_;
                    std::uint64_t session_;
                    std::optional<ui::RequestId> request_;
                };
                class ChannelSource final : public runtime::fileops::ByteSource {
                public:
                    ChannelSource(std::shared_ptr<runtime::ChannelService> channels,
                                  std::shared_ptr<ui::Service> ui,
                                  std::uint64_t session, runtime::ChannelId channel)
                        : channels_(std::move(channels)), session_(session), channel_(channel),
                          keyboard_(channel == 0), hardware_(channel > 1 && channels_ &&
                              channels_->isHardwareChannel(session, channel)) {
                        if (keyboard_ && !ui)
                            throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                "keyboard input service unavailable");
                        if ((keyboard_ || hardware_) && ui)
                            lines_ = std::make_unique<UiLines>(std::move(ui), session);
                    }
                    std::size_t read(std::uint8_t* destination, std::size_t capacity) override {
                        if (!keyboard_ && !hardware_) {
                            if (channels_->atEnd(session_, channel_)) return 0;
                            const std::string bytes = channels_->readBytes(session_, channel_, capacity);
                            std::memcpy(destination, bytes.data(), bytes.size());
                            return bytes.size();
                        }
                        std::string line;
                        if (!ended_ && lines_) {
                            const auto event = lines_->poll(line);
                            if (event == UiLines::Event::Cancelled)
                                throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                            "cancelled");
                            if (keyboard_ && event == UiLines::Event::Line) {
                                const auto end = line.find('\x1a');
                                if (end != std::string::npos) { line.resize(end); ended_ = true; }
                                else line += '\n';
                                pending_ += line;
                            } else if (hardware_ && event == UiLines::Event::Line) {
                                if (line.find('\x1a') != std::string::npos) ended_ = true;
                            }
                        }
                        if (hardware_ && !ended_ && pending_.empty()) {
                            const std::string bytes = channels_->readBytes(
                                session_, channel_, std::min<std::size_t>(capacity, 256));
                            const auto end = bytes.find('\x1a');
                            pending_ += bytes.substr(0, end);
                            if (end != std::string::npos) ended_ = true;
                        }
                        if (!pending_.empty()) {
                            const std::size_t count = std::min(capacity, pending_.size());
                            std::memcpy(destination, pending_.data(), count);
                            pending_.erase(0, count);
                            return count;
                        }
                        return ended_ ? 0 : runtime::fileops::ByteSource::NoData;
                    }
                private:
                    std::shared_ptr<runtime::ChannelService> channels_;
                    std::uint64_t session_;
                    runtime::ChannelId channel_;
                    bool keyboard_;
                    bool hardware_;
                    bool ended_ = false;
                    std::string pending_;
                    std::unique_ptr<UiLines> lines_;
                };
                return std::shared_ptr<runtime::fileops::ByteSource>(
                    std::make_shared<ChannelSource>(channels_, ui_, sessionId, channel));
            };
            auto makeSink = [&](const std::string& token) {
                const runtime::ChannelId channel = resolveChannel(
                    parseChannelSelector(token, commandName));
                class ChannelSink final : public runtime::fileops::ByteSink {
                public:
                    ChannelSink(Interpreter& owner, std::uint64_t session,
                                runtime::ChannelId channel)
                        : owner_(owner), session_(session), channel_(channel) {}
                    void write(const std::uint8_t* data, std::size_t size) override {
                        const std::string_view text(reinterpret_cast<const char*>(data), size);
                        if (channel_ > 1) {
                            if (!owner_.channels_)
                                throw runtime::ServiceError(
                                    runtime::ServiceErrorCode::Unavailable,
                                    "channel service unavailable");
                            owner_.channels_->writeBytes(session_, channel_, text);
                        } else {
                            std::ostringstream discard;
                            owner_.writeTextToChannel(
                                owner_.fileJobOutput_ ? *owner_.fileJobOutput_ : discard,
                                channel_, text);
                        }
                    }
                private:
                    Interpreter& owner_;
                    std::uint64_t session_;
                    runtime::ChannelId channel_;
                };
                return std::shared_ptr<runtime::fileops::ByteSink>(
                    std::make_shared<ChannelSink>(*this, sessionId, channel));
            };
            runtime::fileops::Plan plan;
            if (sourceChannel && destinationChannel) {
                plan = runtime::fileops::planStream(makeSource(words[0]), makeSink(words[2]));
            } else if (sourceChannel) {
                const std::string rawDestination = commandPathValue(words[2], commandName);
                plan = runtime::fileops::planStreamToFile(
                    *storage_, normalizePath(rawDestination), force, makeSource(words[0]));
            } else if (destinationChannel) {
                const std::string rawSource = commandPathValue(words[0], commandName);
                plan = runtime::fileops::planFileToStream(
                    *storage_, normalizePath(rawSource), makeSink(words[2]));
            } else {
                const std::string rawSource = commandPathValue(words[0], commandName);
                const std::string rawDestination = commandPathValue(words[2], commandName);
                const bool directoryHint = !rawDestination.empty() &&
                    (rawDestination.back() == '/' || rawDestination.back() == ':');
                plan = runtime::fileops::planTransfer(
                    *storage_, normalizePath(rawSource), normalizePath(rawDestination),
                    directoryHint, force, move);
            }
            const auto status = startFileJob(std::move(plan), output, commandName);
            if (status != ExecutionStatus::Completed) {
                preserveInteractiveTail();
                return status;
            }
        } else if (word == "MKDIR" || word.rfind("MKDIR ", 0) == 0) {
            if (!storage_) throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                        "storage service unavailable");
            const auto words = splitCommandWords(normalizedLine.substr(5));
            if (words.size() != 1)
                throw std::runtime_error("MKDIR syntax is MKDIR directory");
            runtime::fileops::makeDirectory(
                *storage_, normalizePath(commandPathValue(words[0], "MKDIR")));
        } else if (word == "RMDIR" || word.rfind("RMDIR ", 0) == 0) {
            if (!storage_) throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                        "storage service unavailable");
            auto words = splitCommandWords(normalizedLine.substr(5));
            const bool force = takeForce(words);
            if (words.size() != 1)
                throw std::runtime_error("RMDIR syntax is RMDIR directory [FORCE]");
            const std::string path = normalizePath(commandPathValue(words[0], "RMDIR"));
            const auto status = startFileJob(
                runtime::fileops::planRemoveDirectory(*storage_, path, current_directory_, force),
                output, "RMDIR");
            if (status != ExecutionStatus::Completed) {
                preserveInteractiveTail();
                return status;
            }
        } else if (word == "FORMAT" || word.rfind("FORMAT ", 0) == 0) {
            if (!storage_) throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                        "storage service unavailable");
            const std::string path = normalizePath(commandPathValue(normalizedLine.substr(6), "FORMAT"));
            storage_->format(path);
        } else if (word == "CD" || word.rfind("CD ", 0) == 0) {
            if (!storage_) throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                        "storage service unavailable");
            const std::string path = normalizePath(commandPathValue(normalizedLine.substr(2), "CD"));
            storage_->list(path);
            current_directory_ = path;
        } else if (word == "DIR" || word.rfind("DIR ", 0) == 0 ||
                   word.rfind("DIR#", 0) == 0 || word == "CAT" ||
                   word.rfind("CAT ", 0) == 0 || word.rfind("CAT#", 0) == 0) {
            const bool catalog = word.rfind("CAT", 0) == 0;
            const char* commandName = catalog ? "CAT" : "DIR";
            if (!storage_) throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                        "storage service unavailable");
            std::uint64_t channel = default_output_channel_;
            std::string argument = trim(normalizedLine.substr(3));
            if (!argument.empty() && argument.front() == '#') {
                const auto separator = argument.find_first_of(" \t");
                const std::string channelToken = argument.substr(0, separator);
                channel = parseChannelSelector(channelToken, commandName);
                argument = separator == std::string::npos ? std::string{} :
                    trim(argument.substr(separator));
            }
            if (uppercaseAscii(argument) == "DETAILS" ||
                uppercaseAscii(argument).rfind("DETAILS ", 0) == 0)
                throw std::runtime_error("DIR DETAILS was replaced by CAT");
            const std::string listing = directoryListing(
                argument.empty() ? std::string{} : commandPathValue(argument, commandName),
                catalog);
            if (writeGeneratedListing(channel, listing)) {
                preserveInteractiveTail();
                return ExecutionStatus::Suspended;
            }
        } else if (word == "DEBUGBAR" || word.rfind("DEBUGBAR ", 0) == 0) {
            if (!taskControl_ || !graphics_)
                throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                            "debug overlay service unavailable");
            const auto tasks = taskControl_->listTasks();
            const auto self = std::find_if(tasks.begin(), tasks.end(), [this](const auto& task) {
                return task.id == task_id_;
            });
            if (self == tasks.end() || !self->supervisor)
                throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                            "DEBUGBAR is supervisor-only");
            const std::string rawArgument = trim(normalizedLine.substr(8));
            const std::string argument = command(rawArgument);
            if (rawArgument.size() >= 2 && rawArgument.front() == '"' && rawArgument.back() == '"') {
                std::string error;
                if (!graphics_->setDebugOverlayFormat(
                        rawArgument.substr(1, rawArgument.size() - 2), error))
                    throw std::runtime_error(error);
                graphics_->setDebugOverlayEnabled(true);
                output << "Debug bar ON\n";
            } else if (argument == "DEFAULT") {
                std::string error;
                graphics_->setDebugOverlayFormat(runtime::debugbar::kDefaultFormat, error);
                graphics_->setDebugOverlayEnabled(true);
                output << "Debug bar ON\n";
            } else if (argument == "ON" || argument == "OFF") {
                graphics_->setDebugOverlayEnabled(argument == "ON");
                output << "Debug bar " << argument << '\n';
            } else {
                throw std::runtime_error("usage: DEBUGBAR ON|OFF|DEFAULT|\"format\"");
            }
        } else if (word == "WINDOWMODE" || word.rfind("WINDOWMODE ", 0) == 0) {
            if (!taskControl_ || !graphics_)
                throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                            "window mode service unavailable");
            const auto tasks = taskControl_->listTasks();
            const auto self = std::find_if(tasks.begin(), tasks.end(), [this](const auto& task) {
                return task.id == task_id_;
            });
            if (self == tasks.end() || !self->supervisor)
                throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                            "WINDOWMODE is supervisor-only");
            const std::string argument = command(trim(normalizedLine.substr(10)));
            if (argument.empty()) {
                writeChannelText(0, std::string("Window mode: ") +
                    (taskControl_->windowMode() == runtime::WindowMode::Isolated ?
                        "ISOLATED\n" : "SHARED\n"));
                continue;
            }
            runtime::WindowMode mode;
            if (argument == "ISOLATED") mode = runtime::WindowMode::Isolated;
            else if (argument == "SHARED") mode = runtime::WindowMode::Shared;
            else throw std::runtime_error("usage: WINDOWMODE [ISOLATED|SHARED]");
            if (!taskControl_->setWindowMode(mode))
                throw std::runtime_error("unable to apply window mode");
            writeChannelText(0, std::string("Window mode set to ") + argument + "\n");
        } else if (word == "MODE" || word.rfind("MODE ", 0) == 0) {
            if (!displayModes_ || !graphics_)
                throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                            "display mode service unavailable");
            const auto tasks = taskControl_ ? taskControl_->listTasks() :
                std::vector<runtime::ManagedTaskInfo>{};
            const auto self = std::find_if(tasks.begin(), tasks.end(), [this](const auto& task) {
                return task.id == task_id_;
            });
            if (self == tasks.end() || !self->supervisor)
                throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                            "MODE is supervisor-only");
            const auto argument = command(trim(normalizedLine.substr(4)));
            if (argument.empty() || argument == "LIST") {
                std::ostringstream listing;
                const auto current = displayModes_->currentMode();
                const auto viewport = graphics_->displaySize();
                listing << "Display mode: " << current << " (viewport "
                        << viewport.first << 'x' << viewport.second << ")\n";
                const auto currentSettings = displayModes_->currentDisplayMode();
                for (const auto& mode : displayModes_->availableModes()) {
                    listing << mode.id << ": " << mode.name << "  "
                            << mode.width << 'x' << mode.height;
                    if (mode.refreshHz) listing << " @" << mode.refreshHz << "Hz";
                    listing << " options="
                            << (mode.id == currentSettings.id ? currentSettings.options :
                                mode.options);
                    if (mode.name == current) listing << " *";
                    listing << '\n';
                }
                writeChannelText(default_output_channel_, listing.str());
                continue;
            }

            const auto previousMode = displayModes_->currentDisplayMode();
            const auto previousSize = graphics_->displaySize();
            std::optional<runtime::DisplayMode> appliedMode;
            const auto requireModeMemory = [&](const runtime::DisplayMode& target) {
                if (!memory_) return;
                if (const auto failure = memory_->displayModeFailure(
                        previousSize.first, previousSize.second, target.width,
                        target.height, target.name))
                    throw runtime::Error::memoryRefused(*failure);
            };
            const auto comma = argument.find(',');
            const bool numericId = !argument.empty() &&
                std::all_of(argument.begin(), comma == std::string::npos ?
                    argument.end() : argument.begin() + comma,
                    [](unsigned char ch) { return std::isdigit(ch); });
            if (numericId) {
                const auto parseModeNumber = [](std::string_view value) {
                    while (!value.empty() && std::isspace(
                               static_cast<unsigned char>(value.front())))
                        value.remove_prefix(1);
                    while (!value.empty() && std::isspace(
                               static_cast<unsigned char>(value.back())))
                        value.remove_suffix(1);
                    std::uint32_t parsed = 0;
                    const auto [end, error] = std::from_chars(
                        value.data(), value.data() + value.size(), parsed);
                    if (value.empty() || error != std::errc{} ||
                        end != value.data() + value.size())
                        throw std::invalid_argument(
                            "MODE expects a numeric mode ID and optional options");
                    return parsed;
                };
                const auto modeId = parseModeNumber(std::string_view(argument).substr(
                    0, comma == std::string::npos ? argument.size() : comma));
                const auto options = comma == std::string::npos ?
                    displayModes_->currentDisplayMode().options :
                    parseModeNumber(std::string_view(argument).substr(comma + 1));
                for (const auto& mode : displayModes_->availableModes())
                    if (mode.id == modeId) requireModeMemory(mode);
                appliedMode = displayModes_->setMode(modeId, options);
            } else {
                for (const auto& mode : displayModes_->availableModes())
                    if (mode.name.size() == argument.size() &&
                        std::equal(argument.begin(), argument.end(), mode.name.begin(),
                                   [](unsigned char a, unsigned char b) {
                                       return std::toupper(a) == std::toupper(b);
                                   }))
                        requireModeMemory(mode);
                appliedMode = displayModes_->setMode(argument);
            }
            const auto applied = *appliedMode;
            bool viewportsRetiled = true;
            try {
                if (!graphics_->setDisplaySize(applied.width, applied.height))
                    throw std::runtime_error("graphics service cannot change display geometry");
                if (previousSize.first == applied.width &&
                    previousSize.second == applied.height &&
                    (previousMode.id != applied.id ||
                     previousMode.options != applied.options))
                    graphics_->update(task_id_);
                if (taskControl_)
                    viewportsRetiled = taskControl_->displayGeometryChanged();
            } catch (...) {
                try {
                    (void)displayModes_->setMode(previousMode.id,
                                                 previousMode.options);
                } catch (...) {}
                try {
                    (void)graphics_->setDisplaySize(previousSize.first, previousSize.second);
                } catch (...) {}
                throw;
            }
            writeChannelText(0, "Display mode set to " + applied.name + " (" +
                std::to_string(applied.width) + "x" + std::to_string(applied.height) +"); " +
                (graphics_->lastDisplayResizeDiscardedWindows() ?
                    "window contents cleared.\n" :
                    "window contents preserved where possible.") +
                (viewportsRetiled ? "\n" :
                    " Task viewports could not be retiled.\n"));
        } else if (word == "TASKS" || word.rfind("TASKS ", 0) == 0) {
            const std::string argument = trim(normalizedLine.substr(5));
            const std::uint64_t outputChannel = argument.empty() ?
                default_output_channel_ : parseChannelSelector(argument, "TASKS");
            if (!taskControl_)
                throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                            "session supervisor unavailable");
            const auto tasks = taskControl_->listTasks();
            std::string listing = "SLICE " +
                std::to_string(taskControl_->instructionBudget()) + " instructions\n";
            for (const auto& task : tasks) {
                if (task.state == runtime::TaskState::Cancelled) continue;
                listing += std::to_string(task.id) + " ";
                listing += task.supervisor ? "SUPERVISOR" :
                    (task.name.empty() ? "(inline)" : task.name);
                listing += " ";
                if (task.priority == 0) {
                    if (task.resumePriority == 0) {
                        listing += "P=0 DISABLED (no saved resume priority)";
                    } else {
                        listing += "P=0 SUSPENDED (resume P=" +
                            std::to_string(task.resumePriority) + ")";
                    }
                } else {
                    listing += "P=" + std::to_string(task.priority) + " ";
                    listing += runtime::taskStateName(task.state);
                }
                if (task.paused) listing += " PAUSED";
                if (!task.error.empty()) listing += " " + task.error;
                listing += "\n";
            }
            if (listing.empty()) listing = "No sessions\n";
            if (writeGeneratedListing(outputChannel, listing)) {
                preserveInteractiveTail();
                return ExecutionStatus::Suspended;
            }
        } else if (word == "TASKCHANNELS" || word.rfind("TASKCHANNELS ", 0) == 0) {
            if (!taskControl_)
                throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                            "session supervisor unavailable");
            const std::string argument = trim(normalizedLine.substr(12));
            std::uint64_t id = 0;
            const auto parsed = std::from_chars(argument.data(),
                                                argument.data() + argument.size(), id);
            if (argument.empty() || parsed.ec != std::errc{} ||
                parsed.ptr != argument.data() + argument.size())
                throw std::runtime_error("TASKCHANNELS requires a session ID");
            const auto channels = taskControl_->listChannels(id);
            if (channels.empty())
                throw std::runtime_error("session has no available channel information");
            std::string listing = "Session " + std::to_string(id) + " channels\n";
            for (const auto& channel : channels)
                listing += "#" + std::to_string(channel.handle) + " " +
                    runtime::channelTypeName(channel.type) + "\n";
            if (writeGeneratedListing(0, listing)) {
                preserveInteractiveTail();
                return ExecutionStatus::Suspended;
            }
        } else if (word == "CONTINUE") {
            if (!stoppedExecution_)
                throw std::runtime_error("no BASIC program stopped at STOP");
            execution_ = std::move(stoppedExecution_);
            const auto status = resumeSlice(output, instructionBudget, stop);
            if (status != ExecutionStatus::Completed) {
                preserveInteractiveTail();
                return status;
            }
        } else if (word == "DEBUG" || word.rfind("DEBUG ", 0) == 0) {
            if (!taskControl_) throw std::runtime_error("debugger service unavailable");
            const std::string argument = trim(normalizedLine.substr(5));
            if (command(argument) == "CONTINUE") {
                if (debugTaskId_ == 0)
                    throw std::runtime_error("use DEBUG taskId first");
                if (!taskControl_->debugResume(debugTaskId_,
                                               runtime::DebugResumeMode::Continue))
                    throw std::runtime_error("debug task is not paused");
                writeChannelText(0, "DEBUG CONTINUE task " +
                                 std::to_string(debugTaskId_) + "\n");
                continue;
            }
            std::uint64_t id = 0;
            const auto parsed = std::from_chars(argument.data(), argument.data() + argument.size(), id);
            if (argument.empty() || parsed.ec != std::errc{} ||
                parsed.ptr != argument.data() + argument.size())
                throw std::runtime_error("DEBUG requires a task ID");
            if (!taskControl_->debugAttach(id))
                throw std::runtime_error("task cannot be attached to the debugger");
            debugTaskId_ = id;
            writeChannelText(0, "Debugger attached to task " + std::to_string(id) + "\n");
        } else if (word == "BREAK" || word.rfind("BREAK ", 0) == 0 ||
                   word == "CLEARBREAK" || word.rfind("CLEARBREAK ", 0) == 0) {
            if (!taskControl_ || debugTaskId_ == 0)
                throw std::runtime_error("use DEBUG taskId first");
            const bool enable = word.rfind("BREAK", 0) == 0 &&
                word.rfind("CLEARBREAK", 0) != 0;
            const std::size_t prefix = enable ? 5 : 10;
            const std::string argument = trim(normalizedLine.substr(prefix));
            int line = 0;
            const auto parsed = std::from_chars(argument.data(), argument.data() + argument.size(), line);
            if (argument.empty() || parsed.ec != std::errc{} ||
                parsed.ptr != argument.data() + argument.size() || line < 1 || line > 32767)
                throw std::runtime_error(enable ? "BREAK requires a BASIC line number" :
                                                  "CLEARBREAK requires a BASIC line number");
            if (!taskControl_->debugSetBreakpoint(debugTaskId_, line, enable))
                throw std::runtime_error("no executable statement at that source line");
            writeChannelText(0, std::string(enable ? "Breakpoint set at " :
                                                   "Breakpoint cleared at ") +
                                 std::to_string(line) + "\n");
        } else if (word == "STEP" || word == "NEXT") {
            if (!taskControl_ || debugTaskId_ == 0)
                throw std::runtime_error("use DEBUG taskId first");
            const runtime::DebugResumeMode mode = word == "STEP" ? runtime::DebugResumeMode::StepInto :
                runtime::DebugResumeMode::StepOver;
            if (!taskControl_->debugResume(debugTaskId_, mode))
                throw std::runtime_error("debug task is not paused");
            writeChannelText(0, word + " task " + std::to_string(debugTaskId_) + "\n");
        } else if (word == "DIAGNOSTICS ON" || word == "DIAGNOSTICS OFF" ||
                   word == "DIAGNOSTICS RESET" ||
                   word == "TRACE ON" || word == "TRACE OFF") {
            if (!taskControl_ || debugTaskId_ == 0)
                throw std::runtime_error("use DEBUG taskId first");
            if (word == "DIAGNOSTICS RESET") {
                if (!taskControl_->debugResetDiagnostics(debugTaskId_))
                    throw std::runtime_error("debug task is unavailable");
                writeChannelText(0, "Diagnostics reset\n");
                continue;
            }
            const bool enabled = word != "DIAGNOSTICS OFF";
            const bool trace = word == "TRACE ON";
            if (!taskControl_->debugSetDiagnostics(debugTaskId_, enabled, trace))
                throw std::runtime_error("debug task is unavailable");
            writeChannelText(0, word + "\n");
        } else if (word == "LOCALS" || word == "GLOBALS") {
            if (writeGeneratedListing(0, variableListing(word == "GLOBALS"))) {
                preserveInteractiveTail();
                return ExecutionStatus::Suspended;
            }
        } else if (word == "WHERE" ||
                   word == "STACK" || word == "STATS" || word == "WATCHES" ||
                   word == "BREAKPOINTS") {
            if (!taskControl_ || debugTaskId_ == 0)
                throw std::runtime_error("use DEBUG taskId first");
            const auto snapshot = taskControl_->debugInspect(debugTaskId_);
            if (!snapshot) throw std::runtime_error("debug task is unavailable");
            std::ostringstream listing;
            if (word == "WHERE") {
                listing << (snapshot->paused ? "PAUSED " : "RUNNING ");
                if (snapshot->location.basicLine != 0)
                    listing << "BASIC line " << snapshot->location.basicLine << " ";
                listing << "source " << snapshot->location.sourceLine << ":" <<
                    snapshot->location.column << " bytecode " << snapshot->location.instruction << '\n';
                if (!snapshot->frames.empty()) listing << "in " << snapshot->frames.back().name << '\n';
            } else if (word == "STACK") {
                if (snapshot->frames.empty()) listing << "(no call frames)\n";
                for (std::size_t i = 0; i < snapshot->frames.size(); ++i)
                    listing << i << ": " << snapshot->frames[i].name <<
                        (snapshot->frames[i].function ? " (function)" : " (procedure)")
                        << " called from source " <<
                        snapshot->frames[i].returnLocation.sourceLine << ":" <<
                        snapshot->frames[i].returnLocation.column << "\n";
            } else if (word == "BREAKPOINTS") {
                const auto breakpoints = taskControl_->debugBreakpoints(debugTaskId_);
                if (breakpoints.empty()) listing << "(no breakpoints)\n";
                for (const auto& breakpoint : breakpoints) {
                    listing << (breakpoint.enabled ? "enabled " : "disabled ")
                            << "line " << breakpoint.requestedLine;
                    if (breakpoint.location)
                        listing << " at source " << breakpoint.location->sourceLine << ":"
                                << breakpoint.location->column << " bytecode "
                                << breakpoint.location->instruction;
                    else listing << " (pending compile)";
                    listing << "\n";
                }
            } else if (word == "WATCHES") {
                if (snapshot->watches.empty()) listing << "(no watches)\n";
                for (const auto& watch : snapshot->watches) {
                    listing << watch.expression << " = ";
                    if (!watch.error.empty()) listing << "<" << watch.error << ">";
                    else if (watch.value) {
                        if (const auto* number = std::get_if<double>(&*watch.value)) listing << *number;
                        else listing << '"' << std::get<std::string>(*watch.value) << '"';
                    } else listing << "<unavailable>";
                    listing << '\n';
                }
            } else {
                listing << "Bytecodes: " << snapshot->bytecodes << '\n'
                        << "User calls: " << snapshot->userCalls << '\n'
                        << "IF true: " << snapshot->ifTrue << '\n'
                        << "IF false: " << snapshot->ifFalse << '\n'
                        << "Free memory: ";
                if (snapshot->freeMemory) listing << *snapshot->freeMemory << " bytes\n";
                else listing << "unavailable\n";
                for (const auto& entry : snapshot->trace) listing << entry << '\n';
            }
            if (writeGeneratedListing(0, listing.str())) {
                preserveInteractiveTail();
                return ExecutionStatus::Suspended;
            }
        } else if (word == "WATCH" || word.rfind("WATCH ", 0) == 0 ||
                   word == "UNWATCH" || word.rfind("UNWATCH ", 0) == 0) {
            if (!taskControl_ || debugTaskId_ == 0)
                throw std::runtime_error("use DEBUG taskId first");
            const bool add = word.rfind("WATCH", 0) == 0 && word.rfind("UNWATCH", 0) != 0;
            const std::string expression = trim(normalizedLine.substr(add ? 5 : 7));
            if (expression.empty()) throw std::runtime_error(add ?
                "WATCH requires an expression" : "UNWATCH requires an expression");
            const bool changed = add ? taskControl_->debugAddWatch(debugTaskId_, expression) :
                                       taskControl_->debugRemoveWatch(debugTaskId_, expression);
            if (!changed) throw std::runtime_error(add ?
                "watch requires a paused task and a safe expression" : "watch was not found");
            writeChannelText(0, std::string(add ? "Watching " : "Stopped watching ") +
                                expression + "\n");
        } else if (word == "EVAL" || word.rfind("EVAL ", 0) == 0) {
            if (!taskControl_ || debugTaskId_ == 0)
                throw std::runtime_error("use DEBUG taskId first");
            const std::string expression = trim(normalizedLine.substr(4));
            if (expression.empty()) throw std::runtime_error("EVAL requires an expression");
            const auto value = taskControl_->debugEvaluate(debugTaskId_, expression);
            if (!value) throw std::runtime_error("debug task is not paused");
            std::ostringstream listing;
            if (const auto* number = std::get_if<double>(&*value)) listing << *number;
            else listing << std::get<std::string>(*value);
            listing << '\n';
            writeChannelText(0, listing.str());
        } else if (word == "KILL" || word.rfind("KILL ", 0) == 0) {
            if (!taskControl_)
                throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                            "session supervisor unavailable");
            const std::string argument = trim(normalizedLine.substr(4));
            std::uint64_t id = 0;
            const auto parsed = std::from_chars(argument.data(),
                                                argument.data() + argument.size(), id);
            if (argument.empty() || parsed.ec != std::errc{} ||
                parsed.ptr != argument.data() + argument.size())
                throw runtime::Error(runtime::ErrorCode::InvalidArgument,
                                     "KILL requires a task ID");
            if (taskControl_->focusedTask() == id)
                throw runtime::Error(runtime::ErrorCode::InvalidTaskState,
                                     "LOGOFF before killing the attached task");
            if (!taskControl_->killTask(id))
                throw runtime::Error(runtime::ErrorCode::InvalidTaskId,
                                     "no active task with that ID");
            writeChannelText(0,
                             "Killed task " + std::to_string(id) + "\n");
        } else if (word == "TASKRESULT" || word.rfind("TASKRESULT ", 0) == 0) {
            if (!taskControl_)
                throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                            "task supervisor unavailable");
            const std::string argument = trim(normalizedLine.substr(10));
            std::uint64_t id = 0;
            const auto parsed = std::from_chars(argument.data(),
                                                argument.data() + argument.size(), id);
            if (argument.empty() || parsed.ec != std::errc{} ||
                parsed.ptr != argument.data() + argument.size())
                throw runtime::Error(runtime::ErrorCode::InvalidArgument,
                                     "TASKRESULT requires a task ID");
            const auto tasks = taskControl_->listTasks();
            const auto found = std::find_if(tasks.begin(), tasks.end(),
                [id](const runtime::ManagedTaskInfo& task) { return task.id == id; });
            if (found == tasks.end())
                throw runtime::Error(runtime::ErrorCode::InvalidTaskId,
                                     "no task exists with that ID");
            std::string detail = "Task " + std::to_string(found->id) + "\n";
            detail += "Status: " + std::string(found->paused ? "PAUSED" :
                runtime::taskStateName(found->state)) + "\n";
            detail += "Kind: " + std::string(found->supervisor ? "SUPERVISOR" :
                (found->interactive ? "WORKER" : "PROGRAM")) + "\n";
            detail += "File: " + (found->name.empty() ? std::string("(none)") :
                                  found->name) + "\n";
            detail += "Priority: " + std::to_string(found->priority) + "\n";
            detail += "Resume priority: " + std::to_string(found->resumePriority) + "\n";
            detail += "Open channels: " + std::to_string(found->openChannels) + "\n";
            detail += "Error: " + std::to_string(static_cast<std::int32_t>(found->errorCode)) +
                " " + runtime::errorText(found->errorCode) + "\n";
            if (!found->errorDetail.empty()) detail += "Detail: " + found->errorDetail + "\n";
            writeChannelText(default_output_channel_, detail);
        } else if (word == "SUSPEND" || word.rfind("SUSPEND ", 0) == 0 ||
                   word == "RESUME" || word.rfind("RESUME ", 0) == 0) {
            if (!taskControl_)
                throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                            "session supervisor unavailable");
            const bool suspend = word == "SUSPEND" || word.rfind("SUSPEND ", 0) == 0;
            const std::string operation = suspend ? "SUSPEND" : "RESUME";
            const std::string argument = trim(normalizedLine.substr(operation.size()));
            std::uint64_t id = 0;
            const auto parsed = std::from_chars(argument.data(),
                                                argument.data() + argument.size(), id);
            if (argument.empty() || parsed.ec != std::errc{} ||
                parsed.ptr != argument.data() + argument.size())
                throw std::runtime_error(operation + " requires a session ID");
            const bool changed = suspend ? taskControl_->suspendTask(id) :
                                           taskControl_->resumeTask(id);
            if (!changed)
                throw std::runtime_error(suspend ?
                    "session cannot be suspended; LOGOFF first if it is attached" :
                    "session is not suspended");
            const auto tasks = taskControl_->listTasks();
            const auto found = std::find_if(tasks.begin(), tasks.end(),
                [id](const auto& task) { return task.id == id; });
            const auto priority = found == tasks.end() ? 0U :
                (suspend ? found->resumePriority : found->priority);
            writeChannelText(0, (suspend ? "Suspended" : "Resumed") +
                std::string(" session ") + std::to_string(id) +
                " (priority " + std::to_string(priority) + ")\n");
        } else if (word == "LOGON" || word.rfind("LOGON ", 0) == 0) {
            if (!taskControl_)
                throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                            "session supervisor unavailable");
            const std::string argument = trim(normalizedLine.substr(5));
            std::uint64_t id = 0;
            const auto parsed = std::from_chars(argument.data(),
                                                argument.data() + argument.size(), id);
            if (argument.empty() || parsed.ec != std::errc{} ||
                parsed.ptr != argument.data() + argument.size())
                throw std::runtime_error("LOGON requires a session ID");
            if (!taskControl_->logon(id))
                throw std::runtime_error("session is not an idle worker");
            writeChannelText(0,
                             "Logged on to session " + std::to_string(id) + "\n");
        } else if (word == "LOGOFF" || word.rfind("LOGOFF ", 0) == 0) {
            if (!trim(normalizedLine.substr(6)).empty())
                throw std::runtime_error("LOGOFF takes no arguments");
            if (!taskControl_)
                throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                            "session supervisor unavailable");
            const auto id = taskControl_->logoff();
            writeChannelText(0,
                             "Logged off; supervisor session " +
                                 std::to_string(id) + "\n");
        } else if (word == "SLICE" || word.rfind("SLICE ", 0) == 0) {
            if (!taskControl_)
                throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                            "session supervisor unavailable");
            const std::string argument = trim(normalizedLine.substr(5));
            if (argument.empty()) {
                writeChannelText(0, "Instruction slice: " +
                    std::to_string(taskControl_->instructionBudget()) + "\n");
                continue;
            }
            std::uint64_t budget = 0;
            const auto parsed = std::from_chars(argument.data(),
                                                argument.data() + argument.size(), budget);
            if (parsed.ec != std::errc{} || parsed.ptr != argument.data() + argument.size() ||
                budget == 0 || budget > runtime::maximumInstructionBudget)
                throw std::runtime_error("SLICE must be an integer in 1..65536");
            if (!taskControl_->setInstructionBudget(static_cast<std::size_t>(budget)))
                throw std::runtime_error("unable to set scheduler instruction slice");
            writeChannelText(0, "Instruction slice set to " +
                std::to_string(budget) + "\n");
        } else if (word == "PRIORITY" || word.rfind("PRIORITY ", 0) == 0) {
            if (!taskControl_)
                throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                            "session supervisor unavailable");
            std::string arguments = trim(normalizedLine.substr(8));
            const auto separator = arguments.find_first_of(", \t");
            if (separator == std::string::npos)
                throw std::runtime_error("PRIORITY syntax is PRIORITY task-id,weight");
            const std::string idText = trim(arguments.substr(0, separator));
            std::size_t valueStart = separator + 1;
            while (valueStart < arguments.size() &&
                   (arguments[valueStart] == ',' || arguments[valueStart] == ' ' ||
                    arguments[valueStart] == '\t'))
                ++valueStart;
            const std::string weightText = trim(arguments.substr(valueStart));
            std::uint64_t id = 0;
            std::uint32_t priority = 0;
            const auto idParsed = std::from_chars(idText.data(),
                idText.data() + idText.size(), id);
            const auto priorityParsed = std::from_chars(weightText.data(),
                weightText.data() + weightText.size(), priority);
            if (idText.empty() || weightText.empty() ||
                idParsed.ec != std::errc{} || idParsed.ptr != idText.data() + idText.size() ||
                priorityParsed.ec != std::errc{} ||
                priorityParsed.ptr != weightText.data() + weightText.size() ||
                priority > runtime::maximumTaskPriority)
                throw std::runtime_error(
                    "PRIORITY weight must be a non-negative 32-bit integer");
            if (!taskControl_->setTaskPriority(id, priority))
                throw std::runtime_error(priority == 0 ?
                    "no active session, or LOGOFF before suspending the attached session" :
                    "no active session with that ID");
            writeChannelText(0, "Session " + std::to_string(id) +
                " priority set to " + std::to_string(priority) + "\n");
        } else {
            interactiveCommandExecution_ = true;
            ExecutionStatus status;
            try {
                status = executeSlice(line + "\n", output, instructionBudget, stop);
            } catch (...) {
                interactiveCommandExecution_ = false;
                throw;
            }
            interactiveCommandExecution_ = false;
            if (status != ExecutionStatus::Completed) return status;
        }
    }
    return ExecutionStatus::Completed;
}

void Interpreter::runRepl(std::istream& input, std::ostream& output,
                          std::ostream& diagnostics, bool showPrompt,
                          std::function<bool()> dispatchUiRequest) {
    std::string line;
    std::optional<InteractiveLineEdit> pendingEdit;
    while (true) {
        if (showPrompt) {
            output << "ql32> " << std::flush;
        }
        if (!std::getline(input, line)) break;
        if (pendingEdit) {
            if (line.find_first_not_of(" \t\r") == std::string::npos)
                line = std::to_string(pendingEdit->lineNumber);
            pendingEdit.reset();
        }
        try {
            ExecutionStatus status = executeInteractiveResumable(line + "\n", output);
            while (status != ExecutionStatus::Completed) {
                if (status == ExecutionStatus::ProgramStopped) {
                    status = ExecutionStatus::Completed;
                    continue;
                }
                if (status == ExecutionStatus::InteractivePending) {
                    if (auto edit = takePendingLineEdit()) {
                        pendingEdit = std::move(edit);
                        output << "Editing line: " << pendingEdit->text
                               << " (enter a replacement line; blank deletes)\n";
                    }
                    const std::string tail = takePendingInteractiveTail();
                    if (tail.empty()) {
                        status = ExecutionStatus::Completed;
                        continue;
                    }
                    status = executeInteractiveResumable(tail, output);
                    continue;
                }
                if (status == ExecutionStatus::Suspended) {
                    if (!dispatchUiRequest || !dispatchUiRequest())
                        throw std::runtime_error("no host presenter for pending UI request");
                    status = resume(output);
                    continue;
                }
                if (status == ExecutionStatus::Yielded) {
                    status = resume(output);
                    continue;
                }
                if (status == ExecutionStatus::WaitingTime) {
                    std::this_thread::sleep_for(
                        std::chrono::milliseconds(requestedPauseDurationMs_));
                    status = resume(output);
                    continue;
                }
                if (status == ExecutionStatus::WaitingChannel) {
                    while (!channelReadReady()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    status = resume(output);
                    continue;
                }
                if (status == ExecutionStatus::Yielded) { status = resume(output); continue; }
                if (status == ExecutionStatus::RunPending)
                    throw std::runtime_error("deferred RUN requires the session scheduler");
                throw std::runtime_error("interactive command did not complete");
            }
        } catch (const std::exception& error) {
            if (ui_) ui_->cancelSession(session_id_);
            execution_.reset();
            clearPager();
            clearFileJob();
            diagnostics << "ql32: " << error.what() << '\n';
        }
    }
}

void Interpreter::clear() {
    if (ui_) ui_->cancelSession(session_id_);
    execution_.reset();
    stoppedExecution_.reset();
    pendingRunSource_.clear();
    pendingInteractiveTail_.clear();
    pendingLineEdit_.reset();
    clearPager();
    clearFileJob();
    closeExecutionChannels();
    *uiSession_ = detail::UISessionState{};
    variables_.clear();
    globalCache_ = {};
    buffers_.clear();
    output_column_ = 0;
    requestedPauseDurationMs_ = 0;
}

} // namespace ql32
