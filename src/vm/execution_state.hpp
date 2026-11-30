#pragma once

#include "../language/bytecode.hpp"
#include "ql32/ui/service.hpp"

#include <array>
#include <map>
#include <cstddef>
#include <cstdint>
#include <chrono>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

namespace ql32::detail {

struct ForRange { double start = 0; double end = 0; double step = 1; bool single = false; };
struct ForState { std::size_t callDepth = 0; std::vector<ForRange> ranges; std::size_t item = 0; };
struct RefBinding { std::string parameter; std::string variable; std::size_t frame = static_cast<std::size_t>(-1); };
struct RuntimeFrame {
    std::size_t selectBase = 0;
    std::size_t passedArguments = 0;
    std::size_t returnAddress = 0;
    std::size_t callInstruction = 0;
    int callSourceLine = 0;
    int callSourceColumn = 0;
    int callBasicLine = 0;
    bool function = false;
    std::string name;
    bool dynamicEvaluation = false;
    bool stringifyResult = false;
    bool dataRead = false;
    std::size_t dynamicCodeStart = 0;
    std::string dataReadTarget;
    std::size_t dataReadRank = 0;
    std::vector<double> dataReadIndices;
    std::unordered_map<std::string, Value> locals;
    std::unordered_map<std::string, std::string> arrayAliases;
    std::vector<RefBinding> refBindings;
    std::vector<std::string> localArrays;
};
struct ArrayReference { std::string name; };
struct VariableReference { std::string name; };
using StackEntry = std::variant<double, std::string, ArrayReference, VariableReference>;
// Numeric arrays store 8 B doubles; only string arrays pay for std::string.
struct RuntimeArray {
    std::vector<std::size_t> lengths;
    std::vector<double> numbers;
    std::vector<std::string> strings;
    bool isString = false;
    Value get(std::size_t offset) const {
        return isString ? Value{strings.at(offset)} : Value{numbers.at(offset)};
    }
    void set(std::size_t offset, Value value) {
        if (isString) strings[offset] = std::move(std::get<std::string>(value));
        else numbers[offset] = std::get<double>(value);
    }
};
struct SelectState { double value = 0; bool matched = false; bool isText = false; std::string text; };
struct DialogBuilder {
    std::string title;
    ui::DialogOptions options;
    std::vector<ui::DialogField> fields;
    std::vector<ui::FieldValue> results;
    std::string acceptLabel = "OK";
    std::string cancelLabel = "Cancel";
    bool hasResults = false;
};
struct MenuBuilder {
    std::string title;
    std::vector<ui::MenuItem> items;
    std::uint32_t selectedCommand = 0;
    bool hasResult = false;
};

struct TrapRecord {
    std::size_t stackDepth, callDepth, selectDepth, codeSize, continuation;
    runtime::ChannelId printChannel;
    std::size_t printColumn;
};
struct TrapState {
    std::array<TrapRecord, 8> records{};
    std::size_t count = 0;
};
struct PendingKey {
    std::optional<std::chrono::steady_clock::time_point> deadline;
    std::optional<std::int32_t> ready;
    bool text = false;
};
struct VMExecutionState {
    // Reused by graphics statements so a drawing loop does not allocate.
    std::vector<StackEntry> graphicsArgumentScratch;
    std::optional<PendingKey> pendingKey;
    bool interactiveSubmission = false;
    std::unique_ptr<TrapState> traps;
    std::size_t sliceInstructions = 0;
    InstructionSequence code;
    std::vector<StackEntry> stack;
    std::map<std::pair<std::size_t, std::size_t>, ForState> forStates;
    std::vector<RuntimeFrame> callFrames;
    std::unordered_map<std::string, RuntimeArray> arrays;
    std::vector<SelectState> selectStates;
    std::size_t pc = 0;
    std::size_t dataPointer = 0;
    std::optional<std::chrono::steady_clock::time_point> pauseUntil;
    std::uint64_t printChannel = 1;
    std::size_t printChannelColumn = 0;
    std::unordered_map<runtime::ChannelId, std::size_t> routedColumns;
    std::optional<runtime::ChannelId> printBatchChannel;
    std::optional<ui::RequestId> pendingUiRequest;
    std::optional<runtime::ChannelId> pendingChannelRead;
    ui::RequestKind pendingUiKind = ui::RequestKind::Alert;
    std::uint64_t pendingUiBuilderHandle = 0;
    std::string pendingInputVariable;
    bool debuggerAttached = false;
    bool debugPaused = false;
    runtime::DebugResumeMode debugMode = runtime::DebugResumeMode::Continue;
    std::set<std::size_t> breakpoints;
    std::size_t skipBreakpointAddress = static_cast<std::size_t>(-1);
    std::size_t stepCallDepth = 0;
    bool stepStarted = false;
    bool diagnosticsEnabled = false;
    bool traceEnabled = false;
    std::uint64_t bytecodes = 0;
    std::uint64_t procedureCalls = 0;
    std::uint64_t ifTrue = 0;
    std::uint64_t ifFalse = 0;
    std::vector<std::string> trace;
};

struct UISessionState {
    std::uint64_t nextUiBuilderHandle = 1;
    std::unordered_map<std::uint64_t, DialogBuilder> dialogs;
    std::unordered_map<std::uint64_t, MenuBuilder> menus;
};

} // namespace ql32::detail
