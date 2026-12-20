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
#include <variant>

namespace lcf::console_app {

class PtyPollerHost;

struct PtyProcessOptions
{
    lcf::pty::TerminalSize m_initial_size {100u, 30u};
    std::chrono::milliseconds m_resize_settle_delay {0};
    bool m_restart_if_running = false;
    bool m_track_process_metadata = false;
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
    std::string m_working_directory {};
    std::optional<std::uint64_t> m_foreground_pid {};
    lcf::pty::TerminalSize m_size {};
    double m_elapsed_seconds = 0.0;
    std::optional<lcf::pty::ExitStatus> m_last_exit {};
};

// Layer 1 (lcf::pty only): asynchronous PTY endpoint multiplexed on a shared PtyPollerHost.
// Owns zero background threads; all I/O and spawn/close/resize calls run on PtyPollerHost's single thread.
class PtyProcess
{
    friend class PtyPollerHost;
public:
    PtyProcess() = default;
    ~PtyProcess() { this->shutdown(); }
    PtyProcess(const PtyProcess &) = delete;
    PtyProcess & operator=(const PtyProcess &) = delete;
public:
    std::expected<void, std::error_code> init(PtyPollerHost & poller_host, PtyProcessOptions options, PtyCallbacks callbacks);
    void shutdown();

    bool spawn(lcf::pty::SpawnOptions options, std::string label, std::uint64_t spawn_tag = 0u);
    void stop();
    std::error_code write(std::string_view raw_bytes);
    std::error_code writeLine(std::string_view utf8_line);
    std::error_code sendSignal(lcf::pty::EControlSignal signal);
    void resize(lcf::pty::TerminalSize size);

    bool isRunning() const noexcept { return m_running.load(std::memory_order_acquire); }
    PtyStatusSnapshot getStatus() const;
    std::optional<lcf::pty::ExitStatus> getLastExitStatus() const noexcept;
    std::expected<std::string, std::error_code> getWorkingDirectory() const;
    std::expected<std::uint64_t, std::error_code> getForegroundProcessId() const;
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

    struct PendingSettle
    {
        lcf::pty::TerminalSize m_size {};
        lcf::pty::PseudoTerminal::clock_t::time_point m_deadline {};
    };

    lcf::pty::PseudoTerminal & getNativePty() noexcept { return m_pty; }
    void setPollerTagOnIoThread(std::uint64_t tag) noexcept { m_poller_tag = tag; }
    void processPendingRequest();
    void processPendingResize();
    void drainOutputOnIoThread();
    void checkTimersOnIoThread(lcf::pty::PseudoTerminal::clock_t::time_point now);
    std::optional<lcf::pty::PseudoTerminal::clock_t::time_point> getNextDeadlineOnIoThread() const noexcept;
    void settlePendingResizeOnIoThread();
    void scheduleMetadataRefreshOnIoThread(lcf::pty::PseudoTerminal::clock_t::time_point now, std::chrono::milliseconds delay) noexcept;
    void checkMetadataRefreshOnIoThread(lcf::pty::PseudoTerminal::clock_t::time_point now);
    void closeOnOwnerFallback() noexcept;
    void executeSpawn(SpawnRequest request);
    void executeStop();
    void executeResize(lcf::pty::TerminalSize size);
    void flushOutputBatchEnd();
    void onPtyOutput(std::string_view raw_chunk);
    void onPtyExit(lcf::pty::ExitStatus status);
    void postRequest(PendingRequest request);
    void notifyWakeTarget() const noexcept;
private:
    PtyPollerHost * m_poller_host_p = nullptr;
    PtyProcessOptions m_options {};
    PtyCallbacks m_callbacks {};
    lcf::pty::PseudoTerminal m_pty {};
    std::uint64_t m_poller_tag = 0u;
    mutable std::mutex m_mutex {};
    std::condition_variable m_idle_cv {};
    PendingRequest m_pending_request {};
    std::optional<lcf::pty::TerminalSize> m_pending_resize {};
    std::optional<PendingSettle> m_pending_settle {};
    lcf::pty::PseudoTerminal::clock_t::time_point m_last_metadata_refresh {};
    std::optional<lcf::pty::PseudoTerminal::clock_t::time_point> m_metadata_refresh_deadline {};
    bool m_has_metadata_refresh = false;
    std::string m_label {};
    std::string m_cached_working_directory {};
    std::optional<std::uint64_t> m_cached_foreground_pid {};
    lcf::pty::TerminalSize m_target_size {100u, 30u};
    lcf::pty::TerminalSize m_active_pty_size {0u, 0u};
    std::chrono::steady_clock::time_point m_started_at {};
    std::optional<lcf::pty::ExitStatus> m_last_exit {};
    bool m_started_once = false;
    bool m_request_in_flight = false;
    std::atomic<bool> m_running {false};
};

} // namespace lcf::console_app
