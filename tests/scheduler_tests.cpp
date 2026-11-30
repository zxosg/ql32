#include "ql32/version.hpp"
#include "ql32/vm/scheduler.hpp"
#include "ql32/vm/tick_batch.hpp"
#include "ql32/runtime/debugbar.hpp"
#include "ql32/ui/service.hpp"
#include "ql32/graphics/windowed_service.hpp"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

class ProgramStorage final : public ql32::runtime::StorageService {
public:
    std::string readText(const std::string& path) override {
        const auto found = files.find(path);
        if (found == files.end())
            throw ql32::runtime::ServiceError(ql32::runtime::ServiceErrorCode::NotFound,
                                              "test file not found");
        return found->second;
    }
    void writeText(const std::string& path, const std::string& contents) override {
        requireVolume(path);
        if (path.rfind("SDC:", 0) == 0 && contents.size() > sdcFree)
            throw ql32::runtime::ServiceError(ql32::runtime::ServiceErrorCode::Unavailable, "card full");
        if (sdcWriteProtected && path.rfind("SDC:", 0) == 0)
            throw ql32::runtime::ServiceError(ql32::runtime::ServiceErrorCode::Unavailable,
                                              "write protected");
        if (failWrites && path.rfind("FFS:.q32-run", 0) == 0)
            throw ql32::runtime::ServiceError(ql32::runtime::ServiceErrorCode::Unavailable,
                                              "test write failure");
        files[path] = contents;
    }
    std::vector<ql32::runtime::FileEntry> list(const std::string&) override {
        return {};
    }
    bool exists(const std::string& path) override {
        requireVolume(path);
        return files.count(path) != 0;
    }
    ql32::runtime::StorageSpace space(const std::string& path) override {
        requireVolume(path);
        ql32::runtime::StorageSpace result;
        result.known = true;
        result.free = path.rfind("SDC:", 0) == 0 ? sdcFree : (1u << 20);
        return result;
    }
    void requireVolume(const std::string& path) const {
        if (!sdcPresent && path.rfind("SDC:", 0) == 0)
            throw ql32::runtime::ServiceError(ql32::runtime::ServiceErrorCode::Unavailable, "no card");
    }
    std::uintmax_t size(const std::string& path) override { return files.at(path).size(); }
    void rename(const std::string& path, const std::string& newPath) override {
        files[newPath] = std::move(files.at(path));
        files.erase(path);
    }
    void remove(const std::string& path) override { files.erase(path); }
    std::unique_ptr<ql32::runtime::StorageReadHandle> openRead(const std::string& path) override {
        requireVolume(path);
        if (!allowOpenRead) return StorageService::openRead(path);
        return std::make_unique<ql32::runtime::MemoryStorageReadHandle>(files.at(path));
    }

    bool allowOpenRead = true;
    bool failWrites = false;
    bool sdcPresent = true;
    bool sdcWriteProtected = false;
    std::uint64_t sdcFree = 1u << 30;
    std::unordered_map<std::string, std::string> files;
};

class CapturingChannelService final : public ql32::runtime::ChannelService {
public:
    ql32::runtime::ChannelId open(ql32::runtime::SessionId,
                                  const std::string&,
                                  ql32::runtime::ChannelMode) override {
        return 2;
    }
    ql32::runtime::ChannelId openDevice(
        ql32::runtime::SessionId, ql32::runtime::ChannelDevice,
        const std::vector<std::string>&) override {
        return 2;
    }
    std::optional<std::string> readLine(ql32::runtime::SessionId,
                                        ql32::runtime::ChannelId) override {
        return std::nullopt;
    }
    std::string readBytes(ql32::runtime::SessionId, ql32::runtime::ChannelId,
                          std::size_t) override {
        return {};
    }
    void writeBytes(ql32::runtime::SessionId, ql32::runtime::ChannelId,
                    std::string_view) override {}
    void seek(ql32::runtime::SessionId, ql32::runtime::ChannelId,
              std::uint64_t) override {}
    bool atEnd(ql32::runtime::SessionId, ql32::runtime::ChannelId) override {
        return true;
    }
    void write(ql32::runtime::SessionId, ql32::runtime::ChannelId channel,
               const std::string& text) override {
        lastChannel = channel;
        lastText = text;
    }
    void close(ql32::runtime::SessionId, ql32::runtime::ChannelId) override {}
    void closeSession(ql32::runtime::SessionId) override {}
    std::vector<ql32::runtime::ChannelInfo> listOpen(
        ql32::runtime::SessionId) override {
        return {{2, ql32::runtime::ChannelType::Null}};
    }

    ql32::runtime::ChannelId lastChannel = 0;
    std::string lastText;
};

class CapturingGraphicsService final : public ql32::graphics::Service {
public:
    void setInk(ql32::graphics::SessionId, ql32::graphics::ColorIndex color) override {
        inkTrace += '[' + std::to_string(color) + ']';
    }
    void setPaper(ql32::graphics::SessionId, ql32::graphics::ColorIndex) override {}
    void line(ql32::graphics::SessionId, ql32::graphics::Point,
              ql32::graphics::Point) override {}
    void rectangle(ql32::graphics::SessionId, ql32::graphics::Point,
                   std::int32_t, std::int32_t) override {}
    void circle(ql32::graphics::SessionId, ql32::graphics::Point,
                std::int32_t) override {}
    void text(ql32::graphics::SessionId, ql32::graphics::Point,
              const std::string& value) override {
        writtenText += value;
    }
    void writeText(ql32::graphics::SessionId session,
                   const std::string& value) override {
        lastTextSession = session;
        writtenText += value;
        inkTrace += value;
    }
    void clear(ql32::graphics::SessionId) override {}
    void closeSession(ql32::graphics::SessionId) override { ++closeSessionCount; }
    void setWindowBounds(ql32::graphics::SessionId,
                         ql32::graphics::ChannelId channel,
                         ql32::graphics::Rect bounds) override {
        windowBounds[channel] = bounds;
    }
    void raiseWindows(ql32::graphics::SessionId session) override {
        raisedSessions.push_back(session);
    }
    void setUpdateMode(ql32::graphics::SessionId,
                       ql32::graphics::UpdateMode mode) override {
        updateMode = mode;
        updateModeHistory.push_back(mode);
    }
    void setFrameSkip(ql32::graphics::SessionId, std::uint32_t frames) override {
        frameSkip = frames;
        frameSkipHistory.push_back(frames);
    }
    void update(ql32::graphics::SessionId) override { ++updateCount; }
    ql32::graphics::WindowInfo windowInfo(ql32::graphics::SessionId) override {
        return info;
    }
    ql32::graphics::RgbColor paletteColor(ql32::graphics::SessionId,
                                          std::uint16_t) override {
        return {};
    }

    std::string writtenText;
    std::string inkTrace; // writeText output interleaved with [ink] changes
    ql32::graphics::SessionId lastTextSession = 0;
    ql32::graphics::WindowInfo info{120, 32, 4, 16, 0, 0, 0};
    ql32::graphics::UpdateMode updateMode = ql32::graphics::UpdateMode::Auto;
    std::uint32_t frameSkip = 0;
    std::size_t updateCount = 0;
    std::size_t closeSessionCount = 0;
    std::unordered_map<ql32::graphics::ChannelId, ql32::graphics::Rect> windowBounds;
    std::vector<ql32::graphics::UpdateMode> updateModeHistory;
    std::vector<std::uint32_t> frameSkipHistory;
    std::vector<ql32::graphics::SessionId> raisedSessions;
};

class TestDisplayModes final : public ql32::runtime::DisplayModeService {
public:
    std::vector<ql32::runtime::DisplayMode> availableModes() const override {
        return {{"320x200", 320, 200, 70, 0, 0},
                {"640x480", 640, 480, 60, 1, 0}};
    }
    std::string currentMode() const override { return current; }
    ql32::runtime::DisplayMode setMode(std::string_view name) override {
        std::string key(name);
        std::transform(key.begin(), key.end(), key.begin(), [](unsigned char ch) {
            return static_cast<char>(std::toupper(ch));
        });
        for (const auto& mode : availableModes()) {
            std::string candidate = mode.name;
            std::transform(candidate.begin(), candidate.end(), candidate.begin(),
                [](unsigned char ch) { return static_cast<char>(std::toupper(ch)); });
            if (candidate == key) {
                return setMode(mode.id, currentOptions);
            }
        }
        throw std::invalid_argument("unknown test display mode");
    }
    ql32::runtime::DisplayMode currentDisplayMode() const override {
        for (auto mode : availableModes()) {
            if (mode.name == current) {
                mode.options = currentOptions;
                return mode;
            }
        }
        throw std::invalid_argument("unknown test display mode");
    }
    ql32::runtime::DisplayMode setMode(std::uint32_t id,
                                       std::uint32_t options) override {
        if (options > 1) throw std::invalid_argument("unsupported options");
        for (auto mode : availableModes()) {
            if (mode.id == id) {
                current = mode.name;
                currentOptions = options;
                mode.options = options;
                return mode;
            }
        }
        throw std::invalid_argument("unknown test display mode");
    }
    std::string current = "320x200";
    std::uint32_t currentOptions = 0;
};

class FakeMemory final : public ql32::runtime::MemoryService {
public:
    std::uint64_t freeBytes() const override { return free; }
    std::optional<ql32::runtime::HeapFragmentationInfo> fragmentationInfo() const override {
        return ql32::runtime::HeapFragmentationInfo{largest, 1, 1};
    }
    std::uint64_t free = 100000;
    std::uint64_t largest = 50000;
};

class ModeFramePresenter final : public ql32::graphics::FramePresenter {
public:
    void present(const ql32::graphics::Frame& frame) override {
        lastFrame = frame;
        ++presentCount;
    }
    ql32::graphics::Frame lastFrame;
    std::size_t presentCount = 0;
};

class CountingSystemControl final : public ql32::runtime::SystemControlService {
public:
    void reboot() override { ++rebootCount; }
    int rebootCount = 0;
};

void testRoundRobinSlicesKeepSessionsIndependent() {
    ql32::vm::SessionScheduler scheduler({}, 1);
    std::ostringstream firstOutput;
    std::ostringstream secondOutput;
    const auto first = scheduler.launch(
        "FOR i=1 TO 3: PRINT \"first\";i: NEXT i\n", firstOutput);
    const auto second = scheduler.launch(
        "FOR i=1 TO 3: PRINT \"second\";i: NEXT i\n", secondOutput);

    for (int tick = 0; tick < 100 && scheduler.tick(); ++tick) {}
    const auto firstState = scheduler.task(first);
    const auto secondState = scheduler.task(second);
    require(firstState && firstState->status == ql32::vm::TaskStatus::Completed,
            "first scheduled program did not complete");
    require(secondState && secondState->status == ql32::vm::TaskStatus::Completed,
            "second scheduled program did not complete");
    require(firstOutput.str() == "first1\nfirst2\nfirst3\n",
            "first program state or output was corrupted across slices");
    require(secondOutput.str() == "second1\nsecond2\nsecond3\n",
            "second program state or output was corrupted across slices");
}

void testUiWaitDoesNotBlockOtherSessions() {
    auto ui = std::make_shared<ql32::ui::QueuedService>();
    ql32::vm::Services services;
    services.ui = ui;
    ql32::vm::SessionScheduler scheduler(std::move(services), 32);
    std::ostringstream waitingOutput;
    std::ostringstream readyOutput;
    const auto waiting = scheduler.launch(
        "ALERT \"wait\",\"acknowledge\"\nPRINT \"resumed\"\n", waitingOutput);
    const auto ready = scheduler.launch("PRINT \"other session ran\"\n", readyOutput);

    require(scheduler.tick(), "scheduler did not run waiting UI task");
    require(scheduler.task(waiting)->status == ql32::vm::TaskStatus::WaitingUi,
            "alert did not suspend only its session");
    require(scheduler.tick(), "scheduler did not run second task while UI was pending");
    require(scheduler.task(ready)->status == ql32::vm::TaskStatus::Completed &&
                readyOutput.str() == "other session ran\n",
            "pending UI blocked another session");

    const auto request = ui->takeNextRequest();
    require(request && ui->resolve(request->id, ql32::ui::ResultKind::Acknowledged),
            "test could not acknowledge queued alert");
    require(scheduler.tick(), "scheduler did not resume acknowledged UI task");
    require(scheduler.task(waiting)->status == ql32::vm::TaskStatus::Completed &&
                waitingOutput.str() == "resumed\n",
            "suspended session did not resume after UI acknowledgement");
}

void testListFormatColourSwitchesInkAndRestoresIt() {
    auto graphics = std::make_shared<CapturingGraphicsService>();
    ql32::vm::Services services;
    services.graphics = graphics;
    ql32::vm::SessionScheduler scheduler(std::move(services), 64);
    std::ostringstream output;
    const auto repl = scheduler.launchInteractive(output);
    require(scheduler.submit(repl, "10 PRINT \"a\"\nLIST FORMAT 2\nLIST\n"),
            "REPL rejected LIST FORMAT input");
    for (int tick = 0; tick < 16; ++tick) (void)scheduler.tick();
    require(graphics->inkTrace.find("10 [5]PRINT[7] [6]\"a\"[7]\n") != std::string::npos,
            (std::string("LIST FORMAT 2 did not colour tokens and restore the ink: ") + graphics->inkTrace).c_str());
}

void testOptionalPagerSuspendsOnlyReplAndContinuesTail() {
    auto ui = std::make_shared<ql32::ui::QueuedService>();
    auto graphics = std::make_shared<CapturingGraphicsService>();
    ql32::vm::Services services;
    services.ui = ui;
    services.graphics = graphics;
    ql32::vm::SessionScheduler scheduler(std::move(services), 64);
    std::ostringstream replOutput;
    std::ostringstream workerOutput;
    const auto repl = scheduler.launchInteractive(replOutput);
    const auto worker = scheduler.launch("PRINT \"other session ran\"\n", workerOutput);

    require(scheduler.submit(repl,
                "PAGER ON\nHELP\nPRINT #0,\"after pager\"\n"),
            "REPL did not accept the pager command sequence");
    for (int tick = 0; tick < 8 && scheduler.task(repl)->status !=
         ql32::vm::TaskStatus::WaitingUi; ++tick)
        (void)scheduler.tick();
    require(scheduler.task(repl)->status == ql32::vm::TaskStatus::WaitingUi,
            "PAGER ON did not suspend after filling the output window");
    const auto firstPage = ui->takeNextRequest();
    require(firstPage && firstPage->kind == ql32::ui::RequestKind::Input &&
                firstPage->title == "Enter=Page, L=Line, Q=Quit",
            "pager did not request its next-page input asynchronously");

    for (int tick = 0; tick < 8 && scheduler.task(worker)->status !=
         ql32::vm::TaskStatus::Completed; ++tick)
        (void)scheduler.tick();
    require(scheduler.task(worker)->status == ql32::vm::TaskStatus::Completed &&
                graphics->writtenText.find("other session ran\n") != std::string::npos,
            "a waiting pager blocked another session");

    auto request = firstPage;
    bool useLineStep = true;
    std::size_t pages = 0;
    while (request) {
        require(ui->submitInput(request->id, useLineStep ? "L" : ""),
                "pager input was not accepted");
        useLineStep = false;
        ++pages;
        request.reset();
        for (int tick = 0; tick < 64; ++tick) {
            (void)scheduler.tick();
            request = ui->takeNextRequest();
            if (request || scheduler.task(repl)->status ==
                               ql32::vm::TaskStatus::WaitingInput)
                break;
        }
    }
    for (int tick = 0; tick < 4 && scheduler.task(repl)->status !=
         ql32::vm::TaskStatus::WaitingInput; ++tick)
        (void)scheduler.tick();
    require(pages > 1 && scheduler.task(repl)->status == ql32::vm::TaskStatus::WaitingInput,
            "pager did not finish and return the REPL to input");
    require(graphics->writtenText.find("Shell commands:") != std::string::npos &&
                graphics->writtenText.find("Built-in functions:") != std::string::npos,
            "pager did not emit the complete HELP listing");
    require(replOutput.str() == "after pager\n",
            "commands after the paged listing were not resumed in order");
}

void testInteractiveSessionUsesSlicesAndKeepsReplState() {
    ql32::vm::SessionScheduler scheduler({}, 1);
    std::ostringstream replOutput;
    std::ostringstream otherOutput;
    const auto repl = scheduler.launchInteractive(replOutput);
    const auto other = scheduler.launch("PRINT \"other task\"\n", otherOutput);

    require(scheduler.task(repl)->status == ql32::vm::TaskStatus::WaitingInput,
            "interactive session did not start waiting for input");
    require(scheduler.submit(repl,
                "10 FOR i=1 TO 3: PRINT \"repl\";i: NEXT i\n"),
            "interactive session rejected input while ready");
    require(scheduler.tick(), "scheduler did not run interactive input");
    require(scheduler.task(repl)->status == ql32::vm::TaskStatus::WaitingInput,
            "program line entry did not return to the REPL");
    require(scheduler.submit(repl, "RUN\n"), "interactive session rejected RUN");

    for (int tick = 0; tick < 200 && scheduler.tick(); ++tick) {}
    require(scheduler.task(repl)->status == ql32::vm::TaskStatus::WaitingInput,
            "sliced RUN did not return to the interactive prompt");
    require(scheduler.task(other)->status == ql32::vm::TaskStatus::Completed,
            "finite scheduled task did not run alongside the interactive session");
    require(replOutput.str() == "repl1\nrepl2\nrepl3\n",
            "interactive RUN output was corrupted across scheduler slices");
    require(otherOutput.str() == "other task\n",
            "other scheduled task output was corrupted");

    require(scheduler.submit(repl, "answer=42\n"),
            "interactive session did not accept another REPL statement");
    for (int tick = 0; tick < 20 && scheduler.tick(); ++tick) {}
    require(scheduler.submit(repl, "PRINT answer\n"),
            "interactive session did not retain variables between submissions");
    for (int tick = 0; tick < 20 && scheduler.tick(); ++tick) {}
    require(replOutput.str() == "repl1\nrepl2\nrepl3\n42\n",
            "interactive session lost state between REPL submissions");
}

void testStopContinueReturnsToPromptWithoutSuspendingSession() {
    ql32::vm::SessionScheduler scheduler({}, 8);
    std::ostringstream output;
    const auto repl = scheduler.launchInteractive(output);
    require(scheduler.submit(repl,
                "10 value=7\n20 STOP\n30 PRINT value\n"),
            "interactive session rejected program lines containing STOP");
    for (int tick = 0; tick < 20 && scheduler.tick(); ++tick) {}
    require(scheduler.task(repl)->status == ql32::vm::TaskStatus::WaitingInput,
            "program line entry did not return to the prompt");
    require(scheduler.submit(repl, "RUN\n"), "interactive session rejected RUN");
    for (int tick = 0; tick < 40 && scheduler.tick(); ++tick) {}
    require(scheduler.task(repl)->status == ql32::vm::TaskStatus::WaitingInput &&
                output.str().empty(),
            "STOP did not return to the prompt before the next program statement");
    require(scheduler.submit(repl, "value=11\nCONTINUE\n"),
            "interactive session rejected CONTINUE after a prompt command");
    for (int tick = 0; tick < 40 && scheduler.tick(); ++tick) {}
    require(scheduler.task(repl)->status == ql32::vm::TaskStatus::WaitingInput &&
                output.str() == "11\n",
            "CONTINUE did not resume the stopped BASIC run in the same session");
}

void testEditPrefillIsDeliveredToInteractiveInputHost() {
    ql32::vm::SessionScheduler scheduler({}, 8);
    std::ostringstream output;
    const auto repl = scheduler.launchInteractive(output);
    require(scheduler.submit(repl, "10 PRINT \"before\"\n") && scheduler.tick(),
            "interactive session did not store a line for EDIT");
    require(scheduler.submit(repl, "EDIT 10\n") && scheduler.tick(),
            "interactive session did not accept EDIT");
    const auto edit = scheduler.takePendingLineEdit(repl);
    require(edit && edit->lineNumber == 10 && edit->text == "10 PRINT \"before\"",
            "scheduler did not deliver the selected source line to the input host");
    require(scheduler.task(repl)->status == ql32::vm::TaskStatus::WaitingInput,
            "EDIT did not return the session to its input prompt");
    require(scheduler.submit(repl, "10 PRINT \"after\"\n") && scheduler.tick(),
            "interactive session did not accept the edited line");
    require(scheduler.submit(repl, "LIST\n") && scheduler.tick() &&
                output.str() == "10 PRINT \"after\"\n",
            "edited line did not replace the stored program source");
}

void testRenumberListRangesAndEditNavigation() {
    ql32::vm::SessionScheduler scheduler({}, 8);
    std::ostringstream output;
    const auto repl = scheduler.launchInteractive(output);
    for (const char* line : {"10 GOTO 40\n", "20 DATA 7\n",
                             "30 RESTORE 20\n", "40 PRINT 40\n"}) {
        require(scheduler.submit(repl, line), "REPL rejected a numbered fixture line");
        require(scheduler.tick(), "scheduler did not store a numbered fixture line");
    }
    require(scheduler.submit(repl, "RENUMBER 100, 10\n") && scheduler.tick(),
            "REPL rejected custom RENUMBER");
    require(scheduler.submit(repl, "LIST\n") && scheduler.tick(),
            "REPL rejected LIST after RENUMBER");
    require(output.str() ==
                "100 GOTO 130\n110 DATA 7\n120 RESTORE 110\n130 PRINT 40\n",
            "RENUMBER failed to update line references or changed a numeric literal");
    output.str(""); output.clear();
    require(scheduler.submit(repl, "LIST 110\n") && scheduler.tick() &&
                output.str() == "110 DATA 7\n",
            "LIST line did not select exactly one numbered line");
    output.str(""); output.clear();
    require(scheduler.submit(repl, "LIST 110 TO\n") && scheduler.tick() &&
                output.str() == "110 DATA 7\n120 RESTORE 110\n130 PRINT 40\n",
            "LIST start TO did not list through the end of the program");
    output.str(""); output.clear();
    require(scheduler.submit(repl, "LIST TO 120\n") && scheduler.tick() &&
                output.str() == "100 GOTO 130\n110 DATA 7\n120 RESTORE 110\n",
            "LIST TO end did not list from the beginning through the end line");
    require(scheduler.submit(repl, "EDIT 120\n") && scheduler.tick(),
            "REPL rejected EDIT for line navigation");
    const auto edit = scheduler.takePendingLineEdit(repl);
    require(edit && edit->lineNumber == 120,
            "EDIT did not provide the selected line to the input host");
    const auto previous = scheduler.navigateProgramEdit(repl, 120, -1);
    const auto next = scheduler.navigateProgramEdit(repl, 120, 1);
    require(previous && previous->lineNumber == 110 &&
                previous->text == "110 DATA 7" && next &&
                next->lineNumber == 130 && next->text == "130 PRINT 40" &&
                !scheduler.navigateProgramEdit(repl, 100, -1) &&
                !scheduler.navigateProgramEdit(repl, 130, 1),
            "EDIT Up/Down did not navigate adjacent stored lines");
    require(scheduler.submit(repl, "RENUMBER\n") && scheduler.tick(),
            "REPL rejected default RENUMBER");
    output.str(""); output.clear();
    require(scheduler.submit(repl, "LIST\n") && scheduler.tick() &&
                output.str() ==
                    "10 GOTO 40\n20 DATA 7\n30 RESTORE 20\n40 PRINT 40\n",
            "default RENUMBER did not use the 10,10 sequence or retain references");
}

void testInteractiveStartupProgramSharesReplSession() {
    ql32::vm::SessionScheduler scheduler({}, 1);
    std::ostringstream output;
    const auto repl = scheduler.launchInteractive(output,
        "startupValue=40\nPRINT \"startup complete\"\n");
    for (int tick = 0; tick < 50 && scheduler.tick(); ++tick) {}
    require(scheduler.task(repl)->status == ql32::vm::TaskStatus::WaitingInput,
            "interactive startup did not yield the prompt after completion");
    require(scheduler.submit(repl, "PRINT startupValue+2\n"),
            "REPL rejected input after startup");
    for (int tick = 0; tick < 20 && scheduler.tick(); ++tick) {}
    require(output.str() == "startup complete\n42\n",
            "startup and REPL did not share one interpreter session");
}

void testInteractiveStartupKeepsOpenedGraphicsWindows() {
    auto channels = std::make_shared<ql32::runtime::ChannelRegistry>(nullptr);
    auto graphics = std::make_shared<CapturingGraphicsService>();
    ql32::vm::Services services;
    services.channels = channels;
    services.graphics = graphics;
    ql32::vm::SessionScheduler scheduler(std::move(services), 128);
    std::ostringstream output;
    const auto repl = scheduler.launchInteractive(output,
        "rightChannel=OPEN(4)\n"
        "WINDOW #1,0,0,160,176\n"
        "PAPER #1,1\nINK #1,6\nCLS #1\n"
        "WINDOW #rightChannel,160,0,160,176\n"
        "PAPER #rightChannel,2\nINK #rightChannel,6\nCLS #rightChannel\n"
        "WINDOW #0,0,176,320,24\nPAPER #0,0\nINK #0,4\nCLS #0\n"
        "CHANNEL #1\nPRINT #0,GETCHANNEL(0)\n");
    for (int tick = 0; tick < 20 && scheduler.tick(); ++tick) {}

    const auto startupTask = scheduler.task(repl);
    require(startupTask &&
                startupTask->status == ql32::vm::TaskStatus::WaitingInput,
            "interactive startup did not return to the supervisor prompt");
    const auto rightWindow = graphics->windowBounds.at(2);
    const auto consoleWindow = graphics->windowBounds.at(0);
    if (!(output.str() == "3\n" && graphics->closeSessionCount == 0 &&
          rightWindow.x == 160 && rightWindow.width == 160 &&
          rightWindow.height == 176 && consoleWindow.y == 176 &&
          consoleWindow.width == 320 && consoleWindow.height == 24)) {
        throw std::runtime_error("startup retained-state check: output=" + output.str() +
            " closeSession=" + std::to_string(graphics->closeSessionCount) +
            " right=" + std::to_string(rightWindow.x) + "," +
            std::to_string(rightWindow.y) + "," + std::to_string(rightWindow.width) +
            "," + std::to_string(rightWindow.height) + " console=" +
            std::to_string(consoleWindow.x) + "," + std::to_string(consoleWindow.y) +
            "," + std::to_string(consoleWindow.width) + "," +
            std::to_string(consoleWindow.height) + " error=" + startupTask->error);
    }

    require(scheduler.submit(repl, "CLS #2\nPRINT #0,GETCHANNEL(0)\n") &&
                scheduler.tick(),
            "supervisor could not use startup window channel #2 after returning to REPL");
    require(scheduler.task(repl)->status == ql32::vm::TaskStatus::WaitingInput &&
                output.str() == "3\n3\n" && graphics->closeSessionCount == 0,
            "startup window channel did not survive a subsequent REPL command");
}

void testInteractiveSessionRecoversFromCommandErrors() {
    ql32::vm::SessionScheduler scheduler({}, 8);
    std::ostringstream output;
    const auto repl = scheduler.launchInteractive(output);
    require(scheduler.submit(repl, "PRINT )\n"),
            "interactive session rejected malformed input");
    require(scheduler.tick(), "scheduler did not report malformed input");
    require(scheduler.task(repl)->status == ql32::vm::TaskStatus::WaitingInput,
            "interactive command error terminated the REPL session");
    require(!scheduler.takeError(repl).empty(),
            "interactive command error was not made available to the host");
    require(scheduler.submit(repl, "PRINT \"recovered\"\n"),
            "interactive session did not recover after an error");
    require(scheduler.tick(), "scheduler did not execute the recovered command");
    require(output.str() == "recovered\n",
            "interactive session output was incorrect after error recovery");
}

void testSchedulerOffersNonAllocatingTaskStatusAndErrorViews() {
    ql32::vm::SessionScheduler scheduler({}, 8);
    std::ostringstream output;
    const auto repl = scheduler.launchInteractive(output);
    require(scheduler.activeTaskCount() == 1 &&
                scheduler.taskStatus(repl) == ql32::vm::TaskStatus::WaitingInput &&
                !scheduler.hasWaitingUiTask(),
            "non-allocating scheduler status queries returned incorrect state");
    require(scheduler.submit(repl, "PRINT )\n") && scheduler.tick(),
            "scheduler did not produce an error for the status-view test");
    std::string captured;
    scheduler.visitTaskErrors([](ql32::vm::TaskId id, const char* error, void* context) {
        require(id == 1, "task error visitor received the wrong task ID");
        static_cast<std::string*>(context)->assign(error);
    }, &captured);
    require(!captured.empty() && scheduler.takeError(repl).empty(),
            "scheduler did not visit and clear a pending task error");
}

void testInteractiveUiWaitResumesThroughScheduler() {
    auto ui = std::make_shared<ql32::ui::QueuedService>();
    ql32::vm::Services services;
    services.ui = ui;
    ql32::vm::SessionScheduler scheduler(std::move(services), 16);
    std::ostringstream output;
    const auto repl = scheduler.launchInteractive(output);
    require(scheduler.submit(repl,
                "ALERT \"wait\",\"acknowledge\"\nPRINT \"resumed\"\n"),
            "interactive session rejected UI command");
    require(scheduler.tick() &&
                scheduler.task(repl)->status == ql32::vm::TaskStatus::WaitingUi,
            "interactive UI request did not suspend its session");
    const auto request = ui->takeNextRequest();
    require(request && ui->resolve(request->id, ql32::ui::ResultKind::Acknowledged),
            "test could not acknowledge interactive alert");
    require(scheduler.tick() &&
                scheduler.task(repl)->status == ql32::vm::TaskStatus::WaitingInput,
            "interactive session did not return to input after UI completion");
    require(output.str() == "resumed\n",
            "interactive session did not continue after UI completion");
}

void testInteractiveRunUnwindsReplAndContinuesTrailingCommands() {
    auto ui = std::make_shared<ql32::ui::QueuedService>();
    ql32::vm::Services services;
    services.ui = ui;
    ql32::vm::SessionScheduler scheduler(std::move(services), 8);
    std::ostringstream output;
    const auto repl = scheduler.launchInteractive(output);
    require(scheduler.submit(repl,
                "10 IF 1 THEN\n"
                "20 IF 1 THEN\n"
                "30 ALERT \"nested\",\"acknowledge\"\n"
                "40 PRINT \"program finished\"\n"
                "50 END IF\n"
                "60 END IF\n"),
            "interactive session rejected nested program lines");
    require(scheduler.tick() &&
                scheduler.task(repl)->status == ql32::vm::TaskStatus::WaitingInput,
            "nested program entry did not return to the REPL");

    require(scheduler.submit(repl, "RUN\nPRINT \"tail command\"\n"),
            "interactive session rejected RUN with a following command");
    require(scheduler.tick() &&
                scheduler.task(repl)->status == ql32::vm::TaskStatus::Runnable,
            "RUN was not deferred to the scheduler after the REPL slice");
    for (int tick = 0; tick < 40 && scheduler.task(repl)->status !=
            ql32::vm::TaskStatus::WaitingUi; ++tick)
        (void)scheduler.tick();
    require(scheduler.task(repl)->status == ql32::vm::TaskStatus::WaitingUi,
            "deferred nested program did not reach its alert");
    const auto request = ui->takeNextRequest();
    require(request && ui->resolve(request->id, ql32::ui::ResultKind::Acknowledged),
            "test could not acknowledge deferred RUN alert");
    for (int tick = 0; tick < 40 && scheduler.task(repl)->status !=
            ql32::vm::TaskStatus::WaitingInput; ++tick)
        (void)scheduler.tick();
    require(scheduler.task(repl)->status == ql32::vm::TaskStatus::WaitingInput,
            "deferred RUN or its trailing command did not return to the prompt");
    require(output.str() == "program finished\ntail command\n",
            "deferred RUN lost program output or its trailing command");
}

void testBreakDuringDeferredRunDiscardsTrailingCommands() {
    auto ui = std::make_shared<ql32::ui::QueuedService>();
    ql32::vm::Services services;
    services.ui = ui;
    ql32::vm::SessionScheduler scheduler(std::move(services), 8);
    std::ostringstream output;
    const auto repl = scheduler.launchInteractive(output);
    require(scheduler.submit(repl, "10 ALERT \"wait\",\"acknowledge\"\n"),
            "interactive session rejected the alert program");
    require(scheduler.tick(), "scheduler did not store the alert program");
    require(scheduler.submit(repl, "RUN\nPRINT \"discarded tail\"\n"),
            "interactive session rejected RUN before break");
    require(scheduler.tick(), "scheduler did not defer RUN before break");
    require(scheduler.tick() && scheduler.task(repl)->status ==
                ql32::vm::TaskStatus::WaitingUi,
            "deferred program did not suspend for UI");
    require(scheduler.breakTaskExecution(repl),
            "break did not abort the deferred interactive run");
    require(scheduler.submit(repl, "PRINT \"after break\"\n"),
            "interactive session did not accept input after breaking RUN");
    require(scheduler.tick() && scheduler.task(repl)->status ==
                ql32::vm::TaskStatus::WaitingInput,
            "interactive session did not return to input after break");
    require(output.str() == "after break\n",
            "breaking deferred RUN executed its trailing command");
}

void testSmoothWeightedRoundRobinMatchesReferenceSequence() {
    ql32::vm::SmoothWeightedRoundRobin policy;
    const std::vector<ql32::vm::SmoothWeightedRoundRobin::Task> tasks = {
        {1, 4}, {2, 5}, {3, 1}, {4, 2}, {5, 16}};
    const std::vector<std::uint64_t> expectedPrefix = {
        5, 2, 5, 1, 5, 4, 5, 5, 2, 5, 1};
    std::vector<std::uint64_t> counts(5, 0);

    for (int tick = 0; tick < 71; ++tick) {
        const auto selected = policy.select(tasks);
        require(selected.has_value(), "positive weights produced an idle tick");
        const auto taskId = tasks[*selected].id;
        if (tick < static_cast<int>(expectedPrefix.size()))
            require(taskId == expectedPrefix[static_cast<std::size_t>(tick)],
                    "scheduler sequence differs from the reference sequence");
        ++counts[static_cast<std::size_t>(taskId - 1)];
    }

    require(counts == std::vector<std::uint64_t>({10, 13, 3, 5, 40}),
            "scheduler totals differ from the reference 71-tick totals");
}

void testZeroPriorityTaskIsNeverSelected() {
    ql32::vm::SmoothWeightedRoundRobin policy;
    const std::vector<ql32::vm::SmoothWeightedRoundRobin::Task> tasks = {
        {1, 4}, {2, 0}};
    for (int tick = 0; tick < 40; ++tick) {
        const auto selected = policy.select(tasks);
        require(selected && *selected == 0,
                "zero-priority task was selected");
    }
}

void testWeightedPolicyResetsForRemovalAndPriorityChanges() {
    using Policy = ql32::vm::SmoothWeightedRoundRobin;
    Policy removalPolicy;
    std::vector<Policy::Task> tasks = {{1, 1}, {2, 1}, {3, 1}};
    require(removalPolicy.select(tasks) == 0,
            "initial tie did not select the first task");
    tasks.pop_back();
    require(removalPolicy.select(tasks) == 0,
            "removing a task did not reset the remaining task credits");

    Policy priorityPolicy;
    tasks = {{1, 1}, {2, 1}};
    require(priorityPolicy.select(tasks) == 0,
            "initial priority-change setup selected the wrong task");
    tasks[0].priority = 2;
    require(priorityPolicy.select(tasks) == 0,
            "changing a priority did not reset all task credits");

    Policy additionPolicy;
    tasks = {{1, 1}, {2, 1}};
    require(additionPolicy.select(tasks) == 0,
            "initial task-addition setup selected the wrong task");
    tasks.push_back({3, 1});
    require(additionPolicy.select(tasks) == 1,
            "adding a task did not preserve existing credits and start new credit at zero");
}

void testPriorityWeightsChangeFrequency() {
    ql32::vm::SessionScheduler scheduler({}, 16);
    std::ostringstream highOutput;
    std::ostringstream normalOutput;
    std::ostringstream backgroundOutput;
    const auto high = scheduler.launch(
        "FOR i=1 TO 100000: PRINT \"high\": NEXT i\n", highOutput);
    const auto normal = scheduler.launch(
        "FOR i=1 TO 100000: PRINT \"normal\": NEXT i\n", normalOutput);
    const auto background = scheduler.launch(
        "FOR i=1 TO 100000: PRINT \"background\": NEXT i\n", backgroundOutput);

    require(scheduler.setTaskPriority(high, 16), "could not set high task priority");
    require(scheduler.setTaskPriority(normal, 4), "could not set normal task priority");
    require(scheduler.setTaskPriority(background, 1),
            "could not set low task priority");
    for (int tick = 0; tick < 260; ++tick)
        require(scheduler.tick(), "weighted scheduler stopped with runnable tasks");

    const auto countLines = [](const std::string& output) {
        std::size_t lines = 0;
        for (char ch : output)
            if (ch == '\n') ++lines;
        return lines;
    };
    const auto highLines = countLines(highOutput.str());
    const auto normalLines = countLines(normalOutput.str());
    const auto backgroundLines = countLines(backgroundOutput.str());
    require(highLines > normalLines && normalLines > backgroundLines,
            "higher priority tasks did not run more often");
    require(backgroundLines > 0,
            "low-priority runnable task was starved");
    require(scheduler.task(high)->priority == 16 &&
                scheduler.task(normal)->priority == 4 &&
                scheduler.task(background)->priority == 1,
            "task priority was not retained in task information");
}

void testSchedulerReleasesTaskBookkeepingAfterWorkerBursts() {
    ql32::vm::SessionScheduler scheduler({}, 8);
    std::ostringstream output;
    for (int cycle = 0; cycle < 4; ++cycle) {
        std::vector<ql32::vm::TaskId> workers;
        for (int index = 0; index < 12; ++index) {
            workers.push_back(scheduler.launchWorker(
                "REPeat forever\nEND REPeat forever\n", output));
        }
        for (int tick = 0; tick < 24; ++tick)
            require(scheduler.tick(), "worker burst unexpectedly became idle");
        for (const auto worker : workers)
            require(scheduler.cancel(worker), "worker cancellation failed");
        for (const auto worker : workers)
            require(scheduler.reap(worker), "cancelled worker was not reaped");
        require(scheduler.activeTaskCount() == 0 && scheduler.tasks().empty(),
                "reaped worker bookkeeping remained in the scheduler");
    }
}

void testSupervisorCanSetSliceAndWorkerPriority() {
    ql32::vm::SessionScheduler scheduler({}, 128);
    std::ostringstream supervisorOutput;
    std::ostringstream workerOutput;
    const auto supervisor = scheduler.launchInteractive(supervisorOutput);
    const auto worker = scheduler.launchWorker("PRINT \"worker ready\"\n", workerOutput);

    require(scheduler.submit(supervisor, "SLICE 16\n"),
            "supervisor did not accept SLICE command");
    for (int tick = 0; tick < 10 && scheduler.instructionBudget() != 16; ++tick)
        require(scheduler.tick(), "scheduler did not execute SLICE command");
    require(scheduler.instructionBudget() == 16,
            "SLICE command did not change scheduler instruction budget");

    require(scheduler.submit(supervisor, "PRIORITY " + std::to_string(worker) + ",12\n"),
            "supervisor did not accept PRIORITY command");
    for (int tick = 0; tick < 10 && scheduler.task(worker)->priority != 12; ++tick)
        require(scheduler.tick(), "scheduler did not execute PRIORITY command");
    require(scheduler.task(worker)->priority == 12,
            "PRIORITY command did not update the selected task");

    require(scheduler.submit(supervisor, "SUSPEND " + std::to_string(worker) + "\n"),
            "supervisor did not accept SUSPEND command");
    for (int tick = 0; tick < 10 && scheduler.task(worker)->priority != 0; ++tick)
        require(scheduler.tick(), "scheduler did not execute SUSPEND command");
    require(scheduler.task(worker)->priority == 0 &&
                scheduler.task(worker)->resumePriority == 12,
            "SUSPEND did not preserve the previous task priority");

    require(scheduler.submit(supervisor, "TASKS\n"),
            "supervisor did not accept TASKS after suspension");
    for (int tick = 0; tick < 10 &&
         supervisorOutput.str().find("SUSPENDED (resume P=12)") == std::string::npos;
         ++tick)
        require(scheduler.tick(), "scheduler did not list the suspended task");

    require(scheduler.submit(supervisor, "RESUME " + std::to_string(worker) + "\n"),
            "supervisor did not accept RESUME command");
    for (int tick = 0; tick < 10 && scheduler.task(worker)->priority == 0; ++tick)
        require(scheduler.tick(), "scheduler did not execute RESUME command");
    require(scheduler.task(worker)->priority == 12,
            "RESUME did not restore the previous task priority");

    require(scheduler.submit(supervisor,
                "PRIORITY " + std::to_string(worker) + ",0\n"),
            "supervisor did not accept zero-priority suspension");
    for (int tick = 0; tick < 10 && scheduler.task(worker)->priority != 0; ++tick)
        require(scheduler.tick(), "scheduler did not execute zero-priority command");
    require(scheduler.task(worker)->resumePriority == 0,
            "PRIORITY 0 did not replace the saved priority baseline");
    require(scheduler.submit(supervisor,
                "PRIORITY " + std::to_string(worker) + ",12\n"),
            "supervisor did not accept a new baseline priority");
    for (int tick = 0; tick < 10 && scheduler.task(worker)->priority != 12; ++tick)
        require(scheduler.tick(), "scheduler did not execute the new priority command");
    require(scheduler.task(worker)->priority == 12,
            "positive PRIORITY did not replace the zero baseline");

    require(supervisorOutput.str().find("Instruction slice set to 16") != std::string::npos &&
                supervisorOutput.str().find("priority set to 12") != std::string::npos &&
                supervisorOutput.str().find("Suspended session") != std::string::npos &&
                supervisorOutput.str().find("Resumed session") != std::string::npos &&
                supervisorOutput.str().find("SUSPENDED (resume P=12)") !=
                    std::string::npos,
            "supervisor did not receive scheduler command confirmations");
}

void testRunCompletionRestoresAutomaticGraphicsUpdatesForConsole() {
    auto graphics = std::make_shared<CapturingGraphicsService>();
    ql32::vm::Services services;
    services.graphics = graphics;
    ql32::vm::SessionScheduler scheduler(std::move(services), 16);
    std::ostringstream output;
    const auto supervisor = scheduler.launchInteractive(output);

    const auto submitAndFinish = [&](const std::string& command) {
        require(scheduler.submit(supervisor, command),
                "supervisor did not accept graphics reset test command");
        for (int tick = 0; tick < 100 && scheduler.task(supervisor)->status !=
                ql32::vm::TaskStatus::WaitingInput; ++tick)
            require(scheduler.tick(), "scheduler stopped before command completed");
        require(scheduler.task(supervisor)->status == ql32::vm::TaskStatus::WaitingInput,
                "supervisor did not return to its console prompt");
    };

    submitAndFinish("10 GUPDATE 0\n");
    submitAndFinish("20 GUPDATE SKIP,3\n");
    const auto updatesBeforeRun = graphics->updateCount;
    submitAndFinish("RUN\n");
    require(graphics->updateMode == ql32::graphics::UpdateMode::Auto &&
                graphics->frameSkip == 0 && graphics->updateCount > updatesBeforeRun &&
                graphics->updateModeHistory.size() >= 2 &&
                graphics->updateModeHistory[0] == ql32::graphics::UpdateMode::Off &&
                graphics->frameSkipHistory.size() >= 2 &&
                graphics->frameSkipHistory[0] == 3,
            "program completion did not restore and present normal console updates");
}

void testIdleWorkerRetainsItsWindowWhenAnotherWorkerStarts() {
    auto graphics = std::make_shared<ql32::graphics::WindowedService>(
        32, 8, nullptr);
    ql32::vm::Services services;
    services.graphics = graphics;
    ql32::vm::SessionScheduler scheduler(std::move(services), 16);
    std::ostringstream supervisorOutput;
    const auto supervisor = scheduler.launchInteractive(supervisorOutput);

    const auto startWorker = [&](const char* source) {
        std::ostringstream output;
        const auto worker = scheduler.launchWorker(source, output);
        for (int tick = 0; tick < 20 && scheduler.task(worker)->status !=
                ql32::vm::TaskStatus::WaitingInput; ++tick)
            require(scheduler.tick(), "worker did not finish its startup source");
        require(scheduler.task(worker)->status == ql32::vm::TaskStatus::WaitingInput,
                "worker did not remain available at its interactive prompt");
        return worker;
    };
    const auto first = startWorker("WINDOW 0,0,16,8\nPAPER 2\nCLS\n");
    require(graphics->windowManager().size() == 1,
            "first worker's window disappeared at its prompt");
    const auto second = startWorker("WINDOW 16,0,16,8\nPAPER 4\nCLS\n");
    require(second != first && graphics->windowManager().size() == 2,
            "starting another worker discarded the idle worker's window");
    require(scheduler.logon(first) && scheduler.focusedTask() == first,
            "LOGON could not focus the first worker after its startup program");
    require(scheduler.logoff() == supervisor,
            "LOGOFF did not return focus to the supervisor");
}

void testCancellingWorkerDiscardsItsGraphicsAllocations() {
    auto graphics = std::make_shared<ql32::graphics::WindowedService>(
        32, 8, nullptr);
    ql32::vm::Services services;
    services.graphics = graphics;
    ql32::vm::SessionScheduler scheduler(std::move(services), 16);
    std::ostringstream supervisorOutput;
    const auto supervisor = scheduler.launchInteractive(supervisorOutput);
    std::ostringstream workerOutput;
    const auto worker = scheduler.launchWorker(
        "WINDOW 0,0,32,8\nPAPER 4\nCLS\nREPeat forever\nEND REPeat forever\n",
        workerOutput);
    for (int tick = 0; tick < 30 && graphics->windowManager().size() == 0; ++tick)
        (void)scheduler.tick();
    require(graphics->windowManager().size() == 1,
            "worker did not allocate its graphics canvas");
    require(scheduler.cancel(worker), "worker cancellation failed");
    require(scheduler.task(worker)->status == ql32::vm::TaskStatus::Cancelled &&
                graphics->windowManager().size() == 0,
            "cancelling a worker retained its canvas allocation");
    require(scheduler.task(supervisor)->status == ql32::vm::TaskStatus::WaitingInput,
            "cancelling a worker changed the supervisor session");
}

void testWorkerCanvasIsLazyAndTileSizedInIsolatedMode() {
    auto graphics = std::make_shared<ql32::graphics::WindowedService>(32, 8, nullptr);
    ql32::vm::Services services;
    services.graphics = graphics;
    ql32::vm::SessionScheduler scheduler(std::move(services), 16);
    std::ostringstream supervisorOutput;
    scheduler.launchInteractive(supervisorOutput);
    require(scheduler.setWindowMode(ql32::runtime::WindowMode::Isolated),
            "could not enable isolated viewports");
    std::ostringstream textOutput;
    scheduler.launchWorker("REPeat forever\n  PAUSE 1\nEND REPeat forever\n", textOutput);
    for (int tick = 0; tick < 30; ++tick) (void)scheduler.tick();
    require(graphics->windowManager().size() == 0,
            "a text-only worker allocated a canvas");
    std::ostringstream drawOutput;
    scheduler.launchWorker("PAPER 4\nCLS\nREPeat forever\n  PAUSE 1\nEND REPeat forever\n",
                           drawOutput);
    for (int tick = 0; tick < 60 && graphics->windowManager().size() == 0; ++tick)
        (void)scheduler.tick();
    require(graphics->windowManager().size() == 1, "drawing worker did not allocate a canvas");
    const auto state = graphics->windowManager().compositionOrder().front();
    const auto bytes = (static_cast<std::size_t>(state.bounds.width) * state.bounds.height + 1) / 2;
    require(bytes < (32u * 8u + 1) / 2,
            "isolated worker canvas was not smaller than the full screen");
}

void testSupervisorTaskViewportUsesTaskToSessionMapping() {
    auto graphics = std::make_shared<ql32::graphics::WindowedService>(
        32, 16, nullptr);
    // Consume a graphics session ID before task IDs are allocated so the test
    // detects accidental use of TaskId as the window owner SessionId.
    ql32::Interpreter unrelatedSession;
    ql32::vm::Services services;
    services.graphics = graphics;
    ql32::vm::SessionScheduler scheduler(std::move(services), 16);
    std::ostringstream supervisorOutput;
    const auto supervisor = scheduler.launchInteractive(supervisorOutput);
    std::ostringstream firstOutput;
    std::ostringstream secondOutput;
    const auto first = scheduler.launchWorker(
        "WINDOW 1,1,6,4\nCLS\n", firstOutput);
    const auto second = scheduler.launchWorker(
        "WINDOW 2,0,4,4\nCLS\n", secondOutput);
    for (int tick = 0; tick < 30; ++tick) {
        const auto firstInfo = scheduler.task(first);
        const auto secondInfo = scheduler.task(second);
        if (firstInfo && secondInfo &&
            firstInfo->status == ql32::vm::TaskStatus::WaitingInput &&
            secondInfo->status == ql32::vm::TaskStatus::WaitingInput)
            break;
        require(scheduler.tick(), "scheduler did not run viewport worker startup");
    }

    const auto before = graphics->windowManager().compositionOrder();
    require(before.size() == 2,
            "viewport workers did not create two graphics windows");
    const auto firstBefore = std::find_if(before.begin(), before.end(),
        [](const auto& item) { return item.bounds.x == 1 && item.bounds.y == 1; });
    const auto secondBefore = std::find_if(before.begin(), before.end(),
        [](const auto& item) { return item.bounds.x == 2 && item.bounds.y == 0; });
    require(firstBefore != before.end() && secondBefore != before.end() &&
                firstBefore->owner != first && secondBefore->owner != second,
            "test did not create distinct task IDs and graphics session IDs");
    require(scheduler.setTaskViewport(first, {5, 2, 12, 8}),
            "supervisor viewport operation rejected a valid task");

    const auto after = graphics->windowManager().compositionOrder();
    const auto firstOwner = firstBefore->owner;
    const auto secondOwner = secondBefore->owner;
    const auto moved = std::find_if(after.begin(), after.end(),
        [firstOwner](const auto& item) { return item.owner == firstOwner; });
    const auto unchanged = std::find_if(after.begin(), after.end(),
        [secondOwner](const auto& item) { return item.owner == secondOwner; });
    require(moved != after.end() && moved->bounds.x == 6 && moved->bounds.y == 3,
            "TaskId-to-SessionId mapping did not move the selected task's window");
    require(unchanged != after.end() && unchanged->bounds.x == 2 &&
                unchanged->bounds.y == 0,
            "setting one task viewport moved another task's window");
    const auto reported = scheduler.task(first);
    const auto untouched = scheduler.task(second);
    require(reported && reported->viewport.originX == 5 &&
                reported->viewport.originY == 2 &&
                reported->viewport.canvasWidth == 12 &&
                reported->viewport.canvasHeight == 8 && untouched &&
                untouched->viewport.originX == 0 &&
                untouched->viewport.canvasWidth == 32 &&
                untouched->viewport.canvasHeight == 16,
            "task information did not report viewport properties");
    (void)supervisor;
}

void testBasicTaskViewCommandIsSupervisorOnly() {
    auto graphics = std::make_shared<ql32::graphics::WindowedService>(
        32, 16, nullptr);
    ql32::vm::Services services;
    services.graphics = graphics;
    ql32::vm::SessionScheduler scheduler(std::move(services), 16);
    std::ostringstream supervisorOutput;
    const auto supervisor = scheduler.launchInteractive(supervisorOutput);
    std::ostringstream workerOutput;
    const auto worker = scheduler.launchWorker("WINDOW 0,0,8,8\nCLS\n", workerOutput);
    for (int tick = 0; tick < 20; ++tick) {
        const auto info = scheduler.task(worker);
        if (info && info->status == ql32::vm::TaskStatus::WaitingInput) break;
        require(scheduler.tick(), "scheduler did not start viewport command worker");
    }

    require(scheduler.submit(supervisor,
                "TASKVIEW " + std::to_string(worker) + ",5,2,12,8,2,-1\n"),
            "supervisor did not accept TASKVIEW");
    require(scheduler.tick(), "scheduler did not execute TASKVIEW");
    const auto changed = scheduler.task(worker);
    require(changed && changed->viewport.originX == 5 &&
                changed->viewport.originY == 2 &&
                changed->viewport.canvasWidth == 12 &&
                changed->viewport.canvasHeight == 8 &&
                changed->viewport.offsetX == 2 &&
                changed->viewport.offsetY == -1,
            "TASKVIEW did not update the selected task's viewport");
    require(scheduler.submit(supervisor,
                "TASKVIEW " + std::to_string(worker) + ",5,2,12,8\n"),
            "supervisor did not accept TASKVIEW without optional offsets");
    require(scheduler.tick(), "scheduler did not execute TASKVIEW without offsets");
    const auto reset = scheduler.task(worker);
    require(reset && reset->viewport.offsetX == 0 && reset->viewport.offsetY == 0,
            "omitted TASKVIEW offsets did not default to zero");
    require(scheduler.submit(supervisor,
                "PRINT #0,GETTASK(KTaskCount)\n"),
            "supervisor did not accept GETTASK count");
    require(scheduler.tick(), "scheduler did not execute GETTASK count");
    require(scheduler.submit(supervisor,
                "PRINT #0,GETTASK(KTaskHandle,1)\n"),
            "supervisor did not accept GETTASK handle");
    require(scheduler.tick(), "scheduler did not execute GETTASK handle");
    require(supervisorOutput.str().find("2") != std::string::npos &&
                supervisorOutput.str().find(std::to_string(worker)) != std::string::npos,
            "GETTASK did not return task count and ID enumeration");

    std::ostringstream unauthorizedOutput;
    const auto unauthorized = scheduler.launchWorker(
        "TASKVIEW 1,0,0,8,8\n", unauthorizedOutput);
    for (int tick = 0; tick < 20; ++tick) {
        const auto info = scheduler.task(unauthorized);
        if (info && info->status == ql32::vm::TaskStatus::Failed) break;
        if (!scheduler.tick()) break;
    }
    const auto rejected = scheduler.task(unauthorized);
    if (!(rejected &&
          rejected->errorDetail.find("supervisor-only") != std::string::npos)) {
        throw std::runtime_error("TASKVIEW was not restricted to the supervisor (state=" +
            (rejected ? std::to_string(static_cast<int>(rejected->status)) :
                        std::string("missing")) + ", error=" +
            (rejected ? rejected->errorDetail : std::string("missing")) + ")");
    }
}

void testSupervisorWindowModeTilesTasksAndRestoresSharedDisplay() {
    auto graphics = std::make_shared<ql32::graphics::WindowedService>(
        320, 240, nullptr);
    ql32::vm::Services services;
    services.graphics = graphics;
    ql32::vm::SessionScheduler scheduler(std::move(services), 16);
    std::ostringstream supervisorOutput;
    std::ostringstream firstOutput;
    std::ostringstream secondOutput;
    const auto supervisor = scheduler.launchInteractive(supervisorOutput);
    const auto first = scheduler.launchWorker("PRINT \"first\"\n", firstOutput);
    const auto second = scheduler.launchWorker("PRINT \"second\"\n", secondOutput);

    require(scheduler.submit(supervisor, "WINDOWMODE ISOLATED\n"),
            "supervisor did not accept WINDOWMODE ISOLATED");
    for (int tick = 0; tick < 30 && scheduler.windowMode() !=
            ql32::runtime::WindowMode::Isolated; ++tick)
        require(scheduler.tick(), "scheduler stopped before applying isolated mode");
    require(scheduler.windowMode() == ql32::runtime::WindowMode::Isolated,
            "WINDOWMODE ISOLATED did not update the scheduler mode");
    const auto supervisorView = scheduler.task(supervisor)->viewport;
    const auto firstView = scheduler.task(first)->viewport;
    const auto secondView = scheduler.task(second)->viewport;
    require(supervisorView.originX == 0 && supervisorView.originY == 0 &&
                supervisorView.canvasWidth == 160 && supervisorView.canvasHeight == 120 &&
                firstView.originX == 160 && firstView.originY == 0 &&
                secondView.originX == 0 && secondView.originY == 120,
            "isolated mode did not assign distinct tiled viewports");

    std::ostringstream thirdOutput;
    const auto third = scheduler.launchWorker("PRINT \"third\"\n", thirdOutput);
    const auto thirdView = scheduler.task(third)->viewport;
    require(thirdView.originX == 160 && thirdView.originY == 120 &&
                scheduler.task(supervisor)->viewport.canvasWidth == 160,
            "new task did not inherit the isolated viewport layout");

    require(scheduler.submit(supervisor, "WINDOWMODE SHARED\n"),
            "supervisor did not accept WINDOWMODE SHARED");
    for (int tick = 0; tick < 30 && scheduler.windowMode() !=
            ql32::runtime::WindowMode::Shared; ++tick)
        require(scheduler.tick(), "scheduler stopped before restoring shared mode");
    require(scheduler.windowMode() == ql32::runtime::WindowMode::Shared,
            "WINDOWMODE SHARED did not update the scheduler mode");
    for (const auto id : {supervisor, first, second, third}) {
        const auto view = scheduler.task(id)->viewport;
        require(view.originX == 0 && view.originY == 0 &&
                    view.canvasWidth == 320 && view.canvasHeight == 240,
                "shared mode did not restore a full-display task viewport");
    }
}

void testSincosWorkerTaskViewOffsetBounce() {
    auto graphics = std::make_shared<ql32::graphics::WindowedService>(
        640, 480, nullptr);
    auto storage = std::make_shared<ProgramStorage>();
    storage->files["taskview/sincos2d.bas"] =
        "WINDOW 0,0,64,48\n"
        "PAPER 0\nINK 0\nCLS\nGUPDATE 0\n"
        "FOR py = 0 TO 46 STEP 2\n"
        "  FOR px = 0 TO 62 STEP 2\n"
        "    z = SIN(px * 0.05) * COS(py * 0.05)\n"
        "    INK 1 + INT((z + 1) * 3)\n"
        "    PLOT px,py\n"
        "  END FOR px\n"
        "END FOR py\n"
        "GUPDATE\n";
    ql32::vm::Services services;
    services.graphics = graphics;
    services.storage = storage;
    ql32::vm::SessionScheduler scheduler(std::move(services), 512);
    std::ostringstream supervisorOutput;
    const auto supervisor = scheduler.launchInteractive(supervisorOutput);
    require(scheduler.submit(supervisor,
                "TASK \"taskview/sincos2d.bas\"\n"),
            "supervisor did not launch the sine/cosine worker");
    require(scheduler.tick(), "scheduler did not launch the sine/cosine worker");

    ql32::vm::TaskId worker = 0;
    for (const auto& task : scheduler.tasks())
        if (!task.supervisor) worker = task.id;
    require(worker != 0, "sine/cosine worker was not created");
    for (int tick = 0; tick < 500; ++tick) {
        const auto info = scheduler.task(worker);
        if (info && info->status == ql32::vm::TaskStatus::WaitingInput) break;
        require(scheduler.tick(), "sine/cosine worker stopped before drawing its surface");
    }
    const auto completed = scheduler.task(worker);
    require(completed && completed->status == ql32::vm::TaskStatus::WaitingInput,
            "sine/cosine worker did not finish drawing its surface");

    const auto moveView = [&](std::int32_t offsetX, std::int32_t offsetY) {
        const auto command = "TASKVIEW " + std::to_string(worker) +
            ",240,180,32,24," + std::to_string(offsetX) + "," +
            std::to_string(offsetY) + "\n";
        require(scheduler.submit(supervisor, command),
                "supervisor did not accept the sine/cosine view offset");
        require(scheduler.tick(), "scheduler did not apply the sine/cosine view offset");
        const auto info = scheduler.task(worker);
        require(info && info->viewport.originX == 240 &&
                    info->viewport.originY == 180 &&
                    info->viewport.canvasWidth == 32 &&
                    info->viewport.canvasHeight == 24 &&
                    info->viewport.offsetX == offsetX &&
                    info->viewport.offsetY == offsetY,
                "sine/cosine worker did not retain the requested half-window view");
        const auto windows = graphics->windowManager().compositionOrder();
        const auto window = std::find_if(windows.begin(), windows.end(),
            [](const auto& item) {
                return item.bounds.width == 64 && item.bounds.height == 48;
            });
        require(window != windows.end(),
                "sine/cosine worker did not retain its 64x48 display window");
        require(window->bounds.x == 240 + offsetX &&
                    window->bounds.y == 180 + offsetY &&
                    window->screenClip.x == 240 && window->screenClip.y == 180 &&
                    window->screenClip.width == 32 && window->screenClip.height == 24,
                "sine/cosine view did not bounce inside its fixed half-size clip");
    };
    moveView(0, 0);
    moveView(-32, 0);
    moveView(-32, -24);
    moveView(0, -24);
    moveView(0, 0);
}

void testSupervisorCanToggleDebugBar() {
    auto graphics = std::make_shared<ql32::graphics::WindowedService>(
        320, 240, nullptr);
    ql32::vm::Services services;
    services.graphics = graphics;
    ql32::vm::SessionScheduler scheduler(std::move(services), 16);
    std::ostringstream output;
    const auto supervisor = scheduler.launchInteractive(output);
    require(scheduler.submit(supervisor, "DEBUGBAR ON\n"),
            "supervisor did not accept DEBUGBAR ON");
    require(scheduler.tick() && graphics->debugOverlayEnabled(),
            "DEBUGBAR ON did not enable the overlay");
    require(scheduler.submit(supervisor, "DEBUGBAR OFF\n"),
            "supervisor did not accept DEBUGBAR OFF");
    require(scheduler.tick() && !graphics->debugOverlayEnabled(),
            "DEBUGBAR OFF did not disable the overlay");
}

void testDebugBarOnAsProgramStatement() {
    auto graphics = std::make_shared<ql32::graphics::WindowedService>(
        320, 240, nullptr);
    ql32::vm::Services services;
    services.graphics = graphics;
    ql32::vm::SessionScheduler scheduler(std::move(services), 16);
    std::ostringstream output;
    const auto id = scheduler.launch("DEBUGBAR OFF\nDEBUGBAR ON\n", output);
    require(scheduler.setPrivileged(id), "program privilege");
    for (int i = 0; i < 200 && scheduler.tick(); ++i) {}
    const auto state = scheduler.task(id);
    require(state && state->status == ql32::vm::TaskStatus::Completed && state->error.empty(),
            "DEBUGBAR ON failed as a program statement");
    require(graphics->debugOverlayEnabled(),
            "DEBUGBAR ON program statement did not enable the overlay");
}

void testDebugBarFormat() {
    using namespace ql32::runtime::debugbar;
    Format format;
    std::string error;
    require(Format::parse("%free %MAX %task/%tasks %uptime %clock 100%% %cpuload|%diskaccess|%blocks",
                          format, error), "valid debugbar format rejected");
    Sample sample;
    sample.freeBytes = 123 * 1024;
    sample.largestBlockBytes = 45 * 1024;
    sample.focusedTaskNumber = 2;
    sample.taskCount = 4;
    sample.uptimeSeconds = 3723;
    sample.cpuLoadPercent = 37;
    sample.blockCount = 9;
    require(format.render(sample) == "123K 45K 2/4 01:02:03 --:--:-- 100% 37%||9",
            "debugbar render");
    sample.secondsOfDay = 12 * 3600 + 20 * 60 + 10;
    sample.diskActiveJobs = 1;
    sample.diskCompleted = 3;
    sample.diskTotal = 9;
    require(format.render(sample).find("12:20:10") != std::string::npos &&
            format.render(sample).find("|IO 3/9|") != std::string::npos,
            "debugbar clock/disk render");
    Format music;
    require(Format::parse("[%music]", music, error) && music.render(sample) == "[]",
            "idle music flag");
    sample.musicTaskNumber = 2;
    require(music.render(sample) == "[MUS:2]", "music owner flag");
    require(!Format::parse("%free %bogus", format, error) &&
            error.find("%bogus") != std::string::npos, "unknown keyword accepted");
    require(!Format::parse(std::string(97, 'x'), format, error), "overlong format accepted");

    CpuLoadMeter meter;
    meter.sample(0);
    meter.addBusy(250000);
    require(meter.sample(1000000) == 25, "cpu load percentage");
}

void testSupervisorSetsDebugBarFormat() {
    auto graphics = std::make_shared<ql32::graphics::WindowedService>(320, 240, nullptr);
    ql32::vm::Services services;
    services.graphics = graphics;
    ql32::vm::SessionScheduler scheduler(std::move(services), 16);
    std::ostringstream output;
    const auto supervisor = scheduler.launchInteractive(output);
    require(scheduler.submit(supervisor, "DEBUGBAR \"%free %task/%tasks\"\n"), "format submit");
    require(scheduler.tick() && graphics->debugOverlayEnabled(), "format did not enable bar");
    require(graphics->debugOverlayFormat().text() == "%free %task/%tasks", "format not stored");
    require(scheduler.submit(supervisor, "DEBUGBAR \"%nope\"\n"), "bad format submit");
    scheduler.tick();
    require(graphics->debugOverlayFormat().text() == "%free %task/%tasks", "bad format replaced good");
    require(scheduler.takeError(supervisor).find("%nope") != std::string::npos,
            "bad format not reported");
    require(scheduler.submit(supervisor, "DEBUGBAR DEFAULT\n"), "default submit");
    scheduler.tick();
    require(graphics->debugOverlayFormat().text() == ql32::runtime::debugbar::kDefaultFormat, "default not restored");
}

void testTaskDisplayName() {
    using ql32::runtime::taskDisplayName;
    require(taskDisplayName("ffs:/name_long_very_12.bas") == "name_lo.._12", "long name");
    require(taskDisplayName("worker-1.bas") == "worker-1", "short name");
    require(taskDisplayName("0123456789.bas") == "0123456789", "exactly 10 characters");
    require(taskDisplayName("sd:/a/b/01234567890") == "0123456..890", "no extension");
    require(taskDisplayName("a.b.bas") == "a.b", "only last extension");
    require(taskDisplayName(".bas") == ".bas", "leading dot is not an extension");
    require(taskDisplayName("").empty(), "empty name");
}

void testTasksUsesDefaultAndExplicitPrintChannels() {
    auto channels = std::make_shared<CapturingChannelService>();
    auto graphics = std::make_shared<CapturingGraphicsService>();
    ql32::vm::Services services;
    services.channels = channels;
    services.graphics = graphics;
    ql32::vm::SessionScheduler scheduler(std::move(services), 32);
    std::ostringstream consoleOutput;
    const auto supervisor = scheduler.launchInteractive(consoleOutput);
    std::ostringstream workerOutput;
    scheduler.launchWorker("PAUSE 1000\n", workerOutput, "ffs:/name_long_very_12.bas");
    scheduler.launchWorker("PAUSE 1000\n", workerOutput);

    require(scheduler.submit(supervisor, "sink=OPEN(3)\n"),
            "supervisor could not open a channel for TASKS output");
    require(scheduler.tick(), "scheduler did not open the test channel");

    require(scheduler.submit(supervisor, "TASKS\n"),
            "supervisor did not accept unqualified TASKS");
    require(scheduler.tick(), "scheduler did not execute unqualified TASKS");
    require(graphics->writtenText.find("SLICE 32 instructions") != std::string::npos,
            "TASKS did not default to print channel #1");
    require(graphics->writtenText.find("SUPERVISOR P=") != std::string::npos &&
                graphics->writtenText.find("name_lo.._12 P=") != std::string::npos &&
                graphics->writtenText.find("(inline) P=") != std::string::npos &&
                graphics->writtenText.find("WORKER") == std::string::npos,
            "TASKS did not list supervisor, shortened file name and inline task");

    require(scheduler.submit(supervisor, "TASKS #2\n"),
            "supervisor did not accept TASKS channel redirection");
    require(scheduler.tick(), "scheduler did not execute redirected TASKS");
    require(channels->lastChannel == 2 &&
                channels->lastText.find("SLICE 32 instructions") != std::string::npos,
            "TASKS #channel did not redirect output to the selected channel");
}

void testKillConfirmationUsesConsoleChannel() {
    auto graphics = std::make_shared<CapturingGraphicsService>();
    ql32::vm::Services services;
    services.graphics = graphics;
    ql32::vm::SessionScheduler scheduler(std::move(services), 32);
    std::ostringstream supervisorOutput;
    std::ostringstream workerOutput;
    const auto supervisor = scheduler.launchInteractive(supervisorOutput);
    const auto worker = scheduler.launchWorker("x=1\n", workerOutput);

    require(scheduler.submit(supervisor, "KILL " + std::to_string(worker) + "\n"),
            "supervisor did not accept KILL command");
    require(scheduler.tick(), "scheduler did not execute KILL command");
    require(supervisorOutput.str() == "Killed task " + std::to_string(worker) + "\n",
            "KILL confirmation was not sent to console channel #0");
    require(graphics->writtenText.empty(),
            "KILL confirmation allocated or wrote to graphics channel #1");
}

void testKillRemovesCompletedAndFailedTaskRecords() {
    ql32::vm::SessionScheduler scheduler({}, 32);
    std::ostringstream completedOutput;
    std::ostringstream failedOutput;
    std::ostringstream supervisorOutput;
    const auto completed = scheduler.launch("PRINT \"done\"\n", completedOutput);
    const auto failed = scheduler.launch("PRINT (\n", failedOutput);
    const auto supervisor = scheduler.launchInteractive(supervisorOutput);

    for (int tick = 0; tick < 8; ++tick) scheduler.tick();
    require(scheduler.task(completed)->status == ql32::vm::TaskStatus::Completed &&
                scheduler.task(failed)->status == ql32::vm::TaskStatus::Failed,
            "test tasks did not reach completed and failed states");

    require(scheduler.submit(supervisor, "KILL " + std::to_string(completed) + "\n"),
            "supervisor did not accept KILL for a completed task");
    require(scheduler.tick(), "scheduler did not remove the completed task record");
    require(!scheduler.task(completed),
            "KILL left a completed task in the task registry");

    require(scheduler.submit(supervisor, "KILL " + std::to_string(failed) + "\n"),
            "supervisor did not accept KILL for a failed task");
    require(scheduler.tick(), "scheduler did not remove the failed task record");
    require(!scheduler.task(failed),
            "KILL left a failed task in the task registry");
    require(supervisorOutput.str() ==
                "Killed task " + std::to_string(completed) + "\n" +
                "Killed task " + std::to_string(failed) + "\n",
            "KILL did not confirm removal of terminal task records");
}

void testKillReleasesRunningWorkerRecord() {
    ql32::vm::SessionScheduler scheduler({}, 32);
    std::ostringstream supervisorOutput;
    std::ostringstream workerOutput;
    const auto supervisor = scheduler.launchInteractive(supervisorOutput);
    const auto worker = scheduler.launchWorker("REPeat forever\nEND REPeat forever\n",
                                               workerOutput);
    for (int tick = 0; tick < 4; ++tick) (void)scheduler.tick();
    require(scheduler.task(worker)->status != ql32::vm::TaskStatus::Cancelled,
            "worker did not start running");

    require(scheduler.kill(worker), "KILL of a running worker failed");
    require(!scheduler.task(worker),
            "KILL left the cancelled worker record in the scheduler");
    require(!scheduler.kill(worker), "KILL of a released worker succeeded");
    require(scheduler.task(supervisor)->status == ql32::vm::TaskStatus::WaitingInput,
            "KILL changed the supervisor session");
}

void testTaskSupportsCommandAndFunctionSyntax() {
    auto storage = std::make_shared<ProgramStorage>();
    storage->files["worker.bas"] = "PRINT \"worker ready\"\n";
    auto graphics = std::make_shared<CapturingGraphicsService>();
    ql32::vm::Services services;
    services.storage = storage;
    services.graphics = graphics;
    ql32::vm::SessionScheduler scheduler(std::move(services), 32);
    std::ostringstream output;
    const auto supervisor = scheduler.launchInteractive(output);

    require(scheduler.submit(supervisor, "id=TASK(\"worker.bas\")\n"),
            "supervisor did not accept TASK function syntax");
    require(scheduler.tick(), "scheduler did not execute TASK function syntax");
    require(graphics->writtenText.empty(),
            "TASK function printed an implicit status message");
    const auto functionChild = scheduler.tasks();
    require(functionChild.size() == 2 && functionChild[1].id == 2,
            "TASK function did not create a worker");

    require(scheduler.submit(supervisor, "TASK \"worker.bas\"\n"),
            "supervisor did not accept TASK command syntax");
    require(scheduler.tick(), "scheduler did not execute TASK command syntax");
    const auto commandChild = scheduler.tasks();
    require(commandChild.size() == 3 && commandChild[2].id == 3,
            "TASK command did not create a worker");
    require(output.str() == "Started task 3\n" && graphics->writtenText.empty(),
            "TASK command did not report its task ID to console channel #0");
}

void testCompletedTaskCanBeReapedExplicitly() {
    ql32::vm::SessionScheduler scheduler;
    std::ostringstream output;
    const auto task = scheduler.launch("PRINT 1\n", output);
    require(scheduler.tick(), "scheduler did not run task before reaping");
    require(scheduler.task(task) &&
                scheduler.task(task)->status == ql32::vm::TaskStatus::Completed,
            "completed task result was not retained before reaping");
    require(scheduler.reap(task), "completed task could not be reaped");
    require(!scheduler.task(task), "reaped task remained queryable");
    require(!scheduler.reap(task), "reaping an unknown task succeeded");
}

void testTaskWaitResumesCallerAndExposesChildStatus() {
    auto storage = std::make_shared<ProgramStorage>();
    storage->files["worker.bas"] = "x=42\n";
    auto graphics = std::make_shared<CapturingGraphicsService>();
    ql32::vm::Services services;
    services.storage = storage;
    services.graphics = graphics;
    ql32::vm::SessionScheduler scheduler(std::move(services), 32);
    std::ostringstream output;
    const auto supervisor = scheduler.launchInteractive(output);

    require(scheduler.submit(supervisor,
                "id=TASK(\"worker.bas\",1)\n"
                "state$=TASKRESULT(id,1)\n"
                "PRINT state$\n"),
            "supervisor did not accept TASK wait syntax");
    require(scheduler.tick(), "scheduler did not start the waiting task");
    require(scheduler.task(supervisor)->status == ql32::vm::TaskStatus::WaitingTask,
            "caller did not suspend while its child was running");
    require(scheduler.focusedTask() == 2,
            "waiting task did not focus its child");
    require(scheduler.tick(), "scheduler did not run the waiting task's child");
    require(scheduler.tick(), "scheduler did not resume the waiting caller");
    const auto tasks = scheduler.tasks();
    require(tasks.size() == 2 && tasks[0].status == ql32::vm::TaskStatus::WaitingInput &&
                tasks[1].status == ql32::vm::TaskStatus::Completed,
            "wait form did not finish child and return caller to its prompt");
    require(graphics->writtenText == "COMPLETED\n",
            "TASKRESULT did not expose the completed standard task status");
    require(!graphics->raisedSessions.empty() &&
                graphics->raisedSessions.back() == graphics->lastTextSession,
            "completed child did not raise its caller's windows");
}

void testAltTabCyclesLiveTasksIncludingNonInteractiveTasks() {
    auto graphics = std::make_shared<CapturingGraphicsService>();
    ql32::vm::Services services;
    services.graphics = graphics;
    ql32::vm::SessionScheduler scheduler(std::move(services), 32);
    std::ostringstream output;
    const auto supervisor = scheduler.launchInteractive(output);
    const auto first = scheduler.launch("x=1\n", output);
    const auto second = scheduler.launch("x=2\n", output);

    require(scheduler.focusedTask() == supervisor &&
                scheduler.focusedTaskNumber() == 1 &&
                scheduler.activeTaskCount() == 3,
            "initial active task position was incorrect");
    const auto raisedBeforeTab = graphics->raisedSessions.size();
    require(scheduler.focusNextTask() && scheduler.focusedTask() == first &&
                scheduler.focusedTaskNumber() == 2,
            "Alt+Tab did not activate a running non-interactive task");
    require(!graphics->raisedSessions.empty() &&
                graphics->raisedSessions.size() > raisedBeforeTab,
            "Alt+Tab did not raise the selected task's windows");
    require(scheduler.focusNextTask() && scheduler.focusedTask() == second &&
                scheduler.focusedTaskNumber() == 3,
            "Alt+Tab did not advance to the next task");
    require(scheduler.focusNextTask() && scheduler.focusedTask() == supervisor &&
                scheduler.focusedTaskNumber() == 1,
            "Alt+Tab did not wrap to the first live task");
}

void testWaitTaskResumesAfterDialogAndMenu() {
    auto storage = std::make_shared<ProgramStorage>();
    storage->files["ui.bas"] =
        "dialogHandle = DINIT(\"Profile\")\n"
        "DTEXT dialogHandle, \"Edit the profile\"\n"
        "DEDIT dialogHandle, \"Name\", \"Ada\"\n"
        "DINT dialogHandle, \"Age\", 36, 0, 150\n"
        "DFLOAT dialogHandle, \"Score\", 1.5, 0, 10\n"
        "DCHOICE dialogHandle, \"Color\", 2, \"Red|Green|Blue\"\n"
        "DCHECK dialogHandle, \"Active\", 1\n"
        "DBUTTONS dialogHandle, \"Apply\", \"Cancel\"\n"
        "IF DIALOG(dialogHandle) THEN\n"
        "  PRINT DGET$(dialogHandle, 2)\n"
        "END IF\n"
        "menuHandle = MINIT(\"Main menu\")\n"
        "MCARD menuHandle, 10, \"Open\", \"O\"\n"
        "MCARD menuHandle, 90, \"Exit\", \"X\"\n"
        "command = MENU(menuHandle)\n"
        "PRINT command\n";
    auto ui = std::make_shared<ql32::ui::QueuedService>();
    ql32::vm::Services services;
    services.storage = storage;
    services.ui = ui;
    ql32::vm::SessionScheduler scheduler(std::move(services), 128);
    std::ostringstream output;
    const auto supervisor = scheduler.launchInteractive(output);
    require(scheduler.submit(supervisor,
                "id=TASK(\"ui.bas\",1)\nPRINT TASKRESULT(id,1)\n"),
            "supervisor did not accept wait-mode UI task");
    require(scheduler.tick() &&
                scheduler.task(supervisor)->status == ql32::vm::TaskStatus::WaitingTask,
            "supervisor did not wait for its UI task");
    require(scheduler.tick() &&
                scheduler.task(2)->status == ql32::vm::TaskStatus::WaitingUi,
            "UI task did not suspend at its dialog");
    auto request = ui->takeNextRequest();
    require(request && request->kind == ql32::ui::RequestKind::Dialog &&
                ui->submitDialog(request->id, {
                    std::monostate{}, std::string("Grace"), 42.0, 2.75, 1.0, false}),
            "test could not submit the UI task's dialog");
    require(scheduler.tick() &&
                scheduler.task(2)->status == ql32::vm::TaskStatus::WaitingUi,
            "UI task did not resume from dialog and suspend at its menu");
    request = ui->takeNextRequest();
    require(request && request->kind == ql32::ui::RequestKind::Menu &&
                ui->selectMenu(request->id, 90),
            "test could not select the UI task's menu item");
    require(scheduler.tick() &&
                scheduler.task(2)->status == ql32::vm::TaskStatus::Completed,
            "UI task did not complete after its menu selection");
    require(scheduler.tick() &&
                scheduler.task(supervisor)->status == ql32::vm::TaskStatus::WaitingInput,
            "wait-mode caller did not resume after UI task completion");
    require(output.str() == "Grace\n90\nCOMPLETED\n",
            "wait-mode caller did not observe the UI task's output and completion");
}

void testTaskWaitReturnsChildErrorContext() {
    auto storage = std::make_shared<ProgramStorage>();
    storage->files["bad.bas"] = "PRINT (\n";
    auto graphics = std::make_shared<CapturingGraphicsService>();
    ql32::vm::Services services;
    services.storage = storage;
    services.graphics = graphics;
    ql32::vm::SessionScheduler scheduler(std::move(services), 32);
    std::ostringstream output;
    const auto supervisor = scheduler.launchInteractive(output);

    require(scheduler.submit(supervisor, "TASK \"bad.bas\",1\n"),
            "supervisor did not accept command-form TASK wait syntax");
    require(scheduler.tick(), "scheduler did not start the failing child");
    require(scheduler.tick(), "scheduler did not report the child's failure");
    require(scheduler.tick(), "scheduler did not resume after child failure");
    const auto parent = scheduler.task(supervisor);
    const auto child = scheduler.task(2);
    require(parent && child && child->status == ql32::vm::TaskStatus::Failed &&
                parent->errorCode == ql32::runtime::ErrorCode::Syntax &&
                !parent->errorDetail.empty(),
            "waiting caller did not receive the child's error code and detail");
}

void testTaskAndVmPausePreserveRunnableSessions() {
    ql32::vm::SessionScheduler scheduler({}, 16);
    std::ostringstream taskOutput;
    const auto task = scheduler.launch("PRINT \"task resumed\"\n", taskOutput);

    const auto paused = scheduler.toggleTaskPaused(task);
    require(paused && *paused && !scheduler.tick() && taskOutput.str().empty(),
            "paused task was allowed to execute");
    const auto resumed = scheduler.toggleTaskPaused(task);
    require(resumed && !*resumed, "task pause toggle did not resume it");
    for (int tick = 0; tick < 20 && scheduler.task(task)->status !=
            ql32::vm::TaskStatus::Completed; ++tick)
        (void)scheduler.tick();
    require(taskOutput.str() == "task resumed\n",
            "resumed task did not continue from its saved execution state");

    ql32::vm::SessionScheduler vmScheduler({}, 16);
    std::ostringstream vmOutput;
    const auto vmTask = vmScheduler.launch("PRINT \"vm resumed\"\n", vmOutput);
    require(vmScheduler.toggleExecutionPaused() && !vmScheduler.tick() &&
                vmOutput.str().empty(),
            "VM-wide pause did not stop scheduler execution");
    require(!vmScheduler.toggleExecutionPaused(), "VM-wide pause did not toggle off");
    for (int tick = 0; tick < 20 && vmScheduler.task(vmTask)->status !=
            ql32::vm::TaskStatus::Completed; ++tick)
        (void)vmScheduler.tick();
    require(vmOutput.str() == "vm resumed\n",
            "unpaused VM did not resume its task");
}

void testPauseWaitIsCooperativeAndUsesMilliseconds() {
    ql32::vm::SessionScheduler scheduler({}, 16);
    std::ostringstream delayedOutput;
    std::ostringstream peerOutput;
    const auto delayed = scheduler.launch(
        "PAUSE 50\nPRINT \"delayed\"\n", delayedOutput);
    const auto peer = scheduler.launch("PRINT \"peer\"\n", peerOutput);

    for (int tick = 0; tick < 12 && scheduler.task(delayed)->status !=
            ql32::vm::TaskStatus::WaitingTime; ++tick)
        (void)scheduler.tick();
    require(scheduler.task(delayed)->status == ql32::vm::TaskStatus::WaitingTime,
            "PAUSE did not put its task into a timed wait");
    for (int tick = 0; tick < 12 && scheduler.task(peer)->status !=
            ql32::vm::TaskStatus::Completed; ++tick)
        (void)scheduler.tick();
    require(scheduler.task(peer)->status == ql32::vm::TaskStatus::Completed &&
                peerOutput.str() == "peer\n",
            "PAUSE blocked another runnable task");
    require(delayedOutput.str().empty() &&
                scheduler.task(delayed)->status == ql32::vm::TaskStatus::WaitingTime,
            "PAUSE resumed before its requested delay elapsed");

    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    for (int tick = 0; tick < 12 && scheduler.task(delayed)->status !=
            ql32::vm::TaskStatus::Completed; ++tick)
        (void)scheduler.tick();
    require(scheduler.task(delayed)->status == ql32::vm::TaskStatus::Completed &&
                delayedOutput.str() == "delayed\n",
            "PAUSE task did not resume after its delay");
}

void testBreakPreservesInteractiveSessionAndStopAllReturnsSupervisor() {
    auto graphics = std::make_shared<CapturingGraphicsService>();
    ql32::vm::Services services;
    services.graphics = graphics;
    ql32::vm::SessionScheduler scheduler(std::move(services), 8);
    std::ostringstream supervisorOutput;
    const auto supervisor = scheduler.launchInteractive(supervisorOutput);
    require(scheduler.submit(supervisor,
                "x=7\nREPeat forever\ny=y+1\nEND REPeat forever\n"),
            "supervisor did not accept the long-running program");
    for (int tick = 0; tick < 8; ++tick) (void)scheduler.tick();
    require(scheduler.breakTaskExecution(supervisor),
            "break did not interrupt the focused interactive program");
    require(scheduler.task(supervisor)->status == ql32::vm::TaskStatus::WaitingInput,
            "break did not return the interactive session to its prompt");
    require(scheduler.submit(supervisor, "PRINT x\n"),
            "broken session did not accept another command");
    require(scheduler.tick(), "broken session did not execute the next command");
    require(graphics->writtenText.find('7') != std::string::npos,
            "break discarded the interactive session's variables");

    std::ostringstream workerOutput;
    const auto worker = scheduler.launchWorker("REPeat forever\nEND REPeat forever\n",
                                               workerOutput);
    scheduler.toggleExecutionPaused();
    scheduler.stopWorkersAndReturnToSupervisor();
    require(scheduler.focusedTask() == supervisor && !scheduler.executionPaused() &&
                scheduler.task(supervisor)->status == ql32::vm::TaskStatus::WaitingInput &&
                scheduler.task(worker)->status == ql32::vm::TaskStatus::Cancelled,
            "stop-all did not cancel workers and restore the supervisor prompt");
}

void testRebootInteractiveCommandCallsSystemService() {
    auto systemControl = std::make_shared<CountingSystemControl>();
    ql32::vm::Services services;
    services.systemControl = systemControl;
    ql32::vm::SessionScheduler scheduler(std::move(services), 16);
    std::ostringstream output;
    const auto supervisor = scheduler.launchInteractive(output);
    require(scheduler.submit(supervisor, "REBOOT\n"),
            "supervisor did not accept REBOOT");
    require(scheduler.tick(), "scheduler did not dispatch REBOOT");
    require(systemControl->rebootCount == 1 &&
                output.str().find("Rebooting QL/32") != std::string::npos,
            "REBOOT did not notify and invoke the system-control service");
}

void testVerCommandReportsVersion() {
    ql32::vm::SessionScheduler scheduler(ql32::vm::Services{}, 16);
    std::ostringstream output;
    const auto repl = scheduler.launchInteractive(output);
    require(scheduler.submit(repl, "VER\n"), "VER rejected");
    for (int tick = 0; tick < 5; ++tick) scheduler.tick();
    require(output.str().find("QL/32 " QL32_VERSION_STRING) != std::string::npos, "VER did not print the version");
}

void testSupervisorCanListAndChangeDisplayMode() {
    auto presenter = std::make_shared<ModeFramePresenter>();
    auto graphics = std::make_shared<ql32::graphics::WindowedService>(320, 200, presenter);
    auto displayModes = std::make_shared<TestDisplayModes>();
    ql32::vm::Services services;
    services.graphics = graphics;
    services.displayModes = displayModes;
    ql32::vm::SessionScheduler scheduler(std::move(services), 16);
    std::ostringstream output;
    const auto supervisor = scheduler.launchInteractive(output);

    require(scheduler.submit(supervisor, "MODE LIST\n"),
            "supervisor did not accept MODE LIST");
    require(scheduler.tick(), "scheduler did not dispatch MODE LIST");
    require(presenter->presentCount > 0 && presenter->lastFrame.width == 320 &&
                output.str().empty(),
            "MODE LIST did not use the default graphics output channel");

    require(scheduler.submit(supervisor, "MODE 640x480\n"),
            "supervisor did not accept MODE selection");
    require(scheduler.tick(), "scheduler did not dispatch MODE selection");
    require(displayModes->current == "640x480" &&
                graphics->displaySize() == std::pair<std::uint32_t, std::uint32_t>{640, 480} &&
                output.str().find("Display mode set to 640x480 (640x480)") != std::string::npos,
            "MODE selection did not update hardware and graphics geometry");

    require(scheduler.submit(supervisor, "MODE 0,0\n"),
            "supervisor did not accept a numeric MODE selection");
    require(scheduler.tick(), "scheduler did not dispatch numeric MODE selection");
    require(displayModes->current == "320x200" &&
                graphics->displaySize() == std::pair<std::uint32_t, std::uint32_t>{320, 200} &&
                output.str().find("Display mode set to 320x200 (320x200)") !=
                    std::string::npos,
            "numeric MODE ID/options did not update the display mode");

    require(scheduler.submit(supervisor, "MODE 0,1\n"),
            "supervisor did not accept double-buffered MODE");
    require(scheduler.tick(), "scheduler did not dispatch double-buffered MODE");
    require(displayModes->current == "320x200" &&
                displayModes->currentOptions == 1 &&
                output.str().find("Display mode set to 320x200 (320x200)") !=
                    std::string::npos,
            "MODE did not retain the requested display option");
}

void testFinishedRunFreezesWindowsOnlyWhenPolicyAsksForIt() {
    for (const bool freeze : {false, true}) {
        auto memory = std::make_shared<FakeMemory>();
        ql32::runtime::AdmissionPolicy policy;
        policy.freezeWindowsAfterRun = freeze;
        memory->setAdmissionPolicy(policy);
        auto graphics = std::make_shared<ql32::graphics::WindowedService>(32, 16, nullptr);
        memory->setReclaimer([graphics] { graphics->releaseFrozenImages(); });
        ql32::vm::Services services;
        services.memory = memory;
        services.graphics = graphics;
        ql32::vm::SessionScheduler scheduler(std::move(services), 16);
        std::ostringstream output;
        const auto repl = scheduler.launchInteractive(output);
        require(scheduler.submit(repl, "10 WINDOW 0,0,8,8\n20 CLS\n"), "program lines rejected");
        require(scheduler.tick(), "program lines did not run");
        require(scheduler.submit(repl, "RUN\n"), "RUN rejected");
        for (int tick = 0; tick < 20; ++tick) {
            const auto info = scheduler.task(repl);
            if (tick > 1 && info && info->status == ql32::vm::TaskStatus::WaitingInput) break;
            scheduler.tick();
        }
        require(graphics->windowManager().size() == 1, "finished RUN lost its image");
        memory->reclaim();
        require(graphics->windowManager().size() == (freeze ? 0u : 1u),
                "frozen image reclaim does not follow the freeze policy");
    }
}

std::size_t countRecoveryFiles(const ProgramStorage& storage) {
    std::size_t count = 0;
    for (const auto& file : storage.files)
        if (file.first.rfind("FFS:.q32-run", 0) == 0) ++count;
    return count;
}

// Runs a three-line program on a fresh scheduler and returns once the REPL waits for input.
void runSpillProgram(ql32::vm::SessionScheduler& scheduler, std::ostringstream& output,
                     ql32::vm::TaskId& repl) {
    repl = scheduler.launchInteractive(output);
    require(scheduler.submit(repl, "10 PRINT \"A\"\n20 PAUSE 50\n30 PRINT \"B\"\n"), "lines rejected");
    require(scheduler.tick(), "lines did not run");
    require(scheduler.submit(repl, "RUN\n"), "RUN rejected");
    for (int tick = 0; tick < 2000; ++tick) {
        if (tick > 10) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        const auto info = scheduler.task(repl);
        if (tick > 1 && info && info->status == ql32::vm::TaskStatus::WaitingInput) break;
        scheduler.tick();
    }
}

void testSpillRecoveryFilesSurviveResetsAndFaults() {
    auto memory = std::make_shared<FakeMemory>();
    ql32::runtime::AdmissionPolicy policy;
    policy.programSpillPath = "FFS:.q32-run";
    memory->setAdmissionPolicy(policy);
    auto storage = std::make_shared<ProgramStorage>();
    const auto makeScheduler = [&] {
        ql32::vm::Services services;
        services.memory = memory;
        services.storage = storage;
        return std::make_unique<ql32::vm::SessionScheduler>(std::move(services), 16);
    };

    // A leftover from a previous boot must never be overwritten or deleted.
    for (int id = 1; id <= 400; ++id) {
        storage->files["FFS:.q32-run-" + std::to_string(id)] = "10 PRINT \"OLD\"\n";
        storage->files["FFS:.q32-run-" + std::to_string(id) + ".meta"] = "old";
    }
    std::ostringstream output;
    ql32::vm::TaskId repl = 0;
    auto first = makeScheduler();
    runSpillProgram(*first, output, repl);
    std::string firstSpill;
    for (const auto& file : storage->files)
        if (file.first.size() > 2 && file.first.compare(file.first.size() - 2, 2, ".1") == 0)
            firstSpill = file.first;
    require(!firstSpill.empty() && storage->files.count(firstSpill + ".meta"),
            [&] { std::string s = "spill did not pick an unused recovery name:"; for (auto& f : storage->files) s += " " + f.first; return s; }().c_str());
    for (int id = 1; id <= 400; ++id)
        require(storage->files["FFS:.q32-run-" + std::to_string(id)] == "10 PRINT \"OLD\"\n" &&
                    storage->files["FFS:.q32-run-" + std::to_string(id) + ".meta"] == "old",
                "orphan recovery file was overwritten");

    // Reset while the program is spilled: the files stay for the user.
    first.reset();
    require(storage->files.count(firstSpill) &&
                storage->files[firstSpill].find("20 PAUSE 50") != std::string::npos,
            "reset removed the recovery file");

    // Damaged recovery file: restoring fails and keeps the file.
    auto second = makeScheduler();
    std::ostringstream output2;
    ql32::vm::TaskId repl2 = 0;
    runSpillProgram(*second, output2, repl2);
    std::string spilled;
    for (const auto& file : storage->files)
        if (file.first != firstSpill && file.first.find(".meta") == std::string::npos &&
            file.first.size() > 2 && file.first.compare(file.first.size() - 2, 2, ".1") == 0)
            spilled = file.first;
    require(!spilled.empty(), "second session did not spill");
    storage->files[spilled][3] = 'X';
    output2.str("");
    require(second->submit(repl2, "LIST\n"), "LIST rejected");
    for (int tick = 0; tick < 20; ++tick) second->tick();
    const auto failed = second->task(repl2);
    require((output2.str() + (failed ? failed->error : std::string())).find("damaged") != std::string::npos,
            "damaged recovery file not reported");
    require(storage->files.count(spilled) && storage->files.count(spilled + ".meta"),
            "damaged recovery file was deleted");
}

void testSpillWriteFailureKeepsProgramInRam() {
    auto memory = std::make_shared<FakeMemory>();
    ql32::runtime::AdmissionPolicy policy;
    policy.programSpillPath = "FFS:.q32-run";
    memory->setAdmissionPolicy(policy);
    auto storage = std::make_shared<ProgramStorage>();
    storage->failWrites = true;
    ql32::vm::Services services;
    services.memory = memory;
    services.storage = storage;
    ql32::vm::SessionScheduler scheduler(std::move(services), 16);
    std::ostringstream output;
    ql32::vm::TaskId repl = 0;
    runSpillProgram(scheduler, output, repl);
    require(countRecoveryFiles(*storage) == 0, "failed spill left recovery files");
    require(output.str().find("B") != std::string::npos, "RUN did not finish after spill failure");
    output.str("");
    require(scheduler.submit(repl, "LIST\n"), "LIST rejected");
    for (int tick = 0; tick < 20; ++tick) scheduler.tick();
    require(output.str().find("20 PAUSE 50") != std::string::npos,
            "program lost after a failed spill");
}

void testSpillMissingFileIsReportedNotSilentlyEmptied() {
    auto memory = std::make_shared<FakeMemory>();
    ql32::runtime::AdmissionPolicy policy;
    policy.programSpillPath = "FFS:.q32-run";
    memory->setAdmissionPolicy(policy);
    auto storage = std::make_shared<ProgramStorage>();
    ql32::vm::Services services;
    services.memory = memory;
    services.storage = storage;
    ql32::vm::SessionScheduler scheduler(std::move(services), 16);
    std::ostringstream output;
    ql32::vm::TaskId repl = 0;
    runSpillProgram(scheduler, output, repl);
    require(countRecoveryFiles(*storage) != 0, "program did not spill");
    for (auto it = storage->files.begin(); it != storage->files.end();)
        it = it->first.rfind("FFS:.q32-run", 0) == 0 && it->first.find(".meta") == std::string::npos
                 ? storage->files.erase(it)
                 : std::next(it);
    output.str("");
    require(scheduler.submit(repl, "LIST\n"), "LIST rejected");
    for (int tick = 0; tick < 20; ++tick) scheduler.tick();
    const auto info = scheduler.task(repl);
    require(!output.str().empty() || (info && !info->error.empty()), "missing recovery file not reported");
    require(output.str().find("20 PAUSE 50") == std::string::npos, "phantom listing from a missing file");
}

void testSpillSkipsProgramsBelowMinimumSize() {
    auto memory = std::make_shared<FakeMemory>();
    ql32::runtime::AdmissionPolicy policy;
    policy.programSpillPath = "FFS:.q32-run";
    policy.programSpillMinBytes = 1 << 20;
    memory->setAdmissionPolicy(policy);
    auto storage = std::make_shared<ProgramStorage>();
    ql32::vm::Services services;
    services.memory = memory;
    services.storage = storage;
    ql32::vm::SessionScheduler scheduler(std::move(services), 16);
    std::ostringstream output;
    ql32::vm::TaskId repl = 0;
    runSpillProgram(scheduler, output, repl);
    require(countRecoveryFiles(*storage) == 0, "small program was spilled despite programSpillMinBytes");
}

std::size_t countFilesWithPrefix(const ProgramStorage& storage, const std::string& prefix) {
    std::size_t count = 0;
    for (const auto& file : storage.files)
        if (file.first.rfind(prefix, 0) == 0 && file.first.find(".meta") == std::string::npos) ++count;
    return count;
}

// Spills on a scheduler whose policy prefers SDC: and falls back to FFS:.
void runPreferredSpill(const std::shared_ptr<ProgramStorage>& storage, std::size_t* sdc, std::size_t* ffs) {
    auto memory = std::make_shared<FakeMemory>();
    ql32::runtime::AdmissionPolicy policy;
    policy.programSpillPreferredPath = "SDC:.q32-run";
    policy.programSpillPath = "FFS:.q32-run";
    memory->setAdmissionPolicy(policy);
    ql32::vm::Services services;
    services.memory = memory;
    services.storage = storage;
    std::unordered_map<std::string, std::string> survivors;
    {
        ql32::vm::SessionScheduler scheduler(std::move(services), 16);
        std::ostringstream output;
        ql32::vm::TaskId repl = 0;
        runSpillProgram(scheduler, output, repl);
        survivors = storage->files;
    }
    // A reset never runs destructors: model it by restoring what the spill left behind.
    storage->files = std::move(survivors);
    *sdc = countFilesWithPrefix(*storage, "SDC:.q32-run");
    *ffs = countFilesWithPrefix(*storage, "FFS:.q32-run");
}

// Session ids count up across schedulers in one process; a real reset restarts them, so move the
// leftovers to the id the next scheduler will receive.
void renameLeftoversToNextSession(ProgramStorage& storage) {
    std::unordered_map<std::string, std::string> moved;
    for (auto& file : storage.files) {
        const auto dash = file.first.find("-", file.first.find(".q32-run") + 8);
        const auto end = file.first.find('.', dash);
        const int id = std::stoi(file.first.substr(dash + 1, end == std::string::npos ? end : end - dash - 1));
        moved[file.first.substr(0, dash + 1) + std::to_string(id + 1) +
              (end == std::string::npos ? std::string() : file.first.substr(end))] = file.second;
    }
    storage.files = std::move(moved);
}

void testSpillPrefersSdcAndFallsBackToFfs() {
    std::size_t sdc = 0, ffs = 0;
    auto storage = std::make_shared<ProgramStorage>();
    runPreferredSpill(storage, &sdc, &ffs);
    require(sdc == 1 && ffs == 0, "present SD card was not preferred");

    storage = std::make_shared<ProgramStorage>();
    storage->sdcPresent = false;
    runPreferredSpill(storage, &sdc, &ffs);
    require(sdc == 0 && ffs == 1, "missing SD card did not fall back to FFS");

    storage = std::make_shared<ProgramStorage>();
    storage->sdcFree = 4;
    runPreferredSpill(storage, &sdc, &ffs);
    require(sdc == 0 && ffs == 1, "full SD card did not fall back to FFS");

    storage = std::make_shared<ProgramStorage>();
    storage->sdcWriteProtected = true;
    runPreferredSpill(storage, &sdc, &ffs);
    require(sdc == 0 && ffs == 1 && countFilesWithPrefix(*storage, "SDC:") == 0,
            "write-protected SD card did not fall back cleanly");
}

void testSpillAdoptsLeftoverOnEitherVolumeAndSurvivesCardRemoval() {
    std::size_t sdc = 0, ffs = 0;
    auto storage = std::make_shared<ProgramStorage>();
    runPreferredSpill(storage, &sdc, &ffs);
    require(sdc == 1, "setup spill missing");
    // A reset leaves the SDC leftover; the same program run again must adopt it, not create a second one.
    renameLeftoversToNextSession(*storage);
    runPreferredSpill(storage, &sdc, &ffs);
    require(sdc == 1 && ffs == 0, "identical SDC leftover was not adopted");
    // With the card gone the FFS copy is created; the SDC leftover is untouched.
    storage->sdcPresent = false;
    runPreferredSpill(storage, &sdc, &ffs);
    storage->sdcPresent = true;
    require(ffs == 1 && sdc == 1, "fallback after card removal failed");
}

void testSpillRestoreReportsRemovedCard() {
    auto memory = std::make_shared<FakeMemory>();
    ql32::runtime::AdmissionPolicy policy;
    policy.programSpillPreferredPath = "SDC:.q32-run";
    policy.programSpillPath = "FFS:.q32-run";
    memory->setAdmissionPolicy(policy);
    auto storage = std::make_shared<ProgramStorage>();
    ql32::vm::Services services;
    services.memory = memory;
    services.storage = storage;
    ql32::vm::SessionScheduler scheduler(std::move(services), 16);
    std::ostringstream output;
    ql32::vm::TaskId repl = 0;
    runSpillProgram(scheduler, output, repl);
    require(countFilesWithPrefix(*storage, "SDC:.q32-run") == 1, "setup spill missing");
    storage->sdcPresent = false;
    output.str("");
    require(scheduler.submit(repl, "LIST\n"), "LIST rejected");
    for (int tick = 0; tick < 20; ++tick) scheduler.tick();
    const auto info = scheduler.task(repl);
    require(output.str().find("20 PAUSE 50") == std::string::npos, "phantom listing without the card");
    require(!output.str().empty() || (info && !info->error.empty()), "removed card not reported");
    storage->sdcPresent = true;
    require(countFilesWithPrefix(*storage, "SDC:.q32-run") == 1, "recovery file lost after card removal");
}

void testSpillIgnoresOrphanSidecars() {
    auto memory = std::make_shared<FakeMemory>();
    ql32::runtime::AdmissionPolicy policy;
    policy.programSpillPath = "FFS:.q32-run";
    memory->setAdmissionPolicy(policy);
    auto storage = std::make_shared<ProgramStorage>();
    for (int i = 0; i < 16; ++i)
        storage->files["FFS:.q32-run-1" + (i ? "." + std::to_string(i) : std::string()) + ".meta"] = "stale\n";
    ql32::vm::Services services;
    services.memory = memory;
    services.storage = storage;
    ql32::vm::SessionScheduler scheduler(std::move(services), 16);
    std::ostringstream output;
    ql32::vm::TaskId repl = 0;
    runSpillProgram(scheduler, output, repl);
    std::size_t spilled = 0;
    for (const auto& file : storage->files)
        if (file.first.rfind("FFS:.q32-run", 0) == 0 && file.first.find(".meta") == std::string::npos) ++spilled;
    require(spilled == 1, "orphan sidecars disabled the program spill");
}

void testRunSpillsProgramAndRestoresOnDemand() {
    for (const bool canVerify : {true, false}) {
        auto memory = std::make_shared<FakeMemory>();
        ql32::runtime::AdmissionPolicy policy;
        policy.programSpillPath = "FFS:.q32-run";
        memory->setAdmissionPolicy(policy);
        auto storage = std::make_shared<ProgramStorage>();
        storage->allowOpenRead = canVerify;
        ql32::vm::Services services;
        services.memory = memory;
        services.storage = storage;
        ql32::vm::SessionScheduler scheduler(std::move(services), 16);
        std::ostringstream output;
        const auto repl = scheduler.launchInteractive(output);
        require(scheduler.submit(repl, "10 PRINT \"A\"\n20 PAUSE 50\n30 PRINT \"B\"\n"), "lines rejected");
        require(scheduler.tick(), "lines did not run");
        require(scheduler.submit(repl, "RUN\n"), "RUN rejected");
        bool sawSpill = false;
        for (int tick = 0; tick < 2000; ++tick) {
            if (tick > 10) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            sawSpill = sawSpill || countRecoveryFiles(*storage) != 0;
            const auto info = scheduler.task(repl);
            if (tick > 1 && info && info->status == ql32::vm::TaskStatus::WaitingInput) break;
            scheduler.tick();
        }
        require(sawSpill == canVerify, "spill did not follow verification capability");
        output.str("");
        require(scheduler.submit(repl, "LIST\n"), "LIST rejected");
        for (int tick = 0; tick < 20; ++tick) scheduler.tick();
        require(output.str().find("20 PAUSE 50") != std::string::npos,
                "program was not restored for LIST");
        require(countRecoveryFiles(*storage) == 0, "recovery file not removed after restore");
        require(scheduler.submit(repl, "25 PRINT 1\nSAVE \"x\"\n"), "edit rejected");
        for (int tick = 0; tick < 20; ++tick) scheduler.tick();
        require(storage->files["x"].find("25 PRINT 1\n") != std::string::npos &&
                    storage->files["x"].find("30 PRINT \"B\"") != std::string::npos,
                "restored program lost lines");
    }
}

void testAdmissionRefusesWorkersAndModeGrowthWhenMemoryIsLow() {
    auto memory = std::make_shared<FakeMemory>();
    ql32::runtime::AdmissionPolicy policy;
    policy.workerTotalBytes = 14000;
    policy.workerContiguousBytes = 6000;
    policy.displayModeGuard = true;
    memory->setAdmissionPolicy(policy);
    auto presenter = std::make_shared<ModeFramePresenter>();
    auto graphics = std::make_shared<ql32::graphics::WindowedService>(320, 200, presenter);
    auto displayModes = std::make_shared<TestDisplayModes>();
    ql32::vm::Services services;
    services.memory = memory;
    services.graphics = graphics;
    services.displayModes = displayModes;
    ql32::vm::SessionScheduler scheduler(std::move(services), 16);
    std::ostringstream output;

    const auto ok = scheduler.launchWorker("PRINT 1\n", output);
    require(scheduler.cancel(ok) && scheduler.reap(ok), "admitted worker not reaped");

    memory->free = 13000;
    std::string message;
    try { scheduler.launchWorker("PRINT 1\n", output); }
    catch (const ql32::runtime::Error& e) {
        require(e.code() == ql32::runtime::ErrorCode::OutOfMemory, "wrong error code");
        message = e.what();
    }
    require(message.find("need 14000 bytes free (6000 contiguous), have 13000 free, "
                         "50000 largest") != std::string::npos,
            ("low free memory did not refuse a worker clearly: " + message).c_str());
    require(scheduler.tasks().empty(), "refused worker left a task behind");

    memory->free = 100000;
    memory->largest = 5000;
    bool refused = false;
    try { scheduler.launch("PRINT 1\n", output); }
    catch (const ql32::runtime::Error&) { refused = true; }
    require(refused, "fragmented heap did not refuse a launch");

    memory->largest = 50000;
    memory->free = 1000;
    const auto supervisor = scheduler.launchInteractive(output);
    require(scheduler.submit(supervisor, "MODE 640x480\n") && scheduler.tick(),
            "MODE not dispatched");
    const auto info = scheduler.task(supervisor);
    require(displayModes->current == "320x200" &&
                (output.str() + info->error + info->errorDetail)
                        .find("not enough memory for display mode 640x480") !=
                    std::string::npos,
            ("MODE growth was not refused when memory is low: " + output.str() +
             info->error).c_str());

    memory->free = 400000;
    require(scheduler.submit(supervisor, "MODE 640x480\n") && scheduler.tick() &&
                displayModes->current == "640x480",
            "MODE growth was refused despite enough memory");
    memory->free = 100;
    require(scheduler.submit(supervisor, "MODE 320x200\n") && scheduler.tick() &&
                displayModes->current == "320x200",
            "shrinking MODE was refused");
}

void testAdmissionDisabledByDefault() {
    auto memory = std::make_shared<FakeMemory>();
    memory->free = 1;
    memory->largest = 1;
    ql32::vm::Services services;
    services.memory = memory;
    ql32::vm::SessionScheduler scheduler(std::move(services), 16);
    std::ostringstream output;
    const auto id = scheduler.launchWorker("PRINT 1\n", output);
    require(scheduler.cancel(id), "default policy refused a worker");
}

void testCanvasAdmissionNeedsContiguousBlockPlusHeadroom() {
    FakeMemory memory;
    memory.free = 60000;
    memory.largest = 17000;
    require(!memory.canvasFailure(38400), "canvas guard fired while disabled");
    ql32::runtime::AdmissionPolicy policy;
    policy.canvasGuard = true;
    policy.canvasHeadroomBytes = 8192;
    memory.setAdmissionPolicy(policy);
    const auto refusal = memory.canvasFailure(38400);
    require(refusal && refusal->find("38400") != std::string::npos &&
                refusal->find("17000 largest") != std::string::npos,
            "canvas admission did not refuse a block larger than the largest free block");
    memory.largest = 50000;
    require(!memory.canvasFailure(38400), "canvas admission refused a canvas that fits");
    memory.free = 40000;
    require(memory.canvasFailure(38400).has_value(),
            "canvas admission ignored required headroom");
}

void testBasicProgramChangesModeWhileWorkersRunAndQueriesMode() {
    auto presenter = std::make_shared<ModeFramePresenter>();
    auto graphics = std::make_shared<ql32::graphics::WindowedService>(320, 200, presenter);
    auto displayModes = std::make_shared<TestDisplayModes>();
    ql32::vm::Services services;
    services.graphics = graphics;
    services.displayModes = displayModes;
    ql32::vm::SessionScheduler scheduler(std::move(services), 16);
    std::ostringstream output;
    std::ostringstream workerOutput;
    const auto supervisor = scheduler.launchInteractive(output,
        "MODE 1,1\nPRINT #0,MODE(0);\",\";MODE(1)\n");
    require(scheduler.setWindowMode(ql32::runtime::WindowMode::Isolated),
            "could not enable isolated task viewports for the mode-change test");
    const auto worker = scheduler.launchWorker(
        "REPeat forever\n  PAUSE 1\nEND REPeat forever\n", workerOutput);
    for (int tick = 0; tick < 200 && output.str().find("1,1") == std::string::npos; ++tick)
        (void)scheduler.tick();

    require(scheduler.task(supervisor) &&
                scheduler.task(supervisor)->status == ql32::vm::TaskStatus::WaitingInput &&
                scheduler.task(worker) &&
                scheduler.task(worker)->status != ql32::vm::TaskStatus::Completed &&
                displayModes->current == "640x480" &&
                displayModes->currentOptions == 1 &&
                graphics->displaySize() ==
                    std::pair<std::uint32_t, std::uint32_t>{640, 480} &&
                scheduler.task(worker)->viewport.canvasWidth == 320 &&
                scheduler.task(worker)->viewport.canvasHeight == 480 &&
                output.str().find("1,1") != std::string::npos,
            "compiled MODE did not switch/query display mode with an active worker");
}

} // namespace

void testTickBatchHonoursBudgetIdleAndUiWait() {
    struct Fake {
        int slices = 0;
        int limit = 0;
        int uiAfter = -1;
        bool tick() { if (slices >= limit) return false; ++slices; return true; }
        bool hasWaitingUiTask() const { return slices == uiAfter; }
    };
    std::uint64_t clock = 0;
    const auto now = [&] { return clock += 100; };
    Fake idle;
    require(!ql32::vm::tickBatch(idle, 5000, now) && idle.slices == 0, "idle scheduler reports no slice");
    Fake busy{0, 1000};
    require(ql32::vm::tickBatch(busy, 1000, now) && busy.slices > 1 && busy.slices < 20,
            "batch runs several slices within the budget");
    Fake one{0, 1000};
    require(ql32::vm::tickBatch(one, 0, now) && one.slices == 1, "zero budget runs one slice");
    Fake ui{0, 1000, 3};
    require(ql32::vm::tickBatch(ui, 1000000, now) && ui.slices == 3, "UI wait ends the batch");
    Fake few{0, 4};
    require(ql32::vm::tickBatch(few, 1000000, now) && few.slices == 4, "batch stops when nothing is runnable");
}

void testPrivilegedWorkerRunsSupervisorStatements() {
    ql32::vm::SessionScheduler scheduler({}, 128);
    std::ostringstream out;
    const auto victim = scheduler.launchWorker("PRINT 1\n", out);
    const std::string program = "slice = 3\nSLICE 24\nPRIORITY " + std::to_string(victim) +
                                ",9\nPRINT slice\n";
    const auto plain = scheduler.launchWorker("SLICE 24\n", out);
    const auto granted = scheduler.launchWorker(program, out);
    require(scheduler.setPrivileged(granted), "grant failed");
    for (int i = 0; i < 40; ++i) (void)scheduler.tick();
    require(scheduler.task(plain)->error.find("supervisor-only") != std::string::npos,
            (std::string("unprivileged: ") + scheduler.task(plain)->error + "|" + out.str()).c_str());
    require(scheduler.task(granted)->error.empty(),
            (std::string("privileged worker failed: ") + scheduler.task(granted)->error).c_str());
    require(scheduler.instructionBudget() == 24, "SLICE statement not applied");
    require(scheduler.task(victim)->priority == 9, "PRIORITY statement not applied");
    require(out.str().find("3") != std::string::npos, "soft name still a variable");
}

void testTaskArgumentVisibleToWorker() {
    ql32::vm::SessionScheduler scheduler({}, 128);
    std::ostringstream out;
    const auto worker = scheduler.launchWorker("arg$ = \"v\"\nPRINT ARG$();arg$\n", out);
    scheduler.setTaskArgument(worker, "scene=3");
    for (int i = 0; i < 20; ++i) (void)scheduler.tick();
    require(out.str() == "scene=3v\n", ("ARG$ got: " + out.str()).c_str());
}

void testTaskMessaging() {
    ql32::vm::SessionScheduler scheduler({}, 128);
    std::ostringstream out;
    const auto receiver = scheduler.launchWorker(
        "REPeat wait\n"
        "  IF MSGCOUNT() >= 2 THEN EXIT wait\n"
        "  PAUSE 0\n"
        "END REPeat wait\n"
        "PRINT MSGRECV$();\"|\";MSGRECV$();\"|\";MSGRECV$();\"|\";MSGCOUNT()\n", out);
    std::ostringstream sendOut;
    const auto sender = scheduler.launchWorker(
        "id = VAL(ARG$())\n"
        "MSGSEND id, \"hello\"\n"
        "MSGSEND id, \"from \" & STR$(MYTASK())\n", sendOut);
    scheduler.setTaskArgument(sender, std::to_string(receiver));
    for (int i = 0; i < 200; ++i) (void)scheduler.tick();
    require(out.str() == "hello|from " + std::to_string(sender) + "||0\n",
            ("messaging got: " + out.str() + sendOut.str() + scheduler.task(receiver)->error + "/" + scheduler.task(sender)->error).c_str());
    require(scheduler.task(sender)->error.empty(), "sender failed");

    ql32::vm::SessionScheduler limits({}, 128);
    std::ostringstream limitOut;
    const auto idle = limits.launchWorker("PAUSE 100000\n", limitOut);
    const auto flooder = limits.launchWorker(
        "id = VAL(ARG$())\n"
        "FOR i = 1 TO 16 : MSGSEND id, \"m\" : NEXT i\n"
        "TRAP MSGSEND id, \"overflow\"\n"
        "PRINT \"full \"; ERR\n"
        "TRAP MSGSEND 9999, \"x\"\n"
        "PRINT \"gone \"; ERR\n", limitOut);
    limits.setTaskArgument(flooder, std::to_string(idle));
    for (int i = 0; i < 200; ++i) (void)limits.tick();
    require(limitOut.str().find("full ") != std::string::npos &&
            limitOut.str().find("gone ") != std::string::npos,
            ("mailbox limits got: " + limitOut.str() + limits.task(flooder)->error).c_str());
}

int main() {
    testTaskMessaging();
    testTaskArgumentVisibleToWorker();
    testPrivilegedWorkerRunsSupervisorStatements();
    testTickBatchHonoursBudgetIdleAndUiWait();
    testAdmissionRefusesWorkersAndModeGrowthWhenMemoryIsLow();
    testAdmissionDisabledByDefault();
    testCanvasAdmissionNeedsContiguousBlockPlusHeadroom();
    testRoundRobinSlicesKeepSessionsIndependent();
    testUiWaitDoesNotBlockOtherSessions();
    testListFormatColourSwitchesInkAndRestoresIt();
    testOptionalPagerSuspendsOnlyReplAndContinuesTail();
    testInteractiveSessionUsesSlicesAndKeepsReplState();
    testStopContinueReturnsToPromptWithoutSuspendingSession();
    testEditPrefillIsDeliveredToInteractiveInputHost();
    testRenumberListRangesAndEditNavigation();
    testInteractiveStartupProgramSharesReplSession();
    testInteractiveStartupKeepsOpenedGraphicsWindows();
    testInteractiveSessionRecoversFromCommandErrors();
    testSchedulerOffersNonAllocatingTaskStatusAndErrorViews();
    testInteractiveUiWaitResumesThroughScheduler();
    testInteractiveRunUnwindsReplAndContinuesTrailingCommands();
    testBreakDuringDeferredRunDiscardsTrailingCommands();
    testSmoothWeightedRoundRobinMatchesReferenceSequence();
    testZeroPriorityTaskIsNeverSelected();
    testWeightedPolicyResetsForRemovalAndPriorityChanges();
    testPriorityWeightsChangeFrequency();
    testSchedulerReleasesTaskBookkeepingAfterWorkerBursts();
    testSupervisorCanSetSliceAndWorkerPriority();
    testRunCompletionRestoresAutomaticGraphicsUpdatesForConsole();
    testIdleWorkerRetainsItsWindowWhenAnotherWorkerStarts();
    testCancellingWorkerDiscardsItsGraphicsAllocations();
    testSupervisorTaskViewportUsesTaskToSessionMapping();
    testWorkerCanvasIsLazyAndTileSizedInIsolatedMode();
    testBasicTaskViewCommandIsSupervisorOnly();
    testFinishedRunFreezesWindowsOnlyWhenPolicyAsksForIt();
    testRunSpillsProgramAndRestoresOnDemand();
    testVerCommandReportsVersion();
    testSpillRecoveryFilesSurviveResetsAndFaults();
    testSpillWriteFailureKeepsProgramInRam();
    testSpillMissingFileIsReportedNotSilentlyEmptied();
    testSpillIgnoresOrphanSidecars();
    testSpillPrefersSdcAndFallsBackToFfs();
    testSpillAdoptsLeftoverOnEitherVolumeAndSurvivesCardRemoval();
    testSpillRestoreReportsRemovedCard();
    testSpillSkipsProgramsBelowMinimumSize();
    testSupervisorWindowModeTilesTasksAndRestoresSharedDisplay();
    testSincosWorkerTaskViewOffsetBounce();
    testSupervisorCanToggleDebugBar();
    testDebugBarOnAsProgramStatement();
    testDebugBarFormat();
    testSupervisorSetsDebugBarFormat();
    testTaskDisplayName();
    testTasksUsesDefaultAndExplicitPrintChannels();
    testKillConfirmationUsesConsoleChannel();
    testKillRemovesCompletedAndFailedTaskRecords();
    testKillReleasesRunningWorkerRecord();
    testTaskSupportsCommandAndFunctionSyntax();
    testCompletedTaskCanBeReapedExplicitly();
    testTaskWaitResumesCallerAndExposesChildStatus();
    testAltTabCyclesLiveTasksIncludingNonInteractiveTasks();
    testWaitTaskResumesAfterDialogAndMenu();
    testTaskWaitReturnsChildErrorContext();
    testTaskAndVmPausePreserveRunnableSessions();
    testPauseWaitIsCooperativeAndUsesMilliseconds();
    testBreakPreservesInteractiveSessionAndStopAllReturnsSupervisor();
    testRebootInteractiveCommandCallsSystemService();
    testSupervisorCanListAndChangeDisplayMode();
    testBasicProgramChangesModeWhileWorkersRunAndQueriesMode();
    return 0;
}
