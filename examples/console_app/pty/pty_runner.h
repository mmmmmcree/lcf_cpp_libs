#pragma once

#include "pty/vt_stream_adapter.h"

#include <console/Console.h>
#include <pty/PseudoTerminal.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <expected>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <variant>

namespace lcf::console_app {

struct PtyViewStatus
{
    bool m_running = false;
    bool m_attached_repl = false;
    std::string m_label {};
    std::string m_working_directory {};
    lcf::pty::TerminalSize m_size {};
    double m_elapsed_seconds = 0.0;
};

// Runs PseudoTerminal's I/O loop (spawn -> drainReadyIo/wait -> close) on a dedicated thread, accepts caller-thread
// writeLine/sendSignal/resize controls, and bridges raw output through VtStreamAdapter into the 1D lcf::console view.
class PtyRunner
{
public:
    PtyRunner() = default;
    ~PtyRunner() { this->shutdown(); }
    PtyRunner(const PtyRunner &) = delete;
    PtyRunner & operator=(const PtyRunner &) = delete;
public:
    bool init(lcf::console::Console & console, lcf::pty::utils::AnyWakeableRef ui_wake);
    void shutdown();

    void runShellCommand(std::string_view command_line);
    void attachProcess(std::string_view program, std::span<const std::string> args, std::string_view label);
    void detach();
    bool writeLine(std::string_view utf8_line);
    bool sendInterrupt();
    bool sendEof();
    void resize(lcf::pty::TerminalSize size);

    std::expected<std::string, std::string> setWorkingDirectory(std::string_view path);
    std::string getWorkingDirectory() const;
    bool isRunning() const noexcept { return m_running.load(std::memory_order_acquire); }
    PtyViewStatus getStatus() const;
    std::optional<lcf::pty::ExitStatus> getLastExitStatus() const noexcept;
    bool waitForIdle(std::chrono::milliseconds timeout);
private:
    struct SpawnRequest
    {
        lcf::pty::SpawnOptions m_options {};
        std::string m_label {};
        bool m_attached_repl = false;
    };

    struct DetachRequest {};

    using PendingRequest = std::variant<std::monostate, SpawnRequest, DetachRequest>;

    void ioThreadMain();
    void processPendingRequest();
    void executeSpawn(const SpawnRequest & request);
    void executeDetach();
    void onPtyOutput(std::string_view raw_chunk);
    void onPtyExit(lcf::pty::ExitStatus status);
    void postRequest(PendingRequest request);
    void notifyUi() const noexcept;
private:
    lcf::console::Console * m_console_p = nullptr;
    lcf::pty::utils::AnyWakeableRef m_ui_wake {};
    lcf::pty::PseudoTerminal m_terminal {};
    VtStreamAdapter m_adapter {};
    std::thread m_io_thread {};
    mutable std::mutex m_mutex {};
    std::condition_variable m_idle_cv {};
    PendingRequest m_pending_request {};
    std::string m_working_directory {};
    std::string m_label {};
    lcf::pty::TerminalSize m_size {100u, 30u};
    std::chrono::steady_clock::time_point m_started_at {};
    std::optional<lcf::pty::ExitStatus> m_last_exit_status {};
    bool m_attached_repl = false;
    bool m_request_in_flight = false;
    std::atomic<bool> m_running {false};
    std::atomic<bool> m_stopping {false};
};

} // namespace lcf::console_app
