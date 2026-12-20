#pragma once

#include "app/workspace_state.h"
#include "pty/pty_process.h"
#include "ui/ui_types.h"
#include "vterm/terminal_emulator.h"

#include <chrono>
#include <memory_resource>
#include <string>
#include <string_view>

namespace lcf::console_app {

class PtyPollerHost;

// Layer 2 Pipeline B (2D): PtyProcess <-> TerminalEmulator (lcf::vterm).
// Directly couples raw PTY bytes with 2D VT state, replies, resize settle, and encoded input.
class TerminalPipeline
{
public:
    TerminalPipeline() = default;
    ~TerminalPipeline() { this->shutdown(); }
    TerminalPipeline(const TerminalPipeline &) = delete;
    TerminalPipeline & operator=(const TerminalPipeline &) = delete;
public:
    bool init(
        PtyPollerHost & poller_host,
        WorkspaceState & workspace,
        lcf::vterm::utils::AnyWakeableRef screen_wake_target,
        lcf::pty::utils::AnyWakeableRef pty_wake_target);
    void shutdown();

    void setInitialWorkingDirectory(std::string_view cwd);
    void startDefaultShell(std::string_view cwd_override = {});
    void startShellCommand(std::string_view command_line, std::string_view label = {}, std::string_view cwd_override = {});
    void stop();
    void clearScreen();
    void applyInputActions(const TerminalInputActions & actions);

    std::string resolveWorkingDirectory(std::string_view cwd_override = {}) const;
    const TerminalEmulator & getEmulator() const noexcept { return m_emulator; }
    TerminalStatus getViewStatus() const;
    bool waitForIdle(std::chrono::milliseconds timeout) { return m_pty.waitForIdle(timeout); }
private:
    void sendKey(lcf::vterm::KeyEvent event);
    void sendText(std::string_view utf8_text);
    void sendPaste(std::string_view utf8_text);
    void sendMouse(lcf::vterm::MouseEvent event);
    void sendFocus(bool focused);
    void flushOutputBatch();
private:
    WorkspaceState * m_workspace_p = nullptr;
    TerminalEmulator m_emulator {};
    PtyProcess m_pty {};
    std::string m_initial_cwd {};
    std::pmr::string m_output_batch {};
};

} // namespace lcf::console_app
