#pragma once

#include <pty/PseudoTerminal.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <expected>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <variant>

namespace lcf::console_app {

// Builds SpawnOptions for the platform's default interactive shell with xterm-256color/truecolor env.
lcf::pty::SpawnOptions make_default_shell_options(std::string_view working_directory, std::string & label_out);

struct PtyProcessOptions
{
    lcf::pty::TerminalSize m_initial_size {100u, 30u};
    std::chrono::milliseconds m_resize_settle_delay {0};
    bool m_restart_if_running = false;
    lcf::pty::utils::AnyWakeableRef m_wake_target {};
};

struct PtyCallbacks
{
    std::function<void(lcf::pty::TerminalSize spawn_size)> m_on_pre_spawn {};
    std::function<void(std::string_view label, lcf::pty::TerminalSize actual_size, std::uint64_t spawn_tag)> m_on_started {};
    std::function<void(std::string_view label, std::error_code ec)> m_on_spawn_failed {};
    std::function<void(std::string_view raw_chunk)> m_on_output {};
    std::function<void()> m_on_output_batch_end {};
    std::function<void(lcf::pty::TerminalSize new_size, bool was_running)> m_on_resize_settled {};
    std::function<void(std::string_view label)> m_on_stopped {};
    std::function<void(std::string_view label, lcf::pty::ExitStatus status, double elapsed_seconds)> m_on_exit {};
};

struct PtyStatusSnapshot
{
    bool m_running = false;
    bool m_started_once = false;
    std::string m_label {};
    lcf::pty::TerminalSize m_size {};
    double m_elapsed_seconds = 0.0;
    std::optional<lcf::pty::ExitStatus> m_last_exit {};
};

// Layer 1 (lcf::pty only): shared asynchronous PTY process host reused by both the 1D Console pipeline
// and the 2D VirtualTerminal pipeline. Owns only the PseudoTerminal and its dedicated I/O thread;
// upper-layer semantics (VT parsing, prompts, logs, working directory) live strictly in callbacks/pipelines.
class PtyProcess
{
public:
    PtyProcess() = default;
    ~PtyProcess() { this->shutdown(); }
    PtyProcess(const PtyProcess &) = delete;
    PtyProcess & operator=(const PtyProcess &) = delete;
public:
    std::expected<void, std::error_code> init(PtyProcessOptions options, PtyCallbacks callbacks);
    void shutdown();

    bool spawn(lcf::pty::SpawnOptions options, std::string label, std::uint64_t spawn_tag = 0u);
    void stop();
    std::error_code write(std::string_view raw_bytes);
    std::error_code writeLine(std::string_view utf8_line);
    std::error_code sendSignal(lcf::pty::ControlSignal signal);
    void resize(lcf::pty::TerminalSize size);

    bool isRunning() const noexcept { return m_running.load(std::memory_order_acquire); }
    PtyStatusSnapshot getStatus() const;
    std::optional<lcf::pty::ExitStatus> getLastExitStatus() const noexcept;
    bool waitForIdle(std::chrono::milliseconds timeout);
private:
    struct SpawnRequest
    {
        lcf::pty::SpawnOptions m_options {};
        std::string m_label {};
        std::uint64_t m_tag = 0u;
    };
    struct StopRequest {};
    using PendingRequest = std::variant<std::monostate, SpawnRequest, StopRequest>;

    void ioThreadMain();
    void processPendingRequest();
    void processPendingResize();
    void executeSpawn(SpawnRequest request);
    void executeStop();
    void executeResize(lcf::pty::TerminalSize size);
    void flushOutputBatchEnd();
    void onPtyOutput(std::string_view raw_chunk);
    void onPtyExit(lcf::pty::ExitStatus status);
    void postRequest(PendingRequest request);
    void notifyWakeTarget() const noexcept;
private:
    PtyProcessOptions m_options {};
    PtyCallbacks m_callbacks {};
    lcf::pty::PseudoTerminal m_pty {};
    std::thread m_io_thread {};
    mutable std::mutex m_mutex {};
    std::condition_variable m_idle_cv {};
    PendingRequest m_pending_request {};
    std::optional<lcf::pty::TerminalSize> m_pending_resize {};
    std::string m_label {};
    lcf::pty::TerminalSize m_target_size {100u, 30u};
    lcf::pty::TerminalSize m_active_pty_size {0u, 0u};
    std::chrono::steady_clock::time_point m_started_at {};
    std::optional<lcf::pty::ExitStatus> m_last_exit {};
    bool m_started_once = false;
    bool m_request_in_flight = false;
    std::atomic<bool> m_running {false};
    std::atomic<bool> m_stopping {false};
};

} // namespace lcf::console_app
