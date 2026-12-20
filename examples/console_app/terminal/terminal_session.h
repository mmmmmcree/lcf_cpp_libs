#pragma once

#include <pty/PseudoTerminal.h>
#include <vterm/VirtualTerminal.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <expected>
#include <memory_resource>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <thread>
#include <variant>

namespace lcf::console_app {

struct TerminalViewStatus
{
    bool m_running = false;
    bool m_started_once = false;
    std::string m_label {};
    lcf::vterm::TerminalSize m_size {};
    std::optional<lcf::pty::ExitStatus> m_last_exit {};
};

// Full 2D terminal emulator loop on a single I/O thread:
// lcf::pty raw output -> lcf::vterm::VirtualTerminal::feed() -> pull readReplies() -> m_pty.write().
class TerminalSession
{
public:
    TerminalSession() = default;
    ~TerminalSession() { this->shutdown(); }
    TerminalSession(const TerminalSession &) = delete;
    TerminalSession & operator=(const TerminalSession &) = delete;
public:
    bool init(lcf::vterm::utils::AnyWakeableRef ui_wake);
    void shutdown();

    void startDefaultShell();
    void startShellCommand(std::string_view command_line, std::string_view label = {});
    void stop();
    void clearScreen();

    void sendKey(lcf::vterm::KeyEvent event);
    void sendText(std::string_view utf8_text);
    void sendPaste(std::string_view utf8_text);
    void sendMouse(lcf::vterm::MouseEvent event);
    void sendFocus(bool focused);
    void resize(lcf::vterm::TerminalSize size);

    void setWorkingDirectory(std::string_view dir);
    std::string getWorkingDirectory() const;
    bool isRunning() const noexcept { return m_running.load(std::memory_order_acquire); }
    TerminalViewStatus getStatus() const;
    lcf::vterm::ScreenBufferCapacity getScreenBufferCapacity() const noexcept;
    std::expected<lcf::vterm::ReadStatus, std::error_code> readScreen(
        lcf::vterm::ScreenBuffer & target, std::size_t scroll_offset = 0u) const noexcept;
    bool waitForIdle(std::chrono::milliseconds timeout);
private:
    struct SpawnRequest
    {
        lcf::pty::SpawnOptions m_options {};
        std::string m_label {};
    };
    struct StopRequest {};
    using PendingRequest = std::variant<std::monostate, SpawnRequest, StopRequest>;

    void ioThreadMain();
    void processPendingRequest();
    void processPendingResize();
    void executeSpawn(SpawnRequest request);
    void executeStop();
    void executeResize(lcf::vterm::TerminalSize size);
    void flushOutputBatch();
    void onPtyOutput(std::string_view raw_bytes);
    void onPtyExit(lcf::pty::ExitStatus status);
    void postRequest(PendingRequest request);
    void notifyUi() const noexcept;
private:
    lcf::vterm::utils::AnyWakeableRef m_ui_wake {};
    lcf::pty::PseudoTerminal m_pty {};
    lcf::vterm::VirtualTerminal m_vterm {};
    std::thread m_io_thread {};
    mutable std::mutex m_mutex {};
    // Keeps vterm resize() + post-resize output flush atomic relative to UI readScreen() snapshots.
    mutable std::shared_mutex m_screen_gate_mutex {};
    std::condition_variable m_idle_cv {};
    PendingRequest m_pending_request {};
    std::optional<lcf::vterm::TerminalSize> m_pending_resize {};
    std::pmr::string m_output_batch {};
    std::string m_working_directory {};
    std::string m_label {};
    lcf::vterm::TerminalSize m_size {100u, 32u};
    lcf::vterm::TerminalSize m_pty_size {0u, 0u};
    std::optional<lcf::pty::ExitStatus> m_last_exit {};
    bool m_started_once = false;
    bool m_request_in_flight = false;
    std::atomic<bool> m_running {false};
    std::atomic<bool> m_stopping {false};
};

} // namespace lcf::console_app
