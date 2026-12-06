#include "ql32/interpreter.hpp"
#include "../language/bytecode.hpp"
#include "../language/compact_program.hpp"
#include "execution_state.hpp"
#include "ql32/runtime/path_glob.hpp"
#include "ql32/graphics/display_defaults.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <deque>
#include <limits>
#include <new>
#include <optional>
#include <ostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include <unordered_map>
#include <thread>

namespace {
bool isGraphicsCommandName(const std::string& name) {
    switch (name.size()) {
    case 3: return name == "INK" || name == "CLS";
    case 4: return name == "OVER" || name == "PLOT" || name == "LINE" ||
                   name == "RECT" || name == "TEXT" || name == "FONT" ||
                   name == "BLIT";
    case 5: return name == "PAPER" || name == "GCOPY" || name == "GFONT";
    case 6: return name == "CIRCLE" || name == "WINDOW";
    case 8: return name == "BLITRECT";
    case 11: return name == "CLOSEWINDOW";
    default: return false;
    }
}
}

namespace ql32 {
namespace {

// Frame whose locals are in scope: dynamic (EVAL/EXEC) frames see the caller's.
detail::RuntimeFrame* scopeFrame(std::vector<detail::RuntimeFrame>& frames) {
    for (auto frame = frames.rbegin(); frame != frames.rend(); ++frame)
        if (!frame->dynamicEvaluation) return &*frame;
    return nullptr;
}
using detail::Instruction;
using detail::Op;
using detail::PrintSeparator;
using detail::ForItemSpec;
using detail::SelectItemSpec;
using detail::ArrayArgumentCandidate;
using detail::ForRange;
using detail::ForState;
using detail::RuntimeFrame;
using detail::ArrayReference;
using detail::ArrayView;
using detail::VariableReference;
using detail::RefBinding;
using detail::StackEntry;
using detail::RuntimeArray;
using detail::SelectState;
using detail::DialogBuilder;
using detail::MenuBuilder;

double nextRandomUnit(std::uint64_t& state) {
    state += 0x9e3779b97f4a7c15ULL;
    std::uint64_t value = state;
    value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ULL;
    value = (value ^ (value >> 27)) * 0x94d049bb133111ebULL;
    value ^= value >> 31;
    return static_cast<double>(value >> 11) * (1.0 / 9007199254740992.0);
}

bool mayContainInclude(std::string_view source) {
    constexpr std::string_view directive = "INCLUDE";
    for (std::size_t start = 0; start + directive.size() <= source.size(); ++start) {
        std::size_t offset = 0;
        while (offset < directive.size()) {
            const auto character = static_cast<unsigned char>(source[start + offset]);
            if (static_cast<char>(std::toupper(character)) != directive[offset]) break;
            ++offset;
        }
        if (offset == directive.size()) return true;
    }
    return false;
}

bool hasNumberedStatements(const detail::InstructionSequence& code) {
    for (std::size_t i = 0, n = code.instructionCount(); i < n; ++i) {
        const Instruction& instruction = code.instructionAt(i);
        if (instruction.statementStart && instruction.basicLine != 0) return true;
    }
    return false;
}

void verifyBytecode(const detail::InstructionSequence& code) {
    const auto invalid = [](const Instruction& instruction, const char* reason) {
        throw std::runtime_error("line " + std::to_string(instruction.line) +
            ", column " + std::to_string(instruction.column) +
            ": invalid bytecode: " + reason);
    };
    const auto validTarget = [&](const Instruction& instruction, std::size_t target) {
        if (target > code.size()) invalid(instruction, "jump target is outside the program");
    };
    for (const Instruction& instruction : code) {
        if (instruction.line < 1 || instruction.column < 1)
            invalid(instruction, "source location is invalid");
        switch (instruction.op) {
        case Op::TrapBegin:
        case Op::Jump:
        case Op::JumpIfFalse:
        case Op::AndJump:
        case Op::OrJump:
        case Op::DefaultParam:
        case Op::LoopNext:
        case Op::ExitLoop:
            validTarget(instruction, instruction.target);
            break;
        case Op::ForInit:
            if (instruction.extra().forItems.empty()) invalid(instruction, "FOR has no range items");
            validTarget(instruction, instruction.target);
            break;
        case Op::ForNext:
            validTarget(instruction, instruction.target);
            validTarget(instruction, instruction.exitTarget);
            break;
        case Op::Call:
            if (!instruction.builtin && instruction.target >= code.size())
                invalid(instruction, "call target is invalid");
            if (!instruction.builtin && instruction.extra().parameters.size() < instruction.argCount())
                invalid(instruction, "call argument metadata is inconsistent");
            break;
        case Op::DimArray:
        case Op::LocalArray:
        case Op::ArrayGet:
        case Op::ArraySet:
            if (instruction.rank == 0) invalid(instruction, "array rank must be positive");
            break;
        case Op::SelectMatch:
            if (instruction.extra().selectItems.empty()) invalid(instruction, "SELECT arm is empty");
            break;
        case Op::Push:
        case Op::PushArrayRef:
        case Op::PushArrayView:
        case Op::PushVarRef:
        case Op::Load:
        case Op::StringSlice:
        case Op::StringSliceSet:
        case Op::Store:
        case Op::Add:
        case Op::Concat:
        case Op::Subtract:
        case Op::Multiply:
        case Op::Divide:
        case Op::IntegerDivide:
        case Op::Modulo:
        case Op::Power:
        case Op::Equal:
        case Op::NotEqual:
        case Op::Less:
        case Op::LessEqual:
        case Op::Greater:
        case Op::GreaterEqual:
        case Op::And:
        case Op::Or:
        case Op::Xor:
        case Op::Negate:
        case Op::Not:
        case Op::Print:
        case Op::PrintChannel:
        case Op::PrintStyle:
        case Op::PrintSeparator:
        case Op::PrintCommit:
        case Op::PrintEnd:
        case Op::PrintBegin:
        case Op::At:
        case Op::ChannelDefault:
        case Op::ChannelRoute:
        case Op::ChannelMirror:
        case Op::ChannelMirrorDelete:
        case Op::ChannelMirrorList:
        case Op::ChannelSeek:
        case Op::ChannelRead:
        case Op::ChannelWrite:
        case Op::Read:
        case Op::Restore:
        case Op::Stop:
        case Op::Input:
        case Op::TrapEnd:
        case Op::Raise:
        case Op::Pause:
        case Op::Beep:
        case Op::Volume:
        case Op::Return:
        case Op::FunctionEnd:
        case Op::SelectBegin:
        case Op::SelectRemainder:
        case Op::SelectEnd:
            break;
        }
    }

    // Chunked: a per-instruction vector needs one large contiguous block.
    std::deque<std::optional<std::size_t>> stackDepth(code.size() + 1);
    std::deque<std::size_t> pending;
    const auto merge = [&](std::size_t target, std::size_t depth,
                           const Instruction& source) {
        validTarget(source, target);
        if (stackDepth[target] && *stackDepth[target] != depth)
            throw std::runtime_error("line " + std::to_string(source.line) +
                ", column " + std::to_string(source.column) +
                ": invalid bytecode: control-flow paths join at " +
                std::to_string(target) + " with stack depths " +
                std::to_string(*stackDepth[target]) + " and " + std::to_string(depth));
        if (!stackDepth[target]) {
            stackDepth[target] = depth;
            pending.push_back(target);
        }
    };
    stackDepth[0] = 0;
    pending.push_back(0);
    for (const Instruction& instruction : code) {
        if (instruction.op == Op::Call && !instruction.builtin)
            merge(instruction.target, 0, instruction);
    }

    while (!pending.empty()) {
        const std::size_t pc = pending.front();
        pending.pop_front();
        const std::size_t depth = *stackDepth[pc];
        if (pc == code.size()) {
            if (depth != 0)
                throw std::runtime_error("invalid bytecode: program exits with values on the stack");
            continue;
        }
        const Instruction& instruction = code[pc];
        std::size_t consumed = 0;
        std::size_t produced = 0;
        switch (instruction.op) {
        case Op::Push:
        case Op::PushArrayRef:
        case Op::PushVarRef:
        case Op::Load:
        case Op::SelectRemainder:
            produced = 1;
            break;
        case Op::Store:
        case Op::Print:
        case Op::JumpIfFalse:
        case Op::AndJump:
        case Op::OrJump:
        case Op::SelectBegin:
            consumed = 1;
            break;
        case Op::Add:
        case Op::Concat:
        case Op::Subtract:
        case Op::Multiply:
        case Op::Divide:
        case Op::IntegerDivide:
        case Op::Modulo:
        case Op::Power:
        case Op::Equal:
        case Op::NotEqual:
        case Op::Less:
        case Op::LessEqual:
        case Op::Greater:
        case Op::GreaterEqual:
        case Op::And:
        case Op::Or:
        case Op::Xor:
            consumed = 2;
            produced = 1;
            break;
        case Op::Negate:
        case Op::Not:
        case Op::Truth:
            consumed = 1;
            produced = 1;
            break;
        case Op::PrintChannel:
        case Op::PrintStyle:
            consumed = 1;
            break;
        case Op::ChannelDefault:
            consumed = 1;
            break;
        case Op::ChannelRoute:
        case Op::ChannelMirror:
            consumed = 2;
            break;
        case Op::ChannelMirrorDelete:
            consumed = 1;
            break;
        case Op::ChannelMirrorList:
            break;
        case Op::ChannelSeek:
        case Op::ChannelRead:
            consumed = 2;
            break;
        case Op::ChannelWrite:
            consumed = 3;
            break;
        case Op::At:
            consumed = 2 + static_cast<std::size_t>(instruction.channelArgument);
            break;
        case Op::Restore:
            break;
        case Op::Read:
            consumed = instruction.rank;
            break;
        case Op::Input:
            consumed = static_cast<std::size_t>(instruction.expectsValue) +
                       static_cast<std::size_t>(instruction.channelArgument) +
                       static_cast<std::size_t>(instruction.clearTarget);
            break;
        case Op::Raise:
        case Op::Pause:
        case Op::Volume:
            consumed = 1;
            break;
        case Op::Beep:
            consumed = instruction.argCount();
            break;
        case Op::MusicPlay:
        case Op::MusicWav:
            consumed = 1;
            break;
        case Op::MusicTest:
        case Op::MusicStop:
        case Op::MusicPause:
        case Op::MusicResume:
        case Op::MusicStatus:
            break;
        case Op::ForInit:
            for (const ForItemSpec& item : instruction.extra().forItems)
                consumed += 1 + static_cast<std::size_t>(item.hasEnd) +
                            static_cast<std::size_t>(item.hasStep);
            break;
        case Op::Call:
            consumed = instruction.argCount();
            produced = instruction.expectsValue ? 1 : 0;
            break;
        case Op::Return:
            consumed = instruction.expectsValue ? 1 : 0;
            break;
        case Op::DimArray:
        case Op::LocalArray:
            consumed = instruction.rank;
            break;
        case Op::ArrayGet:
            consumed = instruction.rank;
            produced = 1;
            break;
        case Op::PushArrayView:
            consumed = 2;
            produced = 1;
            break;
        case Op::StringSlice:
            consumed = 1 + static_cast<std::size_t>(instruction.sliceHasStart) +
                       static_cast<std::size_t>(instruction.sliceHasEnd);
            produced = 1;
            break;
        case Op::StringSliceSet:
            consumed = 2 + static_cast<std::size_t>(instruction.sliceHasStart) +
                       static_cast<std::size_t>(instruction.sliceHasEnd);
            produced = 1;
            break;
        case Op::ArraySet:
            consumed = instruction.rank + 1;
            break;
        case Op::SelectMatch:
            for (const SelectItemSpec& item : instruction.extra().selectItems)
                consumed += 1 + static_cast<std::size_t>(item.hasEnd);
            produced = 1;
            break;
        case Op::TrapBegin:
        case Op::TrapEnd:
        case Op::Jump:
        case Op::ForNext:
        case Op::LoopNext:
        case Op::ExitLoop:
        case Op::FunctionEnd:
        case Op::PrintSeparator:
        case Op::PrintCommit:
        case Op::PrintEnd:
        case Op::PrintBegin:
        case Op::SelectEnd:
        case Op::Stop:
            break;
        }
        if (depth < consumed) invalid(instruction, "operand stack underflow");
        const std::size_t after = depth - consumed + produced;
        if (instruction.op == Op::TrapBegin) merge(instruction.target, after, instruction);
        if (instruction.op == Op::Return || instruction.op == Op::FunctionEnd) {
            if (after != 0) invalid(instruction, "definition exits with values on the stack");
            continue;
        }
        if (instruction.op == Op::Jump || instruction.op == Op::LoopNext ||
            instruction.op == Op::ExitLoop) {
            merge(instruction.target, after, instruction);
        } else if (instruction.op == Op::JumpIfFalse || instruction.op == Op::ForInit) {
            merge(instruction.target, after, instruction);
            merge(pc + 1, after, instruction);
        } else if (instruction.op == Op::DefaultParam) {
            merge(instruction.target, after, instruction);
            merge(pc + 1, after, instruction);
        } else if (instruction.op == Op::AndJump || instruction.op == Op::OrJump) {
            merge(instruction.target, after + 1, instruction);
            merge(pc + 1, after, instruction);
        } else if (instruction.op == Op::ForNext) {
            merge(instruction.target, after, instruction);
            merge(instruction.exitTarget, after, instruction);
        } else {
            merge(pc + 1, after, instruction);
        }
    }
}

double numeric(const Value& value, const Instruction& at) {
    if (const auto* number = std::get_if<double>(&value)) return *number;
    const int line = at.basicLine != 0 ? at.basicLine : at.line;
    throw runtime::Error(runtime::ErrorCode::TypeMismatch, "line " + std::to_string(line) + ", column " +
                             std::to_string(at.column) + ": numeric value required");
}

[[noreturn]] void runtimeError(const Instruction& at, const char* message) {
    const int line = at.basicLine != 0 ? at.basicLine : at.line;
    const std::string detail = "line " + std::to_string(line) + ", column " +
                               std::to_string(at.column) + ": " + message;
    throw runtime::Error(runtime::errorCodeForMessage(detail), detail);
}

// Waveform is a number 0..4 or a case-insensitive name.
runtime::ToneWaveform waveformArgument(const Value& value, const Instruction& at) {
    using runtime::ToneWaveform;
    if (const auto* number = std::get_if<double>(&value)) {
        if (std::isfinite(*number) && std::trunc(*number) == *number &&
            *number >= 0 && *number <= 4)
            return static_cast<ToneWaveform>(static_cast<int>(*number));
    } else if (const auto* text = std::get_if<std::string>(&value)) {
        std::string upper;
        for (const char c : *text)
            upper.push_back(c >= 'a' && c <= 'z' ? static_cast<char>(c - 32) : c);
        if (upper == "SQUARE") return ToneWaveform::Square;
        if (upper == "SINE") return ToneWaveform::Sine;
        if (upper == "TRIANGLE") return ToneWaveform::Triangle;
        if (upper == "SAW" || upper == "SAWTOOTH" || upper == "/|")
            return ToneWaveform::SawtoothRising;
        if (upper == "SAWDOWN" || upper == "|\\") return ToneWaveform::SawtoothFalling;
    }
    runtimeError(at, "BEEP waveform must be 0-4 or SQUARE, SINE, TRIANGLE, SAW, SAWDOWN");
}

std::size_t utf8Length(const std::string& text) {
    std::size_t count = 0;
    for (const unsigned char byte : text)
        if ((byte & 0xc0) != 0x80) ++count;
    return count;
}

std::uint32_t firstCodePoint(std::string_view text) {
    if (text.empty()) return 0;
    const auto first = static_cast<unsigned char>(text[0]);
    if (first < 0x80) return first;
    std::size_t count = 0;
    std::uint32_t value = 0;
    if (first >= 0xc2 && first <= 0xdf) { count = 2; value = first & 0x1f; }
    else if (first >= 0xe0 && first <= 0xef) { count = 3; value = first & 0x0f; }
    else if (first >= 0xf0 && first <= 0xf4) { count = 4; value = first & 0x07; }
    else return first;
    if (text.size() < count) return first;
    for (std::size_t i = 1; i < count; ++i) {
        const auto byte = static_cast<unsigned char>(text[i]);
        if ((byte & 0xc0) != 0x80) return first;
        value = (value << 6) | (byte & 0x3f);
    }
    if ((count == 3 && value < 0x800) || (count == 4 && value < 0x10000) ||
        value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff)) return first;
    return value;
}

std::string encodeCodePoint(std::uint32_t value) {
    std::string result;
    if (value <= 0x7f) {
        result.push_back(static_cast<char>(value));
    } else if (value <= 0x7ff) {
        result.push_back(static_cast<char>(0xc0 | (value >> 6)));
        result.push_back(static_cast<char>(0x80 | (value & 0x3f)));
    } else if (value <= 0xffff) {
        result.push_back(static_cast<char>(0xe0 | (value >> 12)));
        result.push_back(static_cast<char>(0x80 | ((value >> 6) & 0x3f)));
        result.push_back(static_cast<char>(0x80 | (value & 0x3f)));
    } else {
        result.push_back(static_cast<char>(0xf0 | (value >> 18)));
        result.push_back(static_cast<char>(0x80 | ((value >> 12) & 0x3f)));
        result.push_back(static_cast<char>(0x80 | ((value >> 6) & 0x3f)));
        result.push_back(static_cast<char>(0x80 | (value & 0x3f)));
    }
    return result;
}

unsigned char foldAscii(unsigned char byte) {
    return byte >= 'A' && byte <= 'Z' ? static_cast<unsigned char>(byte + ('a' - 'A')) : byte;
}

std::size_t locateString(std::string_view haystack, std::string_view needle) {
    if (needle.empty()) return 1;
    if (needle.size() > haystack.size()) return 0;
    for (std::size_t start = 0; start + needle.size() <= haystack.size(); ++start) {
        const auto lead = static_cast<unsigned char>(haystack[start]);
        if ((lead & 0xc0) == 0x80) continue;
        bool equal = true;
        for (std::size_t i = 0; i < needle.size(); ++i) {
            if (foldAscii(static_cast<unsigned char>(haystack[start + i])) !=
                foldAscii(static_cast<unsigned char>(needle[i]))) {
                equal = false;
                break;
            }
        }
        if (equal) return utf8Length(std::string(haystack.substr(0, start))) + 1;
    }
    return 0;
}

void writeText(const std::string& text, std::ostream& output, std::size_t& column) {
    output << text;
    column += utf8Length(text);
}

std::string formatNumber(double number) {
    char buffer[400];
    std::string fixed;
    for (int precision = 0; precision <= 340; ++precision) {
        const int length = std::snprintf(buffer, sizeof(buffer), "%.*f", precision, number);
        if (length <= 0 || static_cast<std::size_t>(length) >= sizeof(buffer)) break;
        char* parsedEnd = nullptr;
        if (std::strtod(buffer, &parsedEnd) == number && parsedEnd == buffer + length) {
            fixed.assign(buffer, static_cast<std::size_t>(length));
            break;
        }
    }

    std::string scientific;
    for (int precision = 1; precision <= std::numeric_limits<double>::max_digits10;
         ++precision) {
        const int length = std::snprintf(buffer, sizeof(buffer), "%.*g", precision, number);
        if (length <= 0 || static_cast<std::size_t>(length) >= sizeof(buffer)) break;
        char* parsedEnd = nullptr;
        if (std::strtod(buffer, &parsedEnd) == number && parsedEnd == buffer + length) {
            scientific.assign(buffer, static_cast<std::size_t>(length));
            break;
        }
    }

    if (fixed.empty() && scientific.empty())
        throw std::runtime_error("numeric formatting failed");
    if (fixed.empty()) return scientific;
    if (scientific.empty() || fixed.size() <= scientific.size()) return fixed;
    return scientific;
}

void printValue(const Value& value, std::ostream& output, std::size_t& column) {
    if (const auto* number = std::get_if<double>(&value)) {
        if (*number == 0) {
            writeText("0", output, column);
        } else {
            writeText(formatNumber(*number), output, column);
        }
    } else {
        writeText(std::get<std::string>(value), output, column);
    }
}

void printSeparator(PrintSeparator separator, std::ostream& output, std::size_t& column) {
    switch (separator) {
    case PrintSeparator::None:
    case PrintSeparator::Semicolon:
        break;
    case PrintSeparator::Exclamation:
        if (column != 0) writeText(" ", output, column);
        break;
    case PrintSeparator::Comma: {
        const std::size_t spaces = 8 - (column % 8);
        writeText(std::string(spaces, ' '), output, column);
        break;
    }
    case PrintSeparator::Backslash:
        output << '\n';
        column = 0;
        break;
    }
}

const char* opcodeName(Op op) {
    switch (op) {
    case Op::Push: return "PUSH"; case Op::Load: return "LOAD"; case Op::Store: return "STORE";
    case Op::Concat: return "CONCAT"; case Op::Add: return "ADD"; case Op::Subtract: return "SUBTRACT";
    case Op::Multiply: return "MULTIPLY"; case Op::Divide: return "DIVIDE";
    case Op::IntegerDivide: return "INTEGER_DIVIDE"; case Op::Modulo: return "MODULO";
    case Op::Power: return "POWER"; case Op::Equal: return "EQUAL";
    case Op::NotEqual: return "NOT_EQUAL"; case Op::Less: return "LESS";
    case Op::LessEqual: return "LESS_EQUAL"; case Op::Greater: return "GREATER";
    case Op::GreaterEqual: return "GREATER_EQUAL"; case Op::And: return "AND";
    case Op::Or: return "OR"; case Op::Xor: return "XOR"; case Op::Negate: return "NEGATE";
    case Op::Not: return "NOT"; case Op::Truth: return "TRUTH"; case Op::DefaultParam: return "DEFAULT_PARAM";
    case Op::PushVarRef: return "PUSH_VAR_REF";
    case Op::AndJump: return "AND_JUMP"; case Op::OrJump: return "OR_JUMP"; case Op::PrintBegin: return "PRINT_BEGIN";
    case Op::PrintChannel: return "PRINT_CHANNEL"; case Op::PrintStyle: return "PRINT_STYLE";
    case Op::Print: return "PRINT";
    case Op::PrintSeparator: return "PRINT_SEPARATOR"; case Op::PrintEnd: return "PRINT_END";
    case Op::PrintCommit: return "PRINT_COMMIT";
    case Op::ChannelMirror: return "CHANNEL_MIRROR";
    case Op::ChannelMirrorDelete: return "CHANNEL_MIRROR_DELETE";
    case Op::ChannelMirrorList: return "CHANNEL_MIRROR_LIST";
    case Op::ChannelDefault: return "CHANNEL_DEFAULT"; case Op::ChannelRoute: return "CHANNEL_ROUTE";
    case Op::ChannelSeek: return "CHANNEL_SEEK"; case Op::ChannelRead: return "CHANNEL_READ";
    case Op::ChannelWrite: return "CHANNEL_WRITE"; case Op::Read: return "READ";
    case Op::Restore: return "RESTORE"; case Op::Stop: return "STOP";
    case Op::Input: return "INPUT";
    case Op::At: return "AT";
    case Op::Pause: return "PAUSE";
    case Op::Beep: return "BEEP";
    case Op::Volume: return "VOLUME";
    case Op::MusicPlay: return "MUSIC_PLAY";
    case Op::MusicWav: return "MUSIC_WAV";
    case Op::MusicTest: return "MUSIC_TEST";
    case Op::MusicStop: return "MUSIC_STOP";
    case Op::MusicPause: return "MUSIC_PAUSE";
    case Op::MusicResume: return "MUSIC_RESUME";
    case Op::MusicStatus: return "MUSIC_STATUS";
    case Op::JumpIfFalse: return "JUMP_IF_FALSE"; case Op::Jump: return "JUMP";
    case Op::ForInit: return "FOR_INIT"; case Op::ForNext: return "FOR_NEXT";
    case Op::LoopNext: return "LOOP_NEXT"; case Op::ExitLoop: return "EXIT_LOOP";
    case Op::Call: return "CALL"; case Op::Return: return "RETURN";
    case Op::FunctionEnd: return "FUNCTION_END"; case Op::DimArray: return "DIM_ARRAY"; case Op::LocalArray: return "LOCAL_ARRAY";
    case Op::ArrayGet: return "ARRAY_GET"; case Op::ArraySet: return "ARRAY_SET";
    case Op::StringSliceSet: return "STRING_SLICE_SET";
    case Op::StringSlice: return "STRING_SLICE"; case Op::PushArrayRef: return "PUSH_ARRAY_REF";
    case Op::PushArrayView: return "PUSH_ARRAY_VIEW";
    case Op::SelectBegin: return "SELECT_BEGIN"; case Op::SelectMatch: return "SELECT_MATCH";
    case Op::SelectRemainder: return "SELECT_REMAINDER"; case Op::SelectEnd: return "SELECT_END";
    }
    return "UNKNOWN";
}

} // namespace

void Interpreter::execute(const std::string& source, std::ostream& output,
                          runtime::CancellationToken stop) {
    auto status = executeResumable(source, output, stop);
    while (status == ExecutionStatus::WaitingTime || status == ExecutionStatus::Yielded) {
        if (status == ExecutionStatus::WaitingTime) std::this_thread::sleep_for(
            std::chrono::milliseconds(requestedPauseDurationMs_));
        status = resume(output, stop);
    }
    if (status == ExecutionStatus::Suspended || status == ExecutionStatus::WaitingChannel ||
        status == ExecutionStatus::WaitingTime)
        throw std::runtime_error("execution suspended; use executeResumable() and resume()");
}

ExecutionStatus Interpreter::executeResumable(const std::string& source, std::ostream& output,
                                               runtime::CancellationToken stop) {
    return executeSlice(source, output, std::numeric_limits<std::size_t>::max(), stop);
}

ExecutionStatus Interpreter::executeSlice(const std::string& source, std::ostream& output,
                                           std::size_t instructionBudget,
                                           runtime::CancellationToken stop) {
    if (execution_) throw std::runtime_error("interpreter already has a suspended execution");
    if (instructionBudget == 0)
        throw std::invalid_argument("instruction budget must be positive");
    if (!interactiveCommandExecution_) closeExecutionChannels();
    bool preparingProgram = true;
    try {
        execution_ = std::make_unique<detail::VMExecutionState>();
        execution_->interactiveSubmission = interactiveCommandExecution_;
        if (mayContainInclude(source)) {
            const std::string expanded = detail::expandIncludes(source, storage_.get(),
                                                                    source_path_);
            execution_->code = detail::compileSource(expanded, memory_.get());
        } else {
            // Compile ordinary programs directly from their source. Avoid
            // retaining an expanded duplicate while tokens and bytecode grow.
            execution_->code = detail::compileSource(source, memory_.get());
        }
        verifyBytecode(execution_->code);
        execution_->debuggerAttached = debuggerAttached_;
        execution_->debugPaused = debugPauseRequested_;
        execution_->diagnosticsEnabled = diagnosticsEnabled_;
        execution_->traceEnabled = traceEnabled_;
        const bool numbered = hasNumberedStatements(execution_->code);
        for (const auto& [line, enabled] : pendingBreakpoints_) {
            for (std::size_t address = 0; address < execution_->code.instructionCount(); ++address) {
                const Instruction& instruction = execution_->code.instructionAt(address);
                if (!instruction.statementStart ||
                    (numbered ? instruction.basicLine != line : instruction.line != line)) continue;
                if (enabled) execution_->breakpoints.insert(address);
                else execution_->breakpoints.erase(address);
                break;
            }
        }
#if defined(QL32_COMPACT_CODE) || defined(QL32_COMPACT_DUALRUN)
        execution_->code.makeCompact();
#endif
        preparingProgram = false;
        if (std::exchange(spillProgramAfterCompile_, false)) spillProgramForRun();
#if defined(QL32_COMPACT_CODE) && !defined(QL32_COMPACT_DUALRUN) && !defined(QL32_NO_RELOCATE)
        if (auto* compact = execution_->code.compact.get()) compact->relocate();
#endif
        if (execution_->code.cpuFrequencyMHz != 0 && cpuFrequency_ &&
            !cpuFrequency_->setFrequencyMHz(execution_->code.cpuFrequencyMHz))
            throw runtime::Error(runtime::ErrorCode::ServiceUnavailable,
                                 "platform could not set requested CPU frequency");
        const auto status = runExecution(output, stop, instructionBudget);
        if (status == ExecutionStatus::Completed) {
            if (ui_) ui_->clearBusy(session_id_);
            execution_.reset();
            if (!interactiveCommandExecution_) closeExecutionChannels();
    } else if (status == ExecutionStatus::ProgramStopped) {
        stoppedExecution_ = std::move(execution_);
        }
        return status;
    } catch (const std::bad_alloc&) {
        if (memory_) (void)memory_->releaseEmergencyReserve();
        if (ui_) ui_->cancelSession(session_id_);
        execution_.reset();
        if (!interactiveCommandExecution_) closeExecutionChannels();
        const char* detail = preparingProgram ? "out of memory preparing BASIC program" :
                                                "out of memory executing BASIC program";
        setErrorContext(runtime::ErrorCode::OutOfMemory, {});
        throw std::runtime_error(detail);
    } catch (const runtime::Error& error) {
        if (ui_) ui_->cancelSession(session_id_);
        execution_.reset();
        if (!interactiveCommandExecution_) closeExecutionChannels();
        setErrorContext(error.code(), error.detail());
        throw;
    } catch (const runtime::ServiceError& error) {
        if (ui_) ui_->cancelSession(session_id_);
        execution_.reset();
        if (!interactiveCommandExecution_) closeExecutionChannels();
        setErrorContext(error.languageCode(), error.detail());
        throw;
    } catch (const std::exception& error) {
        if (ui_) ui_->cancelSession(session_id_);
        execution_.reset();
        if (!interactiveCommandExecution_) closeExecutionChannels();
        setErrorContext(runtime::errorCodeFor(error), runtime::extendedErrorText(error));
        throw;
    } catch (...) {
        if (ui_) ui_->cancelSession(session_id_);
        execution_.reset();
        if (!interactiveCommandExecution_) closeExecutionChannels();
        setErrorContext(runtime::ErrorCode::GeneralFailure, "unknown BASIC execution failure");
        throw;
    }
}

ExecutionStatus Interpreter::resume(std::ostream& output, runtime::CancellationToken stop) {
    return resumeSlice(output, std::numeric_limits<std::size_t>::max(), stop);
}

ExecutionStatus Interpreter::resumeSlice(std::ostream& output,
                                          std::size_t instructionBudget,
                                          runtime::CancellationToken stop) {
    if (hasPendingInteractivePager()) return resumeInteractivePager(output);
    if (hasPendingFileJob()) return resumeFileJob(output);
    if (!execution_) throw std::runtime_error("interpreter has no suspended execution");
    if (instructionBudget == 0)
        throw std::invalid_argument("instruction budget must be positive");
    const bool keepChannels = execution_->interactiveSubmission;
    try {
        const auto status = runExecution(output, stop, instructionBudget);
        if (status == ExecutionStatus::Completed) {
            if (ui_) ui_->clearBusy(session_id_);
            execution_.reset();
            if (!keepChannels) closeExecutionChannels();
        } else if (status == ExecutionStatus::ProgramStopped) {
            stoppedExecution_ = std::move(execution_);
        }
        return status;
    } catch (const runtime::Error& error) {
        if (ui_) ui_->cancelSession(session_id_);
        execution_.reset();
        if (!keepChannels) closeExecutionChannels();
        setErrorContext(error.code(), error.detail());
        throw;
    } catch (const runtime::ServiceError& error) {
        if (ui_) ui_->cancelSession(session_id_);
        execution_.reset();
        if (!keepChannels) closeExecutionChannels();
        setErrorContext(error.languageCode(), error.detail());
        throw;
    } catch (const std::bad_alloc&) {
        if (memory_) (void)memory_->releaseEmergencyReserve();
        if (ui_) ui_->cancelSession(session_id_);
        execution_.reset();
        if (!keepChannels) closeExecutionChannels();
        setErrorContext(runtime::ErrorCode::OutOfMemory, {});
        throw std::runtime_error("out of memory resuming BASIC program");
    } catch (const std::exception& error) {
        if (ui_) ui_->cancelSession(session_id_);
        execution_.reset();
        if (!keepChannels) closeExecutionChannels();
        setErrorContext(runtime::errorCodeFor(error), runtime::extendedErrorText(error));
        throw;
    } catch (...) {
        if (ui_) ui_->cancelSession(session_id_);
        execution_.reset();
        if (!keepChannels) closeExecutionChannels();
        setErrorContext(runtime::ErrorCode::GeneralFailure, "unknown BASIC execution failure");
        throw;
    }
}

ExecutionStatus Interpreter::runExecution(std::ostream& output,
                                           runtime::CancellationToken stop,
                                           std::size_t instructionBudget) {
    auto& state = *execution_;
    state.sliceInstructions = 0;
    for (;;) {
        runtime::ErrorCode caught = runtime::ErrorCode::None;
        // Reserve is allocated before installing the first protected statement.
        // Capturing an allocation error never requires a new diagnostic allocation.
        char detail[97]{};
        auto capture = [&](std::string_view message) {
            std::size_t size = std::min<std::size_t>(96, message.size());
            while (size < message.size() && size &&
                   (static_cast<unsigned char>(message[size]) & 0xc0) == 0x80) --size;
            std::copy_n(message.data(), size, detail);
        };
        try {
            const auto remaining = instructionBudget == 0 ? 0 :
                instructionBudget - std::min(instructionBudget, state.sliceInstructions);
            if (instructionBudget && remaining == 0) return ExecutionStatus::Yielded;
            return runExecutionBody(output, stop, remaining);
        } catch (const runtime::Error& error) {
            // Program compilation occurs before protection is installed.
            // EVAL parsing happens at runtime and is a catchable operation.
            if (error.code() == runtime::ErrorCode::TaskCancelled) throw;
            caught = error.code(); capture(error.detail());
            if (!state.traps || !state.traps->count) throw;
        } catch (const runtime::ServiceError& error) {
            caught = error.languageCode(); capture(error.detail());
            if (!state.traps || !state.traps->count) throw;
        } catch (const std::bad_alloc&) {
            caught = runtime::ErrorCode::OutOfMemory;
            if (!state.traps || !state.traps->count) throw;
        } catch (const std::invalid_argument& error) {
            // Graphics/image registries report bad handles this way.
            caught = runtime::ErrorCode::InvalidArgument; capture(error.what());
            if (!state.traps || !state.traps->count) throw;
        } catch (const std::out_of_range& error) {
            caught = runtime::ErrorCode::OutOfRange; capture(error.what());
            if (!state.traps || !state.traps->count) throw;
        }
        const auto saved = state.traps->records[--state.traps->count];
        state.stack.resize(saved.stackDepth);
        state.viewArguments.erase(std::remove_if(state.viewArguments.begin(), state.viewArguments.end(),
            [&](const auto& entry) { return entry.first >= saved.stackDepth; }), state.viewArguments.end());
        for (std::size_t f = saved.callDepth; f < state.callFrames.size(); ++f)
            for (const std::string& key : state.callFrames[f].localArrays) state.arrays.erase(key);
        state.callFrames.resize(saved.callDepth);
        state.selectStates.resize(saved.selectDepth);
        for (auto it = state.forStates.begin(); it != state.forStates.end();) {
            if (it->second.callDepth > saved.callDepth) it = state.forStates.erase(it);
            else ++it;
        }
        if (state.code.instructionCount() > saved.codeSize)
            state.code.truncateInstructions(saved.codeSize);
        if (state.pendingUiRequest && ui_) ui_->cancel(*state.pendingUiRequest);
        state.pendingUiRequest.reset();
        state.pendingChannelRead.reset();
        if (channels_) channels_->cancelPendingOperations(session_id_);
        if (state.pendingKey && ui_ && ui_->keyInput()) ui_->keyInput()->endWait(session_id_);
        state.pendingKey.reset();
        state.pauseUntil.reset();
        state.pendingInputVariable.clear();
        state.pendingUiBuilderHandle = 0;
        state.printChannel = saved.printChannel;
        state.printChannelColumn = saved.printColumn;
        state.pc = saved.continuation;
        errorCode_ = caught;
        std::copy_n(detail, sizeof detail, trappedDetail_);
        hasTrappedDetail_ = true;
        errorDetail_.clear();
    }
}

ExecutionStatus Interpreter::runExecutionBody(std::ostream& output,
                                           runtime::CancellationToken stop,
                                           std::size_t instructionBudget) {
    if (stop.stopRequested()) throw std::runtime_error("execution cancelled");
    auto& state = *execution_;
    auto& code = state.code;
    auto& stack = state.stack;
    auto& forStates = state.forStates;
    auto& callFrames = state.callFrames;
    // Global lookup by interned name; the key comparison guards against a
    // pooled address being reused by another name after a program change.
    const auto globalSlot = [this](const detail::SharedText& name, bool create) -> Value* {
        const void* id = name.storageId();
        if (!id) {
            const auto found = create ? variables_.try_emplace(name.str()).first
                                      : variables_.find(name.str());
            return found == variables_.end() ? nullptr : &found->second;
        }
        auto& entry = globalCache_[(reinterpret_cast<std::uintptr_t>(id) >> 4) & 63];
        if (entry.id == id && *entry.key == name.str()) return entry.value;
        const auto found = create ? variables_.try_emplace(name.str()).first
                                  : variables_.find(name.str());
        if (found == variables_.end()) return nullptr;
        entry = {id, &found->first, &found->second};
        return &found->second;
    };
    auto& arrays = state.arrays;
    auto& selectStates = state.selectStates;
    auto& pc = state.pc;
    if (state.debuggerAttached && state.debugPaused)
        return ExecutionStatus::DebugPaused;
    if (state.pauseUntil) {
        const auto now = std::chrono::steady_clock::now();
        if (now < *state.pauseUntil) {
            const auto remaining = *state.pauseUntil - now;
            const auto wholeMilliseconds =
                std::chrono::duration_cast<std::chrono::milliseconds>(remaining);
            auto roundedMilliseconds = wholeMilliseconds.count();
            if (wholeMilliseconds < remaining) ++roundedMilliseconds;
            requestedPauseDurationMs_ = static_cast<std::uint32_t>(roundedMilliseconds);
            return ExecutionStatus::WaitingTime;
        }
        state.pauseUntil.reset();
    }
    const bool singlePrecision = code.numericPrecision == detail::NumericPrecision::Single;
    const Instruction* activeInstruction = pc == 0 ? nullptr : &code.instructionAt(pc - 1);
    auto quantizeNumeric = [&](double value, const Instruction* at = nullptr) {
        if (!singlePrecision) return value;
        const float rounded = static_cast<float>(value);
        if (std::isfinite(value) && !std::isfinite(rounded)) {
            if (at) runtimeError(*at, "single-precision numeric overflow");
            throw runtime::Error(runtime::ErrorCode::NumericOverflow,
                                 "single-precision numeric overflow");
        }
        return static_cast<double>(rounded);
    };
    auto popEntry = [&]() -> StackEntry {
        if (stack.empty()) throw std::runtime_error("internal VM stack underflow");
        StackEntry value = std::move(stack.back());
        stack.pop_back();
        return value;
    };
    auto pop = [&]() -> Value {
        if (stack.empty()) throw std::runtime_error("internal VM stack underflow");
        StackEntry& top = stack.back();
        if (const auto* number = std::get_if<double>(&top)) {
            Value result = *number;
            stack.pop_back();
            return result;
        }
        if (auto* text = std::get_if<std::string>(&top)) {
            Value result = std::move(*text);
            stack.pop_back();
            return result;
        }
        stack.pop_back();
        throw std::runtime_error("array reference used outside an array parameter");
    };
    auto pushValue = [&](Value value, bool preserveInteger = false) {
        if (const auto* number = std::get_if<double>(&value))
            stack.emplace_back(preserveInteger ? *number :
                               quantizeNumeric(*number, activeInstruction));
        else stack.emplace_back(std::move(std::get<std::string>(value)));
    };
    auto pushStored = [&](const Value& value, bool preserveInteger) {
        if (const auto* number = std::get_if<double>(&value))
            stack.emplace_back(preserveInteger ? *number :
                               quantizeNumeric(*number, activeInstruction));
        else stack.emplace_back(std::get<std::string>(value));
    };
    auto storeInputValue = [&](const std::string& name, const std::string& text,
                               const Instruction& at) {
        Value value;
        if (!name.empty() && name.back() == '$') {
            value = text;
        } else {
            char* end = nullptr;
            const double number = std::strtod(text.c_str(), &end);
            if (text.empty() || end != text.c_str() + text.size() || !std::isfinite(number))
                throw runtime::Error(runtime::ErrorCode::TypeMismatch,
                    "line " + std::to_string(at.basicLine != 0 ? at.basicLine : at.line) +
                    ", column " + std::to_string(at.column) + ": numeric input required");
            if (!name.empty() && name.back() == '%' &&
                (std::trunc(number) != number ||
                 number < static_cast<double>(std::numeric_limits<std::int32_t>::min()) ||
                 number > static_cast<double>(std::numeric_limits<std::int32_t>::max())))
                runtimeError(at, "Int32 input out of range");
            value = name.empty() || name.back() != '%' ?
                quantizeNumeric(number, &at) : number;
        }
        if (auto* scope = scopeFrame(callFrames); scope && scope->locals.count(name))
            scope->locals[name] = std::move(value);
        else variables_[name] = std::move(value);
    };
    const auto splitInputRecord = [](const std::string& text) {
        std::vector<std::string> fields;
        std::string field;
        bool quoted = false;
        for (std::size_t index = 0; index < text.size(); ++index) {
            const char character = text[index];
            if (character == '"') {
                if (quoted && index + 1 < text.size() && text[index + 1] == '"') {
                    field.push_back('"');
                    ++index;
                } else {
                    quoted = !quoted;
                }
            } else if (character == ',' && !quoted) {
                fields.push_back(std::move(field));
                field.clear();
            } else {
                field.push_back(character);
            }
        }
        fields.push_back(std::move(field));
        return fields;
    };
    auto storeDataReadValue = [&](const Instruction& at, const std::string& target,
                                  std::size_t rank, const std::vector<double>& indices,
                                  Value value) {
        const auto validateValue = [&](const std::string& name, bool arrayElement) {
            if (!name.empty() && name.back() == '$') {
                if (!std::holds_alternative<std::string>(value))
                    runtimeError(at, arrayElement ?
                        "string value required for array element" : "string value required");
            } else {
                const double number = numeric(value, at);
                if (!std::isfinite(number)) runtimeError(at, "numeric value must be finite");
                if (!name.empty() && name.back() == '%' &&
                    (std::trunc(number) != number ||
                     number < static_cast<double>(std::numeric_limits<std::int32_t>::min()) ||
                     number > static_cast<double>(std::numeric_limits<std::int32_t>::max())))
                    runtimeError(at, arrayElement ?
                        "Int32 array element out of range" : "Int32 value out of range");
                if (name.empty() || name.back() != '%')
                    value = quantizeNumeric(number, &at);
            }
        };

        if (rank == 0) {
            validateValue(target, false);
            for (auto frame = callFrames.rbegin(); frame != callFrames.rend(); ++frame) {
                if (frame->dynamicEvaluation) continue;
                const auto local = frame->locals.find(target);
                if (local != frame->locals.end()) {
                    local->second = std::move(value);
                    return;
                }
            }
            variables_[target] = std::move(value);
            return;
        }

        std::string actualName = target;
        const ArrayView* view = nullptr;
        for (auto frame = callFrames.rbegin(); frame != callFrames.rend(); ++frame) {
            if (frame->dynamicEvaluation) continue;
            const auto alias = frame->arrayAliases.find(actualName);
            if (alias != frame->arrayAliases.end()) {
                view = frame->viewOf(target);
                actualName = alias->second;
                break;
            }
        }
        const auto found = arrays.find(actualName);
        if (found == arrays.end()) runtimeError(at, "array is not dimensioned");
        RuntimeArray& array = found->second;
        if (array.lengths.size() != rank || indices.size() != rank)
            runtimeError(at, "incorrect array rank");
        validateValue(actualName, true);
        std::size_t offset = 0;
        std::size_t stride = 1;
        for (std::size_t i = rank; i-- > 0;) {
            const double index = indices[i];
            if (!std::isfinite(index) || std::trunc(index) != index || index < 0 ||
                index > 2147483647.0)
                runtimeError(at, "array index must be a nonnegative integer");
            const auto dimensionIndex = static_cast<std::size_t>(index);
            if (dimensionIndex >= (view ? view->length : array.lengths[i]))
                runtimeError(at, "array index out of bounds");
            offset += dimensionIndex * stride + (view ? view->offset : 0);
            stride *= array.lengths[i];
        }
        array.set(offset, std::move(value));
    };
    auto writePrintText = [&](const std::string& text, const Instruction& at) {
        if (state.printChannel == 0) {
            output_column_ += utf8Length(text);
        } else if (state.printChannel == 1) {
            if (!graphics_) output_column_ += utf8Length(text);
            state.printChannelColumn += utf8Length(text);
        } else if (!channels_) {
            runtimeError(at, "channel output is unavailable");
        } else {
            // Routed channels (serial, file) track the column within the
            // current PRINT statement so ! and , behave like other channels.
            std::size_t& column = state.routedColumns[state.printChannel];
            const auto newline = text.rfind('\n');
            column = newline == std::string::npos ? column + utf8Length(text)
                                                  : utf8Length(text.substr(newline + 1));
        }
        emitText(output, state.printChannel, text);
    };
    auto selectPrintBatch = [&](runtime::ChannelId channel) {
        if (!graphics_) return;
        if (state.printBatchChannel) {
            graphics_->endTextOutputBatch(session_id_, *state.printBatchChannel);
            state.printBatchChannel.reset();
        }
        // Channel 0 also batches its screen-console invalidations through the
        // graphics service, while preserving immediate writes to the serial
        // stream. Other adapters may treat this as a no-op.
        graphics_->beginTextOutputBatch(session_id_, channel);
        state.printBatchChannel = channel;
    };
    auto finishPrintBatch = [&]() {
        if (!graphics_ || !state.printBatchChannel) return;
        graphics_->endTextOutputBatch(session_id_, *state.printBatchChannel);
        state.printBatchChannel.reset();
    };
    auto printColumn = [&]() -> std::size_t& {
        if (state.printChannel == 0) return output_column_;
        if (state.printChannel == 1) return state.printChannelColumn;
        return state.routedColumns[state.printChannel];
    };
    auto resolveArrayView = [&](const std::string& name) -> const ArrayView* {
        for (auto frame = callFrames.rbegin(); frame != callFrames.rend(); ++frame) {
            if (frame->dynamicEvaluation) continue;
            if (frame->arrayAliases.find(name) != frame->arrayAliases.end()) {
                return frame->viewOf(name);
            }
        }
        return nullptr;
    };
    auto resolveArrayName = [&](const Instruction& instruction) {
        std::string name = instruction.name;
        for (auto frame = callFrames.rbegin(); frame != callFrames.rend(); ++frame) {
            if (frame->dynamicEvaluation) continue;
            const auto alias = frame->arrayAliases.find(name);
            if (alias != frame->arrayAliases.end()) {
                name = alias->second;
                break;
            }
        }
        return name;
    };
    auto assignLoopValue = [&](const Instruction& instruction, double value) {
        if (!std::isfinite(value)) runtimeError(instruction, "numeric overflow");
        if (instruction.name.empty() || instruction.name.back() != '%')
            value = quantizeNumeric(value, &instruction);
        if (!instruction.name.empty() && instruction.name.back() == '%' &&
            (std::trunc(value) != value ||
             value < static_cast<double>(std::numeric_limits<std::int32_t>::min()) ||
             value > static_cast<double>(std::numeric_limits<std::int32_t>::max())))
            runtimeError(instruction, "Int32 value out of range");
        if (auto* scope = scopeFrame(callFrames)) {
            const auto local = scope->locals.find(instruction.name);
            if (local != scope->locals.end()) {
                local->second = value;
                return;
            }
        }
        *globalSlot(instruction.name, true) = value;
    };
    // forStates is ordered by loop id, so only the tail can hold inner loops.
    auto eraseInnerLoops = [&](std::size_t loopId, bool inclusive) {
        auto loop = inclusive ? forStates.lower_bound({loopId, 0})
                              : forStates.upper_bound({loopId, static_cast<std::size_t>(-1)});
        while (loop != forStates.end()) {
            if (loop->second.callDepth == callFrames.size()) loop = forStates.erase(loop);
            else ++loop;
        }
    };
    auto rangeContains = [](const ForRange& range, double value) {
        if (range.single) return true;
        return range.step > 0 ? value <= range.end : value >= range.end;
    };
    auto arrayOffset = [&](const Instruction& instruction) {
        const auto found = arrays.find(resolveArrayName(instruction));
        if (found == arrays.end()) runtimeError(instruction, "array is not dimensioned");
        RuntimeArray& array = found->second;
        if (array.lengths.size() != instruction.rank)
            throw runtime::Error(runtime::ErrorCode::InvalidArgument, "line " + std::to_string(instruction.line) +
                ", column " + std::to_string(instruction.column) +
                ": incorrect array rank (expected " + std::to_string(instruction.rank) +
                ", actual " + std::to_string(array.lengths.size()) + ")");
        const ArrayView* view = resolveArrayView(instruction.name.str());
        std::size_t offset = view ? view->offset : 0;
        std::size_t stride = 1;
        for (std::size_t i = instruction.rank; i-- > 0;) {
            const double index = numeric(pop(), instruction);
            if (std::trunc(index) != index || index < 0 || index > 2147483647.0)
                runtimeError(instruction, "array index must be a nonnegative integer");
            const auto dimensionIndex = static_cast<std::size_t>(index);
            if (dimensionIndex >= (view ? view->length : array.lengths[i]))
                runtimeError(instruction, "array index out of bounds");
            offset += dimensionIndex * stride;
            stride *= array.lengths[i];
        }
        return std::pair<RuntimeArray*, std::size_t>{&array, offset};
    };

    if (state.pendingKey) {
        auto input = ui_ ? ui_->keyInput() : nullptr;
        if (!input) throw runtime::Error(runtime::ErrorCode::ServiceUnavailable, "keyboard input unavailable");
        auto& pending = *state.pendingKey;
        if (!pending.ready) pending.ready = input->poll(session_id_);
        if (!pending.ready && (!pending.deadline || std::chrono::steady_clock::now() < *pending.deadline))
            return ExecutionStatus::WaitingChannel;
        const auto key = pending.ready.value_or(0);
        if (pending.text) pushValue(input::keyText(key));
        else pushValue(static_cast<double>(key), true);
        input->endWait(session_id_);
        state.pendingKey.reset();
    }
    if (state.pendingUiRequest) {
        if (!ui_) throw runtime::Error(runtime::ErrorCode::ServiceUnavailable, "UI service unavailable");
        const auto result = ui_->poll(*state.pendingUiRequest);
        if (!result) return ExecutionStatus::Suspended;
        if (state.pendingUiKind == ui::RequestKind::Confirm)
            stack.emplace_back(result->kind == ui::ResultKind::Confirmed ? 1.0 : 0.0);
        else if (state.pendingUiKind == ui::RequestKind::Dialog) {
            auto found = uiSession_->dialogs.find(state.pendingUiBuilderHandle);
            if (found == uiSession_->dialogs.end())
                throw std::runtime_error("pending dialog builder no longer exists");
            DialogBuilder& dialog = found->second;
            dialog.hasResults = result->kind == ui::ResultKind::Submitted;
            if (dialog.hasResults) {
                dialog.results = std::move(result->fields);
                for (std::size_t i = 0; i < dialog.fields.size(); ++i)
                    dialog.fields[i].initialValue = dialog.results[i];
            }
            stack.emplace_back(dialog.hasResults ? 1.0 : 0.0);
        } else if (state.pendingUiKind == ui::RequestKind::Menu) {
            auto found = uiSession_->menus.find(state.pendingUiBuilderHandle);
            if (found == uiSession_->menus.end())
                throw std::runtime_error("pending menu builder no longer exists");
            MenuBuilder& menu = found->second;
            menu.hasResult = result->kind == ui::ResultKind::Selected;
            menu.selectedCommand = menu.hasResult ? result->commandId : 0;
            pushValue(static_cast<double>(menu.selectedCommand));
        } else if (state.pendingUiKind == ui::RequestKind::Input) {
            if (result->kind != ui::ResultKind::Submitted || result->fields.empty() ||
                !std::holds_alternative<std::string>(result->fields.front()))
                throw runtime::Error(runtime::ErrorCode::TaskCancelled, "input cancelled");
            storeInputValue(state.pendingInputVariable,
                            std::get<std::string>(result->fields.front()),
                            code.instructionAt(state.pc == 0 ? 0 : state.pc - 1));
            state.pendingInputVariable.clear();
        }
        state.pendingUiRequest.reset();
        state.pendingUiBuilderHandle = 0;
    }
    constexpr std::size_t PrintLineBudgetCost = 48;
    std::size_t instructionsExecuted = 0;
    while (pc < code.instructionCount()) {
        if (stop.stopRequested()) throw std::runtime_error("execution cancelled");
        if (instructionBudget != 0 && instructionsExecuted >= instructionBudget)
            return ExecutionStatus::Yielded;
        const Instruction& nextInstruction = code.instructionAt(pc);
        if (state.debuggerAttached && nextInstruction.statementStart) {
            if (state.skipBreakpointAddress == pc) {
                state.skipBreakpointAddress = static_cast<std::size_t>(-1);
            } else if (state.debugMode != runtime::DebugResumeMode::Continue &&
                       state.stepStarted &&
                       (state.debugMode == runtime::DebugResumeMode::StepInto ||
                        callFrames.size() <= state.stepCallDepth)) {
                state.debugPaused = true;
                return ExecutionStatus::DebugPaused;
            } else if (state.debugMode == runtime::DebugResumeMode::Continue &&
                       state.breakpoints.count(pc) != 0) {
                state.debugPaused = true;
                return ExecutionStatus::DebugPaused;
            }
        }
        const auto& instruction = nextInstruction;
        ++pc;
        activeInstruction = &instruction;
        ++instructionsExecuted;
        ++state.sliceInstructions;
        if (state.diagnosticsEnabled) ++state.bytecodes;
        if (state.traceEnabled) {
            state.trace.push_back(std::to_string(instruction.line) + ":" +
                std::to_string(instruction.column) + " " + opcodeName(instruction.op) +
                (instruction.name.empty() ? "" : " " + instruction.name));
            if (state.trace.size() > 32) state.trace.erase(state.trace.begin());
        }
        if (state.debugMode != runtime::DebugResumeMode::Continue &&
            !state.stepStarted) state.stepStarted = true;
        switch (instruction.op) {
        case Op::TrapBegin:
            if (!state.traps) {
                state.traps = std::make_unique<detail::TrapState>();
            }
            if (state.traps->count == state.traps->records.size())
                throw runtime::Error(runtime::ErrorCode::TaskLimit, "TRAP nesting limit reached");
            state.traps->records[state.traps->count++] = {
                stack.size(), callFrames.size(), selectStates.size(), code.instructionCount(), instruction.target,
                state.printChannel, state.printChannelColumn};
            errorCode_ = runtime::ErrorCode::None;
            hasTrappedDetail_ = false;
            errorDetail_.clear();
            break;
        case Op::TrapEnd:
            if (!state.traps || !state.traps->count)
                throw std::logic_error("internal VM trap underflow");
            --state.traps->count;
            errorCode_ = runtime::ErrorCode::None;
            hasTrappedDetail_ = false;
            errorDetail_.clear();
            break;
        case Op::Raise: {
            const double number = numeric(pop(), instruction);
            if (!std::isfinite(number) || std::trunc(number) != number ||
                number < 1 || number > 21 || number == 17)
                throw runtime::Error(runtime::ErrorCode::InvalidArgument, "invalid RAISE code");
            throw runtime::Error(static_cast<runtime::ErrorCode>(static_cast<int>(number)), "RAISE");
        }
        case Op::Stop:
            return ExecutionStatus::ProgramStopped;
        case Op::Call: {
            if (state.diagnosticsEnabled && !instruction.builtin) ++state.procedureCalls;
            const bool scratchArguments = !instruction.builtin ||
                isGraphicsCommandName(instruction.name);
            std::vector<StackEntry> ownedArguments;
            if (scratchArguments) state.graphicsArgumentScratch.clear();
            std::vector<StackEntry>& arguments = scratchArguments ? state.graphicsArgumentScratch
                                                                  : ownedArguments;
            arguments.resize(instruction.argCount());
            for (std::size_t i = instruction.argCount(); i-- > 0;)
                arguments[i] = popEntry();
            const std::size_t argumentBase = stack.size();
            std::vector<std::pair<std::size_t, ArrayView>> viewArguments;
            if (!state.viewArguments.empty()) {
                for (const auto& entry : state.viewArguments)
                    if (entry.first >= argumentBase) viewArguments.push_back(entry);
                state.viewArguments.erase(
                    std::remove_if(state.viewArguments.begin(), state.viewArguments.end(),
                                   [&](const auto& entry) { return entry.first >= argumentBase; }),
                    state.viewArguments.end());
            }
            std::optional<runtime::ChannelId> selectedChannel;
            if (instruction.channelArgument) {
                const auto* number = arguments.empty() ? nullptr :
                    std::get_if<double>(&arguments.front());
                if (!number || !std::isfinite(*number) || std::trunc(*number) != *number ||
                    *number < 0 || *number > static_cast<double>(
                        std::numeric_limits<std::uint64_t>::max()))
                    runtimeError(instruction, "channel handle must be a nonnegative integer");
                selectedChannel = resolveChannel(static_cast<std::uint64_t>(*number));
                arguments.erase(arguments.begin());
            }
            if (instruction.builtin) {
                // Graphics statements are hot; skip the long name chain below.
                if (isGraphicsCommandName(instruction.name)) goto graphicsCommand;
                if (instruction.name == "DIR" || instruction.name == "CAT" ||
                    instruction.name == "COPY" || instruction.name == "MOVE" ||
                    instruction.name == "DELETE" || instruction.name == "RMDIR" ||
                    instruction.name == "MKDIR") {
                    std::vector<std::string> paths;
                    for (std::size_t i = 0; i < arguments.size(); ++i) {
                        const auto* text = std::get_if<std::string>(&arguments[i]);
                        if (text) paths.push_back(*text);
                        else if (i + 1 != arguments.size() ||
                                 instruction.name == "DIR" || instruction.name == "CAT")
                            runtimeError(instruction, (instruction.name + " expects a string path").c_str());
                    }
                    if (instruction.name == "DIR" || instruction.name == "CAT") {
                        writePrintText(directoryListing(paths[0], instruction.name == "CAT"),
                                       instruction);
                    } else {
                        const auto* force = std::get_if<double>(&arguments.back());
                        if (!programFileCommand(instruction.name, paths, force && *force != 0)) {
                            stack.reserve(stack.size() + arguments.size());
                            for (auto& argument : arguments) stack.push_back(std::move(argument));
                            --pc; return ExecutionStatus::Yielded;
                        }
                    }
                    setErrorContext(runtime::ErrorCode::None);
                    break;
                }
                if (instruction.name == "TILE") {
                    if (!taskControl_)
                        throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                    "session supervisor unavailable");
                    const auto tasks = taskControl_->listTasks();
                    const auto self = std::find_if(tasks.begin(), tasks.end(),
                        [this](const runtime::ManagedTaskInfo& task) {
                            return task.id == task_id_;
                        });
                    if (self == tasks.end() || !(self->supervisor || self->privileged))
                        runtimeError(instruction, "TILE is supervisor-only");
                    if (!graphics_)
                        throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                    "graphics service unavailable");
                    if (!graphics_->tileWindows())
                        throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                    "window tiling is unsupported");
                } else if (instruction.name == "MODE") {
                    if (!displayModes_ || !graphics_)
                        throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                    "display mode service unavailable");
                    const auto integerArgument = [&](std::size_t index) {
                        const auto* number = std::get_if<double>(&arguments[index]);
                        if (!number || !std::isfinite(*number) ||
                            std::trunc(*number) != *number || *number < 0 ||
                            *number > static_cast<double>(
                                std::numeric_limits<std::uint32_t>::max()))
                            runtimeError(instruction,
                                "MODE arguments must be nonnegative 32-bit integers");
                        return static_cast<std::uint32_t>(*number);
                    };

                    if (instruction.expectsValue) {
                        if (arguments.size() != 1)
                            runtimeError(instruction, "MODE query expects one selector");
                        const auto selector = integerArgument(0);
                        const auto current = displayModes_->currentDisplayMode();
                        if (selector == 0)
                            pushValue(static_cast<double>(current.id));
                        else if (selector == 1)
                            pushValue(static_cast<double>(current.options));
                        else
                            runtimeError(instruction,
                                "MODE selector must be KModeCurrent or KModeOptions");
                        break;
                    }

                    if (!taskControl_)
                        throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                    "session supervisor unavailable");
                    const auto tasks = taskControl_->listTasks();
                    const auto self = std::find_if(tasks.begin(), tasks.end(),
                        [this](const runtime::ManagedTaskInfo& task) {
                            return task.id == task_id_;
                        });
                    if (self == tasks.end() || !self->supervisor)
                        runtimeError(instruction, "MODE is supervisor-only");

                    if (arguments.empty() || arguments.size() > 2)
                        runtimeError(instruction,
                            "MODE statement expects mode id and optional options");
                    const auto modeId = integerArgument(0);
                    const auto previousMode = displayModes_->currentDisplayMode();
                    const auto options = arguments.size() > 1 ? integerArgument(1) :
                        previousMode.options;
                    const auto previousSize = graphics_->displaySize();
                    if (memory_) {
                        for (const auto& mode : displayModes_->availableModes()) {
                            if (mode.id != modeId) continue;
                            if (const auto failure = memory_->displayModeFailure(
                                    previousSize.first, previousSize.second, mode.width,
                                    mode.height, mode.name))
                                throw runtime::Error::memoryRefused(*failure);
                        }
                    }
                    const auto applied = displayModes_->setMode(modeId, options);
                    bool viewportsRetiled = true;
                    try {
                        if (!graphics_->setDisplaySize(applied.width, applied.height))
                            throw std::runtime_error(
                                "graphics service cannot change display geometry");
                        if (previousSize.first == applied.width &&
                            previousSize.second == applied.height &&
                            (previousMode.id != applied.id ||
                             previousMode.options != applied.options))
                            graphics_->update(session_id_);
                        viewportsRetiled = taskControl_->displayGeometryChanged();
                    } catch (...) {
                        try {
                            (void)displayModes_->setMode(previousMode.id,
                                                         previousMode.options);
                        } catch (...) {}
                        try {
                            (void)graphics_->setDisplaySize(previousSize.first,
                                                            previousSize.second);
                        } catch (...) {}
                        throw;
                    }
                    const bool discarded = graphics_->lastDisplayResizeDiscardedWindows();
                    writePrintText("Display mode set to " + applied.name + " (" +
                        std::to_string(applied.width) + "x" +
                        std::to_string(applied.height) + "); " +
                        (discarded ? "window contents cleared.\n" :
                                     "window contents preserved where possible.") +
                        (viewportsRetiled ? "\n" :
                            " Task viewports could not be retiled.\n"),
                        instruction);
                    break;
                }
                if (instruction.name == "INKEY" || instruction.name == "INKEY$") {
                    const auto* timeout = arguments.empty() ? nullptr : std::get_if<double>(&arguments[0]);
                    if (!arguments.empty() && !timeout)
                        throw runtime::Error(runtime::ErrorCode::TypeMismatch, "INKEY timeout must be numeric");
                    const double delay = timeout ? *timeout : 0;
                    if (!std::isfinite(delay) || std::trunc(delay) != delay || delay < -1 || delay > 2147483647)
                        throw runtime::Error(runtime::ErrorCode::OutOfRange, "invalid INKEY timeout");
                    if (resolveChannel(0) != 0)
                        throw runtime::Error(runtime::ErrorCode::UnsupportedOperation, "bound console lacks key input");
                    auto input = ui_ ? ui_->keyInput() : nullptr;
                    if (!input) throw runtime::Error(runtime::ErrorCode::ServiceUnavailable, "keyboard input unavailable");
                    state.pendingKey.emplace();
                    state.pendingKey->text = instruction.name == "INKEY$";
                    if (delay >= 0) state.pendingKey->deadline = std::chrono::steady_clock::now() +
                        std::chrono::milliseconds(static_cast<std::int32_t>(delay));
                    state.pendingKey->ready = input->poll(session_id_);
                    if (!state.pendingKey->ready && delay != 0) return ExecutionStatus::WaitingChannel;
                    const auto key = state.pendingKey->ready.value_or(0);
                    if (state.pendingKey->text) pushValue(input::keyText(key));
                    else pushValue(static_cast<double>(key), true);
                    input->endWait(session_id_);
                    state.pendingKey.reset();
                } else if (instruction.name == "TASK") {
                    if (!storage_)
                        throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                    "storage service unavailable");
                    if (!taskControl_)
                        throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                    "session supervisor unavailable");
                    const auto* path = std::get_if<std::string>(&arguments[0]);
                    if (!path) runtimeError(instruction, "string path required");
                    std::uint32_t flags = runtime::TaskStartNone;
                    std::string taskArgument;
                    if (arguments.size() == 3 && !std::holds_alternative<std::string>(arguments[2]))
                        runtimeError(instruction, "TASK argument must be a string");
                    if (arguments.size() == 3) taskArgument = std::get<std::string>(arguments[2]);
                    if (arguments.size() == 2 && std::holds_alternative<std::string>(arguments[1])) {
                        taskArgument = std::get<std::string>(arguments[1]);
                    } else if (arguments.size() >= 2) {
                        const auto* numericFlags = std::get_if<double>(&arguments[1]);
                        if (!numericFlags || !std::isfinite(*numericFlags) ||
                            std::trunc(*numericFlags) != *numericFlags ||
                            *numericFlags < 0 || *numericFlags > 3)
                            runtimeError(instruction, "TASK flags must be a nonnegative bit field");
                        flags = static_cast<std::uint32_t>(*numericFlags);
                    }
                    const std::string source = storage_->readText(*path);
                    const runtime::TaskId id = taskControl_->startTask(
                        source, output, task_id_, flags, *path, std::move(taskArgument));
                    setErrorContext(runtime::ErrorCode::None);
                    if (instruction.expectsValue) {
                        pushValue(static_cast<double>(id));
                    } else {
                        const runtime::ChannelId previousChannel = state.printChannel;
                        state.printChannel = resolveChannel(0);
                        writePrintText("Started task " + std::to_string(id) + "\n",
                                       instruction);
                        if (state.printChannel == 0) output_column_ = 0;
                        else if (state.printChannel == 1) state.printChannelColumn = 0;
                        state.printChannel = previousChannel;
                    }
                    if ((flags & runtime::TaskStartWait) != 0)
                        return ExecutionStatus::WaitingTask;
                    break;
                }
                if (instruction.name == "RANDOMIZE") {
                    const auto* seed = std::get_if<double>(&arguments[0]);
                    if (!seed || !std::isfinite(*seed) || std::trunc(*seed) != *seed ||
                        *seed < 0 || *seed > 4294967295.0)
                        runtimeError(instruction,
                            "RANDOMIZE seed must be an integer from 0 through 4294967295");
                    randomState_ = static_cast<std::uint64_t>(*seed);
                    break;
                }
                if (instruction.name == "RND") {
                    double low = 0;
                    double high = 1;
                    if (arguments.size() == 1) {
                        const auto* bound = std::get_if<double>(&arguments[0]);
                        if (!bound) runtimeError(instruction, "numeric value required");
                        high = *bound;
                    } else if (arguments.size() == 2) {
                        const auto* lower = std::get_if<double>(&arguments[0]);
                        const auto* upper = std::get_if<double>(&arguments[1]);
                        if (!lower || !upper)
                            runtimeError(instruction, "numeric bounds required");
                        low = *lower;
                        high = *upper;
                    }
                    if (!std::isfinite(low) || !std::isfinite(high))
                        runtimeError(instruction, "RND bounds must be finite");
                    if (high < low)
                        runtimeError(instruction,
                            "RND upper bound must not be less than lower bound");

                    double result = low;
                    if (low < high) {
                        const double unit = nextRandomUnit(randomState_);
                        result = (low < 0 && high > 0) ?
                            low * (1.0 - unit) + high * unit :
                            low + (high - low) * unit;
                        result = quantizeNumeric(result, &instruction);
                        if (result < low) result = low;
                        if (result >= high) {
                            result = singlePrecision ?
                                static_cast<double>(std::nextafter(
                                    static_cast<float>(high), static_cast<float>(low))) :
                                std::nextafter(high, low);
                        }
                    }
                    pushValue(result);
                    break;
                }
                if (instruction.name == "TASKRESULT") {
                    if (!taskControl_)
                        throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                    "task supervisor unavailable");
                    const auto* numericId = std::get_if<double>(&arguments[0]);
                    const auto* numericField = std::get_if<double>(&arguments[1]);
                    if (!numericId || !std::isfinite(*numericId) ||
                        std::trunc(*numericId) != *numericId || *numericId < 1 ||
                        *numericId >= std::ldexp(1.0, 64))
                        runtimeError(instruction, "TASKRESULT requires a positive task ID");
                    if (!numericField || !std::isfinite(*numericField) ||
                        std::trunc(*numericField) != *numericField ||
                        *numericField < 1 || *numericField > 11)
                        runtimeError(instruction, "invalid TASKRESULT selector");
                    const auto tasks = taskControl_->listTasks();
                    const auto found = std::find_if(tasks.begin(), tasks.end(),
                        [&](const runtime::ManagedTaskInfo& task) {
                            return task.id == static_cast<runtime::TaskId>(*numericId);
                        });
                    if (found == tasks.end())
                        throw runtime::Error(runtime::ErrorCode::InvalidTaskId,
                                             "no task exists with that ID");
                    setErrorContext(found->errorCode, found->errorDetail);
                    switch (static_cast<runtime::TaskResultField>(*numericField)) {
                    case runtime::TaskResultField::Status:
                        pushValue(std::string(found->paused ? "PAUSED" :
                            runtime::taskStateName(found->state)));
                        break;
                    case runtime::TaskResultField::Channels:
                        pushValue(static_cast<double>(found->openChannels));
                        break;
                    case runtime::TaskResultField::ErrorCode:
                        pushValue(static_cast<double>(found->errorCode));
                        break;
                    case runtime::TaskResultField::ErrorDetail:
                        pushValue(found->errorDetail);
                        break;
                    case runtime::TaskResultField::Kind:
                        pushValue(std::string(found->supervisor ? "SUPERVISOR" :
                            (found->interactive ? "WORKER" : "PROGRAM")));
                        break;
                    case runtime::TaskResultField::Priority:
                        pushValue(static_cast<double>(found->priority));
                        break;
                    case runtime::TaskResultField::ResumePriority:
                        pushValue(static_cast<double>(found->resumePriority));
                        break;
                    case runtime::TaskResultField::CanvasOriginX:
                        pushValue(static_cast<double>(found->canvasOriginX));
                        break;
                    case runtime::TaskResultField::CanvasOriginY:
                        pushValue(static_cast<double>(found->canvasOriginY));
                        break;
                    case runtime::TaskResultField::CanvasWidth:
                        pushValue(static_cast<double>(found->canvasWidth));
                        break;
                    case runtime::TaskResultField::CanvasHeight:
                        pushValue(static_cast<double>(found->canvasHeight));
                        break;
                    }
                    break;
                }
                if (instruction.name == "ERR") {
                    pushValue(static_cast<double>(errorCode_));
                    break;
                }
                if (instruction.name == "ERR$") {
                    const auto* numericCode = std::get_if<double>(&arguments[0]);
                    if (!numericCode || !std::isfinite(*numericCode) ||
                        std::trunc(*numericCode) != *numericCode)
                        runtimeError(instruction, "ERR$ requires an integer error code");
                    if (*numericCode < -std::ldexp(1.0, 63) ||
                        *numericCode >= std::ldexp(1.0, 63))
                        runtimeError(instruction, "ERR$ error code is out of range");
                    const auto value = static_cast<std::int64_t>(*numericCode);
                    if (value < 0 || value > static_cast<std::int64_t>(runtime::ErrorCode::ResourceBusy))
                        pushValue("Unknown QL/32 error code " + std::to_string(value));
                    else
                        pushValue(std::string(runtime::errorText(
                            static_cast<runtime::ErrorCode>(value))));
                    break;
                }
                if (instruction.name == "ERRX$") {
                    pushValue(errorDetail());
                    break;
                }
                if (instruction.name == "VAL") {
                    const auto* text = std::get_if<std::string>(&arguments[0]);
                    if (!text) runtimeError(instruction, "VAL requires a numeric string");
                    std::size_t first = 0;
                    std::size_t last = text->size();
                    while (first < last && std::isspace(static_cast<unsigned char>((*text)[first])))
                        ++first;
                    while (last > first && std::isspace(static_cast<unsigned char>((*text)[last - 1])))
                        --last;
                    std::size_t index = first;
                    if (index < last && ((*text)[index] == '+' || (*text)[index] == '-')) ++index;
                    bool digits = false;
                    while (index < last && std::isdigit(static_cast<unsigned char>((*text)[index]))) {
                        digits = true;
                        ++index;
                    }
                    if (index < last && (*text)[index] == '.') {
                        ++index;
                        while (index < last && std::isdigit(static_cast<unsigned char>((*text)[index]))) {
                            digits = true;
                            ++index;
                        }
                    }
                    if (index < last && ((*text)[index] == 'e' || (*text)[index] == 'E')) {
                        ++index;
                        if (index < last && ((*text)[index] == '+' || (*text)[index] == '-')) ++index;
                        const std::size_t exponentStart = index;
                        while (index < last && std::isdigit(static_cast<unsigned char>((*text)[index])))
                            ++index;
                        if (index == exponentStart) digits = false;
                    }
                    if (!digits || index != last)
                        runtimeError(instruction, "VAL requires one complete numeric value");
                    const std::string numericText = text->substr(first, last - first);
                    char* end = nullptr;
                    const double number = std::strtod(numericText.c_str(), &end);
                    if (end != numericText.c_str() + numericText.size() || !std::isfinite(number))
                        runtimeError(instruction, "VAL numeric value is invalid or out of range");
                    pushValue(number);
                    break;
                }
                if (instruction.name == "EVAL" || instruction.name == "EVAL$") {
                    const auto* expressionText = std::get_if<std::string>(&arguments[0]);
                    if (!expressionText) runtimeError(instruction, "EVAL requires an expression string");
                    if (callFrames.size() >= 256) runtimeError(instruction, "call stack limit exceeded");
                    detail::InstructionSequence expression;
                    try {
                        expression = detail::compileExpression(*expressionText, code);
                    } catch (const runtime::Error& error) {
                        runtimeError(instruction, error.what());
                    }
                    const std::size_t start = code.instructionCount();
                    for (const Instruction& compiled : expression) {
                        Instruction relocated = compiled;
                        if (relocated.op == Op::AndJump || relocated.op == Op::OrJump)
                            relocated.target += start;
                        code.appendInstruction(std::move(relocated));
                    }
                    Instruction finish{Op::Return, 0.0, {}, instruction.line, instruction.column};
                    finish.expectsValue = true;
                    code.appendInstruction(std::move(finish));
                    RuntimeFrame frame;
            frame.selectBase = selectStates.size();
                    frame.returnAddress = pc;
                    frame.callInstruction = pc == 0 ? 0 : pc - 1;
                    frame.callSourceLine = instruction.line;
                    frame.callSourceColumn = instruction.column;
                    frame.callBasicLine = instruction.basicLine;
                    frame.function = true;
                    frame.dynamicEvaluation = true;
                    frame.stringifyResult = instruction.name == "EVAL$";
                    frame.dynamicCodeStart = start;
                    callFrames.push_back(std::move(frame));
                    pc = start;
                    break;
                }
                if (instruction.name == "SIN" || instruction.name == "COS" ||
                    instruction.name == "SQRT" || instruction.name == "LN" ||
                    instruction.name == "EXP" || instruction.name == "ATAN" ||
                    instruction.name == "INT" || instruction.name == "ABS" ||
                    instruction.name == "SGN") {
                    const auto* number = std::get_if<double>(&arguments[0]);
                    if (!number) runtimeError(instruction, "numeric value required");
                    if (!std::isfinite(*number))
                        runtimeError(instruction, "argument must be finite");
                    double result = 0;
                    if (instruction.name == "SIN")
                        result = singlePrecision ?
                            static_cast<double>(std::sin(static_cast<float>(*number))) :
                            std::sin(*number);
                    else if (instruction.name == "COS")
                        result = singlePrecision ?
                            static_cast<double>(std::cos(static_cast<float>(*number))) :
                            std::cos(*number);
                    else if (instruction.name == "INT")
                        result = std::floor(*number);
                    else if (instruction.name == "ABS")
                        result = std::fabs(*number);
                    else if (instruction.name == "SGN")
                        result = *number > 0 ? 1 : (*number < 0 ? -1 : 0);
                    else {
                        if (instruction.name == "SQRT" && *number < 0)
                            runtimeError(instruction, "SQRT argument must not be negative");
                        if (instruction.name == "LN" && *number <= 0)
                            runtimeError(instruction, "LN argument must be positive");
                        const double x = singlePrecision ?
                            static_cast<double>(static_cast<float>(*number)) : *number;
                        if (instruction.name == "SQRT") result = std::sqrt(x);
                        else if (instruction.name == "LN") result = std::log(x);
                        else if (instruction.name == "EXP") result = std::exp(x);
                        else result = std::atan(x);
                        if (singlePrecision) result = static_cast<double>(static_cast<float>(result));
                        if (!std::isfinite(result))
                            runtimeError(instruction, "result out of range");
                    }
                    pushValue(result);
                    break;
                }
                if (instruction.name == "RGB") {
                    std::uint32_t packed = 0;
                    for (std::size_t index = 0; index < 3; ++index) {
                        const auto* component = std::get_if<double>(&arguments[index]);
                        if (!component || !std::isfinite(*component) ||
                            std::trunc(*component) != *component ||
                            *component < 0 || *component > 255)
                            runtimeError(instruction,
                                "RGB components must be integers in range 0..255");
                        packed = (packed << 8) | static_cast<std::uint32_t>(*component);
                    }
                    pushValue(static_cast<double>(packed));
                    break;
                }
                if (instruction.name == "BAND" || instruction.name == "BOR" ||
                    instruction.name == "BXOR" || instruction.name == "BNOT" ||
                    instruction.name == "ROL" || instruction.name == "ROR" ||
                    instruction.name == "SRA" || instruction.name == "SRL" ||
                    instruction.name == "SLA" || instruction.name == "SLL" ||
                    instruction.name == "HEX$" || instruction.name == "BIN$") {
                    constexpr std::uint64_t mask = 0xffffffffULL;
                    const auto requireWord = [&](std::size_t index) -> std::uint32_t {
                        const auto* number = std::get_if<double>(&arguments[index]);
                        if (!number) runtimeError(instruction, "32-bit unsigned integer required");
                        if (!std::isfinite(*number) || std::trunc(*number) != *number ||
                            *number < 0.0 || *number > static_cast<double>(mask))
                            runtimeError(instruction,
                                "value must be an integer from 0 through 4294967295");
                        return static_cast<std::uint32_t>(*number);
                    };
                    const std::uint32_t first = requireWord(0);
                    if (instruction.name == "BAND" || instruction.name == "BOR" ||
                        instruction.name == "BXOR") {
                        const std::uint32_t second = requireWord(1);
                        const std::uint32_t result = instruction.name == "BAND" ?
                            (first & second) : instruction.name == "BOR" ?
                            (first | second) : (first ^ second);
                        pushValue(static_cast<double>(result));
                    } else if (instruction.name == "BNOT") {
                        pushValue(static_cast<double>((~first) & mask));
                    } else if (instruction.name == "ROL" || instruction.name == "ROR") {
                        const auto* countValue = std::get_if<double>(&arguments[1]);
                        if (!countValue) runtimeError(instruction, "rotation count must be an integer");
                        if (!std::isfinite(*countValue) || std::trunc(*countValue) != *countValue)
                            runtimeError(instruction, "rotation count must be an integer");
                        double reduced = std::fmod(*countValue, 32.0);
                        if (reduced < 0.0) reduced += 32.0;
                        const unsigned count = static_cast<unsigned>(reduced);
                        const std::uint32_t result = count == 0 ? first :
                            instruction.name == "ROL" ?
                                static_cast<std::uint32_t>((first << count) | (first >> (32u - count))) :
                                static_cast<std::uint32_t>((first >> count) | (first << (32u - count)));
                        pushValue(static_cast<double>(result));
                    } else if (instruction.name == "SRA" || instruction.name == "SRL" ||
                               instruction.name == "SLA" || instruction.name == "SLL") {
                        const auto* countValue = std::get_if<double>(&arguments[1]);
                        if (!countValue) runtimeError(instruction,
                                                      "shift count must be a nonnegative integer");
                        if (!std::isfinite(*countValue) || std::trunc(*countValue) != *countValue ||
                            *countValue < 0.0)
                            runtimeError(instruction,
                                         "shift count must be a nonnegative integer");
                        std::uint32_t result = first;
                        if (*countValue >= 32.0) {
                            if (instruction.name == "SRA")
                                result = (first & 0x80000000u) != 0 ? 0xffffffffu : 0u;
                            else if (instruction.name == "SLL")
                                result = 0xffffffffu;
                            else
                                result = 0;
                        } else {
                            const unsigned count = static_cast<unsigned>(*countValue);
                            if (count == 0) {
                                result = first;
                            } else if (instruction.name == "SRA") {
                                result = first >> count;
                                if ((first & 0x80000000u) != 0)
                                    result |= 0xffffffffu << (32u - count);
                            } else if (instruction.name == "SRL") {
                                result = first >> count;
                            } else if (instruction.name == "SLA") {
                                result = first << count;
                            } else {
                                result = (first << count) | ((1u << count) - 1u);
                            }
                        }
                        pushValue(static_cast<double>(result));
                    } else if (instruction.name == "HEX$") {
                        char buffer[9];
                        std::snprintf(buffer, sizeof(buffer), "%X", first);
                        pushValue(std::string(buffer));
                    } else {
                        std::string digits;
                        std::uint32_t value = first;
                        do {
                            digits.push_back((value & 1u) != 0 ? '1' : '0');
                            value >>= 1u;
                        } while (value != 0);
                        std::reverse(digits.begin(), digits.end());
                        pushValue(std::move(digits));
                    }
                    break;
                }
                if (instruction.name == "DEFAULTS") {
                    const auto* words = std::get_if<std::string>(&arguments[0]);
                    if (!words || (arguments.size() == 2 &&
                                   !std::holds_alternative<std::string>(arguments[1])))
                        runtimeError(instruction, "DEFAULTS expects words and an optional path string");
                    const bool factory = words->rfind("FACTORY", 0) == 0;
                    const bool windowGeometry = *words == "WINDOW" || *words == "FACTORY WINDOW";
                    const bool everything = *words == "ALL" || *words == "FACTORY ALL";
                    const bool save = *words == "SAVE";
                    const bool load = *words == "LOAD";
                    if (!words->empty() && *words != "FACTORY" && !everything && !save && !load &&
                        !windowGeometry)
                        runtimeError(instruction,
                            "usage: DEFAULTS [FACTORY] [ALL | WINDOW] | SAVE [path] | LOAD [path]");
                    if (arguments.size() == 2 && !save && !load)
                        runtimeError(instruction, "a path is only valid with SAVE or LOAD");
                    if (!graphics_)
                        throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                    "display service unavailable");
                    if (windowGeometry) {
                        if (!graphics_->restoreDefaultWindowGeometry(session_id_))
                            throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                        "window geometry is not adjustable");
                        setErrorContext(runtime::ErrorCode::None);
                        break;
                    }
                    if (everything || save || load) {
                        if (!taskControl_)
                            throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                        "session supervisor unavailable");
                        const auto tasks = taskControl_->listTasks();
                        const auto self = std::find_if(tasks.begin(), tasks.end(),
                            [this](const runtime::ManagedTaskInfo& task) {
                                return task.id == task_id_;
                            });
                        if (self == tasks.end() || !(self->supervisor || self->privileged))
                            throw runtime::Error(runtime::ErrorCode::InvalidTaskState,
                                                 "DEFAULTS " + *words + " is supervisor-only");
                    }
                    const std::string explicitPath = arguments.size() == 2 ?
                        std::get<std::string>(arguments[1]) : std::string{};
                    if (save) {
                        if (!storage_)
                            throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                        "storage service unavailable");
                        auto current = graphics::DisplayDefaults::factory();
                        current.ink = graphics_->inkColor(session_id_, default_output_channel_);
                        current.paper = graphics_->paperColor(session_id_, default_output_channel_);
                        const int level = graphics_->backlightLevel();
                        if (level >= 0) current.brightness = static_cast<std::uint8_t>(level);
                        for (std::size_t index = 0; index < current.palette.size(); ++index)
                            current.palette[index] = graphics_->paletteColor(
                                session_id_, default_output_channel_, static_cast<std::uint16_t>(index));
                        storage_->writeText(explicitPath.empty() ? "FFS:ql32.cfg" : explicitPath,
                                            graphics::formatDisplayDefaults(current));
                        setErrorContext(runtime::ErrorCode::None);
                        break;
                    }
                    graphics::DisplayDefaultsParse defaults;
                    defaults.values = graphics::DisplayDefaults::factory();
                    if (!factory) {
                        std::string text;
                        bool found = false;
                        if (!storage_ && load)
                            throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                        "storage service unavailable");
                        if (load && !explicitPath.empty()) {
                            if (storage_->size(explicitPath) >
                                graphics::DisplayDefaults::maximumFileBytes)
                                runtimeError(instruction, "defaults file is too large");
                            text = storage_->readText(explicitPath);
                            found = true;
                        } else if (storage_) {
                            for (const char* candidate : {"FFS:ql32.cfg", "SDC:ql32.cfg"}) {
                                try {
                                    if (!storage_->exists(candidate) ||
                                        storage_->size(candidate) >
                                            graphics::DisplayDefaults::maximumFileBytes) continue;
                                    text = storage_->readText(candidate);
                                    found = true;
                                    break;
                                } catch (const runtime::ServiceError&) {
                                }
                            }
                            if (!found && load)
                                throw runtime::ServiceError(runtime::ServiceErrorCode::NotFound,
                                                            "ql32.cfg not found");
                        }
                        if (found) defaults = graphics::parseDisplayDefaults(text);
                    }
                    graphics_->beginPresentationBatch(session_id_);
                    try {
                        graphics_->applyChannelDefaults(session_id_, everything || load,
                                                        defaults.values.ink, defaults.values.paper);
                        std::vector<graphics::FontChannel> fontChannels;
                        for (const auto& entry : fontRegistry_.textSelections())
                            fontChannels.push_back(entry.first);
                        for (const auto& entry : fontRegistry_.graphicsSelections())
                            fontChannels.push_back(entry.first);
                        for (const auto fontChannel : fontChannels) {
                            fontRegistry_.resetText(fontChannel);
                            fontRegistry_.resetGraphics(fontChannel);
                        }
                        if (everything || load) {
                            graphics::applyDisplayWideDefaults(*graphics_, session_id_, defaults.values);
                            graphics_->commitPaletteState(session_id_);
                        }
                    } catch (...) {
                        graphics_->endPresentationBatch(session_id_);
                        throw;
                    }
                    graphics_->endPresentationBatch(session_id_);
                    if (load && defaults.rejected != 0)
                        throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                            "defaults applied; " + std::to_string(defaults.rejected) +
                            " entries rejected, first at " + defaults.firstError);
                    setErrorContext(runtime::ErrorCode::None);
                    break;
                }
                if (instruction.name == "BRIGHTNESS") {
                    const int level = graphics_ ? graphics_->backlightLevel() : -1;
                    if (instruction.expectsValue) {
                        pushValue(static_cast<double>(level));
                        break;
                    }
                    const auto* number = std::get_if<double>(&arguments[0]);
                    if (!number || !std::isfinite(*number) || std::trunc(*number) != *number ||
                        *number < 0 || *number > 255)
                        runtimeError(instruction, "BRIGHTNESS must be an integer in 0..255");
                    if (level < 0 || !graphics_->setBacklightLevel(static_cast<std::uint8_t>(*number)))
                        throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                    "display backlight is not adjustable");
                    setErrorContext(runtime::ErrorCode::None);
                    break;
                }
                if (instruction.name == "SUSPEND" || instruction.name == "RESUME" ||
                    instruction.name == "PRIORITY" || instruction.name == "SLICE" ||
                    instruction.name == "WINDOWMODE" || instruction.name == "DEBUGBAR") {
                    if (!taskControl_)
                        throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                    "session supervisor unavailable");
                    const auto tasks = taskControl_->listTasks();
                    const auto self = std::find_if(tasks.begin(), tasks.end(),
                        [this](const runtime::ManagedTaskInfo& task) {
                            return task.id == task_id_;
                        });
                    if (self == tasks.end() || !(self->supervisor || self->privileged))
                        throw runtime::Error(runtime::ErrorCode::InvalidTaskState,
                                             instruction.name + " is supervisor-only");
                    const auto integerArgument = [&](std::size_t index, double maximum) {
                        const auto* number = std::get_if<double>(&arguments[index]);
                        if (!number || !std::isfinite(*number) ||
                            std::trunc(*number) != *number || *number < 0 || *number > maximum)
                            runtimeError(instruction, (instruction.name + " argument out of range").c_str());
                        return static_cast<std::uint64_t>(*number);
                    };
                    const auto wordArgument = [&](const char* first, const char* second) {
                        const auto* word = std::get_if<std::string>(&arguments[0]);
                        if (!word || (*word != first && *word != second))
                            runtimeError(instruction, (instruction.name + " expects " +
                                         first + " or " + second).c_str());
                        return *word == first;
                    };
                    if (instruction.name == "SUSPEND" || instruction.name == "RESUME") {
                        const auto id = integerArgument(0, std::ldexp(1.0, 53));
                        const bool changed = instruction.name == "SUSPEND" ?
                            taskControl_->suspendTask(id) : taskControl_->resumeTask(id);
                        if (!changed)
                            throw runtime::Error(runtime::ErrorCode::InvalidTaskState,
                                                 instruction.name == "SUSPEND" ?
                                                 "task cannot be suspended" : "task is not suspended");
                    } else if (instruction.name == "PRIORITY") {
                        const auto id = integerArgument(0, std::ldexp(1.0, 53));
                        const auto weight = integerArgument(1, 4294967295.0);
                        if (!taskControl_->setTaskPriority(id, static_cast<std::uint32_t>(weight)))
                            throw runtime::Error(runtime::ErrorCode::InvalidTaskId,
                                                 "task priority cannot be set");
                    } else if (instruction.name == "SLICE") {
                        const auto budget = integerArgument(0, runtime::maximumInstructionBudget);
                        if (budget == 0 ||
                            !taskControl_->setInstructionBudget(static_cast<std::size_t>(budget)))
                            runtimeError(instruction, "SLICE must be an integer in 1..65536");
                    } else if (instruction.name == "WINDOWMODE") {
                        if (!taskControl_->setWindowMode(wordArgument("ISOLATED", "SHARED") ?
                                runtime::WindowMode::Isolated : runtime::WindowMode::Shared))
                            runtimeError(instruction, "unable to apply window mode");
                    } else {
                        if (!graphics_)
                            throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                        "debug overlay service unavailable");
                        graphics_->setDebugOverlayEnabled(wordArgument("ON", "OFF"));
                    }
                    setErrorContext(runtime::ErrorCode::None);
                    break;
                }
                if (instruction.name == "EXEC") {
                    const auto* statementText = std::get_if<std::string>(&arguments[0]);
                    if (!statementText) runtimeError(instruction, "EXEC requires a statement string");
                    if (statementText->size() > 255)
                        runtimeError(instruction, "EXEC statement text exceeds 255 characters");
                    for (const auto& active : callFrames)
                        if (active.dynamicStatements) runtimeError(instruction, "EXEC cannot be nested");
                    if (callFrames.size() >= 256) runtimeError(instruction, "call stack limit exceeded");
                    detail::InstructionSequence fragment;
                    try {
                        fragment = detail::compileStatements(*statementText, code);
                    } catch (const runtime::Error& error) {
                        runtimeError(instruction, error.what());
                    }
                    for (const Instruction& compiled : fragment) {
                        switch (compiled.op) {
                        case Op::Jump: case Op::JumpIfFalse: case Op::ForInit: case Op::ForNext:
                        case Op::LoopNext: case Op::ExitLoop: case Op::SelectBegin:
                        case Op::SelectMatch: case Op::SelectRemainder: case Op::SelectEnd:
                        case Op::TrapBegin: case Op::TrapEnd: case Op::Raise: case Op::Stop:
                        case Op::Return: case Op::FunctionEnd: case Op::DefaultParam:
                        case Op::DimArray: case Op::LocalArray: case Op::Input:
                        case Op::Read: case Op::Restore:
                            runtimeError(instruction, "EXEC statement is not allowed in a fragment");
                        default: break;
                        }
                    }
                    const std::size_t start = code.instructionCount();
                    for (const Instruction& compiled : fragment) {
                        Instruction relocated = compiled;
                        if (relocated.op == Op::AndJump || relocated.op == Op::OrJump)
                            relocated.target += start;
                        code.appendInstruction(std::move(relocated));
                    }
                    code.appendInstruction(
                        Instruction{Op::Return, 0.0, {}, instruction.line, instruction.column});
                    RuntimeFrame frame;
                    frame.selectBase = selectStates.size();
                    frame.returnAddress = pc;
                    frame.callInstruction = pc == 0 ? 0 : pc - 1;
                    frame.callSourceLine = instruction.line;
                    frame.callSourceColumn = instruction.column;
                    frame.callBasicLine = instruction.basicLine;
                    frame.dynamicEvaluation = true;
                    frame.dynamicStatements = true;
                    frame.dynamicCodeStart = start;
                    callFrames.push_back(std::move(frame));
                    pc = start;
                    break;
                }
                if (instruction.name == "MSGSEND") {
                    if (!taskControl_)
                        throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                    "task supervisor unavailable");
                    const auto* numericId = std::get_if<double>(&arguments[0]);
                    const auto* text = std::get_if<std::string>(&arguments[1]);
                    if (!numericId || !std::isfinite(*numericId) ||
                        std::trunc(*numericId) != *numericId || *numericId < 1 ||
                        *numericId >= std::ldexp(1.0, 64))
                        runtimeError(instruction, "MSGSEND requires a positive task ID");
                    if (!text) runtimeError(instruction, "MSGSEND requires a string message");
                    if (text->size() > MaximumMessageLength)
                        runtimeError(instruction, "message is longer than 255 characters");
                    if (!taskControl_->sendMessage(static_cast<runtime::TaskId>(*numericId), *text))
                        throw runtime::Error(runtime::ErrorCode::InvalidTaskId,
                                             "task is not active or its mailbox is full");
                    setErrorContext(runtime::ErrorCode::None);
                    break;
                }
                if (instruction.name == "KILL") {
                    if (!taskControl_)
                        throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                    "task supervisor unavailable");
                    const auto* numericId = std::get_if<double>(&arguments[0]);
                    if (!numericId || !std::isfinite(*numericId) ||
                        std::trunc(*numericId) != *numericId || *numericId < 1 ||
                        *numericId >= std::ldexp(1.0, 64))
                        runtimeError(instruction, "KILL requires a positive task ID");
                    const auto target = static_cast<runtime::TaskId>(*numericId);
                    if (target == task_id_)
                        throw runtime::Error(runtime::ErrorCode::InvalidTaskState,
                                             "a task cannot kill itself");
                    if (!taskControl_->killTask(target))
                        throw runtime::Error(runtime::ErrorCode::InvalidTaskId,
                                             "no active task exists with that ID");
                    setErrorContext(runtime::ErrorCode::None);
                    const auto previousChannel = state.printChannel;
                    state.printChannel = resolveChannel(default_output_channel_);
                    writePrintText("Killed task " + std::to_string(target) + "\n",
                                   instruction);
                    state.printChannel = previousChannel;
                    break;
                }
                if (instruction.name == "TASKVIEW") {
                    if (!taskControl_)
                        throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                    "task supervisor service unavailable");
                    const auto tasks = taskControl_->listTasks();
                    const auto self = std::find_if(tasks.begin(), tasks.end(),
                        [this](const runtime::ManagedTaskInfo& task) {
                            return task.id == task_id_;
                        });
                    if (self == tasks.end() || !(self->supervisor || self->privileged))
                        throw runtime::Error(runtime::ErrorCode::InvalidTaskState,
                                             "TASKVIEW is supervisor-only");

                    const auto* numericId = std::get_if<double>(&arguments[0]);
                    if (!numericId || !std::isfinite(*numericId) ||
                        std::trunc(*numericId) != *numericId || *numericId < 1 ||
                        *numericId >= std::ldexp(1.0, 64))
                        runtimeError(instruction, "TASKVIEW requires a positive task ID");
                    const auto target = static_cast<runtime::TaskId>(*numericId);
                    const auto requireInteger = [&](std::size_t index, double minimum,
                                                    double maximum, const char* message) {
                        const auto* number = std::get_if<double>(&arguments[index]);
                        if (!number || !std::isfinite(*number) ||
                            std::trunc(*number) != *number || *number < minimum ||
                            *number > maximum)
                            runtimeError(instruction, message);
                        return *number;
                    };
                    const auto x = static_cast<std::int32_t>(requireInteger(1,
                        static_cast<double>(std::numeric_limits<std::int32_t>::min()),
                        static_cast<double>(std::numeric_limits<std::int32_t>::max()),
                        "TASKVIEW origin X must be a signed 32-bit integer"));
                    const auto y = static_cast<std::int32_t>(requireInteger(2,
                        static_cast<double>(std::numeric_limits<std::int32_t>::min()),
                        static_cast<double>(std::numeric_limits<std::int32_t>::max()),
                        "TASKVIEW origin Y must be a signed 32-bit integer"));
                    const auto width = static_cast<std::uint32_t>(requireInteger(3, 1,
                        static_cast<double>(std::numeric_limits<std::uint32_t>::max()),
                        "TASKVIEW canvas width must be a positive 32-bit integer"));
                    const auto height = static_cast<std::uint32_t>(requireInteger(4, 1,
                        static_cast<double>(std::numeric_limits<std::uint32_t>::max()),
                        "TASKVIEW canvas height must be a positive 32-bit integer"));
                    const auto offsetX = arguments.size() > 5 ?
                        static_cast<std::int32_t>(requireInteger(5,
                            static_cast<double>(std::numeric_limits<std::int32_t>::min()),
                            static_cast<double>(std::numeric_limits<std::int32_t>::max()),
                            "TASKVIEW offset X must be a signed 32-bit integer")) : 0;
                    const auto offsetY = arguments.size() > 6 ?
                        static_cast<std::int32_t>(requireInteger(6,
                            static_cast<double>(std::numeric_limits<std::int32_t>::min()),
                            static_cast<double>(std::numeric_limits<std::int32_t>::max()),
                            "TASKVIEW offset Y must be a signed 32-bit integer")) : 0;
                    const auto targetInfo = std::find_if(tasks.begin(), tasks.end(),
                        [target](const runtime::ManagedTaskInfo& task) {
                            return task.id == target;
                        });
                    if (targetInfo == tasks.end())
                        throw runtime::Error(runtime::ErrorCode::InvalidTaskId,
                                             "no task exists with that ID");
                    if (!taskControl_->setTaskViewport(target, x, y, width, height,
                                                       offsetX, offsetY))
                        throw runtime::Error(runtime::ErrorCode::InvalidTaskState,
                                             "task viewport could not be updated");
                    setErrorContext(runtime::ErrorCode::None);
                    break;
                }
                if (instruction.name == "CODE" || instruction.name == "ASC") {
                    const auto* text = std::get_if<std::string>(&arguments[0]);
                    if (!text) runtimeError(instruction, "string value required");
                    pushValue(static_cast<double>(firstCodePoint(*text)));
                    break;
                }
                if (instruction.name == "CHR$") {
                    const auto* number = std::get_if<double>(&arguments[0]);
                    if (!number) runtimeError(instruction, "numeric character code required");
                    if (!std::isfinite(*number) || std::trunc(*number) != *number ||
                        *number < 0.0 || *number > 0x10ffff ||
                        (*number >= 0xd800 && *number <= 0xdfff))
                        runtimeError(instruction,
                                     "CHR$ code must be a Unicode scalar value");
                    pushValue(encodeCodePoint(static_cast<std::uint32_t>(*number)));
                    break;
                }
                if (instruction.name == "LOC") {
                    const auto* haystack = std::get_if<std::string>(&arguments[0]);
                    const auto* needle = std::get_if<std::string>(&arguments[1]);
                    if (!haystack || !needle)
                        runtimeError(instruction, "string value required for LOC");
                    pushValue(static_cast<double>(locateString(*haystack, *needle)));
                    break;
                }
                if (instruction.name == "FILETYPE" || instruction.name == "FSIZE" ||
                    instruction.name == "FILENAME$" || instruction.name == "FILEDIR$" ||
                    instruction.name == "FILEEXT$" || instruction.name == "FILEBASE$") {
                    const auto* path = std::get_if<std::string>(&arguments[0]);
                    if (!path) runtimeError(instruction, "string path required");
                    if (instruction.name == "FILETYPE" || instruction.name == "FSIZE") {
                        if (!storage_)
                            throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                        "storage service unavailable");
                        std::optional<runtime::FileEntry> entry;
                        try {
                            entry = runtime::fileops::statPath(*storage_, normalizeStoragePath(*path));
                        } catch (const runtime::ServiceError& error) {
                            if (error.code() != runtime::ServiceErrorCode::NotFound) throw;
                        }
                        if (instruction.name == "FILETYPE")
                            pushValue(entry ? (entry->isDirectory ? 1.0 : 0.0) : -1.0);
                        else
                            pushValue(entry ? (entry->isDirectory ? 0.0 : static_cast<double>(entry->size)) : -1.0);
                        break;
                    }
                    const auto slash = path->find_last_of("/:");
                    const std::size_t leafStart = slash == std::string::npos ? 0 : slash + 1;
                    const std::string leaf = path->substr(leafStart);
                    const auto dot = leaf.find_last_of('.');
                    const bool hasExt = dot != std::string::npos && dot != 0 && dot + 1 < leaf.size();
                    std::string result;
                    if (instruction.name == "FILENAME$") result = leaf;
                    else if (instruction.name == "FILEEXT$") result = hasExt ? leaf.substr(dot + 1) : "";
                    else if (instruction.name == "FILEBASE$") result = hasExt ? leaf.substr(0, dot) : leaf;
                    else if (slash == std::string::npos) result.clear();
                    else if ((*path)[slash] == ':' || slash == 0 ||
                             (*path)[slash - 1] == ':') result = path->substr(0, slash + 1);
                    else result = path->substr(0, slash);
                    pushValue(std::move(result));
                    break;
                }
                if (instruction.name == "UPPER$" || instruction.name == "LOWER$") {
                    const auto* text = std::get_if<std::string>(&arguments[0]);
                    if (!text) runtimeError(instruction, "string value required");
                    std::string result = *text;
                    for (char& character : result) {
                        const auto byte = static_cast<unsigned char>(character);
                        if (instruction.name == "UPPER$" && byte >= 'a' && byte <= 'z')
                            character = static_cast<char>(byte - ('a' - 'A'));
                        else if (instruction.name == "LOWER$" && byte >= 'A' && byte <= 'Z')
                            character = static_cast<char>(byte + ('a' - 'A'));
                    }
                    pushValue(std::move(result));
                    break;
                }
                if (instruction.name == "STR$") {
                    const auto* number = std::get_if<double>(&arguments[0]);
                    if (!number) runtimeError(instruction, "numeric value required");
                    if (!std::isfinite(*number))
                        runtimeError(instruction, "STR$ requires a finite number");
                    pushValue(*number == 0.0 ? std::string("0") : formatNumber(*number));
                    break;
                }
                if (instruction.name == "REPT$") {
                    const auto* text = std::get_if<std::string>(&arguments[0]);
                    if (!text) runtimeError(instruction, "string value required");
                    const auto* number = std::get_if<double>(&arguments[1]);
                    if (!number) runtimeError(instruction, "numeric repeat count required");
                    if (!std::isfinite(*number) || std::trunc(*number) != *number ||
                        *number < 0.0)
                        runtimeError(instruction,
                                     "REPT$ count must be a nonnegative integer");
                    if (text->empty() || *number == 0.0) {
                        pushValue(std::string{});
                        break;
                    }
                    const std::string empty;
                    const auto maxCopies = empty.max_size() / text->size();
                    if (static_cast<long double>(*number) >
                        static_cast<long double>(maxCopies))
                        runtimeError(instruction, "REPT$ result is too long");
                    const auto copies = static_cast<std::size_t>(*number);
                    std::string result;
                    try {
                        result.reserve(text->size() * copies);
                        for (std::size_t i = 0; i < copies; ++i)
                            result.append(*text);
                    } catch (const std::bad_alloc&) {
                        runtimeError(instruction, "REPT$ result could not be allocated");
                    } catch (const std::length_error&) {
                        runtimeError(instruction, "REPT$ result is too long");
                    }
                    pushValue(std::move(result));
                    break;
                }
                if (instruction.name == "LEFT$" || instruction.name == "RIGHT$" ||
                    instruction.name == "MID$") {
                    const auto* text = std::get_if<std::string>(&arguments[0]);
                    if (!text) runtimeError(instruction, "string value required");
                    const auto requireIndex = [&](const StackEntry& value, const char* description,
                                                  bool allowZero) {
                        const auto* number = std::get_if<double>(&value);
                        if (!number) runtimeError(instruction,
                                                  "numeric value required for string index");
                        if (!std::isfinite(*number) || std::trunc(*number) != *number ||
                            *number < (allowZero ? 0.0 : 1.0))
                            runtimeError(instruction, description);
                        return *number;
                    };
                    const std::size_t length = utf8Length(*text);
                    const auto byteOffset = [&](std::size_t characterIndex) {
                        std::size_t seen = 0;
                        for (std::size_t i = 0; i < text->size(); ++i) {
                            const auto byte = static_cast<unsigned char>((*text)[i]);
                            if ((byte & 0xc0) == 0x80) continue;
                            if (seen == characterIndex) return i;
                            ++seen;
                        }
                        return text->size();
                    };
                    std::size_t first = 0;
                    std::size_t count = 0;
                    if (instruction.name == "LEFT$") {
                        const double requested = requireIndex(
                            arguments[1], "LEFT$ length must be a nonnegative integer", true);
                        count = requested >= static_cast<double>(length) ? length :
                            static_cast<std::size_t>(requested);
                    } else if (instruction.name == "RIGHT$") {
                        const double requested = requireIndex(
                            arguments[1], "RIGHT$ length must be a nonnegative integer", true);
                        count = requested >= static_cast<double>(length) ? length :
                            static_cast<std::size_t>(requested);
                        first = length - count;
                    } else {
                        const double requestedStart = requireIndex(
                            arguments[1], "MID$ start must be a positive integer", false);
                        if (requestedStart > static_cast<double>(length)) {
                            pushValue(std::string{});
                            break;
                        }
                        first = static_cast<std::size_t>(requestedStart) - 1;
                        const std::size_t remaining = length - first;
                        if (arguments.size() == 2) {
                            count = remaining;
                        } else {
                            const double requestedLength = requireIndex(
                                arguments[2], "MID$ length must be a nonnegative integer", true);
                            count = requestedLength >= static_cast<double>(remaining) ? remaining :
                                static_cast<std::size_t>(requestedLength);
                        }
                    }
                    const std::size_t firstByte = byteOffset(first);
                    const std::size_t lastByte = byteOffset(first + count);
                    pushValue(text->substr(firstByte, lastByte - firstByte));
                    break;
                }
                if (instruction.name == "LEN") {
                    const auto* text = std::get_if<std::string>(&arguments[0]);
                    if (!text) runtimeError(instruction, "string value required");
                    pushValue(static_cast<double>(utf8Length(*text)));
                    break;
                }
                if (instruction.name == "FREE") {
                    if (!memory_)
                        throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                    "memory service unavailable");
                    // The no-argument form is intended for convenient heap
                    // logging. Keep the selector form numeric for existing
                    // programs that request one metric at a time.
                    if (arguments.empty()) {
                        std::string values = std::to_string(memory_->freeBytes());
                        if (const auto info = memory_->fragmentationInfo()) {
                            values += "," + std::to_string(info->largestFreeBlockBytes) +"," +
                                      std::to_string(info->freeBlockCount) + "," +
                                      std::to_string(info->allocatedBlockCount);
                        } else {
                            // Preserve CSV column positions on platforms that
                            // cannot report allocator fragmentation details.
                            values += ",,,";
                        }
                        pushValue(std::move(values));
                        break;
                    }
                    std::uint64_t selector = 0;
                    const auto* number = std::get_if<double>(&arguments[0]);
                    if (!number || !std::isfinite(*number) || std::trunc(*number) != *number ||
                        *number < 0 || *number > 3)
                        runtimeError(instruction, "FREE selector must be 0, 1, 2, or 3");
                    selector = static_cast<std::uint64_t>(*number);
                    if (selector == 0) {
                        pushValue(static_cast<double>(memory_->freeBytes()));
                    } else {
                        const auto info = memory_->fragmentationInfo();
                        if (!info)
                            throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                "heap fragmentation metrics unavailable on this platform");
                        const auto value = selector == 1 ? info->largestFreeBlockBytes :
                                           selector == 2 ? info->freeBlockCount :
                                                           info->allocatedBlockCount;
                        pushValue(static_cast<double>(value));
                    }
                    break;
                }
                if (instruction.name == "CPUFREQ") {
                    pushValue(static_cast<double>(cpuFrequency_ ?
                        cpuFrequency_->currentFrequencyMHz() : 0));
                    break;
                }
                if (instruction.name == "ARG$") {
                    pushValue(taskArgument_);
                    break;
                }
                if (instruction.name == "MYTASK") {
                    pushValue(static_cast<double>(task_id_));
                    break;
                }
                if (instruction.name == "MSGCOUNT") {
                    pushValue(static_cast<double>(mailbox_.size()));
                    break;
                }
                if (instruction.name == "MSGRECV$") {
                    std::string text;
                    if (!mailbox_.empty()) {
                        text = std::move(mailbox_.front());
                        mailbox_.pop_front();
                    }
                    pushValue(std::move(text));
                    break;
                }
                if (instruction.name == "TICKS" || instruction.name == "TIMER") {
                    const std::uint64_t ms = clock_ ? clock_->monotonicMilliseconds() :
                        static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now().time_since_epoch()).count());
                    pushValue(static_cast<double>(ms));
                    break;
                }
                if (instruction.name == "MIN" || instruction.name == "MAX") {
                    const auto* a = std::get_if<double>(&arguments[0]);
                    const auto* b = std::get_if<double>(&arguments[1]);
                    if (!a || !b) runtimeError(instruction, "numeric value required");
                    pushValue(instruction.name == "MIN" ? std::min(*a, *b) : std::max(*a, *b));
                    break;
                }
                if (instruction.name == "CLAMP") {
                    const auto* v = std::get_if<double>(&arguments[0]);
                    const auto* lo = std::get_if<double>(&arguments[1]);
                    const auto* hi = std::get_if<double>(&arguments[2]);
                    if (!v || !lo || !hi) runtimeError(instruction, "numeric value required");
                    if (*lo > *hi) runtimeError(instruction, "CLAMP low bound exceeds high bound");
                    pushValue(std::min(std::max(*v, *lo), *hi));
                    break;
                }
                if (instruction.name == "INSTR") {
                    const auto* haystack = std::get_if<std::string>(&arguments[0]);
                    const auto* needle = std::get_if<std::string>(&arguments[1]);
                    if (!haystack || !needle) runtimeError(instruction, "string value required for INSTR");
                    double first = 1;
                    if (arguments.size() == 3) {
                        const auto* number = std::get_if<double>(&arguments[2]);
                        if (!number) runtimeError(instruction, "numeric start required for INSTR");
                        first = *number;
                        if (!std::isfinite(first) || std::trunc(first) != first || first < 1.0)
                            runtimeError(instruction, "INSTR start must be a positive integer");
                    }
                    std::size_t offset = 0;
                    for (double seen = 1; seen < first && offset < haystack->size(); ++seen) {
                        ++offset;
                        while (offset < haystack->size() &&
                               (static_cast<unsigned char>((*haystack)[offset]) & 0xc0) == 0x80)
                            ++offset;
                    }
                    const std::size_t characters = utf8Length(*haystack);
                    if (first > static_cast<double>(characters) + 1.0) {
                        pushValue(0.0);
                        break;
                    }
                    const std::size_t at = haystack->find(*needle, offset);
                    std::size_t position = 0;
                    if (at != std::string::npos) {
                        position = 1;
                        for (std::size_t i = 0; i < at; ++i)
                            if ((static_cast<unsigned char>((*haystack)[i]) & 0xc0) != 0x80) ++position;
                    }
                    pushValue(static_cast<double>(position));
                    break;
                }
                if (instruction.name.str().rfind("MUSIC.", 0) == 0) {
                    if (!music_)
                        throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                    "music service unavailable");
                    const char kind = instruction.name.str()[6];
                    if (instruction.name == "MUSIC.TITLE$") pushValue(music_->title());
                    else if (instruction.name == "MUSIC.STATE") pushValue(static_cast<double>(
                        static_cast<int>(music_->state())));
                    else if (instruction.name == "MUSIC.VOICES")
                        pushValue(static_cast<double>(music_->voiceActivity().count));
                    else if (instruction.name == "MUSIC.LEVEL") {
                        const auto* voice = std::get_if<double>(&arguments[0]);
                        if (!voice || !std::isfinite(*voice) || std::trunc(*voice) != *voice)
                            runtimeError(instruction, "MUSIC LEVEL requires an integer voice number");
                        const auto activity = music_->voiceActivity();
                        pushValue(*voice >= 1 && *voice <= activity.count
                            ? static_cast<double>(activity.levels[static_cast<std::size_t>(*voice) - 1])
                            : 0.0);
                    }
                    else if (kind == 'P') pushValue(static_cast<double>(music_->positionMs()));
                    else if (kind == 'L') pushValue(static_cast<double>(music_->lengthMs()));
                    else pushValue(static_cast<double>(music_->volume()));
                    break;
                }
                if (instruction.name == "GETCHANNEL") {
                    const auto integerArgument = [&](std::size_t index, double maximum,
                                                     const char* message) {
                        const auto* number = std::get_if<double>(&arguments[index]);
                        if (!number) runtimeError(instruction, "numeric value required");
                        if (!std::isfinite(*number) || std::trunc(*number) != *number ||
                            *number < 0 || *number > maximum)
                            runtimeError(instruction, message);
                        return static_cast<std::uint64_t>(*number);
                    };
                    const auto selector = integerArgument(0, 2, "invalid GETCHANNEL selector");
                    std::vector<runtime::ChannelInfo> openChannels{
                        {0, runtime::ChannelType::Console},
                        {1, runtime::ChannelType::Window}
                    };
                    if (channels_) {
                        const auto adapterChannels = channels_->listOpen(session_id_);
                        for (const auto& channel : adapterChannels) {
                            if (channel.handle < 2)
                                runtimeError(instruction, "channel handle conflicts with a reserved channel");
                            openChannels.push_back(channel);
                        }
                    }
                    std::sort(openChannels.begin(), openChannels.end(),
                        [](const auto& left, const auto& right) {
                            return left.handle < right.handle;
                        });
                    if (selector == 0) {
                        if (arguments.size() != 1)
                            runtimeError(instruction, "GETCHANNEL count takes one argument");
                        pushValue(static_cast<double>(openChannels.size()));
                    } else if (selector == 1) {
                        if (arguments.size() != 2)
                            runtimeError(instruction, "GETCHANNEL handle requires a position");
                        const auto position = integerArgument(1,
                            static_cast<double>(openChannels.size()),
                            "channel position out of range");
                        if (position >= openChannels.size())
                            runtimeError(instruction, "channel position out of range");
                        pushValue(static_cast<double>(openChannels[position].handle));
                    } else {
                        if (arguments.size() != 2)
                            runtimeError(instruction, "GETCHANNEL type requires a channel handle");
                        const auto handle = integerArgument(1, 9007199254740991.0,
                                                           "invalid channel handle");
                        const runtime::ChannelId activeEndpoint =
                            resolveChannel(static_cast<runtime::ChannelId>(handle));
                        const auto found = std::find_if(openChannels.begin(), openChannels.end(),
                            [activeEndpoint](const auto& channel) {
                                return channel.handle == activeEndpoint;
                            });
                        if (found == openChannels.end())
                            runtimeError(instruction, "channel handle is not open");
                        pushValue(std::string(runtime::channelTypeName(found->type)));
                    }
                    break;
                }
                if (instruction.name == "GETTASK") {
                    if (!taskControl_)
                        throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                    "task supervisor unavailable");
                    const auto tasks = taskControl_->listTasks();
                    const auto self = std::find_if(tasks.begin(), tasks.end(),
                        [this](const runtime::ManagedTaskInfo& task) {
                            return task.id == task_id_;
                        });
                    if (self == tasks.end() || !self->supervisor)
                        throw runtime::Error(runtime::ErrorCode::InvalidTaskState,
                                             "GETTASK is supervisor-only");
                    const auto integerArgument = [&](std::size_t index,
                                                     std::uint64_t maximum,
                                                     const char* message) {
                        const auto* number = std::get_if<double>(&arguments[index]);
                        if (!number || !std::isfinite(*number) ||
                            std::trunc(*number) != *number || *number < 0 ||
                            *number > static_cast<double>(maximum))
                            runtimeError(instruction, message);
                        return static_cast<std::uint64_t>(*number);
                    };
                    const auto selector = integerArgument(0, 1,
                                                          "invalid GETTASK selector");
                    std::vector<runtime::ManagedTaskInfo> ordered = tasks;
                    std::sort(ordered.begin(), ordered.end(),
                        [](const auto& left, const auto& right) {
                            return left.id < right.id;
                        });
                    if (selector == static_cast<std::uint64_t>(
                                        runtime::TaskListField::Count)) {
                        if (arguments.size() != 1)
                            runtimeError(instruction, "GETTASK count takes one argument");
                        pushValue(static_cast<double>(ordered.size()));
                    } else {
                        if (arguments.size() != 2)
                            runtimeError(instruction, "GETTASK handle requires a position");
                        const auto position = integerArgument(1, ordered.size(),
                                                              "task position out of range");
                        if (position >= ordered.size())
                            runtimeError(instruction, "task position out of range");
                        pushValue(static_cast<double>(ordered[position].id));
                    }
                    break;
                }
                if (instruction.name == "GWIDTH" || instruction.name == "GHEIGHT" ||
                    instruction.name == "GDEPTH" || instruction.name == "GORIGINX" ||
                    instruction.name == "GORIGINY" || instruction.name == "GROTATION" ||
                    instruction.name == "GPALETTESIZE" || instruction.name == "GPALETTE$" ||
                    instruction.name == "GX" || instruction.name == "GY" ||
                    instruction.name == "ROTATE") {
                    if (!graphics_)
                        throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                    "graphics service unavailable");
                    const auto integerArgument = [&](std::size_t index) {
                        const auto* number = std::get_if<double>(&arguments[index]);
                        if (!number) runtimeError(instruction, "numeric value required");
                        if (!std::isfinite(*number) || std::trunc(*number) != *number ||
                            *number < 0 || *number > 65535)
                            runtimeError(instruction, "argument must be a nonnegative integer");
                        return static_cast<std::uint16_t>(*number);
                    };
                    if (instruction.name == "ROTATE") {
                        const auto degrees = integerArgument(0);
                        if (degrees != 0 && degrees != 90 && degrees != 180 && degrees != 270)
                            runtimeError(instruction, "rotation must be 0, 90, 180, or 270 degrees");
                        graphics_->setRotation(session_id_, degrees);
                    } else if (instruction.name == "GPALETTE$") {
                        const auto index = integerArgument(0);
                        if (index >= graphics_->windowInfo(session_id_).paletteSize)
                            runtimeError(instruction, "palette index out of range");
                        const auto color = graphics_->paletteColor(session_id_, index);
                        constexpr char hex[] = "0123456789ABCDEF";
                        std::string result = "#000000";
                        const std::uint8_t channels[] = {color.red, color.green, color.blue};
                        for (std::size_t i = 0; i < 3; ++i) {
                            result[1 + i * 2] = hex[channels[i] >> 4];
                            result[2 + i * 2] = hex[channels[i] & 0x0F];
                        }
                        pushValue(std::move(result));
                    } else if (instruction.name == "GX" || instruction.name == "GY") {
                        const auto position = graphics_->graphicsPosition(session_id_, 1);
                        pushValue(static_cast<double>(instruction.name == "GX" ?
                            position.x : position.y));
                    } else {
                        const auto info = graphics_->windowInfo(session_id_);
                        if (instruction.name == "GWIDTH") pushValue(static_cast<double>(info.width));
                        else if (instruction.name == "GHEIGHT") pushValue(static_cast<double>(info.height));
                        else if (instruction.name == "GORIGINX") pushValue(static_cast<double>(info.originX));
                        else if (instruction.name == "GORIGINY") pushValue(static_cast<double>(info.originY));
                        else if (instruction.name == "GDEPTH") pushValue(static_cast<double>(info.colorDepth));
                        else if (instruction.name == "GROTATION") pushValue(static_cast<double>(info.rotationDegrees));
                        else pushValue(static_cast<double>(info.paletteSize));
                    }
                    break;
                }
                if (instruction.name == "GETNET") {
                    if (!network_)
                        throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                    "network service unavailable");
                    const auto* ssid = std::get_if<std::string>(&arguments[0]);
                    const auto* password = std::get_if<std::string>(&arguments[1]);
                    if (!ssid || !password) runtimeError(instruction, "string values required");
                    network_->connectWifi(*ssid, *password);
                    break;
                }
                if (instruction.name == "DISNET") {
                    if (!network_)
                        throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                    "network service unavailable");
                    network_->disconnectWifi();
                    break;
                }
                if (instruction.name == "NETTIME$") {
                    if (!network_)
                        throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                    "network service unavailable");
                    pushValue(network_->networkTime());
                    break;
                }
                if (instruction.name == "NETSTAT$" || instruction.name == "NETADDR$" ||
                    instruction.name == "NETSIGNAL") {
                    if (!network_)
                        throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                    "network service unavailable");
                    const runtime::WifiStatus status = network_->wifiStatus();
                    if (instruction.name == "NETADDR$") {
                        pushValue(status.ipv4Address);
                    } else if (instruction.name == "NETSIGNAL") {
                        pushValue(status.state == runtime::WifiState::Connected ?
                            static_cast<double>(status.signalDbm) : 0.0);
                    } else {
                        switch (status.state) {
                        case runtime::WifiState::Disconnected: pushValue(std::string("DISCONNECTED")); break;
                        case runtime::WifiState::Connecting: pushValue(std::string("CONNECTING")); break;
                        case runtime::WifiState::Connected: pushValue(std::string("CONNECTED")); break;
                        case runtime::WifiState::Failed: pushValue(std::string("FAILED")); break;
                        }
                    }
                    break;
                }
                if (instruction.name == "BUSY") {
                    if (!ui_) throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                           "UI service unavailable");
                    if (arguments.empty()) {
                        ui_->clearBusy(session_id_);
                        break;
                    }
                    std::uint8_t ink = 0, paper = 7, displayMode = 0;
                    for (std::size_t i = 0; i < instruction.optionCount(); ++i) {
                        const auto* option = std::get_if<double>(&arguments[i]);
                        if (!option || !std::isfinite(*option) || std::trunc(*option) != *option)
                            runtimeError(instruction, "BUSY style values must be integers");
                        if (instruction.extra().parameters[i] == "INK" ||
                            instruction.extra().parameters[i] == "PAPER") {
                            if (*option < 0 || *option > 7)
                                runtimeError(instruction, "BUSY ink and paper must be in 0..7");
                            if (instruction.extra().parameters[i] == "INK")
                                ink = static_cast<std::uint8_t>(*option);
                            else paper = static_cast<std::uint8_t>(*option);
                        } else {
                            if (*option < 0 || *option > 2)
                                runtimeError(instruction, "BUSY FLASH mode must be 0, 1, or 2");
                            displayMode = static_cast<std::uint8_t>(*option);
                        }
                    }
                    const auto textIndex = instruction.optionCount();
                    const auto* text = std::get_if<std::string>(&arguments[textIndex]);
                    if (!text) runtimeError(instruction, "BUSY text must be a string");
                    int positionX = -1;
                    int positionY = 1;
                    if (arguments.size() > textIndex + 1) {
                        const auto* position = std::get_if<double>(&arguments[textIndex + 1]);
                        if (!position || !std::isfinite(*position) ||
                            std::trunc(*position) != *position)
                            runtimeError(instruction,
                                "BUSY position must be a DINIT corner flag");
                        if (*position == 64.0) {
                            positionX = -1; positionY = -1;
                        } else if (*position == 128.0) {
                            positionX = 1; positionY = -1;
                        } else if (*position == 256.0) {
                            positionX = -1; positionY = 1;
                        } else if (*position == 512.0) {
                            positionX = 1; positionY = 1;
                        } else {
                            runtimeError(instruction,
                                "BUSY position must be a DINIT corner flag");
                        }
                    }
                    ui_->showBusy(session_id_, *text, positionX, positionY,
                                  ink, paper, displayMode);
                    break;
                }
                if (instruction.name == "IPRINT") {
                    if (!ui_) throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                           "UI service unavailable");
                    std::uint8_t ink = 0, paper = 7, displayMode = 0;
                    for (std::size_t i = 0; i < instruction.optionCount(); ++i) {
                        const auto* option = std::get_if<double>(&arguments[i]);
                        if (!option || !std::isfinite(*option) || std::trunc(*option) != *option)
                            runtimeError(instruction, "IPRINT style values must be integers");
                        if (instruction.extra().parameters[i] == "INK" ||
                            instruction.extra().parameters[i] == "PAPER") {
                            if (*option < 0 || *option > 7)
                                runtimeError(instruction, "IPRINT ink and paper must be in 0..7");
                            if (instruction.extra().parameters[i] == "INK")
                                ink = static_cast<std::uint8_t>(*option);
                            else paper = static_cast<std::uint8_t>(*option);
                        } else {
                            if (*option < 0 || *option > 2)
                                runtimeError(instruction, "IPRINT FLASH mode must be 0, 1, or 2");
                            displayMode = static_cast<std::uint8_t>(*option);
                        }
                    }
                    const auto textIndex = instruction.optionCount();
                    const auto* text = std::get_if<std::string>(&arguments[textIndex]);
                    if (!text) runtimeError(instruction, "IPRINT text must be a string");
                    double durationSeconds = 3.0;
                    if (arguments.size() > textIndex + 1) {
                        const auto* duration = std::get_if<double>(&arguments[textIndex + 1]);
                        if (!duration || !std::isfinite(*duration) || *duration <= 0 ||
                            *duration > static_cast<double>(
                                std::numeric_limits<std::uint32_t>::max()) / 1000.0)
                            runtimeError(instruction,
                                "IPRINT duration must be positive seconds within range");
                        durationSeconds = *duration;
                    }
                    int positionX = -1;
                    int positionY = 1;
                    if (arguments.size() > textIndex + 2) {
                        const auto* position = std::get_if<double>(&arguments[textIndex + 2]);
                        if (!position || !std::isfinite(*position) ||
                            std::trunc(*position) != *position)
                            runtimeError(instruction,
                                "IPRINT position must be a DINIT corner flag");
                        if (*position == 64.0) {
                            positionX = -1; positionY = -1;
                        } else if (*position == 128.0) {
                            positionX = 1; positionY = -1;
                        } else if (*position == 256.0) {
                            positionX = -1; positionY = 1;
                        } else if (*position == 512.0) {
                            positionX = 1; positionY = 1;
                        } else {
                            runtimeError(instruction,
                                "IPRINT position must be a DINIT corner flag");
                        }
                    }
                    const auto durationMs = static_cast<std::uint32_t>(std::clamp(
                        std::round(durationSeconds * 1000.0), 1.0,
                        static_cast<double>(std::numeric_limits<std::uint32_t>::max())));
                    ui_->showInfo(session_id_, *text, durationMs, positionX, positionY,
                                  ink, paper, displayMode);
                    break;
                }
                if (instruction.name == "ALERT" || instruction.name == "CONFIRM") {
                    if (!ui_) throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                           "UI service unavailable");
                    const auto textArgument = [&](std::size_t index) -> const std::string& {
                        if (const auto* text = std::get_if<std::string>(&arguments[index])) return *text;
                        runtimeError(instruction, "string value required");
                    };
                    const std::string title = textArgument(0);
                    const std::string message = textArgument(1);
                    if (graphics_) graphics_->resetUpdateState(session_id_);
                    state.pendingUiKind = instruction.name == "ALERT" ?
                        ui::RequestKind::Alert : ui::RequestKind::Confirm;
                    state.pendingUiRequest = instruction.name == "ALERT" ?
                        ui_->beginAlert(session_id_, title, message) :
                        ui_->beginConfirm(session_id_, title, message);
                    return ExecutionStatus::Suspended;
                }
                if (instruction.name == "DINIT" || instruction.name == "MINIT" ||
                    instruction.name == "DTEXT" || instruction.name == "DEDIT" ||
                    instruction.name == "DINT" || instruction.name == "DFLOAT" ||
                    instruction.name == "DCHOICE" || instruction.name == "DCHECK" ||
                    instruction.name == "DBUTTONS" || instruction.name == "DIALOG" ||
                    instruction.name == "DGET" || instruction.name == "DGET$" ||
                    instruction.name == "MCARD" || instruction.name == "MENABLE" ||
                    instruction.name == "MENU") {
                    const auto stringArgument = [&](std::size_t index) -> const std::string& {
                        if (const auto* value = std::get_if<std::string>(&arguments[index]))
                            return *value;
                        runtimeError(instruction, "string value required");
                    };
                    const auto numericArgument = [&](std::size_t index) {
                        if (const auto* value = std::get_if<double>(&arguments[index]))
                            return *value;
                        runtimeError(instruction, "numeric value required");
                    };
                    const auto handleArgument = [&](std::size_t index) {
                        const double value = numericArgument(index);
                        if (!std::isfinite(value) || std::trunc(value) != value || value < 1 ||
                            value > 9007199254740991.0)
                            runtimeError(instruction, "invalid UI builder handle");
                        return static_cast<std::uint64_t>(value);
                    };
                    const auto fieldPosition = [&](std::size_t index) {
                        const double value = numericArgument(index);
                        if (!std::isfinite(value) || std::trunc(value) != value || value < 1 ||
                            value > 9007199254740991.0)
                            runtimeError(instruction, "field number must be a positive integer");
                        return static_cast<std::size_t>(value - 1);
                    };
                    if (instruction.name == "DINIT" || instruction.name == "MINIT") {
                        if (uiSession_->nextUiBuilderHandle > 9007199254740991ULL)
                            runtimeError(instruction, "UI builder handle limit exceeded");
                        const std::uint64_t handle = uiSession_->nextUiBuilderHandle++;
                        if (instruction.name == "DINIT") {
                            DialogBuilder dialog;
                            if (!arguments.empty()) dialog.title = stringArgument(0);
                            if (arguments.size() > 1) {
                                const double rawOptions = numericArgument(1);
                                constexpr std::uint32_t knownOptions = 0x3ff;
                                if (!std::isfinite(rawOptions) || std::trunc(rawOptions) != rawOptions ||
                                    rawOptions < 0 || rawOptions > knownOptions)
                                    runtimeError(instruction, "invalid DINIT options mask");
                                const auto options = static_cast<std::uint32_t>(rawOptions);
                                const auto positionFlags = options & 0x3c0u;
                                if (positionFlags && (positionFlags & (positionFlags - 1u)) != 0)
                                    runtimeError(instruction,
                                        "DINIT accepts only one dialog corner position");
                                dialog.options.buttonsRight = (options & 1u) != 0;
                                dialog.options.noTitle = (options & 2u) != 0;
                                dialog.options.fullScreen = (options & 4u) != 0;
                                dialog.options.noDrag = (options & 8u) != 0;
                                dialog.options.densePack = (options & 16u) != 0;
                                dialog.options.hideButtons = (options & 32u) != 0;
                                if (options & 64u) {
                                    dialog.options.positionX = -1;
                                    dialog.options.positionY = -1;
                                } else if (options & 128u) {
                                    dialog.options.positionX = 1;
                                    dialog.options.positionY = -1;
                                } else if (options & 256u) {
                                    dialog.options.positionX = -1;
                                    dialog.options.positionY = 1;
                                } else if (options & 512u) {
                                    dialog.options.positionX = 1;
                                    dialog.options.positionY = 1;
                                }
                            }
                            uiSession_->dialogs.emplace(handle, std::move(dialog));
                        } else
                            uiSession_->menus.emplace(handle, MenuBuilder{stringArgument(0)});
                        pushValue(static_cast<double>(handle));
                    } else if (instruction.name == "DTEXT" || instruction.name == "DEDIT" ||
                               instruction.name == "DINT" || instruction.name == "DFLOAT" ||
                               instruction.name == "DCHOICE" || instruction.name == "DCHECK" ||
                               instruction.name == "DBUTTONS" || instruction.name == "DIALOG" ||
                               instruction.name == "DGET" || instruction.name == "DGET$") {
                        const std::uint64_t handle = handleArgument(0);
                        const auto found = uiSession_->dialogs.find(handle);
                        if (found == uiSession_->dialogs.end())
                            runtimeError(instruction, "unknown dialog handle");
                        DialogBuilder& dialog = found->second;
                        if (instruction.name == "DTEXT") {
                            dialog.fields.push_back({ui::FieldKind::Text, stringArgument(1),
                                                     std::monostate{}});
                        } else if (instruction.name == "DEDIT") {
                            dialog.fields.push_back({ui::FieldKind::Edit, stringArgument(1),
                                                     stringArgument(2)});
                        } else if (instruction.name == "DINT" || instruction.name == "DFLOAT") {
                            const double initial = numericArgument(2);
                            const double minimum = numericArgument(3);
                            const double maximum = numericArgument(4);
                            if (!std::isfinite(minimum) || !std::isfinite(maximum) ||
                                minimum > maximum ||
                                (instruction.name == "DINT" && std::trunc(initial) != initial))
                                runtimeError(instruction, "invalid dialog numeric range or initial value");
                            dialog.fields.push_back({
                                instruction.name == "DINT" ? ui::FieldKind::Integer : ui::FieldKind::Float,
                                stringArgument(1), initial, {}, minimum, maximum});
                        } else if (instruction.name == "DCHOICE") {
                            const double initial = numericArgument(2);
                            if (!std::isfinite(initial) || std::trunc(initial) != initial || initial < 1)
                                runtimeError(instruction, "choice number must be a positive integer");
                            std::vector<std::string> choices;
                            const std::string& encoded = stringArgument(3);
                            std::size_t start = 0;
                            while (start <= encoded.size()) {
                                const std::size_t separator = encoded.find('|', start);
                                choices.push_back(encoded.substr(start, separator == std::string::npos ?
                                    std::string::npos : separator - start));
                                if (separator == std::string::npos) break;
                                start = separator + 1;
                            }
                            if (choices.empty() || initial > static_cast<double>(choices.size()))
                                runtimeError(instruction, "initial choice is outside the option list");
                            dialog.fields.push_back({ui::FieldKind::Choice, stringArgument(1),
                                                     initial - 1, std::move(choices)});
                        } else if (instruction.name == "DCHECK") {
                            const double initial = numericArgument(2);
                            if (initial != 0 && initial != 1)
                                runtimeError(instruction, "check initial value must be 0 or 1");
                            dialog.fields.push_back({ui::FieldKind::Check, stringArgument(1),
                                                     initial == 1});
                        } else if (instruction.name == "DBUTTONS") {
                            const std::string& accept = stringArgument(1);
                            const std::string& cancel = stringArgument(2);
                            if (accept.empty() || cancel.empty())
                                runtimeError(instruction, "dialog button labels cannot be empty");
                            dialog.acceptLabel = accept;
                            dialog.cancelLabel = cancel;
                        } else if (instruction.name == "DGET" || instruction.name == "DGET$") {
                            if (!dialog.hasResults)
                                runtimeError(instruction, "dialog has no submitted values");
                            const std::size_t position = fieldPosition(1);
                            if (position >= dialog.results.size())
                                runtimeError(instruction, "dialog field number out of range");
                            const ui::FieldValue& value = dialog.results[position];
                            if (instruction.name == "DGET$") {
                                const auto* text = std::get_if<std::string>(&value);
                                if (!text) runtimeError(instruction, "dialog field is not a string");
                                pushValue(*text);
                            } else if (const auto* number = std::get_if<double>(&value)) {
                                const double result = dialog.fields[position].kind == ui::FieldKind::Choice ?
                                    *number + 1 : *number;
                                pushValue(result);
                            } else if (const auto* checked = std::get_if<bool>(&value)) {
                                pushValue(*checked ? 1.0 : 0.0);
                            } else {
                                runtimeError(instruction, "dialog field has no value");
                            }
                        } else {
                            if (!ui_) throw runtime::ServiceError(
                                runtime::ServiceErrorCode::Unavailable, "UI service unavailable");
                            if (graphics_) graphics_->resetUpdateState(session_id_);
                            dialog.hasResults = false;
                            state.pendingUiKind = ui::RequestKind::Dialog;
                            state.pendingUiBuilderHandle = handle;
                            state.pendingUiRequest = ui_->beginDialog(
                                session_id_, dialog.title, dialog.fields,
                                dialog.acceptLabel, dialog.cancelLabel, dialog.options);
                            return ExecutionStatus::Suspended;
                        }
                    } else if (instruction.name == "MCARD") {
                        const std::uint64_t handle = handleArgument(0);
                        const auto found = uiSession_->menus.find(handle);
                        if (found == uiSession_->menus.end())
                            runtimeError(instruction, "unknown menu handle");
                        const double rawId = numericArgument(1);
                        if (!std::isfinite(rawId) || std::trunc(rawId) != rawId || rawId < 1 ||
                            rawId > static_cast<double>(std::numeric_limits<std::uint32_t>::max()))
                            runtimeError(instruction, "menu command ID must be a positive 32-bit integer");
                        const auto id = static_cast<std::uint32_t>(rawId);
                        for (const auto& item : found->second.items)
                            if (item.commandId == id)
                                runtimeError(instruction, "duplicate menu command ID");
                        found->second.items.push_back({id, stringArgument(2), stringArgument(3), true});
                    } else if (instruction.name == "MENABLE") {
                        const std::uint64_t handle = handleArgument(0);
                        const auto found = uiSession_->menus.find(handle);
                        if (found == uiSession_->menus.end())
                            runtimeError(instruction, "unknown menu handle");
                        const double rawId = numericArgument(1);
                        if (!std::isfinite(rawId) || std::trunc(rawId) != rawId ||
                            rawId < 1 || rawId > static_cast<double>(
                                std::numeric_limits<std::uint32_t>::max()))
                            runtimeError(instruction,
                                "menu command ID must be a positive 32-bit integer");
                        const double rawEnabled = numericArgument(2);
                        if (!std::isfinite(rawEnabled) || std::trunc(rawEnabled) != rawEnabled ||
                            (rawEnabled != 0 && rawEnabled != 1))
                            runtimeError(instruction, "menu enabled flag must be 0 or 1");
                        const auto id = static_cast<std::uint32_t>(rawId);
                        const auto item = std::find_if(found->second.items.begin(),
                            found->second.items.end(), [id](const ui::MenuItem& candidate) {
                                return candidate.commandId == id;
                            });
                        if (item == found->second.items.end())
                            runtimeError(instruction, "unknown menu command ID");
                        item->enabled = rawEnabled == 1;
                    } else if (instruction.name == "MENU") {
                        if (!ui_) throw runtime::ServiceError(
                            runtime::ServiceErrorCode::Unavailable, "UI service unavailable");
                        const std::uint64_t handle = handleArgument(0);
                        const auto found = uiSession_->menus.find(handle);
                        if (found == uiSession_->menus.end())
                            runtimeError(instruction, "unknown menu handle");
                        found->second.hasResult = false;
                        found->second.selectedCommand = 0;
                        if (graphics_) graphics_->resetUpdateState(session_id_);
                        state.pendingUiKind = ui::RequestKind::Menu;
                        state.pendingUiBuilderHandle = handle;
                        state.pendingUiRequest = ui_->beginMenu(
                            session_id_, found->second.title, found->second.items);
                        return ExecutionStatus::Suspended;
                    }
                    break;
                }
                if (instruction.name == "GUPDATE") {
                    if (!graphics_)
                        throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                    "graphics service unavailable");
                    if (arguments.empty()) {
                        graphics_->update(session_id_);
                    } else if (arguments.size() == 2) {
                        const auto* option = std::get_if<std::string>(&arguments[0]);
                        const auto* frames = std::get_if<double>(&arguments[1]);
                        if (!option || *option != "SKIP")
                            runtimeError(instruction, "GUPDATE option must be SKIP");
                        if (!frames || !std::isfinite(*frames) ||
                            std::trunc(*frames) != *frames || *frames < 0 ||
                            *frames > std::numeric_limits<std::uint32_t>::max())
                            runtimeError(instruction,
                                "GUPDATE SKIP count must be a nonnegative 32-bit integer");
                        graphics_->setFrameSkip(session_id_,
                            static_cast<std::uint32_t>(*frames));
                    } else {
                        const auto* mode = std::get_if<double>(&arguments[0]);
                        if (!mode || !std::isfinite(*mode) || std::trunc(*mode) != *mode)
                            runtimeError(instruction, "GUPDATE mode must be an integer");
                        if (*mode == 0.0)
                            graphics_->setUpdateMode(session_id_, graphics::UpdateMode::Off);
                        else if (*mode == 1.0)
                            graphics_->setUpdateMode(session_id_, graphics::UpdateMode::Auto);
                        else
                            throw runtime::Error(runtime::ErrorCode::InvalidArgument,
                                                 "GUPDATE mode must be 0 (off) or 1 (automatic)");
                    }
                    break;
                }
                if (instruction.name == "IMAGEPALETTE" && !instruction.expectsValue) {
                    if (!graphics_)
                        throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                    "graphics service unavailable");
                    const auto integerArgument = [&](std::size_t index, const char* description,
                                                     std::uint32_t maximum) {
                        const auto* number = std::get_if<double>(&arguments[index]);
                        if (!number) runtimeError(instruction, "numeric value required");
                        if (!std::isfinite(*number) || std::trunc(*number) != *number ||
                            *number < 0 || *number > maximum)
                            runtimeError(instruction, description);
                        return static_cast<std::uint32_t>(*number);
                    };
                    const auto handle = integerArgument(0,
                        "bitmap handle must be a positive integer",
                        std::numeric_limits<std::uint32_t>::max());
                    if (handle == 0)
                        runtimeError(instruction, "bitmap handle must be a positive integer");
                    const auto& imagePalette = bitmapRegistry_.get(
                        static_cast<graphics::BitmapHandle>(handle)).palette();
                    const auto paletteSize = graphics_->windowInfo(session_id_).paletteSize;
                    const std::uint32_t first = arguments.size() > 1 ?
                        integerArgument(1, "palette start index must be an integer in range", 255) : 0;
                    const std::uint32_t count = arguments.size() > 2 ?
                        integerArgument(2, "palette count must be from 1 to 16", 16) :
                        static_cast<std::uint32_t>(imagePalette.size());
                    if (count == 0 || count > imagePalette.size() ||
                        first >= paletteSize || count > paletteSize - first)
                        runtimeError(instruction, "palette range exceeds the active palette");
                    std::vector<graphics::RgbColor> colors;
                    colors.reserve(count);
                    // Image colour i goes to display index first+i.
                    for (std::uint32_t index = 0; index < count; ++index)
                        colors.push_back({imagePalette[index][0], imagePalette[index][1],
                                          imagePalette[index][2]});
                    graphics_->setPaletteColors(session_id_,
                        static_cast<std::uint16_t>(first), colors);
                    break;
                }
                if (instruction.name == "PALETTE") {
                    if (!graphics_)
                        throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                    "graphics service unavailable");
                    if (arguments.size() < 2)
                        runtimeError(instruction,
                            "PALETTE expects a start index and at least one RGB color");
                    const auto integerArgument = [&](std::size_t index,
                                                     const char* description,
                                                     std::uint32_t maximum) {
                        const auto* number = std::get_if<double>(&arguments[index]);
                        if (!number) runtimeError(instruction, "numeric value required");
                        if (!std::isfinite(*number) || std::trunc(*number) != *number ||
                            *number < 0 || *number > maximum)
                            runtimeError(instruction, description);
                        return static_cast<std::uint32_t>(*number);
                    };
                    const auto first = integerArgument(0,
                        "palette start index must be an integer in range", 255);
                    const auto paletteSize = graphics_->windowInfo(session_id_).paletteSize;
                    if (first >= paletteSize || arguments.size() - 1 > paletteSize - first)
                        runtimeError(instruction, "palette range exceeds the active palette");
                    std::vector<graphics::RgbColor> colors;
                    colors.reserve(arguments.size() - 1);
                    for (std::size_t index = 1; index < arguments.size(); ++index) {
                        const auto value = integerArgument(index,
                            "RGB color must be an integer in range 0..16777215", 0xFFFFFF);
                        colors.push_back({
                            static_cast<std::uint8_t>((value >> 16) & 0xFF),
                            static_cast<std::uint8_t>((value >> 8) & 0xFF),
                            static_cast<std::uint8_t>(value & 0xFF)});
                    }
                    graphics_->setPaletteColors(session_id_,
                        static_cast<std::uint16_t>(first), colors);
                    break;
                }
                if (instruction.name == "PALROT" || instruction.name == "PALSHIFT" ||
                    instruction.name == "PALFADE") {
                    if (!graphics_)
                        throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                    "graphics service unavailable");
                    const auto integerArgument = [&](std::size_t index,
                                                     const char* description,
                                                     std::int64_t minimum,
                                                     std::int64_t maximum) {
                        const auto* number = std::get_if<double>(&arguments[index]);
                        if (!number || !std::isfinite(*number) || std::trunc(*number) != *number ||
                            *number < static_cast<double>(minimum) ||
                            *number > static_cast<double>(maximum))
                            runtimeError(instruction, description);
                        return static_cast<std::int64_t>(*number);
                    };
                    const auto first = integerArgument(0,
                        "palette start must be an integer", 0, 255);
                    const auto count = integerArgument(1,
                        "palette count must be a positive integer", 1, 256);
                    const auto paletteSize = graphics_->windowInfo(session_id_).paletteSize;
                    if (first >= paletteSize || count > paletteSize - first)
                        runtimeError(instruction, "palette range exceeds the active palette");
                    std::vector<graphics::RgbColor> colors;
                    colors.reserve(static_cast<std::size_t>(count));
                    for (std::int64_t offset = 0; offset < count; ++offset)
                        colors.push_back(graphics_->paletteColor(session_id_,
                            static_cast<std::uint16_t>(first + offset)));

                    if (instruction.name == "PALROT") {
                        const auto steps = integerArgument(2,
                            "palette rotation steps must be an integer", INT32_MIN, INT32_MAX);
                        const auto length = static_cast<std::int64_t>(count);
                        const auto right = (steps % length + length) % length;
                        if (right != 0)
                            std::rotate(colors.begin(), colors.end() - right, colors.end());
                    } else if (instruction.name == "PALSHIFT") {
                        const auto direction = integerArgument(2,
                            "palette shift direction must be -1 or 1", -1, 1);
                        if (direction == 0)
                            runtimeError(instruction, "palette shift direction must be -1 or 1");
                        const auto packed = integerArgument(3,
                            "RGB color must be an integer in range 0..16777215", 0, 0xFFFFFF);
                        const graphics::RgbColor inserted{
                            static_cast<std::uint8_t>((packed >> 16) & 0xFF),
                            static_cast<std::uint8_t>((packed >> 8) & 0xFF),
                            static_cast<std::uint8_t>(packed & 0xFF)};
                        if (direction > 0) {
                            std::move_backward(colors.begin(), colors.end() - 1, colors.end());
                            colors.front() = inserted;
                        } else {
                            std::move(colors.begin() + 1, colors.end(), colors.begin());
                            colors.back() = inserted;
                        }
                    } else {
                        const auto packed = integerArgument(2,
                            "target RGB must be an integer in range 0..16777215", 0, 0xFFFFFF);
                        const auto* amountValue = std::get_if<double>(&arguments[3]);
                        if (!amountValue || !std::isfinite(*amountValue) ||
                            *amountValue < 0.0 || *amountValue > 1.0)
                            runtimeError(instruction, "fade amount must be in the range 0..1");
                        const graphics::RgbColor target{
                            static_cast<std::uint8_t>((packed >> 16) & 0xFF),
                            static_cast<std::uint8_t>((packed >> 8) & 0xFF),
                            static_cast<std::uint8_t>(packed & 0xFF)};
                        const auto mix = [amount = *amountValue](std::uint8_t from,
                                                                 std::uint8_t to) {
                            return static_cast<std::uint8_t>(std::lround(
                                from + (static_cast<double>(to) - from) * amount));
                        };
                        for (auto& color : colors) {
                            color.red = mix(color.red, target.red);
                            color.green = mix(color.green, target.green);
                            color.blue = mix(color.blue, target.blue);
                        }
                    }
                    graphics_->setPaletteColors(session_id_,
                        static_cast<std::uint16_t>(first), colors);
                    break;
                }
                graphicsCommand:
                if (instruction.name == "INK" || instruction.name == "PAPER" ||
                    instruction.name == "OVER" || instruction.name == "PLOT" ||
                    instruction.name == "LINE" ||
                    instruction.name == "RECT" ||
                    instruction.name == "CIRCLE" || instruction.name == "TEXT" ||
                    instruction.name == "GCOPY" ||
                    instruction.name == "BLIT" || instruction.name == "BLITRECT" ||
                    instruction.name == "FONT" || instruction.name == "GFONT" ||
                    instruction.name == "CLS" || instruction.name == "WINDOW" ||
                    instruction.name == "CLOSEWINDOW") {
                    const auto channel = selectedChannel.value_or(
                        resolveChannel(default_output_channel_));
                    bool nullSink = false;
                    bool windowEndpoint = channel == 0 || channel == 1;
                    if (channel > 1 && channels_) {
                        const auto endpoints = channels_->listOpen(session_id_);
                        const auto endpoint = std::find_if(endpoints.begin(), endpoints.end(),
                            [&](const runtime::ChannelInfo& candidate) {
                                return candidate.handle == channel;
                            });
                        if (endpoint != endpoints.end()) {
                            windowEndpoint = endpoint->type == runtime::ChannelType::Window;
                            nullSink = endpoint->type == runtime::ChannelType::Null;
                        }
                    }
                    if (!windowEndpoint && !nullSink)
                        runtimeError(instruction, "selected channel is not a graphics window");
                    if (!nullSink && !graphics_)
                        throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                    "graphics service unavailable");
                    if (!nullSink) {
                    // Mirrored destinations receive the same command as-is and keep
                    // their own attributes; WINDOW and CLOSEWINDOW are never forwarded.
                    const auto sourceChannel = channel;
                    auto& graphicsTargets = graphicsTargetScratch_;
                    graphicsTargets.clear();
                    graphicsTargets.push_back(sourceChannel);
                    if (instruction.name != "WINDOW" && instruction.name != "CLOSEWINDOW")
                        for (const auto destination : graphicsMirrorTargets(sourceChannel))
                            graphicsTargets.push_back(destination);
                    const bool batchTargets = graphicsTargets.size() > 1 &&
                        instruction.name != "BLIT" && instruction.name != "BLITRECT";
                    if (batchTargets) graphics_->beginPresentationBatch(session_id_);
                    try {
                    for (std::size_t targetIndex = 0; targetIndex < graphicsTargets.size();
                         ++targetIndex) {
                    const auto channel = graphicsTargets[targetIndex];
                    const bool mirrorTarget = targetIndex != 0;
                    try {
                    const auto integerArgument = [&](std::size_t index,
                                                     const char* description) {
                        const auto* number = std::get_if<double>(&arguments[index]);
                        if (!number) runtimeError(instruction, "numeric value required");
                        const double value = *number;
                        if (!std::isfinite(value) || std::trunc(value) != value ||
                            value < std::numeric_limits<std::int32_t>::min() ||
                            value > std::numeric_limits<std::int32_t>::max())
                            runtimeError(instruction, description);
                        return static_cast<std::int32_t>(value);
                    };
                    const auto pixelArgument = [&](std::size_t index,
                                                    const char* description) {
                        const auto* number = std::get_if<double>(&arguments[index]);
                        if (!number) runtimeError(instruction, "numeric value required");
                        if (!std::isfinite(*number)) runtimeError(instruction, description);
                        const double pixel = std::floor(*number);
                        if (pixel < std::numeric_limits<std::int32_t>::min() ||
                            pixel > std::numeric_limits<std::int32_t>::max())
                            runtimeError(instruction, description);
                        return static_cast<std::int32_t>(pixel);
                    };
                    const auto pointArguments = [&]() {
                        return graphics::Point{pixelArgument(0, "pixel coordinate out of range"),
                                               pixelArgument(1, "pixel coordinate out of range")};
                    };
                    const auto fillRequested = [&](std::size_t index) {
                        const auto fill = integerArgument(index, "fill flag must be 0 or 1");
                        if (fill != 0 && fill != 1)
                            runtimeError(instruction, "fill flag must be 0 or 1");
                        return fill == 1;
                    };
                    if (instruction.name == "BLIT" || instruction.name == "BLITRECT") {
                        const auto& options = instruction.extra().parameters;
                        const bool masked = !options.empty() && options[0] == "MASK";
                        const bool flipGiven = options.size() > 1;
                        const bool rect = instruction.name == "BLITRECT";
                        const std::size_t o = masked ? 1 : 0;
                        const std::size_t count = arguments.size() - (flipGiven ? 1 : 0);
                        const auto handle = integerArgument(o,
                            "bitmap handle must be a positive integer");
                        if (handle <= 0)
                            runtimeError(instruction, "bitmap handle must be a positive integer");
                        const std::size_t d = o + (rect ? 5 : 1);
                        const auto destination = graphics::Point{
                            pixelArgument(d, "pixel coordinate out of range"),
                            pixelArgument(d + 1, "pixel coordinate out of range")};
                        const auto bitmapHandle = static_cast<graphics::BitmapHandle>(handle);
                        const auto& bitmap = bitmapRegistry_.get(bitmapHandle);
                        if (bitmap.isMask())
                            runtimeError(instruction, "BLIT needs an image, not a mask");
                        const auto info = bitmap.info();
                        std::optional<graphics::ColorIndex> transparent;
                        if (count > d + 2) {
                            const auto index = integerArgument(d + 2,
                                "transparent palette index must be an integer from 0 to 15");
                            if (index < 0 || index > 15)
                                runtimeError(instruction,
                                    "transparent palette index must be from 0 to 15");
                            transparent = static_cast<graphics::ColorIndex>(index);
                        }
                        const int flip = flipGiven ? integerArgument(arguments.size() - 1,
                            "FLIP must be 0 to 3") : 0;
                        if (flip < 0 || flip > 3) runtimeError(instruction, "FLIP must be 0 to 3");
                        const bool mapped = !options.empty() && options[0] == "MAP";
                        if (mapped && (flip || rect))
                            runtimeError(instruction, "MAP cannot be combined with FLIP or BLITRECT");
                        if (masked || flip || rect) {
                            const graphics::IndexedBitmap* mask = nullptr;
                            if (masked) {
                                const auto maskHandle = integerArgument(0,
                                    "mask handle must be a positive integer");
                                if (maskHandle <= 0)
                                    runtimeError(instruction, "mask handle must be a positive integer");
                                mask = &bitmapRegistry_.get(
                                    static_cast<graphics::BitmapHandle>(maskHandle));
                                if (!mask->isMask())
                                    runtimeError(instruction, "BLIT MASK needs a mask handle");
                                if (mask->info().width < info.width || mask->info().height < info.height)
                                    runtimeError(instruction, "mask is smaller than the image");
                            }
                            std::int64_t sx = 0, sy = 0, sw = info.width, sh = info.height;
                            if (rect) {
                                const auto coordinate = [&](std::size_t index) {
                                    const auto* number = std::get_if<double>(&arguments[index]);
                                    if (!number || !std::isfinite(*number))
                                        runtimeError(instruction, "numeric value required");
                                    return static_cast<std::int64_t>(std::max(-1e9,
                                        std::min(1e9, std::floor(*number))));
                                };
                                sx = coordinate(o + 1); sy = coordinate(o + 2);
                                sw = coordinate(o + 3); sh = coordinate(o + 4);
                                if (sw < 0 || sh < 0)
                                    runtimeError(instruction, "source width and height must not be negative");
                            }
                            const std::int64_t x0 = std::max<std::int64_t>(sx, 0);
                            const std::int64_t y0 = std::max<std::int64_t>(sy, 0);
                            const std::int64_t x1 = std::min<std::int64_t>(sx + sw, info.width);
                            const std::int64_t y1 = std::min<std::int64_t>(sy + sh, info.height);
                            if (x1 > x0 && y1 > y0) {
                                const bool flipH = flip & 1, flipV = flip & 2;
                                const std::int64_t offsetX = flipH ? sx + sw - x1 : x0 - sx;
                                constexpr auto skip = std::numeric_limits<graphics::ColorIndex>::max();
                                std::vector<std::uint8_t> row, bits, out(static_cast<std::size_t>(x1 - x0));
                                graphics_->beginPresentationBatch(session_id_);
                                try {
                                    for (std::int64_t y = y0; y < y1; ++y) {
                                        const std::int64_t rowY = destination.y +
                                            (flipV ? sy + sh - 1 - y : y - sy);
                                        if (rowY < std::numeric_limits<std::int32_t>::min() ||
                                            rowY > std::numeric_limits<std::int32_t>::max()) continue;
                                        bitmap.readRow(static_cast<std::uint32_t>(y), row);
                                        if (mask) mask->readRow(static_cast<std::uint32_t>(y), bits);
                                        for (std::int64_t k = 0; k < x1 - x0; ++k) {
                                            const auto x = static_cast<std::size_t>(flipH ? x1 - 1 - k : x0 + k);
                                            out[static_cast<std::size_t>(k)] =
                                                (mask && !bits[x]) || (transparent && row[x] == *transparent)
                                                    ? skip : row[x];
                                        }
                                        const std::int64_t columnX = destination.x + offsetX;
                                        if (columnX < std::numeric_limits<std::int32_t>::min() ||
                                            columnX > std::numeric_limits<std::int32_t>::max()) continue;
                                        graphics_->drawIndexedRow(session_id_, channel,
                                            {static_cast<std::int32_t>(columnX),
                                             static_cast<std::int32_t>(rowY)},
                                            out.data(), out.size(), skip);
                                    }
                                } catch (...) {
                                    try { graphics_->endPresentationBatch(session_id_); } catch (...) {}
                                    throw;
                                }
                                graphics_->endPresentationBatch(session_id_);
                            }
                        }
                        if (masked || flip || rect) {
                        } else if (!mapped) {
                            // Raw index copy: one present for a cached image, one per
                            // band of rows for a streamed one.
                            std::vector<std::uint8_t> scratch;
                            if (bitmap.cached()) {
                                graphics_->drawPackedImage(session_id_, channel, destination,
                                    bitmap.packedRows(0, info.height, scratch), bitmap.stride(),
                                    info.width, info.height, transparent);
                            } else {
                                const std::uint32_t band = std::max<std::uint32_t>(
                                    1, 2048u / bitmap.stride());
                                graphics_->beginPresentationBatch(session_id_);
                                try {
                                    for (std::uint32_t y = 0; y < info.height; y += band) {
                                        const auto rows = std::min(band, info.height - y);
                                        const auto rowY = static_cast<std::int64_t>(destination.y) + y;
                                        const auto* packed = bitmap.packedRows(y, rows, scratch);
                                        if (rowY < std::numeric_limits<std::int32_t>::min() ||
                                            rowY > std::numeric_limits<std::int32_t>::max()) continue;
                                        graphics_->drawPackedImage(session_id_, channel,
                                            {destination.x, static_cast<std::int32_t>(rowY)},
                                            packed, bitmap.stride(), info.width, rows, transparent);
                                    }
                                } catch (...) {
                                    try { graphics_->endPresentationBatch(session_id_); } catch (...) {}
                                    throw;
                                }
                                graphics_->endPresentationBatch(session_id_);
                            }
                        } else {
                        const auto paletteSize = graphics_->windowPaletteSize(session_id_, channel);
                        std::array<graphics::ColorIndex, 16> paletteMap{};
                        for (std::size_t sourceIndex = 0;
                             sourceIndex < paletteMap.size(); ++sourceIndex) {
                            const auto& sourceColor = bitmap.palette()[sourceIndex];
                            std::uint32_t bestDistance = std::numeric_limits<std::uint32_t>::max();
                            for (std::uint16_t targetIndex = 0;
                                 targetIndex < paletteSize; ++targetIndex) {
                                const auto targetColor = graphics_->paletteColor(
                                    session_id_, channel, targetIndex);
                                const auto red = static_cast<int>(sourceColor[0]) - targetColor.red;
                                const auto green = static_cast<int>(sourceColor[1]) - targetColor.green;
                                const auto blue = static_cast<int>(sourceColor[2]) - targetColor.blue;
                                const auto distance = static_cast<std::uint32_t>(
                                    red * red + green * green + blue * blue);
                                if (distance < bestDistance) {
                                    bestDistance = distance;
                                    paletteMap[sourceIndex] =
                                        static_cast<graphics::ColorIndex>(targetIndex);
                                }
                            }
                        }
                        std::vector<std::uint8_t> row;
                        if (!bitmap.cached()) {
                            for (std::uint32_t y = 0; y < info.height; ++y) {
                                if (!bitmap.readRow(y, row))
                                    runtimeError(instruction, "QIMG row is unavailable");
                            }
                        }
                        graphics_->beginPresentationBatch(session_id_);
                        try {
                            for (std::uint32_t y = 0; y < info.height; ++y) {
                                if (!bitmap.readRow(y, row))
                                    runtimeError(instruction, "QIMG row is unavailable");
                                for (auto& index : row) {
                                    index = transparent && index == *transparent
                                        ? std::numeric_limits<graphics::ColorIndex>::max()
                                        : paletteMap[index];
                                }
                                const auto rowY = static_cast<std::int64_t>(destination.y) + y;
                                if (rowY < std::numeric_limits<std::int32_t>::min() ||
                                    rowY > std::numeric_limits<std::int32_t>::max()) continue;
                                graphics_->drawIndexedRow(session_id_, channel,
                                    {destination.x, static_cast<std::int32_t>(rowY)},
                                    row.data(), row.size(),
                                    transparent ? std::optional<graphics::ColorIndex>(
                                        std::numeric_limits<graphics::ColorIndex>::max())
                                        : std::nullopt);
                            }
                        } catch (...) {
                            try { graphics_->endPresentationBatch(session_id_); } catch (...) {}
                            throw;
                        }
                        graphics_->endPresentationBatch(session_id_);
                        }
                    } else if (instruction.name == "FONT" || instruction.name == "GFONT") {
                        const auto handle = integerArgument(0,
                            "font handle must be a positive integer");
                        const auto style = integerArgument(1,
                            "font style must be a combination of style flags");
                        if (handle < 0 || static_cast<std::uint64_t>(handle) >
                                std::numeric_limits<graphics::FontHandle>::max())
                            runtimeError(instruction, "font handle is out of range");
                        if (style < 0 || style > 3)
                            runtimeError(instruction, "font style must be 0..3");
                        if (handle == 0) {
                            if (style != 0)
                                runtimeError(instruction,
                                    "default font handle 0 requires normal style 0");
                            if (instruction.name == "FONT") {
                                fontRegistry_.resetText(channel);
                                graphics_->resetTextFont(session_id_, channel);
                            } else {
                                fontRegistry_.resetGraphics(channel);
                                graphics_->resetGraphicsFont(session_id_, channel);
                            }
                            continue;
                        }
                        try {
                            const auto fontHandle = static_cast<graphics::FontHandle>(handle);
                            const auto styleBits = static_cast<std::uint8_t>(style);
                            if (instruction.name == "FONT") {
                                const auto& selected = fontRegistry_.selectText(
                                    channel, fontHandle, styleBits);
                                graphics_->setTextFont(session_id_, channel, &selected,
                                    static_cast<graphics::FontStyle>(styleBits));
                            } else {
                                const auto& selected = fontRegistry_.selectGraphics(
                                    channel, fontHandle, styleBits);
                                graphics_->setGraphicsFont(session_id_, channel, &selected,
                                    static_cast<graphics::FontStyle>(styleBits));
                            }
                        } catch (const std::invalid_argument& error) {
                            runtimeError(instruction, error.what());
                        }
                    } else if (instruction.name == "CLOSEWINDOW") {
                        graphics_->closeWindow(session_id_, channel);
                    } else if (instruction.name == "INK" || instruction.name == "PAPER") {
                        const auto color = integerArgument(0, "color index must be a nonnegative integer");
                        const auto paletteSize = graphics_->windowPaletteSize(session_id_, channel);
                        if (color < 0 || static_cast<std::uint32_t>(color) >= paletteSize)
                            runtimeError(instruction, "color index exceeds the current window palette");
                        if (instruction.name == "INK")
                            graphics_->setInk(session_id_, channel,
                                static_cast<graphics::ColorIndex>(color));
                        else
                            graphics_->setPaper(session_id_, channel,
                                static_cast<graphics::ColorIndex>(color));
                    } else if (instruction.name == "OVER") {
                        const auto mode = integerArgument(0,
                            "OVER mode must be 0 (set), 1 (clear), or 2 (invert)");
                        if (mode < 0 || mode > 2)
                            runtimeError(instruction,
                                "OVER mode must be 0 (set), 1 (clear), or 2 (invert)");
                        graphics_->setOverMode(session_id_, channel,
                            static_cast<graphics::OverMode>(mode));
                    } else if (instruction.name == "WINDOW") {
                        const auto x = pixelArgument(0, "window position out of range");
                        const auto y = pixelArgument(1, "window position out of range");
                        const auto width = pixelArgument(2, "window size must be positive");
                        const auto height = pixelArgument(3, "window size must be positive");
                        if (width <= 0 || height <= 0)
                            runtimeError(instruction, "window size must be positive");
                        graphics_->setWindowBounds(session_id_, channel,
                            {x, y, static_cast<std::uint32_t>(width),
                             static_cast<std::uint32_t>(height)});
                    } else if (instruction.name == "PLOT") {
                        graphics_->pixel(session_id_, channel, pointArguments());
                    } else if (instruction.name == "LINE") {
                        const std::string lineForm = instruction.extra().parameters.empty() ?
                            std::string{} : instruction.extra().parameters[0];
                        if (lineForm == "MOVE") {
                            graphics_->setGraphicsPosition(session_id_, channel,
                                                           pointArguments());
                        } else if (lineForm == "TO") {
                            const auto to = pointArguments();
                            graphics_->line(session_id_, channel,
                                graphics_->graphicsPosition(session_id_, channel), to);
                        } else if (lineForm == "FROM_TO") {
                            const auto from = pointArguments();
                            const auto to = graphics::Point{
                                pixelArgument(2, "pixel coordinate out of range"),
                                pixelArgument(3, "pixel coordinate out of range")};
                            graphics_->setGraphicsPosition(session_id_, channel, from);
                            graphics_->line(session_id_, channel, from, to);
                        } else {
                            const auto from = pointArguments();
                            const auto to = graphics::Point{
                                pixelArgument(2, "pixel coordinate out of range"),
                                pixelArgument(3, "pixel coordinate out of range")};
                            graphics_->line(session_id_, channel, from, to);
                        }
                    } else if (instruction.name == "RECT") {
                        const auto topLeft = pointArguments();
                        const auto width = pixelArgument(2, "rectangle size must be positive");
                        const auto height = pixelArgument(3, "rectangle size must be positive");
                        if (width <= 0 || height <= 0)
                            runtimeError(instruction, "rectangle size must be positive");
                        if (arguments.size() > 4 && fillRequested(4))
                            graphics_->fillRectangle(session_id_, channel,
                                                     topLeft, width, height);
                        else
                            graphics_->rectangle(session_id_, channel,
                                                 topLeft, width, height);
                    } else if (instruction.name == "GCOPY") {
                        const auto source = graphics::Point{
                            pixelArgument(0, "pixel coordinate out of range"),
                            pixelArgument(1, "pixel coordinate out of range")};
                        const auto width = pixelArgument(2, "copy size must be nonnegative");
                        const auto height = pixelArgument(3, "copy size must be nonnegative");
                        if (width < 0 || height < 0)
                            runtimeError(instruction, "copy size must be nonnegative");
                        const auto destination = graphics::Point{
                            pixelArgument(4, "pixel coordinate out of range"),
                            pixelArgument(5, "pixel coordinate out of range")};
                        auto op = graphics::CopyOp::Copy;
                        if (arguments.size() > 6) {
                            const auto value = integerArgument(6,
                                "copy operation must be 0 (copy), 1 (or), 2 (xor), or 3 (and-not)");
                            if (value < 0 || value > 3)
                                runtimeError(instruction,
                                    "copy operation must be 0 (copy), 1 (or), 2 (xor), or 3 (and-not)");
                            op = static_cast<graphics::CopyOp>(value);
                        }
                        const bool fillVacated = arguments.size() > 7 && fillRequested(7);
                        if (width != 0 && height != 0)
                            graphics_->copyRegion(session_id_, channel,
                                {source.x, source.y, static_cast<std::uint32_t>(width),
                                 static_cast<std::uint32_t>(height)},
                                destination, op, fillVacated);
                    } else if (instruction.name == "CIRCLE") {
                        const auto center = pointArguments();
                        const auto radius = pixelArgument(2, "circle radius must be nonnegative");
                        if (radius < 0) runtimeError(instruction, "circle radius must be nonnegative");
                        if (arguments.size() > 3 && fillRequested(3))
                            graphics_->fillCircle(session_id_, channel, center, radius);
                        else
                            graphics_->circle(session_id_, channel, center, radius);
                    } else if (instruction.name == "TEXT") {
                        const auto position = pointArguments();
                        const auto* value = std::get_if<std::string>(&arguments[2]);
                        if (!value) runtimeError(instruction, "string value required");
                        graphics_->text(session_id_, channel, position, *value);
                    } else if (instruction.name == "CLS") {
                        if (!arguments.empty()) {
                            const auto ink = integerArgument(0,
                                "ink color must be an integer in the active window palette");
                            const auto paper = integerArgument(1,
                                "paper color must be an integer in the active window palette");
                            const auto paletteSize = graphics_->windowInfo(
                                session_id_, channel).paletteSize;
                            if (ink < 0 || paper < 0 ||
                                static_cast<std::uint32_t>(ink) >= paletteSize ||
                                static_cast<std::uint32_t>(paper) >= paletteSize)
                                runtimeError(instruction,
                                    "CLS color index exceeds the current window palette");
                            graphics_->setInk(session_id_, channel,
                                static_cast<graphics::ColorIndex>(ink));
                            graphics_->setPaper(session_id_, channel,
                                static_cast<graphics::ColorIndex>(paper));
                        }
                        graphics_->clear(session_id_, channel);
                    } else {
                        graphics_->clear(session_id_, channel);
                    }
                    } catch (...) {
                        if (!mirrorTarget) throw;
                        failMirror(sourceChannel, channel, "graphics command failed");
                    }
                    }
                    } catch (...) {
                        if (batchTargets) {
                            try { graphics_->endPresentationBatch(session_id_); } catch (...) {}
                        }
                        throw;
                    }
                    if (batchTargets) graphics_->endPresentationBatch(session_id_);
                    }
                    break;
                }
                const auto textArgument = [&](std::size_t index) -> const std::string& {
                    if (const auto* text = std::get_if<std::string>(&arguments[index])) return *text;
                    runtimeError(instruction, "string value required");
                };
                const auto numericDeviceArgument = [&](std::size_t index) {
                    const auto* value = std::get_if<double>(&arguments[index]);
                    if (!value) throw runtime::Error(runtime::ErrorCode::TypeMismatch,
                        "numeric device argument required");
                    return *value;
                };
                const auto channelArgument = [&](std::size_t index) {
                    const auto* number = std::get_if<double>(&arguments[index]);
                    if (!number) runtimeError(instruction, "numeric value required");
                    const double value = *number;
                    if (!std::isfinite(value) || std::trunc(value) != value || value < 0 ||
                        value > 9007199254740991.0)
                        runtimeError(instruction, "invalid channel number");
                    return static_cast<runtime::ChannelId>(value);
                };
                const auto integerArgument = [&](std::size_t index, const char* label,
                                                 double minimum, double maximum) {
                    const auto* number = std::get_if<double>(&arguments[index]);
                    if (!number || !std::isfinite(*number) || std::trunc(*number) != *number ||
                        *number < minimum || *number > maximum)
                        runtimeError(instruction, label);
                    return static_cast<std::uint64_t>(*number);
                };
                if (instruction.name == "IMAGECOLORS" || instruction.name == "IMAGEPALETTE") {
                    const auto handle = integerArgument(0,
                        "bitmap handle must be a positive integer", 1,
                        std::numeric_limits<std::uint32_t>::max());
                    try {
                        const auto& bitmap = bitmapRegistry_.get(
                            static_cast<graphics::BitmapHandle>(handle));
                        if (instruction.name == "IMAGECOLORS") {
                            pushValue(static_cast<double>(bitmap.palette().size()));
                        } else {
                            const auto index = integerArgument(1,
                                "image palette index must be from 0 to 15", 0,
                                bitmap.palette().size() - 1);
                            const auto& color = bitmap.palette()[index];
                            pushValue(static_cast<double>(
                                (static_cast<std::uint32_t>(color[0]) << 16) |
                                (static_cast<std::uint32_t>(color[1]) << 8) | color[2]));
                        }
                    } catch (const std::invalid_argument& error) {
                        runtimeError(instruction, error.what());
                    }
                } else if (instruction.name == "LOADIMAGE") {
                    const auto* path = std::get_if<std::string>(&arguments[0]);
                    if (!path) runtimeError(instruction, "image path must be a string");
                    try {
                        pushValue(static_cast<double>(bitmapRegistry_.load(*path)));
                    } catch (const std::invalid_argument& error) {
                        runtimeError(instruction, error.what());
                    }
                } else if (instruction.name == "UNLOADIMAGE") {
                    const auto handle = integerArgument(0,
                        "bitmap handle must be a positive integer", 1,
                        std::numeric_limits<std::uint32_t>::max());
                    if (handle <= 0)
                        runtimeError(instruction, "bitmap handle must be a positive integer");
                    try {
                        bitmapRegistry_.unload(static_cast<graphics::BitmapHandle>(handle));
                    } catch (const std::invalid_argument& error) {
                        runtimeError(instruction, error.what());
                    }
                } else if (instruction.name == "NEWIMAGE" || instruction.name == "NEWMASK" ||
                           instruction.name == "GGRAB" || instruction.name == "GPIXEL" ||
                           instruction.name == "IMAGEPIXEL" || instruction.name == "IMAGEWIDTH" ||
                           instruction.name == "IMAGEHEIGHT" || instruction.name == "MASKFROM" ||
                           instruction.name == "LOADMASK" || instruction.name == "SETPIXEL" ||
                           instruction.name == "SAVEIMAGE" || instruction.name == "SAVESCREEN" ||
                           instruction.name == "CLONEIMAGE") {
                    const auto requireGraphics = [&]() {
                        if (!graphics_)
                            throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                        "graphics service unavailable");
                    };
                    const auto coordinate = [&](std::size_t index) {
                        const auto* number = std::get_if<double>(&arguments[index]);
                        if (!number || !std::isfinite(*number))
                            runtimeError(instruction, "numeric coordinate required");
                        return static_cast<std::int64_t>(std::max(-1e9, std::min(1e9,
                            std::floor(*number))));
                    };
                    const auto handleArgument = [&](std::size_t index) {
                        return static_cast<graphics::BitmapHandle>(integerArgument(index,
                            "bitmap handle must be a positive integer", 1,
                            std::numeric_limits<std::uint32_t>::max()));
                    };
                    const auto displayPalette = [&]() {
                        graphics::BitmapPalette palette{};
                        const auto size = std::min<std::size_t>(16,
                            graphics_->windowInfo(session_id_, 1).paletteSize);
                        for (std::size_t i = 0; i < size; ++i) {
                            const auto color = graphics_->paletteColor(session_id_, 1,
                                static_cast<std::uint16_t>(i));
                            palette[i] = {color.red, color.green, color.blue};
                        }
                        return palette;
                    };
                    try {
                        const auto& name = instruction.name;
                        if (name == "NEWIMAGE") {
                            requireGraphics();
                            const auto width = integerArgument(0, "image width must be 1..2048", 1, 2048);
                            const auto height = integerArgument(1, "image height must be 1..2048", 1, 2048);
                            const auto fill = arguments.size() > 2 ? integerArgument(2,
                                "fill index must be 0..15", 0, 15) : 0;
                            pushValue(static_cast<double>(bitmapRegistry_.add(
                                graphics::IndexedBitmap::createRam(
                                    width, height, displayPalette(), static_cast<std::uint8_t>(fill))
                                )));
                        } else if (name == "NEWMASK") {
                            const auto width = integerArgument(0, "mask width must be 1..2048", 1, 2048);
                            const auto height = integerArgument(1, "mask height must be 1..2048", 1, 2048);
                            pushValue(static_cast<double>(bitmapRegistry_.add(
                                graphics::IndexedBitmap::createMask(width, height))));
                        } else if (name == "GGRAB") {
                            requireGraphics();
                            const auto info = graphics_->windowInfo(session_id_, 1);
                            auto x0 = coordinate(0), y0 = coordinate(1);
                            auto x1 = x0 + coordinate(2), y1 = y0 + coordinate(3);
                            x0 = std::max<std::int64_t>(x0, 0);
                            y0 = std::max<std::int64_t>(y0, 0);
                            x1 = std::min<std::int64_t>(x1, info.width);
                            y1 = std::min<std::int64_t>(y1, info.height);
                            if (x1 <= x0 || y1 <= y0)
                                runtimeError(instruction, "GGRAB rectangle is empty or outside the window");
                            const auto width = static_cast<std::uint32_t>(x1 - x0);
                            const auto height = static_cast<std::uint32_t>(y1 - y0);
                            graphics::BitmapHandle target = 0;
                            if (arguments.size() > 4) {
                                target = handleArgument(4);
                                const auto& into = bitmapRegistry_.get(target);
                                if (!into.isRam() || into.isMask())
                                    runtimeError(instruction, "GGRAB target must be a RAM image");
                                if (into.info().width < width || into.info().height < height)
                                    runtimeError(instruction, "GGRAB target image is too small");
                            } else {
                                target = bitmapRegistry_.add(graphics::IndexedBitmap::createRam(
                                    width, height, displayPalette(), 0));
                            }
                            auto& image = bitmapRegistry_.mutableGet(target);
                            std::vector<std::uint8_t> row(width);
                            for (std::uint32_t y = 0; y < height; ++y) {
                                if (!graphics_->readRow(session_id_, 1,
                                        {static_cast<std::int32_t>(x0),
                                         static_cast<std::int32_t>(y0 + y)}, width, row.data()))
                                    runtimeError(instruction, "window pixels are unavailable");
                                for (std::uint32_t x = 0; x < width; ++x)
                                    image.setPixel(x, y, row[x]);
                            }
                            pushValue(static_cast<double>(target));
                        } else if (name == "GPIXEL") {
                            requireGraphics();
                            std::uint8_t value = 0;
                            const auto x = coordinate(0), y = coordinate(1);
                            const bool inside = x >= 0 && y >= 0 && x < 65536 && y < 65536 &&
                                graphics_->readRow(session_id_, 1,
                                    {static_cast<std::int32_t>(x), static_cast<std::int32_t>(y)},
                                    1, &value);
                            pushValue(inside ? static_cast<double>(value) : -1.0);
                        } else if (name == "IMAGEWIDTH" || name == "IMAGEHEIGHT") {
                            const auto info = bitmapRegistry_.get(handleArgument(0)).info();
                            pushValue(static_cast<double>(name == "IMAGEWIDTH" ? info.width : info.height));
                        } else if (name == "IMAGEPIXEL") {
                            const auto& image = bitmapRegistry_.get(handleArgument(0));
                            const auto x = coordinate(1), y = coordinate(2);
                            int value = -1;
                            if (x >= 0 && y >= 0 && x < image.info().width && y < image.info().height) {
                                std::vector<std::uint8_t> row;
                                image.readRow(static_cast<std::uint32_t>(y), row);
                                value = row[static_cast<std::size_t>(x)];
                            }
                            pushValue(static_cast<double>(value));
                        } else if (name == "SETPIXEL") {
                            auto& image = bitmapRegistry_.mutableGet(handleArgument(0));
                            if (!image.isRam())
                                runtimeError(instruction, "SETPIXEL needs a RAM image or mask");
                            const auto value = integerArgument(3, image.isMask() ?
                                "mask value must be 0 or 1" : "pixel index must be 0..15",
                                0, image.isMask() ? 1 : 15);
                            const auto x = coordinate(1), y = coordinate(2);
                            if (x >= 0 && y >= 0 && x < image.info().width && y < image.info().height)
                                image.setPixel(static_cast<std::uint32_t>(x),
                                               static_cast<std::uint32_t>(y),
                                               static_cast<std::uint8_t>(value));
                        } else if (name == "MASKFROM") {
                            const auto& source = bitmapRegistry_.get(handleArgument(0));
                            if (source.isMask()) runtimeError(instruction, "MASKFROM needs an image");
                            const auto key = integerArgument(1, "key index must be 0..15", 0, 15);
                            const auto info = source.info();
                            auto mask = graphics::IndexedBitmap::createMask(info.width, info.height);
                            std::vector<std::uint8_t> row;
                            for (std::uint32_t y = 0; y < info.height; ++y) {
                                source.readRow(y, row);
                                for (std::uint32_t x = 0; x < info.width; ++x)
                                    if (row[x] != key) mask->setPixel(x, y, 1);
                            }
                            pushValue(static_cast<double>(bitmapRegistry_.add(std::move(mask))));
                        } else if (name == "CLONEIMAGE") {
                            const auto& source = bitmapRegistry_.get(handleArgument(0));
                            const auto info = source.info();
                            auto copy = source.isMask()
                                ? graphics::IndexedBitmap::createMask(info.width, info.height)
                                : graphics::IndexedBitmap::createRam(info.width, info.height,
                                                                     source.palette(), 0);
                            std::vector<std::uint8_t> row;
                            for (std::uint32_t y = 0; y < info.height; ++y) {
                                source.readRow(y, row);
                                for (std::uint32_t x = 0; x < info.width; ++x)
                                    if (row[x]) copy->setPixel(x, y, row[x]);
                            }
                            pushValue(static_cast<double>(bitmapRegistry_.add(std::move(copy))));
                        } else if (name == "SAVESCREEN") {
                            requireGraphics();
                            const auto* path = std::get_if<std::string>(&arguments[0]);
                            if (!path) runtimeError(instruction, "image path must be a string");
                            const auto* force = std::get_if<double>(&arguments[1]);
                            const auto info = graphics_->windowInfo(session_id_, 1);
                            bitmapRegistry_.saveRows(*path, force && *force != 0, info.width, info.height,
                                displayPalette(),
                                [&](std::uint32_t y, std::vector<std::uint8_t>& row) {
                                    row.assign(info.width, 0);
                                    if (!graphics_->readRow(session_id_, 1,
                                            {0, static_cast<std::int32_t>(y)}, info.width, row.data()))
                                        runtimeError(instruction, "window pixels are unavailable");
                                });
                        } else if (name == "LOADMASK") {
                            const auto* path = std::get_if<std::string>(&arguments[0]);
                            if (!path) runtimeError(instruction, "mask path must be a string");
                            pushValue(static_cast<double>(bitmapRegistry_.loadMask(*path)));
                        } else {
                            const auto* path = std::get_if<std::string>(&arguments[1]);
                            if (!path) runtimeError(instruction, "image path must be a string");
                            const auto* force = std::get_if<double>(&arguments[2]);
                            bitmapRegistry_.save(handleArgument(0), *path, force && *force != 0);
                        }
                    } catch (const std::invalid_argument& error) {
                        runtimeError(instruction, error.what());
                    }
                } else if (instruction.name == "LOADFONT") {
                    const auto* path = std::get_if<std::string>(&arguments[0]);
                    if (!path) runtimeError(instruction, "font path must be a string");
                    try {
                        pushValue(static_cast<double>(fontRegistry_.load(*path)));
                    } catch (const std::invalid_argument& error) {
                        runtimeError(instruction, error.what());
                    }
                } else if (instruction.name == "UNLOADFONT") {
                    const auto handle = integerArgument(0,
                        "font handle must be a positive integer", 1,
                        std::numeric_limits<std::uint32_t>::max());
                    try {
                        fontRegistry_.unload(static_cast<graphics::FontHandle>(handle));
                    } catch (const std::invalid_argument& error) {
                        runtimeError(instruction, error.what());
                    }
                } else if (instruction.name == "GETFONT") {
                    const auto selector = integerArgument(0,
                        "font metric selector must be an integer", 0, 6);
                    const auto handle = integerArgument(1,
                        "font handle must be a positive integer", 1,
                        std::numeric_limits<std::uint32_t>::max());
                    try {
                        pushValue(static_cast<double>(fontRegistry_.metric(
                            static_cast<graphics::FontMetric>(selector),
                            static_cast<graphics::FontHandle>(handle))));
                    } catch (const std::invalid_argument& error) {
                        runtimeError(instruction, error.what());
                    }
                } else if (instruction.name == "SYSINFO$") {
                    const auto selector = integerArgument(0,
                        "system information selector must be an integer", 0, 6);
                    pushValue(systemInfo_->value(
                        static_cast<runtime::SystemInfoSelector>(selector)));
                } else if (instruction.name == "CAPABILITY") {
                    const auto* query = std::get_if<std::string>(&arguments[0]);
                    if (!query) runtimeError(instruction,
                        "capability query must be a string");
                    if (*query == "image.rawblit" || *query == "image.ram") {
                        pushValue(1.0);
                        break;
                    }
                    if (const auto property = systemInfo_->property(*query)) {
                        pushValue(static_cast<double>(*property));
                        break;
                    }
                    const auto supported = systemInfo_->capability(*query);
                    pushValue(supported ? (*supported ? 1.0 : 0.0) : -1.0);
                } else if (instruction.name == "OPEN") {
                    if (!channels_)
                        throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                    "channel service unavailable");
                    runtime::ChannelDevice device = runtime::ChannelDevice::File;
                    std::vector<runtime::DeviceArgument> parameters;
                    if (const auto* deviceNumber = std::get_if<double>(&arguments[0])) {
                        if (!std::isfinite(*deviceNumber) ||
                            std::trunc(*deviceNumber) != *deviceNumber ||
                            *deviceNumber < static_cast<double>(runtime::ChannelDevice::File) ||
                            *deviceNumber > static_cast<double>(runtime::ChannelDevice::Directory))
                            runtimeError(instruction, "invalid OPEN device kind");
                        device = static_cast<runtime::ChannelDevice>(
                            static_cast<std::uint64_t>(*deviceNumber));
                        for (std::size_t index = 1; index < arguments.size(); ++index) {
                            if (const auto* text = std::get_if<std::string>(&arguments[index]))
                                parameters.emplace_back(*text);
                            else parameters.emplace_back(numericDeviceArgument(index));
                        }
                    } else {
                        if (arguments.size() != 2)
                            runtimeError(instruction, "legacy OPEN requires a path and mode");
                        parameters.emplace_back(textArgument(0));
                        parameters.emplace_back(textArgument(1));
                    }
                    try {
                        std::optional<runtime::ChannelId> opened;
                        if (device == runtime::ChannelDevice::Directory) {
                            if (arguments.size() != 4) throw runtime::Error(runtime::ErrorCode::InvalidArgument, "directory OPEN requires path, wildcard and options");
                            const auto* mask = std::get_if<double>(&arguments[3]);
                            if (!mask) throw runtime::Error(runtime::ErrorCode::TypeMismatch, "directory options must be numeric");
                            if (!std::isfinite(*mask) || std::trunc(*mask) != *mask || *mask < 0 || *mask > 2147483647)
                                throw runtime::Error(runtime::ErrorCode::InvalidArgument, "invalid directory options");
                            opened = channels_->pollDirectoryOpen(session_id_, textArgument(1), textArgument(2), static_cast<std::uint32_t>(*mask));
                            if (!opened) {
                                // Retry only CALL, with the already evaluated operands.
                                stack.reserve(stack.size() + arguments.size());
                                for (auto& argument : arguments) stack.push_back(std::move(argument));
                                --pc; return ExecutionStatus::Yielded;
                            }
                        } else opened = channels_->openTypedDevice(session_id_, device, parameters);
                        const auto id = *opened;
                        try {
                            if (!state.interactiveSubmission) executionChannels_.push_back(id);
                            pushValue(static_cast<double>(id));
                        } catch (...) {
                            executionChannels_.erase(std::remove(executionChannels_.begin(), executionChannels_.end(), id), executionChannels_.end());
                            try { channels_->close(session_id_, id); } catch (...) {}
                            throw;
                        }
                    } catch (const runtime::ServiceError& error) {
                        if (error.code() != runtime::ServiceErrorCode::ResourceBusy) throw;
                        pushValue(-static_cast<double>(runtime::ErrorCode::ResourceBusy));
                    }
                } else if (instruction.name == "IN") {
                    if (!channels_) throw runtime::ServiceError(
                        runtime::ServiceErrorCode::Unavailable, "channel service unavailable");
                    const auto channel = resolveChannel(channelArgument(0));
                    std::optional<double> reg;
                    if (arguments.size() == 2) reg = numericDeviceArgument(1);
                    pushValue(channels_->readValue(session_id_, channel, reg));
                } else if (instruction.name == "ALLOC") {
                    const auto size = integerArgument(0, "ALLOC size must be a positive integer",
                                                      1, 16 * 1024 * 1024);
                    pushValue(static_cast<double>(buffers_.allocate(static_cast<std::size_t>(size))));
                } else if (instruction.name == "PEEK" || instruction.name == "PEEK_W" ||
                           instruction.name == "PEEK_L") {
                    const auto address = integerArgument(0, "invalid buffer address", 0,
                        9007199254740991.0);
                    const std::size_t width = instruction.name == "PEEK" ? 1 :
                        instruction.name == "PEEK_W" ? 2 : 4;
                    const auto value = width == 1 ? buffers_.peek(address) :
                        buffers_.peekWord(address, width);
                    pushValue(static_cast<double>(value));
                } else if (instruction.name == "IOREAD" || instruction.name == "IOWRITE") {
                    if (!channels_) throw runtime::ServiceError(
                        runtime::ServiceErrorCode::Unavailable, "channel service unavailable");
                    try {
                        const auto channel = resolveChannel(channelArgument(0));
                        const bool hasRegister = arguments.size() == 3;
                        const std::optional<double> reg = hasRegister ?
                            std::optional<double>(numericDeviceArgument(1)) : std::nullopt;
                        const std::size_t addressIndex = hasRegister ? 2 : 1;
                        const auto address = integerArgument(addressIndex,
                            "invalid buffer address", 0, 9007199254740991.0);
                        const auto size = buffers_.allocationSize(address);
                        std::vector<std::uint8_t> bytes(size);
                        if (instruction.name == "IOWRITE") {
                            buffers_.read(address, bytes.data(), bytes.size());
                            channels_->writeDeviceBytes(session_id_, channel, reg,
                                bytes.data(), bytes.size());
                            pushValue(0.0);
                        } else {
                            const auto count = channels_->readDeviceBytes(session_id_, channel,
                                reg, bytes.data(), bytes.size());
                            if (count > bytes.size()) runtimeError(instruction,
                                "device returned more bytes than the buffer can hold");
                            buffers_.write(address, bytes.data(), count);
                            pushValue(static_cast<double>(count));
                        }
                    } catch (const runtime::ServiceError& error) {
                        pushValue(-static_cast<double>(error.languageCode()));
                    }
                } else if (instruction.name == "DIRINFO" || instruction.name == "DIRINFO$") {
                    if (!channels_) throw runtime::Error(runtime::ErrorCode::ServiceUnavailable, "channel service unavailable");
                    const auto channel = resolveChannel(channelArgument(0));
                    const auto* selectorValue = std::get_if<double>(&arguments[1]);
                    if (!selectorValue) throw runtime::Error(runtime::ErrorCode::TypeMismatch, "DIRINFO selector must be numeric");
                    if (!std::isfinite(*selectorValue) || std::trunc(*selectorValue) != *selectorValue || *selectorValue < 1 || *selectorValue > 5)
                        throw runtime::Error(runtime::ErrorCode::InvalidArgument, "invalid DIRINFO selector");
                    const auto selector = static_cast<unsigned>(*selectorValue);
                    if (instruction.name == "DIRINFO$") pushValue(channels_->directoryInfoText(session_id_, channel, static_cast<unsigned>(selector)));
                    else pushValue(channels_->directoryInfo(session_id_, channel, static_cast<unsigned>(selector), singlePrecision));
                } else if (instruction.name == "FPOS" || instruction.name == "FLEN") {
                    if (!channels_)
                        throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                    "channel service unavailable");
                    const auto fileChannel = resolveChannel(channelArgument(0));
                    if (fileChannel <= 1)
                        runtimeError(instruction, "selected channel is not a file");
                    pushValue(static_cast<double>(instruction.name == "FPOS"
                        ? channels_->position(session_id_, fileChannel)
                        : channels_->length(session_id_, fileChannel)));
                } else if (instruction.name == "READ$") {
                    if (!channels_)
                        throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                    "channel service unavailable");
                    const auto channel = channelArgument(0);
                    const auto inputChannel = resolveChannel(channel);
                    if (inputChannel <= 1)
                        runtimeError(instruction, "selected channel does not support line input");
                    if (channels_->isDirectoryChannel(session_id_, inputChannel)) {
                        if (!channels_->directoryReady(session_id_, inputChannel)) {
                            stack.emplace_back(static_cast<double>(inputChannel)); --pc;
                            return ExecutionStatus::Yielded;
                        }
                        pushValue(std::string(channels_->directoryName(session_id_, inputChannel)));
                        channels_->commitDirectoryRead(session_id_, inputChannel);
                        break;
                    }
                    const auto line = channels_->readLine(session_id_, inputChannel);
                    if (!line && channels_->isHardwareChannel(session_id_, inputChannel)) {
                        state.pendingChannelRead = inputChannel;
                        stack.emplace_back(static_cast<double>(inputChannel));
                        --pc;
                        return ExecutionStatus::WaitingChannel;
                    }
                    state.pendingChannelRead.reset();
                    pushValue(line ? Value(*line) : Value(std::string{}));
                } else if (instruction.name == "EOF") {
                    if (arguments.empty()) {
                        pushValue(state.dataPointer >= code.dataItems.size() ? 1.0 : 0.0);
                    } else {
                        if (!channels_)
                            throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                        "channel service unavailable");
                        const auto channel = channelArgument(0);
                        const auto inputChannel = resolveChannel(channel);
                        if (inputChannel <= 1)
                            runtimeError(instruction, "selected channel does not support EOF");
                        if (channels_->isDirectoryChannel(session_id_, inputChannel) &&
                            !channels_->directoryReady(session_id_, inputChannel)) {
                            stack.emplace_back(static_cast<double>(inputChannel)); --pc;
                            return ExecutionStatus::Yielded;
                        }
                        pushValue(channels_->atEnd(session_id_, inputChannel) ? 1.0 : 0.0);
                    }
                } else if (instruction.name == "WRITE") {
                    const auto channel = resolveChannel(channelArgument(0));
                    const std::string text = textArgument(1) + "\n";
                    emitText(output, channel, text);
                    if (channel == 0) output_column_ = 0;
                } else if (instruction.name == "CLOSE") {
                    closeChannel(channelArgument(0));
                } else if (instruction.name == "DEALLOC") {
                    buffers_.deallocate(integerArgument(0, "invalid buffer address", 0,
                        9007199254740991.0));
                } else if (instruction.name == "POKE" || instruction.name == "POKE_W" ||
                           instruction.name == "POKE_L") {
                    const auto address = integerArgument(0, "invalid buffer address", 0,
                        9007199254740991.0);
                    const std::size_t width = instruction.name == "POKE" ? 1 :
                        instruction.name == "POKE_W" ? 2 : 4;
                    if (width > 1) {
                        const auto value = integerArgument(1, "POKE value is out of range", 0,
                            width == 2 ? 65535 : 4294967295.0);
                        buffers_.pokeWord(address, width, value);
                    } else {
                        for (std::size_t index = 1; index < arguments.size(); ++index) {
                            const auto value = integerArgument(index,
                                "POKE byte must be an integer from 0 to 255", 0, 255);
                            buffers_.poke(address + index - 1, static_cast<std::uint8_t>(value));
                        }
                    }
                } else if (instruction.name == "OUT") {
                    if (!channels_) throw runtime::ServiceError(
                        runtime::ServiceErrorCode::Unavailable, "channel service unavailable");
                    const auto channel = resolveChannel(channelArgument(0));
                    const bool hasRegister = arguments.size() == 3;
                    const std::optional<double> reg = hasRegister ?
                        std::optional<double>(numericDeviceArgument(1)) : std::nullopt;
                    const double value = numericDeviceArgument(hasRegister ? 2 : 1);
                    channels_->writeValue(session_id_, channel, value, reg);
                } else if (instruction.name == "XFER") {
                    if (!channels_ || !selectedChannel)
                        throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                    "hardware channel service unavailable");
                    const auto channel = resolveChannel(*selectedChannel);
                    const auto txAddress = integerArgument(0, "invalid transmit buffer address", 0,
                        9007199254740991.0);
                    const auto txLength = integerArgument(1, "invalid transmit length", 0,
                        runtime::maximumHardwareTransferBytes);
                    const auto rxAddress = integerArgument(2, "invalid receive buffer address", 0,
                        9007199254740991.0);
                    const auto rxLength = integerArgument(3, "invalid receive length", 0,
                        runtime::maximumHardwareTransferBytes);
                    if (txLength > runtime::maximumHardwareTransferBytes - rxLength)
                        runtimeError(instruction, "XFER combined length exceeds 4096 bytes");
                    std::vector<std::uint8_t> tx(static_cast<std::size_t>(txLength));
                    std::vector<std::uint8_t> rx(static_cast<std::size_t>(rxLength));
                    if (txLength != 0) buffers_.read(txAddress, tx.data(), tx.size());
                    if (rxLength != 0) buffers_.write(rxAddress, rx.data(), rx.size());
                    channels_->transfer(session_id_, channel, tx.data(), tx.size(),
                                        rx.data(), rx.size());
                    if (rxLength != 0) buffers_.write(rxAddress, rx.data(), rx.size());
                }
                break;
            }
            if (callFrames.size() >= 256) runtimeError(instruction, "call stack limit exceeded");
            RuntimeFrame frame;
            frame.selectBase = selectStates.size();
            frame.returnAddress = pc;
            frame.callInstruction = pc == 0 ? 0 : pc - 1;
            frame.callSourceLine = instruction.line;
            frame.callSourceColumn = instruction.column;
            frame.callBasicLine = instruction.basicLine;
            frame.function = instruction.expectsValue;
            frame.name = instruction.name;
            frame.passedArguments = arguments.size();
            frame.locals.reserve(instruction.extra().parameters.size() + instruction.extra().localNames.size());
            for (std::size_t i = 0; i < instruction.extra().parameters.size(); ++i) {
                const std::string& parameter = instruction.extra().parameters[i];
                if (i >= arguments.size()) {
                    if (!parameter.empty() && parameter.back() == '$') frame.locals[parameter] = std::string{};
                    else frame.locals[parameter] = 0.0;
                } else if (const auto* array = std::get_if<ArrayReference>(&arguments[i])) {
                    std::string actualName = array->name;
                    ArrayView window;
                    bool isView = false;
                    for (const auto& [index, viewWindow] : viewArguments)
                        if (index == argumentBase + i) { window = viewWindow; isView = true; }
                    if (!callFrames.empty() && !isView) {
                        const auto alias = callFrames.back().arrayAliases.find(actualName);
                        if (alias != callFrames.back().arrayAliases.end()) {
                            if (const ArrayView* inherited = callFrames.back().viewOf(actualName)) {
                                window = *inherited;
                                isView = true;
                            }
                            actualName = alias->second;
                        }
                    }
                    if (arrays.find(actualName) == arrays.end())
                        runtimeError(instruction, "array argument is not dimensioned");
                    if ((!parameter.empty() && parameter.back() == '$') !=
                        (!actualName.empty() && actualName.back() == '$'))
                        runtimeError(instruction, "array argument type does not match parameter");
                    if (isView) {
                        if (!frame.arrayViews)
                            frame.arrayViews = std::make_unique<std::unordered_map<std::string, ArrayView>>();
                        (*frame.arrayViews)[parameter] = window;
                    }
                    frame.arrayAliases[parameter] = std::move(actualName);
                } else if (const auto* reference = std::get_if<VariableReference>(&arguments[i])) {
                    RefBinding binding{parameter, reference->name, static_cast<std::size_t>(-1)};
                    for (std::size_t f = callFrames.size(); f-- > 0;) {
                        if (callFrames[f].dynamicEvaluation) continue;
                        if (callFrames[f].locals.count(binding.variable)) binding.frame = f;
                        break;
                    }
                    Value current = !reference->name.empty() && reference->name.back() == '$' ?
                        Value{std::string{}} : Value{0.0};
                    if (binding.frame != static_cast<std::size_t>(-1))
                        current = callFrames[binding.frame].locals[binding.variable];
                    else if (const auto found = variables_.find(binding.variable); found != variables_.end())
                        current = found->second;
                    frame.locals[parameter] = std::move(current);
                    frame.refBindings.push_back(std::move(binding));
                } else if (const auto* number = std::get_if<double>(&arguments[i])) {
                    frame.locals[parameter] = *number;
                } else {
                    frame.locals[parameter] = std::get<std::string>(arguments[i]);
                }
            }
            for (const std::string& local : instruction.extra().localNames) {
                if (frame.locals.find(local) == frame.locals.end()) {
                    if (!local.empty() && local.back() == '$') frame.locals[local] = std::string{};
                    else frame.locals[local] = 0.0;
                }
            }
            callFrames.push_back(std::move(frame));
            pc = instruction.target;
            break;
        }
        case Op::Return: {
            if (callFrames.empty()) runtimeError(instruction, "RETURN outside a definition");
            RuntimeFrame& frame = callFrames.back();
            Value result = 0.0;
            if (instruction.expectsValue) {
                if (!frame.function) runtimeError(instruction, "procedure cannot return a value");
                result = pop();
            } else if (frame.function) {
                runtimeError(instruction, "function must return a value");
            }
            pc = frame.returnAddress;
            const bool returnsValue = frame.function;
            const bool dynamicEvaluation = frame.dynamicEvaluation;
            const bool dataRead = frame.dataRead;
            const bool stringifyResult = frame.stringifyResult;
            const std::size_t dynamicCodeStart = frame.dynamicCodeStart;
            const std::size_t readInstructionIndex = frame.callInstruction;
            const std::string readTarget = frame.dataReadTarget;
            const std::size_t readRank = frame.dataReadRank;
            std::vector<double> readIndices = std::move(frame.dataReadIndices);
            if (dynamicEvaluation && returnsValue) {
                if (stringifyResult) {
                    if (const auto* number = std::get_if<double>(&result))
                        result = formatNumber(*number);
                } else if (!dataRead && !std::holds_alternative<double>(result)) {
                    runtimeError(instruction, "EVAL expression must return a number");
                }
            }
            selectStates.resize(frame.selectBase);
            for (auto loop = forStates.begin(); loop != forStates.end();) {
                if (loop->second.callDepth == callFrames.size()) loop = forStates.erase(loop);
                else ++loop;
            }
            if (state.traps) while (state.traps->count &&
                state.traps->records[state.traps->count - 1].callDepth >= callFrames.size()) --state.traps->count;
            for (const RefBinding& binding : frame.refBindings) {
                Value value = frame.locals[binding.parameter];
                if (binding.frame != static_cast<std::size_t>(-1)) callFrames[binding.frame].locals[binding.variable] = std::move(value);
                else variables_[binding.variable] = std::move(value);
            }
            for (const std::string& key : frame.localArrays) arrays.erase(key);
            callFrames.pop_back();
            if (dynamicEvaluation && !dataRead)
                code.truncateInstructions(dynamicCodeStart);
            if (dataRead) {
                if (readInstructionIndex >= code.instructionCount())
                    runtimeError(instruction, "READ continuation is invalid");
                storeDataReadValue(code.instructionAt(readInstructionIndex), readTarget, readRank,
                                   readIndices, std::move(result));
            } else if (returnsValue) {
                pushValue(std::move(result));
            }
            break;
        }
        case Op::FunctionEnd:
            runtimeError(instruction, "function did not return a value");
        case Op::DimArray:
        case Op::LocalArray: {
            std::vector<std::size_t> lengths(instruction.rank);
            std::size_t elements = 1;
            for (std::size_t i = instruction.rank; i-- > 0;) {
                const double upper = numeric(pop(), instruction);
                if (std::trunc(upper) != upper || upper < 0 || upper > 2147483647.0)
                    runtimeError(instruction, "array upper bound must be a nonnegative integer");
                const std::size_t length = static_cast<std::size_t>(upper) + 1;
                if (elements > 1000000 / length)
                    runtimeError(instruction, "array allocation limit exceeded");
                elements *= length;
                lengths[i] = length;
            }
            // Fail cleanly before a contiguous allocation that cannot fit,
            // instead of exhausting the heap and unwinding through bad_alloc.
            if (memory_) {
                if (const auto info = memory_->fragmentationInfo()) {
                    const std::size_t elementBytes =
                        !instruction.name.empty() && instruction.name.back() == '$'
                            ? sizeof(std::string)
                            : instruction.name.back() == '%' ? sizeof(std::int32_t) : sizeof(double);
                    if (static_cast<std::uint64_t>(elements) * elementBytes >
                        info->largestFreeBlockBytes)
                        runtimeError(instruction, "array exceeds available memory");
                }
            }
            RuntimeArray array;
            array.lengths = std::move(lengths);
            if (!instruction.name.empty() && instruction.name.back() == '$') {
                array.isString = true;
                array.strings.resize(elements);
            } else if (!instruction.name.empty() && instruction.name.back() == '%') {
                array.isInteger = true;
                array.integers.resize(elements, 0);
            } else {
                array.numbers.resize(elements, 0.0);
            }
            if (instruction.op == Op::LocalArray) {
                if (callFrames.empty()) runtimeError(instruction, "LOCAL array outside a definition");
                std::string key = "#" + std::to_string(callFrames.size()) + ":" + instruction.name.str();
                arrays[key] = std::move(array);
                callFrames.back().localArrays.push_back(key);
                callFrames.back().arrayAliases[instruction.name.str()] = std::move(key);
                break;
            }
            arrays[instruction.name] = std::move(array);
            break;
        }
        case Op::ArrayGet: {
            auto [array, offset] = arrayOffset(instruction);
            pushValue(array->get(offset),
                      !instruction.name.empty() && instruction.name.back() == '%');
            break;
        }
        case Op::StringSlice: {
            double endValue = 0;
            double startValue = 1;
            if (instruction.sliceHasEnd) endValue = numeric(pop(), instruction);
            if (instruction.sliceHasStart) startValue = numeric(pop(), instruction);
            Value source = pop();
            const auto* text = std::get_if<std::string>(&source);
            if (!text) runtimeError(instruction, "string value required for slice");

            std::vector<std::size_t> offsets;
            offsets.reserve(text->size() + 1);
            for (std::size_t i = 0; i < text->size(); ++i) {
                const auto byte = static_cast<unsigned char>((*text)[i]);
                if ((byte & 0xc0) != 0x80) offsets.push_back(i);
            }
            offsets.push_back(text->size());
            const std::size_t length = offsets.size() - 1;
            if (instruction.sliceSingle) endValue = startValue;
            else if (!instruction.sliceHasEnd) endValue = static_cast<double>(length);
            else if (endValue > static_cast<double>(length))
                endValue = static_cast<double>(length);
            const auto validIndex = [&](double value) {
                return std::isfinite(value) && std::trunc(value) == value && value >= 1 &&
                       value <= static_cast<double>(length);
            };
            if (length == 0 && !instruction.sliceHasStart && !instruction.sliceHasEnd &&
                !instruction.sliceSingle) {
                stack.emplace_back(std::string{});
                break;
            }
            if (length == 0 && !instruction.sliceHasStart && instruction.sliceHasEnd &&
                !instruction.sliceSingle && endValue == 0) {
                stack.emplace_back(std::string{});
                break;
            }
            if (!validIndex(startValue) || !validIndex(endValue) || endValue < startValue)
                runtimeError(instruction, "string slice index out of bounds");
            const std::size_t first = static_cast<std::size_t>(startValue) - 1;
            const std::size_t last = static_cast<std::size_t>(endValue);
            stack.emplace_back(text->substr(offsets[first], offsets[last] - offsets[first]));
            break;
        }
        case Op::StringSliceSet: {
            Value replacement = pop();
            double endValue = 0;
            double startValue = 1;
            if (instruction.sliceHasEnd) endValue = numeric(pop(), instruction);
            if (instruction.sliceHasStart) startValue = numeric(pop(), instruction);
            Value source = pop();
            auto* text = std::get_if<std::string>(&source);
            const auto* insert = std::get_if<std::string>(&replacement);
            if (!text) runtimeError(instruction, "string value required for slice");
            if (!insert) runtimeError(instruction, "string value required for slice assignment");

            // Character index -> byte offset, without building an offsets table.
            const auto byteOffset = [&](std::size_t characters) {
                std::size_t seen = 0;
                for (std::size_t i = 0; i < text->size(); ++i) {
                    if ((static_cast<unsigned char>((*text)[i]) & 0xc0) == 0x80) continue;
                    if (seen++ == characters) return i;
                }
                return text->size();
            };
            std::size_t length = 0;
            for (const char ch : *text)
                if ((static_cast<unsigned char>(ch) & 0xc0) != 0x80) ++length;
            if (!instruction.sliceHasEnd || endValue > static_cast<double>(length))
                endValue = static_cast<double>(length);
            if (!instruction.sliceHasStart) startValue = 1;
            std::size_t firstByte = 0;
            std::size_t lastByte = text->size();
            const bool wholeOrEmpty = length == 0 && !instruction.sliceHasStart;
            if (!wholeOrEmpty) {
                const auto validIndex = [&](double value) {
                    return std::isfinite(value) && std::trunc(value) == value && value >= 1 &&
                           value <= static_cast<double>(length);
                };
                if (!validIndex(startValue) || !validIndex(endValue) || endValue < startValue)
                    runtimeError(instruction, "string slice index out of bounds");
                firstByte = byteOffset(static_cast<std::size_t>(startValue) - 1);
                lastByte = byteOffset(static_cast<std::size_t>(endValue));
            }
            text->replace(firstByte, lastByte - firstByte, *insert);
            stack.emplace_back(std::move(*text));
            break;
        }
        case Op::ArraySet: {
            Value value = pop();
            auto [array, offset] = arrayOffset(instruction);
            const std::string actualName = resolveArrayName(instruction);
            if (!actualName.empty() && actualName.back() == '$') {
                if (!std::holds_alternative<std::string>(value))
                    runtimeError(instruction, "string value required for array element");
            } else {
                const double number = numeric(value, instruction);
                if (!actualName.empty() && actualName.back() == '%' &&
                    (std::trunc(number) != number ||
                     number < static_cast<double>(std::numeric_limits<std::int32_t>::min()) ||
                     number > static_cast<double>(std::numeric_limits<std::int32_t>::max())))
                    runtimeError(instruction, "Int32 array element out of range");
            }
            array->set(offset, std::move(value));
            break;
        }
        case Op::SelectBegin: {
            Value selected = pop();
            if (auto* text = std::get_if<std::string>(&selected)) {
                selectStates.push_back({0.0, false, true, std::move(*text)});
            } else {
                selectStates.push_back({numeric(selected, instruction), false});
            }
            break;
        }
        case Op::SelectMatch: {
            if (selectStates.empty()) runtimeError(instruction, "inactive SELECT block");
            bool matched = false;
            for (std::size_t i = instruction.extra().selectItems.size(); i-- > 0;) {
                const SelectItemSpec& item = instruction.extra().selectItems[i];
                const SelectState& active = selectStates.back();
                bool thisMatch = false;
                if (active.isText) {
                    Value endValue;
                    if (item.hasEnd) endValue = pop();
                    const Value startValue = pop();
                    const auto* start = std::get_if<std::string>(&startValue);
                    const auto* end = std::get_if<std::string>(&endValue);
                    if (!start || (item.hasEnd && !end))
                        runtimeError(instruction, "SELECT arm must be a string to match a string selector");
                    thisMatch = item.hasEnd ? (active.text >= *start && active.text <= *end)
                        : runtime::hasWildcard(*start) ? runtime::wildcardMatch(*start, active.text, true)
                                                       : (active.text == *start);
                } else {
                    double end = 0;
                    if (item.hasEnd) end = numeric(pop(), instruction);
                    const double start = numeric(pop(), instruction);
                    thisMatch = item.hasEnd ? (active.value >= start && active.value <= end)
                                            : (active.value == start);
                }
                matched = matched || thisMatch;
            }
            if (matched) selectStates.back().matched = true;
            stack.emplace_back(matched ? 1.0 : 0.0);
            break;
        }
        case Op::SelectRemainder: {
            if (selectStates.empty()) runtimeError(instruction, "inactive SELECT block");
            const bool matched = !selectStates.back().matched;
            if (matched) selectStates.back().matched = true;
            stack.emplace_back(matched ? 1.0 : 0.0);
            break;
        }
        case Op::SelectEnd:
            if (selectStates.empty()) runtimeError(instruction, "inactive SELECT block");
            selectStates.pop_back();
            break;
        case Op::ForInit: {
            ForState state;
            state.ranges.resize(instruction.extra().forItems.size());
            for (std::size_t i = instruction.extra().forItems.size(); i-- > 0;) {
                const ForItemSpec& spec = instruction.extra().forItems[i];
                ForRange& range = state.ranges[i];
                if (spec.hasStep) range.step = numeric(pop(), instruction);
                if (spec.hasEnd) range.end = numeric(pop(), instruction);
                range.start = numeric(pop(), instruction);
                range.single = !spec.hasEnd;
                if (spec.hasEnd && range.step == 0)
                    runtimeError(instruction, "FOR step cannot be zero");
            }
            while (state.item < state.ranges.size() &&
                   !rangeContains(state.ranges[state.item], state.ranges[state.item].start))
                ++state.item;
            if (state.item == state.ranges.size()) {
                pc = instruction.target;
                break;
            }
            const double initial = state.ranges[state.item].start;
            assignLoopValue(instruction, initial);
            state.callDepth = callFrames.size();
            forStates[{instruction.loopId(), callFrames.size()}] = std::move(state);
            break;
        }
        case Op::ForNext: {
            selectStates.resize((callFrames.empty() ? 0 : callFrames.back().selectBase) + instruction.rank);
            auto found = forStates.find({instruction.loopId(), callFrames.size()});
            if (found == forStates.end()) runtimeError(instruction, "inactive FOR loop");
            ForState& state = found->second;
            const Value* loopValue = nullptr;
            if (!callFrames.empty()) {
                const auto local = callFrames.back().locals.find(instruction.name);
                if (local != callFrames.back().locals.end()) loopValue = &local->second;
            }
            if (!loopValue) {
                loopValue = globalSlot(instruction.name, false);
            }
            if (!loopValue) runtimeError(instruction, "missing FOR variable");
            const double current = numeric(*loopValue, instruction);
            const ForRange& range = state.ranges[state.item];
            const double next = range.single ? current :
                singlePrecision &&
                        (instruction.name.empty() || instruction.name.back() != '%') ?
                static_cast<double>(static_cast<float>(current) +
                                    static_cast<float>(range.step)) :
                current + range.step;
            if (!range.single && !std::isfinite(next))
                runtimeError(instruction, "numeric overflow");
            if (!range.single && rangeContains(range, next)) {
                assignLoopValue(instruction, next);
                eraseInnerLoops(instruction.loopId(), false);
                pc = instruction.target;
                break;
            }
            ++state.item;
            while (state.item < state.ranges.size() &&
                   !rangeContains(state.ranges[state.item], state.ranges[state.item].start))
                ++state.item;
            if (state.item == state.ranges.size()) {
                if (!instruction.explicitNext) {
                    forStates.erase(found);
                    pc = instruction.exitTarget;
                } else {
                    --state.item;
                }
                break;
            }
            assignLoopValue(instruction, state.ranges[state.item].start);
            eraseInnerLoops(instruction.loopId(), false);
            pc = instruction.target;
            break;
        }
        case Op::LoopNext:
            selectStates.resize((callFrames.empty() ? 0 : callFrames.back().selectBase) + instruction.rank);
            eraseInnerLoops(instruction.loopId(), false);
            pc = instruction.target;
            break;
        case Op::ExitLoop:
            selectStates.resize((callFrames.empty() ? 0 : callFrames.back().selectBase) + instruction.rank);
            eraseInnerLoops(instruction.loopId(), true);
            pc = instruction.target;
            break;
        case Op::JumpIfFalse:
            if (numeric(pop(), instruction) == 0) {
                if (state.diagnosticsEnabled) ++state.ifFalse;
                pc = instruction.target;
            } else if (state.diagnosticsEnabled) ++state.ifTrue;
            break;
        case Op::Jump:
            pc = instruction.target;
            break;
        case Op::Push:
            pushValue(instruction.textLiteral ? Value{instruction.name.str()}
                                              : Value{instruction.literal()});
            break;
        case Op::PushArrayRef: stack.emplace_back(ArrayReference{instruction.name}); break;
        case Op::PushArrayView: {
            const double last = numeric(pop(), instruction);
            const double first = numeric(pop(), instruction);
            if (std::trunc(first) != first || std::trunc(last) != last || first < 0 || last < first ||
                last > 2147483647.0)
                runtimeError(instruction, "array view bounds must be integers with 0 <= start <= end");
            std::string actualName = instruction.name.str();
            const ArrayView* inherited = nullptr;
            for (auto frame = callFrames.rbegin(); frame != callFrames.rend(); ++frame) {
                if (frame->dynamicEvaluation) continue;
                const auto alias = frame->arrayAliases.find(actualName);
                if (alias == frame->arrayAliases.end()) continue;
                inherited = frame->viewOf(actualName);
                actualName = alias->second;
                break;
            }
            const auto found = arrays.find(actualName);
            if (found == arrays.end()) runtimeError(instruction, "array is not dimensioned");
            if (found->second.lengths.size() != 1)
                runtimeError(instruction, "array view requires a one-dimensional array");
            const std::size_t baseOffset = inherited ? inherited->offset : 0;
            const std::size_t baseLength = inherited ? inherited->length : found->second.lengths[0];
            if (static_cast<std::size_t>(last) >= baseLength)
                runtimeError(instruction, "array view out of bounds");
            state.viewArguments.erase(
                std::remove_if(state.viewArguments.begin(), state.viewArguments.end(),
                               [&](const auto& entry) { return entry.first >= stack.size(); }),
                state.viewArguments.end());
            state.viewArguments.emplace_back(
                stack.size(),
                ArrayView{baseOffset + static_cast<std::size_t>(first),
                          static_cast<std::size_t>(last - first) + 1});
            stack.emplace_back(ArrayReference{std::move(actualName)});
            break;
        }
        case Op::PushVarRef: stack.emplace_back(VariableReference{instruction.name.str()}); break;
        case Op::Load: {
            bool foundLocal = false;
            for (auto frame = callFrames.rbegin(); frame != callFrames.rend(); ++frame) {
                if (frame->dynamicEvaluation) continue;
                const auto local = frame->locals.find(instruction.name);
                if (local != frame->locals.end()) {
                    pushStored(local->second,
                               !instruction.name.empty() && instruction.name.back() == '%');
                    foundLocal = true;
                }
                break;
            }
            if (foundLocal) break;
            if (const Value* found = globalSlot(instruction.name, false)) {
                pushStored(*found,
                           !instruction.name.empty() && instruction.name.back() == '%');
            } else if (!instruction.name.empty() && instruction.name.back() == '$') {
                stack.emplace_back(std::string{});
            } else {
                stack.emplace_back(0.0);
            }
            break;
        }
        case Op::Store: {
            if (!stack.empty() && std::holds_alternative<double>(stack.back()) &&
                !instruction.name.empty() && instruction.name.back() != '$' &&
                instruction.name.back() != '%') {
                const double number = std::get<double>(stack.back());
                stack.pop_back();
                if (auto* scope = scopeFrame(callFrames)) {
                    const auto local = scope->locals.find(instruction.name);
                    if (local != scope->locals.end()) {
                        local->second = number;
                        break;
                    }
                }
                *globalSlot(instruction.name, true) = number;
                break;
            }
            Value value = pop();
            if (!instruction.name.empty() && instruction.name.back() == '$') {
                if (!std::holds_alternative<std::string>(value))
                    throw runtime::Error(runtime::ErrorCode::TypeMismatch, "line " + std::to_string(instruction.line) +
                                             ", column " + std::to_string(instruction.column) +
                                             ": string value required");
            } else {
                const double number = numeric(value, instruction);
                if (!instruction.name.empty() && instruction.name.back() == '%') {
                    if (std::trunc(number) != number ||
                        number < static_cast<double>(std::numeric_limits<std::int32_t>::min()) ||
                        number > static_cast<double>(std::numeric_limits<std::int32_t>::max()))
                        throw runtime::Error(runtime::ErrorCode::OutOfRange, "line " + std::to_string(instruction.line) +
                                                 ", column " + std::to_string(instruction.column) +
                                                 ": Int32 value out of range");
                }
            }
            if (auto* scope = scopeFrame(callFrames)) {
                const auto local = scope->locals.find(instruction.name);
                if (local != scope->locals.end()) {
                    local->second = std::move(value);
                    break;
                }
            }
            *globalSlot(instruction.name, true) = std::move(value);
            break;
        }
        case Op::Negate: {
            const double operand = numeric(pop(), instruction);
            const double value = singlePrecision ?
                static_cast<double>(-static_cast<float>(operand)) : -operand;
            if (!std::isfinite(value)) runtimeError(instruction, "numeric overflow");
            stack.push_back(value);
            break;
        }
        case Op::Not: {
            const double value = numeric(pop(), instruction);
            stack.emplace_back(value == 0 ? 1.0 : 0.0);
            break;
        }
        case Op::Truth: {
            const double value = numeric(pop(), instruction);
            stack.emplace_back(value != 0 ? 1.0 : 0.0);
            break;
        }
        case Op::DefaultParam:
            if (!callFrames.empty() && instruction.rank < callFrames.back().passedArguments)
                pc = instruction.target;
            break;
        case Op::AndJump: case Op::OrJump: {
            const bool decided = (numeric(pop(), instruction) != 0) == (instruction.op == Op::OrJump);
            if (decided) {
                stack.emplace_back(instruction.op == Op::OrJump ? 1.0 : 0.0);
                pc = instruction.target;
            }
            break;
        }
        case Op::Concat: {
            Value right = pop();
            Value left = pop();
            auto* a = std::get_if<std::string>(&left);
            const auto* b = std::get_if<std::string>(&right);
            if (!a || !b) runtimeError(instruction, "string operands required for '&'");
            a->append(*b);
            stack.push_back(std::move(*a));
            break;
        }
        case Op::Add: case Op::Subtract: case Op::Multiply: case Op::Divide:
        case Op::IntegerDivide: case Op::Modulo: case Op::Power: {
            if (!singlePrecision && stack.size() >= 2 &&
                (instruction.op == Op::Add || instruction.op == Op::Subtract ||
                 instruction.op == Op::Multiply)) {
                const auto* right = std::get_if<double>(&stack.back());
                const auto* left = std::get_if<double>(&stack[stack.size() - 2]);
                if (left && right) {
                    const double result = instruction.op == Op::Add ? *left + *right :
                        instruction.op == Op::Subtract ? *left - *right : *left * *right;
                    if (!std::isfinite(result)) runtimeError(instruction, "numeric overflow");
                    stack.pop_back();
                    stack.back() = result;
                    break;
                }
            }
            Value right = pop();
            Value left = pop();
            if (instruction.op == Op::Add &&
                std::holds_alternative<std::string>(left) &&
                std::holds_alternative<std::string>(right)) {
                stack.push_back(std::get<std::string>(left) + std::get<std::string>(right));
                break;
            }
            const double a = numeric(left, instruction);
            const double b = numeric(right, instruction);
            if ((instruction.op == Op::Divide || instruction.op == Op::IntegerDivide ||
                 instruction.op == Op::Modulo) && b == 0)
                runtimeError(instruction, "division by zero");
            if (instruction.op == Op::Power && a == 0 && b < 0)
                runtimeError(instruction, "division by zero");
            if (instruction.op == Op::Power && a < 0 && std::trunc(b) != b)
                runtimeError(instruction, "invalid exponent");
            double result = 0;
            if (instruction.op == Op::IntegerDivide || instruction.op == Op::Modulo) {
                if (std::trunc(a) != a || std::trunc(b) != b ||
                    a < static_cast<double>(std::numeric_limits<std::int32_t>::min()) ||
                    a > static_cast<double>(std::numeric_limits<std::int32_t>::max()) ||
                    b < static_cast<double>(std::numeric_limits<std::int32_t>::min()) ||
                    b > static_cast<double>(std::numeric_limits<std::int32_t>::max()))
                    runtimeError(instruction, "Int32 operands required");
                const auto lhs = static_cast<std::int64_t>(a);
                const auto rhs = static_cast<std::int64_t>(b);
                std::int64_t quotient = lhs / rhs;
                std::int64_t remainder = lhs % rhs;
                if (remainder != 0 && ((lhs < 0) != (rhs < 0))) {
                    --quotient;
                    remainder += rhs;
                }
                if (instruction.op == Op::IntegerDivide) {
                    if (quotient < std::numeric_limits<std::int32_t>::min() ||
                        quotient > std::numeric_limits<std::int32_t>::max())
                        runtimeError(instruction, "Int32 result out of range");
                    result = static_cast<double>(quotient);
                } else {
                    result = static_cast<double>(remainder);
                }
            } else if (singlePrecision) {
                const float lhs = static_cast<float>(a);
                const float rhs = static_cast<float>(b);
                if (instruction.op == Op::Add) result = static_cast<double>(lhs + rhs);
                else if (instruction.op == Op::Subtract) result = static_cast<double>(lhs - rhs);
                else if (instruction.op == Op::Multiply) result = static_cast<double>(lhs * rhs);
                else if (instruction.op == Op::Divide) result = static_cast<double>(lhs / rhs);
                else if (instruction.op == Op::Power)
                    result = static_cast<double>(std::pow(lhs, rhs));
            } else if (instruction.op == Op::Add) result = a + b;
            else if (instruction.op == Op::Subtract) result = a - b;
            else if (instruction.op == Op::Multiply) result = a * b;
            else if (instruction.op == Op::Divide) result = a / b;
            else if (instruction.op == Op::Power) result = std::pow(a, b);
            if (!std::isfinite(result)) runtimeError(instruction, "numeric overflow");
            stack.push_back(result);
            break;
        }
        case Op::Equal: case Op::NotEqual: case Op::Less: case Op::LessEqual:
        case Op::Greater: case Op::GreaterEqual: {
            if (stack.size() >= 2) {
                const auto* right = std::get_if<double>(&stack.back());
                const auto* left = std::get_if<double>(&stack[stack.size() - 2]);
                if (left && right) {
                    bool fast = false;
                    switch (instruction.op) {
                    case Op::Equal: fast = *left == *right; break;
                    case Op::NotEqual: fast = *left != *right; break;
                    case Op::Less: fast = *left < *right; break;
                    case Op::LessEqual: fast = *left <= *right; break;
                    case Op::Greater: fast = *left > *right; break;
                    default: fast = *left >= *right; break;
                    }
                    stack.pop_back();
                    stack.back() = fast ? 1.0 : 0.0;
                    break;
                }
            }
            const Value right = pop();
            const Value left = pop();
            bool result = false;
            const bool strings = std::holds_alternative<std::string>(left) &&
                                 std::holds_alternative<std::string>(right);
            if (instruction.op == Op::Equal || instruction.op == Op::NotEqual) {
                if (strings) result = std::get<std::string>(left) == std::get<std::string>(right);
                else if (std::holds_alternative<double>(left) && std::holds_alternative<double>(right))
                    result = std::get<double>(left) == std::get<double>(right);
                else runtimeError(instruction, "values must have matching types");
                if (instruction.op == Op::NotEqual) result = !result;
            } else {
                if (strings) runtimeError(instruction, "relational comparison requires numbers");
                const double a = numeric(left, instruction);
                const double b = numeric(right, instruction);
                switch (instruction.op) {
                case Op::Less: result = a < b; break;
                case Op::LessEqual: result = a <= b; break;
                case Op::Greater: result = a > b; break;
                case Op::GreaterEqual: result = a >= b; break;
                default: break;
                }
            }
            stack.emplace_back(result ? 1.0 : 0.0);
            break;
        }
        case Op::And: case Op::Or: case Op::Xor: {
            const double right = numeric(pop(), instruction);
            const double left = numeric(pop(), instruction);
            const bool a = left != 0;
            const bool b = right != 0;
            const bool result = instruction.op == Op::And ? (a && b) :
                                instruction.op == Op::Or ? (a || b) : (a != b);
            stack.emplace_back(result ? 1.0 : 0.0);
            break;
        }
        case Op::PrintStyle: {
            const double value = numeric(pop(), instruction);
            if (!std::isfinite(value) || std::trunc(value) != value || value < 0 ||
                value > std::numeric_limits<graphics::ColorIndex>::max())
                runtimeError(instruction, "PRINT color must be an integer palette index");
            if (state.printChannel == 1) {
                if (!graphics_)
                    throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                "graphics service unavailable");
                const auto channel = resolveChannel(1);
                const auto paletteSize = graphics_->windowPaletteSize(session_id_, channel);
                if (static_cast<std::uint32_t>(value) >= paletteSize)
                    runtimeError(instruction, "PRINT color index exceeds the current window palette");
                if (instruction.name == "INK")
                    graphics_->setInk(session_id_, channel,
                        static_cast<graphics::ColorIndex>(value));
                else
                    graphics_->setPaper(session_id_, channel,
                        static_cast<graphics::ColorIndex>(value));
            }
            break;
        }
        case Op::Print:
        {
            std::ostringstream formatted;
            std::size_t column = printColumn();
            printSeparator(instruction.separator, formatted, column);
            const std::string prefix = formatted.str();
            if (!prefix.empty()) writePrintText(prefix, instruction);
            printColumn() = column;
            std::ostringstream valueText;
            std::size_t valueColumn = 0;
            printValue(pop(), valueText, valueColumn);
            const std::string value = valueText.str();
            if (!value.empty()) writePrintText(value, instruction);
            break;
        }
        case Op::PrintSeparator:
        {
            std::ostringstream formatted;
            std::size_t column = printColumn();
            printSeparator(instruction.separator, formatted, column);
            const std::string separator = formatted.str();
            if (!separator.empty()) writePrintText(separator, instruction);
            printColumn() = column;
            break;
        }
        case Op::PrintEnd:
            writePrintText("\n", instruction);
            if (state.printChannel == 0) output_column_ = 0;
            else if (state.printChannel == 1) state.printChannelColumn = 0;
            else state.routedColumns[state.printChannel] = 0;
            finishPrintBatch();
            state.printChannel = 1;
            // A finished output line costs far more wall time than a plain
            // instruction (text scroll and display update), so charge it to
            // the slice budget to keep PRINT-heavy sessions from starving others.
            instructionsExecuted += PrintLineBudgetCost;
            break;
        case Op::PrintCommit:
            finishPrintBatch();
            state.printChannel = 1;
            break;
        case Op::PrintBegin:
            finishPrintBatch();
            state.printChannel = resolveChannel(default_output_channel_);
            selectPrintBatch(state.printChannel);
            break;
        case Op::At: {
            const double columnValue = numeric(pop(), instruction);
            const double rowValue = numeric(pop(), instruction);
            double channelValue = static_cast<double>(resolveChannel(default_output_channel_));
            if (instruction.channelArgument) channelValue = numeric(pop(), instruction);
            const auto validCoordinate = [](double value) {
                return std::isfinite(value) && std::trunc(value) == value && value >= 1 &&
                    value <= static_cast<double>(std::numeric_limits<std::uint32_t>::max());
            };
            if (!validCoordinate(rowValue) || !validCoordinate(columnValue))
                runtimeError(instruction, "AT row and column must be positive integers");
            if (!std::isfinite(channelValue) || std::trunc(channelValue) != channelValue ||
                channelValue < 0 || channelValue > 9007199254740991.0)
                runtimeError(instruction, "AT channel must be a nonnegative integer");
            const auto channel = resolveChannel(static_cast<runtime::ChannelId>(channelValue));
            bool screenChannel = channel == 0 || channel == 1;
            if (channel > 1 && channels_) {
                const auto opened = channels_->listOpen(session_id_);
                const auto endpoint = std::find_if(opened.begin(), opened.end(),
                    [&](const runtime::ChannelInfo& info) { return info.handle == channel; });
                screenChannel = endpoint != opened.end() &&
                    endpoint->type == runtime::ChannelType::Window;
            }
            if (!screenChannel)
                runtimeError(instruction, "AT supports only console and screen channels");
            const auto row = static_cast<std::uint32_t>(rowValue - 1);
            const auto column = static_cast<std::uint32_t>(columnValue - 1);
            for (const auto destination : graphicsMirrorTargets(channel)) {
                try {
                    if (graphics_) (void)graphics_->setTextPosition(session_id_, destination,
                                                                    row, column);
                } catch (...) {
                    failMirror(channel, destination, "AT failed");
                }
            }
            const bool positioned = graphics_ && graphics_->setTextPosition(session_id_,
                channel, row, column);
            if (!positioned && channel == 0) {
                output << "\x1b[" << (row + 1) << ';' << (column + 1) << 'H';
                output_column_ = column;
            } else if (!positioned) {
                runtimeError(instruction, "screen positioning is unavailable");
            }
            if (channel == 0) output_column_ = column;
            else state.printChannelColumn = column;
            break;
        }
        case Op::Read: {
            if (state.dataPointer >= code.dataItems.size())
                runtimeError(instruction, "End of DATA");
            std::vector<double> indices(instruction.rank);
            for (std::size_t i = instruction.rank; i-- > 0;)
                indices[i] = numeric(pop(), instruction);

            const detail::DataItem& item = code.dataItems[state.dataPointer++];
            if (item.address >= code.instructionCount())
                runtimeError(instruction, "DATA expression address is invalid");
            RuntimeFrame frame;
            frame.selectBase = selectStates.size();
            frame.returnAddress = pc;
            frame.callInstruction = pc - 1;
            frame.callSourceLine = instruction.line;
            frame.callSourceColumn = instruction.column;
            frame.callBasicLine = instruction.basicLine;
            frame.function = true;
            frame.dynamicEvaluation = true;
            frame.dataRead = true;
            frame.dataReadTarget = instruction.name;
            frame.dataReadRank = instruction.rank;
            frame.dataReadIndices = std::move(indices);
            callFrames.push_back(std::move(frame));
            pc = item.address;
            break;
        }
        case Op::Restore:
            state.dataPointer = std::min<std::size_t>(instruction.target, code.dataItems.size());
            break;
        case Op::PrintChannel: {
            const double channel = numeric(pop(), instruction);
            if (!std::isfinite(channel) || std::trunc(channel) != channel || channel < 0 ||
                channel > static_cast<double>(std::numeric_limits<std::uint64_t>::max()))
                runtimeError(instruction, "channel handle must be a nonnegative integer");
            state.printChannel = resolveChannel(static_cast<std::uint64_t>(channel));
            selectPrintBatch(state.printChannel);
            break;
        }
        case Op::ChannelDefault: {
            const double channel = numeric(pop(), instruction);
            if (!std::isfinite(channel) || std::trunc(channel) != channel || channel < 0 ||
                channel > static_cast<double>(std::numeric_limits<std::uint64_t>::max()))
                runtimeError(instruction, "channel handle must be a nonnegative integer");
            setDefaultOutputChannel(static_cast<std::uint64_t>(channel));
            break;
        }
        case Op::ChannelRoute: {
            const double destination = numeric(pop(), instruction);
            const double source = numeric(pop(), instruction);
            const auto validHandle = [](double handle) {
                return std::isfinite(handle) && std::trunc(handle) == handle && handle >= 0 &&
                    handle <= static_cast<double>(std::numeric_limits<std::uint64_t>::max());
            };
            if (!validHandle(source) || !validHandle(destination))
                runtimeError(instruction, "channel handles must be nonnegative integers");
            bindChannel(static_cast<std::uint64_t>(source),
                        static_cast<std::uint64_t>(destination));
            break;
        }
        case Op::ChannelMirror: {
            const double destination = numeric(pop(), instruction);
            const double source = numeric(pop(), instruction);
            const auto validHandle = [](double handle) {
                return std::isfinite(handle) && std::trunc(handle) == handle && handle >= 0 &&
                    handle <= static_cast<double>(std::numeric_limits<std::uint64_t>::max());
            };
            if (!validHandle(source) || !validHandle(destination))
                runtimeError(instruction, "channel handles must be nonnegative integers");
            addMirror(static_cast<std::uint64_t>(source),
                      static_cast<std::uint64_t>(destination));
            break;
        }
        case Op::ChannelMirrorDelete: {
            const double destination = numeric(pop(), instruction);
            if (!std::isfinite(destination) || std::trunc(destination) != destination ||
                destination < 0 ||
                destination > static_cast<double>(std::numeric_limits<std::uint64_t>::max()))
                runtimeError(instruction, "channel handle must be a nonnegative integer");
            deleteMirrors(static_cast<std::uint64_t>(destination));
            break;
        }
        case Op::ChannelMirrorList:
            writeTextToChannel(output, default_output_channel_, mirrorListing());
            break;
        case Op::ChannelSeek: {
            if (!channels_) throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                        "channel service unavailable");
            const double offset = numeric(pop(), instruction);
            const double channel = numeric(pop(), instruction);
            if (!std::isfinite(channel) || std::trunc(channel) != channel || channel < 0 ||
                channel > 9007199254740991.0)
                runtimeError(instruction, "invalid channel handle");
            if (!std::isfinite(offset) || std::trunc(offset) != offset || offset < 0 ||
                offset > 9007199254740991.0)
                runtimeError(instruction, "channel offset out of range: must be a nonnegative integer");
            const auto target = resolveChannel(static_cast<runtime::ChannelId>(channel));
            if (static_cast<std::uint64_t>(offset) > channels_->length(session_id_, target))
                throw runtime::ServiceError(runtime::ServiceErrorCode::OutOfRange,
                                            "channel offset is beyond the end of the file");
            channels_->seek(session_id_, target, static_cast<std::uint64_t>(offset));
            break;
        }
        case Op::ChannelRead: {
            if (!channels_) throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                        "channel service unavailable");
            const double count = numeric(pop(), instruction);
            const double channel = numeric(pop(), instruction);
            if (!std::isfinite(channel) || std::trunc(channel) != channel || channel < 0 ||
                channel > 9007199254740991.0 || !std::isfinite(count) ||
                std::trunc(count) != count || count < 0 || count > 8192)
                runtimeError(instruction, "invalid channel or byte count (maximum is 8192)");
            Value value(channels_->readBytes(session_id_,
                resolveChannel(static_cast<runtime::ChannelId>(channel)),
                static_cast<std::size_t>(count)));
            if (instruction.extra().targetVariable.empty() || instruction.extra().targetVariable.back() != '$')
                runtimeError(instruction, "binary IN target must be a string variable");
            if (auto* scope = scopeFrame(callFrames); scope && scope->locals.count(instruction.extra().targetVariable.get()))
                scope->locals[instruction.extra().targetVariable.get()] = std::move(value);
            else variables_[instruction.extra().targetVariable.get()] = std::move(value);
            break;
        }
        case Op::ChannelWrite: {
            if (!channels_) throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                        "channel service unavailable");
            const StackEntry entry = popEntry();
            const auto* bytes = std::get_if<std::string>(&entry);
            if (!bytes) runtimeError(instruction, "string byte buffer required");
            const double count = numeric(pop(), instruction);
            const double channel = numeric(pop(), instruction);
            if (!std::isfinite(channel) || std::trunc(channel) != channel || channel < 0 ||
                channel > 9007199254740991.0 || !std::isfinite(count) ||
                std::trunc(count) != count || count < 0 || count > 8192 ||
                count > static_cast<double>(bytes->size()))
                runtimeError(instruction, "invalid channel or byte count");
            channels_->writeBytes(session_id_, resolveChannel(static_cast<runtime::ChannelId>(channel)),
                                  std::string_view(*bytes).substr(0, static_cast<std::size_t>(count)));
            break;
        }
        case Op::Pause: {
            const double delay = numeric(pop(), instruction);
            constexpr double maximumDelay =
                static_cast<double>(std::numeric_limits<std::uint32_t>::max());
            if (!std::isfinite(delay) || delay < 0 || delay > maximumDelay)
                runtimeError(instruction,
                    "PAUSE delay must be between 0 and 4294967295 milliseconds");
            requestedPauseDurationMs_ = static_cast<std::uint32_t>(std::ceil(delay));
            state.pauseUntil = std::chrono::steady_clock::now() +
                std::chrono::milliseconds(requestedPauseDurationMs_);
            return ExecutionStatus::WaitingTime;
        }
        case Op::Beep: {
            if (!music_)
                throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                            "audio service unavailable");
            runtime::ToneWaveform waveform = runtime::ToneWaveform::Square;
            if (instruction.argCount() == 3) waveform = waveformArgument(pop(), instruction);
            const double pitch = numeric(pop(), instruction);
            const double duration = numeric(pop(), instruction);
            if (!std::isfinite(duration) || std::trunc(duration) != duration ||
                duration < 1 || duration > 600000)
                runtimeError(instruction,
                    "BEEP duration must be an integer from 1 through 600000 milliseconds");
            if (!std::isfinite(pitch) || std::trunc(pitch) != pitch ||
                pitch < 20 || pitch > 10000)
                runtimeError(instruction, "BEEP pitch must be an integer from 20 through 10000 Hz");
            music_->beep(task_id_ != 0 ? task_id_ : session_id_,
                         static_cast<std::uint32_t>(duration),
                         static_cast<std::uint32_t>(pitch), waveform);
            // Only this session waits for the tone; the scheduler keeps running.
            requestedPauseDurationMs_ = static_cast<std::uint32_t>(duration);
            state.pauseUntil = std::chrono::steady_clock::now() +
                std::chrono::milliseconds(requestedPauseDurationMs_);
            return ExecutionStatus::WaitingTime;
        }
        case Op::Volume: {
            if (!music_)
                throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                            "audio service unavailable");
            const double level = numeric(pop(), instruction);
            if (!std::isfinite(level) || std::trunc(level) != level || level < 0 || level > 255)
                runtimeError(instruction, "VOLUME must be an integer from 0 through 255");
            music_->setVolume(static_cast<std::uint8_t>(level));
            break;
        }
        case Op::Input: {
            std::string prompt;
            runtime::ChannelId promptChannel = instruction.expectsValue ?
                static_cast<runtime::ChannelId>(instruction.target) : 1;
            runtime::ChannelId inputChannel = 0;
            std::optional<double> inputChannelExpression;
            std::optional<Value> promptExpression;
            std::optional<double> promptChannelExpression;
            if (instruction.channelArgument) {
                const double channel = numeric(pop(), instruction);
                inputChannelExpression = channel;
                if (!std::isfinite(channel) || std::trunc(channel) != channel || channel < 0 ||
                    channel > 9007199254740991.0)
                    runtimeError(instruction, "invalid INPUT channel");
                inputChannel = static_cast<runtime::ChannelId>(channel);
            }
            if (instruction.expectsValue) {
                const Value value = pop();
                promptExpression = value;
                const auto* text = std::get_if<std::string>(&value);
                if (!text) runtimeError(instruction, "INPUT prompt must be a string");
                prompt = *text;
            }
            if (instruction.clearTarget) {
                const double channel = numeric(pop(), instruction);
                promptChannelExpression = channel;
                if (!std::isfinite(channel) || std::trunc(channel) != channel || channel < 0 ||
                    channel > 9007199254740991.0)
                    runtimeError(instruction, "invalid prompt channel");
                promptChannel = static_cast<runtime::ChannelId>(channel);
            }
            inputChannel = resolveChannel(inputChannel);
            if (inputChannel == 0 && graphics_)
                graphics_->resetUpdateState(session_id_);
            if (instruction.expectsValue) {
                state.printChannel = resolveChannel(promptChannel);
                writePrintText(prompt, instruction);
            }
            if (inputChannel == 0) {
                if (!ui_) throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                                       "keyboard input service unavailable");
                state.pendingInputVariable = instruction.name;
                state.pendingUiKind = ui::RequestKind::Input;
                state.pendingUiRequest = ui_->beginInput(session_id_, {});
                return ExecutionStatus::Suspended;
            }
            if (inputChannel == 1)
                runtimeError(instruction, "selected channel does not support input");
            if (!channels_)
                throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                            "channel service unavailable");
            const auto line = channels_->readLine(session_id_, inputChannel);
            if (!line && channels_->isHardwareChannel(session_id_, inputChannel)) {
                state.pendingChannelRead = inputChannel;
                // The next scheduler slice retries this instruction. Restore
                // its already-evaluated operands because the program counter
                // only rewinds past the instruction, not its expressions.
                if (instruction.clearTarget)
                    stack.emplace_back(*promptChannelExpression);
                if (instruction.expectsValue) {
                    const Value& value = *promptExpression;
                    if (const auto* number = std::get_if<double>(&value))
                        stack.emplace_back(*number);
                    else
                        stack.emplace_back(std::get<std::string>(value));
                }
                if (instruction.channelArgument)
                    stack.emplace_back(*inputChannelExpression);
                --pc;
                return ExecutionStatus::WaitingChannel;
            }
            state.pendingChannelRead.reset();
            if (!line) runtimeError(instruction, "end of file during INPUT");
            if (instruction.extra().inputVariables.size() <= 1) {
                const std::string& target = instruction.extra().inputVariables.empty() ?
                    instruction.name.str() : instruction.extra().inputVariables[0];
                storeInputValue(target, *line, instruction);
            } else {
                const auto fields = splitInputRecord(*line);
                if (fields.size() != instruction.extra().inputVariables.size())
                    runtimeError(instruction, "INPUT field count does not match destinations");
                for (std::size_t index = 0; index < fields.size(); ++index)
                    storeInputValue(instruction.extra().inputVariables[index], fields[index], instruction);
            }
            break;
        }
        case Op::MusicPlay: {
            if (!music_)
                throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                            "music service unavailable");
            auto load = std::move(state.pendingMusicLoad);
            if (!load) {
                const Value pathValue = pop();
                const auto* path = std::get_if<std::string>(&pathValue);
                if (!path) runtimeError(instruction, "MUSIC PLAY requires a string path");
                load = music_->beginPlay(task_id_ != 0 ? task_id_ : session_id_, *path);
            }
            if (load && !load->step()) {
                state.pendingMusicLoad = std::move(load);
                --pc;
                return ExecutionStatus::Yielded;
            }
            break;
        }
        case Op::MusicWav: {
            if (!music_)
                throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                            "music service unavailable");
            const Value pathValue = pop();
            const auto* path = std::get_if<std::string>(&pathValue);
            if (!path) runtimeError(instruction, "MUSIC WAV requires a string path");
            music_->playWav(task_id_ != 0 ? task_id_ : session_id_, *path);
            break;
        }
        case Op::MusicTest: {
            if (!music_)
                throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                            "music service unavailable");
            music_->testTone(task_id_ != 0 ? task_id_ : session_id_);
            break;
        }
        case Op::MusicStop:
        case Op::MusicPause:
        case Op::MusicResume: {
            if (!music_)
                throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                            "music service unavailable");
            const runtime::MusicSessionId owner = task_id_ != 0 ? task_id_ : session_id_;
            if (instruction.op == Op::MusicStop) music_->stop(owner);
            else if (instruction.op == Op::MusicPause) music_->pause(owner);
            else music_->resume(owner);
            break;
        }
        case Op::MusicStatus: {
            if (!music_)
                throw runtime::ServiceError(runtime::ServiceErrorCode::Unavailable,
                                            "music service unavailable");
            const char* state = "STOPPED";
            if (music_->state() == runtime::MusicPlaybackState::Playing) state = "PLAYING";
            else if (music_->state() == runtime::MusicPlaybackState::Paused) state = "PAUSED";
            writePrintText(std::string("MUSIC ") + state + "\n", instruction);
            break;
        }
        }
    }
    return ExecutionStatus::Completed;
}

bool Interpreter::debugAttach() noexcept {
    debuggerAttached_ = true;
    if (execution_) {
        execution_->debuggerAttached = true;
        execution_->debugPaused = true;
    } else {
        debugPauseRequested_ = true;
    }
    return true;
}

bool Interpreter::debugSetBreakpoint(int line, bool enabled) {
    if (line < 1 || line > 32767) return false;
    if (!execution_) {
        auto found = std::find_if(pendingBreakpoints_.begin(), pendingBreakpoints_.end(),
            [line](const auto& item) { return item.first == line; });
        if (found == pendingBreakpoints_.end()) pendingBreakpoints_.emplace_back(line, enabled);
        else found->second = enabled;
        if (enabled) debugPauseRequested_ = false;
        return true;
    }
    const bool numbered = hasNumberedStatements(execution_->code);
    bool matched = false;
    for (std::size_t address = 0; address < execution_->code.instructionCount(); ++address) {
        const Instruction& instruction = execution_->code.instructionAt(address);
        if (!instruction.statementStart ||
            (numbered ? instruction.basicLine != line : instruction.line != line)) continue;
        matched = true;
        if (enabled) execution_->breakpoints.insert(address);
        else execution_->breakpoints.erase(address);
        break;
    }
    return matched;
}

bool Interpreter::debugResume(runtime::DebugResumeMode mode) {
    if (!execution_ || !execution_->debuggerAttached || !execution_->debugPaused)
        return false;
    execution_->debugPaused = false;
    debugPauseRequested_ = false;
    execution_->debugMode = mode;
    execution_->stepCallDepth = execution_->callFrames.size();
    execution_->stepStarted = false;
    execution_->skipBreakpointAddress = execution_->pc;
    return true;
}

bool Interpreter::debugPause() noexcept {
    if (!execution_ || !debuggerAttached_) return false;
    execution_->debugPaused = true;
    return true;
}

void Interpreter::debugSetDiagnostics(bool enabled, bool trace) noexcept {
    diagnosticsEnabled_ = enabled;
    traceEnabled_ = enabled && trace;
    if (execution_) {
        execution_->diagnosticsEnabled = diagnosticsEnabled_;
        execution_->traceEnabled = traceEnabled_;
    }
}

void Interpreter::debugResetDiagnostics() noexcept {
    if (!execution_) return;
    execution_->bytecodes = 0;
    execution_->procedureCalls = 0;
    execution_->ifTrue = 0;
    execution_->ifFalse = 0;
    execution_->trace.clear();
}

bool Interpreter::waitingForKey() const noexcept { return execution_ && execution_->pendingKey.has_value(); }

bool Interpreter::channelReadReady() const {
    if (execution_ && execution_->pendingKey) {
        auto& pending = *execution_->pendingKey;
        try {
            auto input = ui_ ? ui_->keyInput() : nullptr;
            if (!input) return true;
            if (!pending.ready) pending.ready = input->poll(session_id_);
            return pending.ready || (pending.deadline && std::chrono::steady_clock::now() >= *pending.deadline);
        } catch (...) { return true; }
    }
    if (!execution_ || !execution_->pendingChannelRead || !channels_) return false;
    try {
        return channels_->lineAvailable(session_id_, *execution_->pendingChannelRead);
    } catch (...) {
        return true;
    }
}

std::optional<runtime::DebugSnapshot> Interpreter::debugInspect() const {
    if (!debuggerAttached_) return std::nullopt;
    runtime::DebugSnapshot result;
    result.attached = true;
    result.paused = execution_ && execution_->debugPaused;
    for (const auto& [name, value] : variables_) result.globals.emplace(name, value);
    if (!execution_) return result;
    const detail::VMExecutionState& state = *execution_;
    result.bytecodes = state.bytecodes;
    result.userCalls = state.procedureCalls;
    result.ifTrue = state.ifTrue;
    result.ifFalse = state.ifFalse;
    result.trace = state.trace;
    if (memory_) result.freeMemory = memory_->freeBytes();
    const std::size_t address = std::min(state.pc, state.code.instructionCount());
    result.location.instruction = address;
    if (!state.callFrames.empty())
        result.location.procedure = state.callFrames.back().name;
    if (address < state.code.instructionCount()) {
        const detail::Instruction& at = state.code.instructionAt(address);
        result.location.sourceLine = at.line;
        result.location.column = at.column;
        result.location.basicLine = at.basicLine;
    } else if (address != 0 && address <= state.code.instructionCount()) {
        const detail::Instruction& at = state.code.instructionAt(address - 1);
        result.location.sourceLine = at.line;
        result.location.column = at.column;
        result.location.basicLine = at.basicLine;
    }
    for (const auto& frame : state.callFrames) {
        runtime::DebugFrameInfo view;
        view.name = frame.name;
        view.function = frame.function;
        for (const auto& [name, value] : frame.locals) view.locals.emplace(name, value);
        for (const auto& [localName, arrayName] : frame.arrayAliases) {
            const auto array = state.arrays.find(arrayName);
            if (array == state.arrays.end()) continue;
            if (const ArrayView* window = frame.viewOf(localName))
                view.arrays.emplace_back(localName, std::vector<std::size_t>{window->length});
            else
                view.arrays.emplace_back(localName, array->second.lengths);
        }
        if (frame.returnAddress > 0 && frame.returnAddress <= state.code.instructionCount()) {
            view.returnLocation.instruction = frame.callInstruction;
            view.returnLocation.sourceLine = frame.callSourceLine;
            view.returnLocation.column = frame.callSourceColumn;
            view.returnLocation.basicLine = frame.callBasicLine;
            view.returnLocation.procedure = frame.name;
        }
        result.frames.push_back(std::move(view));
    }
    for (const auto& [name, array] : state.arrays)
        if (name.empty() || name.front() != '#') result.arrays.emplace_back(name, array.lengths);
    for (const std::string& expression : debugWatches_) {
        runtime::DebugWatchInfo watch;
        watch.expression = expression;
        try {
            watch.value = debugEvaluate(expression);
            if (!watch.value) watch.error = "task is not paused";
        } catch (const std::exception& error) {
            watch.error = error.what();
        }
        result.watches.push_back(std::move(watch));
    }
    for (std::size_t address : state.breakpoints) {
        if (address >= state.code.instructionCount()) continue;
        const auto& at = state.code.instructionAt(address);
        runtime::DebugBreakpointInfo breakpoint;
        breakpoint.requestedLine = at.basicLine != 0 ? at.basicLine : at.line;
        breakpoint.location = runtime::DebugLocation{address, at.line, at.column,
                                                       at.basicLine, {}};
        result.breakpoints.push_back(std::move(breakpoint));
    }
    return result;
}

std::vector<runtime::DebugBreakpointInfo> Interpreter::debugBreakpoints() const {
    std::vector<runtime::DebugBreakpointInfo> result;
    if (!execution_) {
        result.reserve(pendingBreakpoints_.size());
        for (const auto& [line, enabled] : pendingBreakpoints_)
            result.push_back({line, enabled, std::nullopt});
        return result;
    }
    result.reserve(execution_->breakpoints.size());
    for (std::size_t address : execution_->breakpoints) {
        if (address >= execution_->code.instructionCount()) continue;
        const auto& at = execution_->code.instructionAt(address);
        result.push_back({at.basicLine != 0 ? at.basicLine : at.line, true,
                          runtime::DebugLocation{address, at.line, at.column,
                                                at.basicLine, {}}});
    }
    return result;
}

std::optional<runtime::DebugValue> Interpreter::debugEvaluate(
    const std::string& expression) const {
    if (!execution_ || !execution_->debuggerAttached || !execution_->debugPaused)
        return std::nullopt;
    const auto code = detail::compileExpression(expression, execution_->code);
    std::vector<runtime::DebugValue> values;
    const auto popValue = [&]() -> runtime::DebugValue {
        if (values.empty()) throw std::runtime_error("debug EVAL stack underflow");
        auto value = std::move(values.back());
        values.pop_back();
        return value;
    };
    const auto number = [](const runtime::DebugValue& value) {
        const auto* result = std::get_if<double>(&value);
        if (!result) throw std::runtime_error("debug EVAL requires a numeric value");
        return *result;
    };
    const std::vector<detail::Instruction> program(code.begin(), code.end());
    for (std::size_t pc = 0; pc < program.size();) {
        const detail::Instruction& instruction = program[pc++];
        using detail::Op;
        switch (instruction.op) {
        case Op::AndJump: case Op::OrJump: {
            const bool decided = (number(popValue()) != 0) == (instruction.op == Op::OrJump);
            if (decided) {
                values.emplace_back(instruction.op == Op::OrJump ? 1.0 : 0.0);
                pc = instruction.target;
            }
            break;
        }
        case Op::Truth: values.emplace_back(number(popValue()) != 0 ? 1.0 : 0.0); break;
        case Op::Push:
            if (!instruction.textLiteral) {
                const double literal = instruction.literal();
                const double rounded = execution_->code.numericPrecision ==
                    detail::NumericPrecision::Single ?
                    static_cast<double>(static_cast<float>(literal)) : literal;
                values.emplace_back(rounded);
            } else values.push_back(Value{instruction.name.str()});
            break;
        case Op::Load: {
            bool found = false;
            for (auto frame = execution_->callFrames.rbegin();
                 frame != execution_->callFrames.rend(); ++frame) {
                if (frame->dynamicEvaluation) continue;
                const auto local = frame->locals.find(instruction.name);
                if (local != frame->locals.end()) {
                    values.push_back(local->second);
                    found = true;
                    break;
                }
            }
            if (!found) {
                const auto global = variables_.find(instruction.name);
                if (global != variables_.end()) values.push_back(global->second);
                else {
                    const auto constant = execution_->code.constants.find(instruction.name);
                    if (constant == execution_->code.constants.end())
                        throw std::runtime_error("unknown variable in debug EVAL: " + instruction.name);
                    values.push_back(constant->second);
                }
            }
            break;
        }
        case Op::ArrayGet: {
            std::string name = instruction.name;
            const ArrayView* window = nullptr;
            for (auto frame = execution_->callFrames.rbegin();
                 frame != execution_->callFrames.rend(); ++frame) {
                const auto alias = frame->arrayAliases.find(name);
                if (alias != frame->arrayAliases.end()) {
                    window = frame->viewOf(name);
                    name = alias->second;
                    break;
                }
            }
            const auto array = execution_->arrays.find(name);
            if (array == execution_->arrays.end())
                throw std::runtime_error("array is not available in debug EVAL");
            std::size_t offset = window ? window->offset : 0, stride = 1;
            std::vector<std::size_t> indexes(instruction.rank);
            for (std::size_t i = instruction.rank; i-- > 0;) {
                const double index = number(popValue());
                if (!std::isfinite(index) || std::trunc(index) != index || index < 0 ||
                    index >= static_cast<double>(window ? window->length : array->second.lengths.at(i)))
                    throw std::runtime_error("debug EVAL array index out of bounds");
                indexes[i] = static_cast<std::size_t>(index);
            }
            for (std::size_t i = instruction.rank; i-- > 0;) {
                offset += indexes[i] * stride;
                stride *= array->second.lengths[i];
            }
            values.push_back(array->second.get(offset));
            break;
        }
        case Op::Negate: values.emplace_back(-number(popValue())); break;
        case Op::Not: values.emplace_back(number(popValue()) == 0 ? 1.0 : 0.0); break;
        case Op::Concat: {
            const auto right = popValue();
            const auto left = popValue();
            if (!std::holds_alternative<std::string>(left) || !std::holds_alternative<std::string>(right))
                throw std::runtime_error("debug EVAL type mismatch");
            values.emplace_back(std::get<std::string>(left) + std::get<std::string>(right));
            break;
        }
        case Op::Add: case Op::Subtract: case Op::Multiply: case Op::Divide:
        case Op::IntegerDivide: case Op::Modulo: case Op::Power:
        case Op::Equal: case Op::NotEqual: case Op::Less: case Op::LessEqual:
        case Op::Greater: case Op::GreaterEqual: case Op::And: case Op::Or: case Op::Xor: {
            const auto right = popValue();
            const auto left = popValue();
            if (instruction.op == Op::Add && std::holds_alternative<std::string>(left) &&
                std::holds_alternative<std::string>(right)) {
                values.emplace_back(std::get<std::string>(left) + std::get<std::string>(right));
                break;
            }
            if (instruction.op == Op::Equal || instruction.op == Op::NotEqual) {
                if (left.index() != right.index()) throw std::runtime_error("debug EVAL type mismatch");
                bool equal = left == right;
                values.emplace_back((instruction.op == Op::Equal ? equal : !equal) ? 1.0 : 0.0);
                break;
            }
            if (instruction.op == Op::Less || instruction.op == Op::LessEqual ||
                instruction.op == Op::Greater || instruction.op == Op::GreaterEqual) {
                if (std::holds_alternative<std::string>(left) ||
                    std::holds_alternative<std::string>(right))
                    throw std::runtime_error("debug EVAL relational comparison requires numbers");
                const double a = number(left), b = number(right);
                const bool result = instruction.op == Op::Less ? a < b :
                    instruction.op == Op::LessEqual ? a <= b :
                    instruction.op == Op::Greater ? a > b : a >= b;
                values.emplace_back(result ? 1.0 : 0.0);
                break;
            }
            const double a = number(left), b = number(right);
            if (instruction.op == Op::Power && a == 0 && b < 0)
                throw std::runtime_error("debug EVAL division by zero");
            if (instruction.op == Op::Power && a < 0 && std::trunc(b) != b)
                throw std::runtime_error("debug EVAL invalid exponent");
            double result = 0;
            switch (instruction.op) {
            case Op::Add: result = a + b; break;
            case Op::Subtract: result = a - b; break;
            case Op::Multiply: result = a * b; break;
            case Op::Divide: if (b == 0) throw std::runtime_error("debug EVAL division by zero"); result = a / b; break;
            case Op::IntegerDivide: case Op::Modulo: {
                if (b == 0) throw std::runtime_error("debug EVAL division by zero");
                if (std::trunc(a) != a || std::trunc(b) != b ||
                    a < static_cast<double>(std::numeric_limits<std::int32_t>::min()) ||
                    a > static_cast<double>(std::numeric_limits<std::int32_t>::max()) ||
                    b < static_cast<double>(std::numeric_limits<std::int32_t>::min()) ||
                    b > static_cast<double>(std::numeric_limits<std::int32_t>::max()))
                    throw std::runtime_error("debug EVAL integer operation requires Int32 operands");
                const auto lhs = static_cast<std::int64_t>(a);
                const auto rhs = static_cast<std::int64_t>(b);
                std::int64_t quotient = lhs / rhs;
                std::int64_t remainder = lhs % rhs;
                if (remainder != 0 && ((lhs < 0) != (rhs < 0))) {
                    --quotient;
                    remainder += rhs;
                }
                if (instruction.op == Op::IntegerDivide) {
                    if (quotient < std::numeric_limits<std::int32_t>::min() ||
                        quotient > std::numeric_limits<std::int32_t>::max())
                        throw std::runtime_error("debug EVAL integer result out of range");
                    result = static_cast<double>(quotient);
                } else result = static_cast<double>(remainder);
                break;
            }
            case Op::Power: result = std::pow(a, b); break;
            case Op::And: result = (a != 0 && b != 0) ? 1 : 0; break;
            case Op::Or: result = (a != 0 || b != 0) ? 1 : 0; break;
            case Op::Xor: result = ((a != 0) != (b != 0)) ? 1 : 0; break;
            default: break;
            }
            if (!std::isfinite(result)) throw std::runtime_error("debug EVAL numeric overflow");
            if (execution_->code.numericPrecision == detail::NumericPrecision::Single &&
                instruction.op != Op::IntegerDivide && instruction.op != Op::Modulo)
                result = static_cast<double>(static_cast<float>(result));
            values.emplace_back(result);
            break;
        }
        default:
            throw std::runtime_error("debug EVAL only permits literals, reads, and pure operators");
        }
    }
    if (values.size() != 1) throw std::runtime_error("debug EVAL did not produce one value");
    return values.back();
}

bool Interpreter::debugAddWatch(std::string expression) {
    if (!execution_ || !execution_->debugPaused || expression.empty()) return false;
    (void)debugEvaluate(expression);
    if (std::find(debugWatches_.begin(), debugWatches_.end(), expression) == debugWatches_.end())
        debugWatches_.push_back(std::move(expression));
    return true;
}

bool Interpreter::debugRemoveWatch(const std::string& expression) {
    const auto found = std::find(debugWatches_.begin(), debugWatches_.end(), expression);
    if (found == debugWatches_.end()) return false;
    debugWatches_.erase(found);
    return true;
}


} // namespace ql32
