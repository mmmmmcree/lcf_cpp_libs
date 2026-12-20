#pragma once

#include "app/workspace_state.h"
#include "console/vt_stream_adapter.h"
#include "pty/pty_process.h"
#include "ui/ui_types.h"

#include <console/Console.h>

#include <atomic>
#include <chrono>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace lcf::console_app {

class PtyPollerHost;

// Layer 2 Pipeline A (1D): PtyProcess -> VtStreamAdapter -> lcf::console::Console.
// Keeps PTY transport (pty/) and 1D console/log semantics decoupled.
class ConsolePtyPipeline
{
public:
    ConsolePtyPipeline() = default;
    ~ConsolePtyPipeline() { this->shutdown(); }
    ConsolePtyPipeline(const ConsolePtyPipeline &) = delete;
    ConsolePtyPipeline & operator=(const ConsolePtyPipeline &) = delete;
public:
    bool init(
        PtyPollerHost & poller_host,
        lcf::console::Console & console,
        WorkspaceState & workspace,
        lcf::pty::utils::AnyWakeableRef ui_wake_target);
    void shutdown();

    void runShellCommand(std::string_view command_line);
    void attachProcess(std::string_view program, std::span<const std::string> args, std::string_view label);
    void detach();
    bool writeLine(std::string_view utf8_line);
    bool sendInterrupt();
    bool sendEof();
    void resize(GridDimensions size);

    bool isRunning() const noexcept { return m_pty.isRunning(); }
    ConsoleProcessStatus getViewStatus() const;
    std::optional<lcf::pty::ExitStatus> getLastExitStatus() const noexcept { return m_pty.getLastExitStatus(); }
    bool waitForIdle(std::chrono::milliseconds timeout) { return m_pty.waitForIdle(timeout); }
private:
    lcf::console::Console * m_console_p = nullptr;
    WorkspaceState * m_workspace_p = nullptr;
    PtyProcess m_pty {};
    VtStreamAdapter m_adapter {};
    std::atomic<bool> m_attached_repl {false};
};

} // namespace lcf::console_app
