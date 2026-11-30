#pragma once

#include "../language/bytecode.hpp"
#include "ql32/ui/service.hpp"
#include "ql32/runtime/music.hpp"

#include <array>
#include <map>
#include <memory>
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
// Frames hold a handful of locals: a flat vector with linear search avoids
// hashing and per-entry heap nodes on every call.
class FrameLocals {
public:
    using Entry = std::pair<std::string, Value>;
    using iterator = std::vector<Entry>::iterator;
    using const_iterator = std::vector<Entry>::const_iterator;
    iterator find(const std::string& name) {
        for (auto it = items_.begin(); it != items_.end(); ++it)
            if (it->first == name) return it;
        return items_.end();
    }
    const_iterator find(const std::string& name) const {
        for (auto it = items_.begin(); it != items_.end(); ++it)
            if (it->first == name) return it;
        return items_.end();
    }
    std::size_t count(const std::string& name) const { return find(name) != items_.end() ? 1 : 0; }
    Value& operator[](const std::string& name) {
        const auto it = find(name);
        if (it != items_.end()) return it->second;
        items_.emplace_back(name, Value{});
        return items_.back().second;
    }
    void reserve(std::size_t count) { items_.reserve(count); }
    iterator begin() { return items_.begin(); }
    iterator end() { return items_.end(); }
    const_iterator begin() const { return items_.begin(); }
    const_iterator end() const { return items_.end(); }
private:
    std::vector<Entry> items_;
};
// A one-dimensional window onto a dimensioned array: element i of the view is
// element offset + i of the underlying array.
struct ArrayView {
    std::size_t offset = 0;
    std::size_t length = 0;
};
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
    bool dynamicStatements = false;
    bool dataRead = false;
    std::size_t dynamicCodeStart = 0;
    std::string dataReadTarget;
    std::size_t dataReadRank = 0;
    std::vector<double> dataReadIndices;
    FrameLocals locals;
    std::unordered_map<std::string, std::string> arrayAliases;
    // Rare, so held behind a pointer to keep RuntimeFrame small.
    std::unique_ptr<std::unordered_map<std::string, ArrayView>> arrayViews;
    std::vector<RefBinding> refBindings;
    std::vector<std::string> localArrays;
    const ArrayView* viewOf(const std::string& name) const {
        if (!arrayViews) return nullptr;
        const auto found = arrayViews->find(name);
        return found == arrayViews->end() ? nullptr : &found->second;
    }
};
struct ArrayReference { std::string name; };
struct VariableReference { std::string name; };
using StackEntry = std::variant<double, std::string, ArrayReference, VariableReference>;
// Numeric arrays store 8 B doubles; only string arrays pay for std::string.
struct RuntimeArray {
    std::vector<std::size_t> lengths;
    // `%` arrays hold Int32 (4 B/element); other numeric arrays hold Float64.
    std::vector<double> numbers;
    std::vector<std::int32_t> integers;
    std::vector<std::string> strings;
    bool isString = false;
    bool isInteger = false;
    Value get(std::size_t offset) const {
        if (isString) return Value{strings.at(offset)};
        if (isInteger) return Value{static_cast<double>(integers.at(offset))};
        return Value{numbers.at(offset)};
    }
    void set(std::size_t offset, Value value) {
        if (isString) strings[offset] = std::move(std::get<std::string>(value));
        else if (isInteger) integers[offset] = static_cast<std::int32_t>(std::get<double>(value));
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
    // Windows for PushArrayView entries, keyed by their operand-stack index.
    std::vector<std::pair<std::size_t, ArrayView>> viewArguments;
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
    std::unique_ptr<runtime::MusicLoad> pendingMusicLoad;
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
