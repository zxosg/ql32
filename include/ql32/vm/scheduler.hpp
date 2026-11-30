#pragma once

#include "ql32/interpreter.hpp"
#include "ql32/runtime/error.hpp"
#include "ql32/runtime/display_mode.hpp"
#include "ql32/runtime/clock.hpp"
#include "ql32/runtime/music.hpp"
#include "ql32/vm/smooth_weighted_round_robin.hpp"

#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <list>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace ql32::vm {

using TaskId = std::uint64_t;

enum class TaskStatus {
    Runnable,
    WaitingUi,
    WaitingInput,
    WaitingChannel,
    WaitingTask,
    WaitingTime,
    DebugPaused,
    Completed,
    Failed,
    Cancelled
};

struct TaskInfo {
    TaskId id = 0;
    TaskStatus status = TaskStatus::Runnable;
    std::string error;
    runtime::ErrorCode errorCode = runtime::ErrorCode::None;
    std::string errorDetail;
    bool interactive = false;
    bool supervisor = false;
    std::uint32_t priority = 4;
    std::uint32_t resumePriority = 4;
    bool paused = false;
    std::size_t openChannels = 0;
    graphics::TaskViewport viewport{};
    std::string name;
    bool privileged = false;
};

struct Services {
    std::shared_ptr<runtime::StorageService> storage;
    std::shared_ptr<runtime::ChannelService> channels;
    std::shared_ptr<ui::Service> ui;
    std::shared_ptr<graphics::Service> graphics;
    std::shared_ptr<runtime::NetworkService> network;
    std::shared_ptr<runtime::MemoryService> memory;
    std::shared_ptr<runtime::SystemControlService> systemControl;
    std::shared_ptr<runtime::CpuFrequencyService> cpuFrequency;
    std::shared_ptr<runtime::DisplayModeService> displayModes;
    std::shared_ptr<runtime::SystemInfoService> systemInfo;
    std::shared_ptr<runtime::MusicService> music;
    std::shared_ptr<runtime::ClockService> clock;
};

// Cooperative, single-threaded weighted scheduler. Each task owns one
// Interpreter/session; UI presenters and hardware adapters are driven by the
// host between tick() calls. Output streams must outlive their tasks.
class SessionScheduler {
public:
    static constexpr std::uint32_t MaximumPriority = runtime::maximumTaskPriority;
    static constexpr std::size_t MaximumInstructionBudget =
        runtime::maximumInstructionBudget;

    explicit SessionScheduler(Services services = {},
                              std::size_t instructionBudget = 128);
    ~SessionScheduler();
    SessionScheduler(const SessionScheduler&) = delete;
    SessionScheduler& operator=(const SessionScheduler&) = delete;

    // An optional name is the source path; tasks list its short display form.
    TaskId launch(std::string source, std::ostream& output, std::string name = {});
    TaskId launchWorker(std::string source, std::ostream& output,
                        std::string name = {});
    void setTaskArgument(TaskId id, std::string argument);
    bool sendMessage(TaskId id, std::string text);
    bool setPrivileged(TaskId id);
    bool isPrivileged(TaskId id) const;
    TaskId launchAndWait(std::string source, std::ostream& output, TaskId parent,
                         std::string name = {});
    // Creates a persistent interactive session. An optional initial program
    // runs as source before the session begins accepting REPL input.
    TaskId launchInteractive(std::ostream& output, std::string initialProgram = {});
    bool submit(TaskId id, std::string source);
    std::optional<InteractiveLineEdit> takePendingLineEdit(TaskId id) noexcept;
    std::optional<InteractiveLineEdit> navigateProgramEdit(TaskId id,
                                                            int currentLine,
                                                            int direction);
    bool logon(TaskId id);
    TaskId logoff();
    TaskId focusedTask() const noexcept;
    runtime::SessionId keyInputSession() const noexcept;
    bool focusNextTask();
    std::size_t focusedTaskNumber() const noexcept;
    // Number of the task owning the music stream (as in focusedTaskNumber); 0 when none.
    std::size_t musicTaskNumber() const noexcept;
    bool suspendTask(TaskId id) noexcept;
    bool resumeTask(TaskId id) noexcept;
    std::optional<bool> toggleTaskPaused(TaskId id) noexcept;
    bool taskPaused(TaskId id) const noexcept;
    bool executionPaused() const noexcept { return executionPaused_; }
    bool toggleExecutionPaused() noexcept {
        executionPaused_ = !executionPaused_;
        return executionPaused_;
    }
    bool breakTaskExecution(TaskId id);
    void stopWorkersAndReturnToSupervisor();
    std::size_t instructionBudget() const noexcept { return instructionBudget_; }
    bool setInstructionBudget(std::size_t budget) noexcept;
    bool setTaskPriority(TaskId id, std::uint32_t priority) noexcept;
    bool debugAttach(TaskId id);
    bool debugSetBreakpoint(TaskId id, int line, bool enabled = true);
    bool debugResume(TaskId id, runtime::DebugResumeMode mode);
    bool debugPause(TaskId id);
    bool debugSetDiagnostics(TaskId id, bool enabled, bool trace = false);
    bool debugResetDiagnostics(TaskId id);
    std::optional<runtime::DebugSnapshot> debugInspect(TaskId id) const;
    std::vector<runtime::DebugBreakpointInfo> debugBreakpoints(TaskId id) const;
    std::optional<runtime::DebugValue> debugEvaluate(
        TaskId id, const std::string& expression) const;
    bool debugAddWatch(TaskId id, std::string expression);
    bool debugRemoveWatch(TaskId id, const std::string& expression);
    std::vector<runtime::ChannelInfo> taskChannels(TaskId id) const;
    bool setTaskViewport(TaskId id, graphics::TaskViewport viewport);
    runtime::WindowMode windowMode() const noexcept { return windowMode_; }
    bool setWindowMode(runtime::WindowMode mode);
    bool displayGeometryChanged();
    std::string takeError(TaskId id);
    bool tick();
    bool cancel(TaskId id);
    bool kill(TaskId id);
    // Removes a terminal task and releases its retained interpreter/result.
    // Results remain queryable until this is called.
    bool reap(TaskId id);
    std::optional<TaskInfo> task(TaskId id) const;
    std::vector<TaskInfo> tasks() const;
    std::optional<TaskStatus> taskStatus(TaskId id) const noexcept;
    std::size_t activeTaskCount() const noexcept;
    bool hasWaitingUiTask() const noexcept;
    // Visits and clears pending errors without allocating a TaskInfo snapshot.
    // The callback must not mutate this scheduler.
    void visitTaskErrors(void (*visitor)(TaskId, const char*, void*),
                         void* context);

private:
    struct Task;
    void removeFromSchedule(Task& task) noexcept;
    bool reflowIsolatedViewports(bool includeManual = false);
    bool reflowSharedViewports();
    void resetScheduleCredits() noexcept;
    Services services_;
    std::shared_ptr<runtime::TaskControlService> taskControl_;
    std::size_t instructionBudget_;
    runtime::WindowMode windowMode_ = runtime::WindowMode::Shared;
    bool executionPaused_ = false;
    TaskId nextId_ = 1;
    TaskId supervisorId_ = 0;
    TaskId focusedTaskId_ = 0;
    // Each node belongs to one task and is released with it. Unlike a vector,
    // this does not retain a high-water allocation after a worker burst.
    std::list<std::unique_ptr<Task>> tasks_;
};

} // namespace ql32::vm
