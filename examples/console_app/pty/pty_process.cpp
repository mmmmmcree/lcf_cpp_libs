#include "pty/pty_process.h"

#include "pty/pty_poller_host.h"

#include <pty/error.h>

#include <utility>

namespace lcf::console_app {

namespace pty = lcf::pty;

std::expected<void, std::error_code> PtyProcess::init(PtyPollerHost & poller_host, PtyProcessOptions options, PtyCallbacks callbacks)
{
    this->shutdown();

    m_options = std::move(options);
    m_callbacks = std::move(callbacks);
    m_target_size = m_options.m_initial_size;
    m_active_pty_size = {0u, 0u};
    m_last_exit.reset();
    m_label.clear();
    m_cached_working_directory.clear();
    m_cached_foreground_pid.reset();
    m_started_once = false;
    m_request_in_flight = false;
    m_pending_request = std::monostate {};
    m_pending_resize.reset();
    m_pending_settle.reset();
    m_last_metadata_refresh = {};
    m_metadata_refresh_deadline.reset();
    m_has_metadata_refresh = false;
    m_running.store(false, std::memory_order_release);

    pty::PseudoTerminalOptions pty_options;
    pty_options.setInitialSize(m_target_size);
    auto expected_pty = pty::make_pseudo_terminal(pty_options);
    if (not expected_pty) { return std::unexpected(expected_pty.error()); }
    m_pty = std::move(*expected_pty);
    m_pty.setOutputCallback([this](std::string_view chunk) { this->onPtyOutput(chunk); });
    m_pty.setExitCallback([this](pty::ExitStatus status) { this->onPtyExit(status); });

    if (const std::error_code ec = poller_host.registerEndpoint(*this)) {
        m_pty = {};
        m_callbacks = {};
        return std::unexpected(ec);
    }
    m_poller_host_p = &poller_host;
    return {};
}

void PtyProcess::shutdown()
{
    if (m_poller_host_p != nullptr) {
        m_poller_host_p->unregisterEndpoint(*this);
        m_poller_host_p = nullptr;
    } else if (m_pty) {
        m_pty.close();
    }
    m_pty = {};
    m_callbacks = {};
    m_options.m_wake_target.reset();
    m_pending_settle.reset();
    m_last_metadata_refresh = {};
    m_metadata_refresh_deadline.reset();
    m_has_metadata_refresh = false;
    {
        std::scoped_lock lock {m_mutex};
        m_cached_working_directory.clear();
        m_cached_foreground_pid.reset();
    }
    m_running.store(false, std::memory_order_release);
}

bool PtyProcess::spawn(pty::SpawnOptions options, std::string label, std::uint64_t spawn_tag)
{
    if (m_poller_host_p == nullptr) { return false; }
    {
        std::scoped_lock lock {m_mutex};
        if (not m_options.m_restart_if_running
            and (m_running.load(std::memory_order_acquire) or m_request_in_flight
                or not std::holds_alternative<std::monostate>(m_pending_request))) {
            return false;
        }
        m_started_once = true;
        m_pending_request = SpawnRequest {.m_options = std::move(options), .m_label = std::move(label), .m_tag = spawn_tag};
    }
    m_poller_host_p->wake();
    return true;
}

void PtyProcess::stop()
{
    if (m_poller_host_p == nullptr or not this->isRunning()) { return; }
    this->postRequest(StopRequest {});
}

std::error_code PtyProcess::write(std::string_view raw_bytes)
{
    if (not this->isRunning() or raw_bytes.empty()) { return {}; }
    return m_pty.write(raw_bytes);
}

std::error_code PtyProcess::writeLine(std::string_view utf8_line)
{
    if (not this->isRunning()) { return {}; }
    return m_pty.writeLine(utf8_line);
}

std::error_code PtyProcess::sendSignal(pty::EControlSignal signal)
{
    if (not this->isRunning()) { return {}; }
    return m_pty.sendSignal(signal);
}

void PtyProcess::resize(pty::TerminalSize size)
{
    if (size.isEmpty() or m_poller_host_p == nullptr) { return; }
    {
        std::scoped_lock lock {m_mutex};
        m_pending_resize = size;
    }
    m_poller_host_p->wake();
}

PtyStatusSnapshot PtyProcess::getStatus() const
{
    std::scoped_lock lock {m_mutex};
    const bool running = m_running.load(std::memory_order_acquire);
    double elapsed = 0.0;
    if (running) {
        elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - m_started_at).count();
    }
    return PtyStatusSnapshot {
        .m_running = running,
        .m_started_once = m_started_once,
        .m_label = m_label,
        .m_working_directory = m_cached_working_directory,
        .m_foreground_pid = m_cached_foreground_pid,
        .m_size = m_target_size,
        .m_elapsed_seconds = elapsed,
        .m_last_exit = m_last_exit,
    };
}

std::optional<pty::ExitStatus> PtyProcess::getLastExitStatus() const noexcept
{
    std::scoped_lock lock {m_mutex};
    return m_last_exit;
}

std::expected<std::string, std::error_code> PtyProcess::getWorkingDirectory() const
{
    if (not this->isRunning() or not m_pty) { return std::unexpected(std::make_error_code(std::errc::no_such_process)); }
    return m_pty.getWorkingDirectory();
}

std::expected<std::uint64_t, std::error_code> PtyProcess::getForegroundProcessId() const
{
    if (not this->isRunning() or not m_pty) { return std::unexpected(std::make_error_code(std::errc::no_such_process)); }
    return m_pty.getForegroundProcessId();
}

bool PtyProcess::waitForIdle(std::chrono::milliseconds timeout)
{
    std::unique_lock lock {m_mutex};
    return m_idle_cv.wait_for(lock, timeout, [this] {
        return not m_running.load(std::memory_order_acquire) and not m_request_in_flight
            and std::holds_alternative<std::monostate>(m_pending_request);
    });
}

void PtyProcess::processPendingRequest()
{
    PendingRequest request {};
    {
        std::scoped_lock lock {m_mutex};
        request = std::exchange(m_pending_request, std::monostate {});
        m_request_in_flight = not std::holds_alternative<std::monostate>(request);
    }
    if (auto * spawn_p = std::get_if<SpawnRequest>(&request)) {
        this->executeSpawn(std::move(*spawn_p));
    } else if (std::holds_alternative<StopRequest>(request)) {
        this->executeStop();
    }
    if (not std::holds_alternative<std::monostate>(request)) {
        {
            std::scoped_lock lock {m_mutex};
            m_request_in_flight = false;
        }
        m_idle_cv.notify_all();
    }
}

void PtyProcess::processPendingResize()
{
    std::optional<pty::TerminalSize> pending {};
    {
        std::scoped_lock lock {m_mutex};
        pending = std::exchange(m_pending_resize, std::nullopt);
    }
    if (pending.has_value()) { this->executeResize(*pending); }
}

void PtyProcess::drainOutputOnIoThread()
{
    bool drained = false;
    if (m_pty) { drained = m_pty.drainReadyIo(); }
    if (not m_pending_settle.has_value()) {
        this->flushOutputBatchEnd();
    }
    if (drained and m_options.m_track_process_metadata and m_running.load(std::memory_order_acquire)) {
        this->scheduleMetadataRefreshOnIoThread(pty::PseudoTerminal::clock_t::now(), std::chrono::milliseconds(150));
    }
}

void PtyProcess::checkTimersOnIoThread(pty::PseudoTerminal::clock_t::time_point now)
{
    if (m_pending_settle.has_value() and now >= m_pending_settle->m_deadline) {
        this->settlePendingResizeOnIoThread();
    }
    this->checkMetadataRefreshOnIoThread(now);
}

std::optional<pty::PseudoTerminal::clock_t::time_point> PtyProcess::getNextDeadlineOnIoThread() const noexcept
{
    std::optional<pty::PseudoTerminal::clock_t::time_point> next {};
    if (m_pending_settle.has_value()) { next = m_pending_settle->m_deadline; }
    if (m_metadata_refresh_deadline.has_value()) {
        if (not next.has_value() or *m_metadata_refresh_deadline < *next) {
            next = *m_metadata_refresh_deadline;
        }
    }
    return next;
}

void PtyProcess::settlePendingResizeOnIoThread()
{
    if (not m_pending_settle.has_value()) { return; }
    const pty::TerminalSize settled_size = m_pending_settle->m_size;
    m_pending_settle.reset();
    const bool running = m_running.load(std::memory_order_acquire);
    if (m_callbacks.m_on_resize_settled) { m_callbacks.m_on_resize_settled(settled_size, running); }
    {
        std::scoped_lock lock {m_mutex};
        m_target_size = settled_size;
        if (running) { m_active_pty_size = settled_size; }
    }
    this->notifyWakeTarget();
}

void PtyProcess::scheduleMetadataRefreshOnIoThread(pty::PseudoTerminal::clock_t::time_point now, std::chrono::milliseconds delay) noexcept
{
    if (not m_options.m_track_process_metadata or m_metadata_refresh_deadline.has_value()) { return; }
    constexpr auto k_min_interval = std::chrono::milliseconds(750);
    auto target = now + delay;
    if (m_has_metadata_refresh) {
        const auto earliest = m_last_metadata_refresh + k_min_interval;
        if (earliest > target) { target = earliest; }
    }
    m_metadata_refresh_deadline = target;
}

void PtyProcess::checkMetadataRefreshOnIoThread(pty::PseudoTerminal::clock_t::time_point now)
{
    if (not m_options.m_track_process_metadata or not m_metadata_refresh_deadline.has_value() or now < *m_metadata_refresh_deadline) {
        return;
    }
    if (m_pending_settle.has_value()) {
        m_metadata_refresh_deadline = m_pending_settle->m_deadline + std::chrono::milliseconds(20);
        return;
    }
    m_metadata_refresh_deadline.reset();
    m_last_metadata_refresh = now;
    m_has_metadata_refresh = true;
    if (not m_running.load(std::memory_order_acquire) or not m_pty) { return; }

    std::optional<std::uint64_t> next_pid {};
    if (const auto pid = m_pty.getForegroundProcessId()) { next_pid = *pid; }
    std::string next_cwd {};
    if (const auto cwd = m_pty.getWorkingDirectory()) { next_cwd = *cwd; }

    bool changed = false;
    {
        std::scoped_lock lock {m_mutex};
        if (m_cached_foreground_pid != next_pid) {
            m_cached_foreground_pid = next_pid;
            changed = true;
        }
        if (not next_cwd.empty() and m_cached_working_directory != next_cwd) {
            m_cached_working_directory = std::move(next_cwd);
            changed = true;
        }
    }
    if (changed) { this->notifyWakeTarget(); }
}

void PtyProcess::closeOnOwnerFallback() noexcept
{
    m_pending_settle.reset();
    m_last_metadata_refresh = {};
    m_metadata_refresh_deadline.reset();
    m_has_metadata_refresh = false;
    if (m_pty) { m_pty.close(); }
    {
        std::scoped_lock lock {m_mutex};
        m_active_pty_size = {0u, 0u};
        m_cached_working_directory.clear();
        m_cached_foreground_pid.reset();
        m_pending_request = std::monostate {};
        m_request_in_flight = false;
        m_running.store(false, std::memory_order_release);
    }
    m_idle_cv.notify_all();
}

void PtyProcess::executeSpawn(SpawnRequest request)
{
    if (m_running.load(std::memory_order_acquire)) {
        if (not m_options.m_restart_if_running) { return; }
        m_pty.close();
        m_pending_settle.reset();
        m_metadata_refresh_deadline.reset();
        m_has_metadata_refresh = false;
    }

    pty::TerminalSize spawn_size {};
    {
        std::scoped_lock lock {m_mutex};
        if (const auto queued_resize = std::exchange(m_pending_resize, std::nullopt)) { m_target_size = *queued_resize; }
        spawn_size = m_target_size;
        m_active_pty_size = {0u, 0u};
        m_cached_working_directory.clear();
        m_cached_foreground_pid.reset();
        m_last_exit.reset();
        m_started_once = true;
    }

    if (m_callbacks.m_on_pre_spawn) { m_callbacks.m_on_pre_spawn(spawn_size); }

    request.m_options.setSize(spawn_size);
    const std::error_code ec = m_pty.spawn(request.m_options);
    if (ec) {
        if (ec != pty::errc::already_running) { m_running.store(false, std::memory_order_release); }
        if (m_callbacks.m_on_spawn_failed) { m_callbacks.m_on_spawn_failed(request.m_label, ec); }
        m_idle_cv.notify_all();
        this->notifyWakeTarget();
        return;
    }

    std::optional<pty::TerminalSize> queued_resize {};
    {
        std::scoped_lock lock {m_mutex};
        m_label = request.m_label;
        m_active_pty_size = spawn_size;
        m_started_at = std::chrono::steady_clock::now();
        m_running.store(true, std::memory_order_release);
        queued_resize = std::exchange(m_pending_resize, std::nullopt);
    }

    if (m_callbacks.m_on_started) { m_callbacks.m_on_started(request.m_label, spawn_size, request.m_tag); }
    m_last_metadata_refresh = {};
    m_metadata_refresh_deadline.reset();
    m_has_metadata_refresh = false;
    this->scheduleMetadataRefreshOnIoThread(pty::PseudoTerminal::clock_t::now(), std::chrono::milliseconds(50));
    if (queued_resize.has_value() and *queued_resize != spawn_size) {
        this->executeResize(*queued_resize);
        return;
    }
    this->notifyWakeTarget();
}

void PtyProcess::executeStop()
{
    if (not m_running.load(std::memory_order_acquire)) { return; }
    m_pending_settle.reset();
    m_metadata_refresh_deadline.reset();
    m_has_metadata_refresh = false;
    m_pty.close();
    std::string label;
    {
        std::scoped_lock lock {m_mutex};
        label = m_label;
        m_active_pty_size = {0u, 0u};
        m_cached_working_directory.clear();
        m_cached_foreground_pid.reset();
        m_running.store(false, std::memory_order_release);
    }
    if (m_callbacks.m_on_stopped) { m_callbacks.m_on_stopped(label); }
    m_idle_cv.notify_all();
    this->notifyWakeTarget();
}

void PtyProcess::executeResize(pty::TerminalSize size)
{
    if (size.isEmpty()) { return; }
    if (m_pending_settle.has_value()) {
        if (m_pending_settle->m_size == size) { return; }
        this->settlePendingResizeOnIoThread();
    } else {
        if (m_pty) { (void)m_pty.drainReadyIo(); }
        this->flushOutputBatchEnd();
    }

    if (not m_running.load(std::memory_order_acquire)) {
        m_pending_settle.reset();
        {
            std::scoped_lock lock {m_mutex};
            if (m_target_size == size) { return; }
            m_target_size = size;
        }
        if (m_callbacks.m_on_resize_settled) { m_callbacks.m_on_resize_settled(size, false); }
        this->notifyWakeTarget();
        return;
    }

    if (not m_pending_settle.has_value()) {
        std::scoped_lock lock {m_mutex};
        if (m_active_pty_size == size and m_target_size == size) { return; }
    }
    if (m_pty.resize(size)) {
        m_pending_settle.reset();
        return;
    }

    if (m_options.m_resize_settle_delay.count() > 0) {
        m_pending_settle = PendingSettle {
            .m_size = size,
            .m_deadline = pty::PseudoTerminal::clock_t::now() + m_options.m_resize_settle_delay,
        };
        return;
    }
    if (m_callbacks.m_on_resize_settled) { m_callbacks.m_on_resize_settled(size, true); }
    {
        std::scoped_lock lock {m_mutex};
        m_target_size = size;
        if (m_running.load(std::memory_order_acquire)) { m_active_pty_size = size; }
    }
    this->notifyWakeTarget();
}

void PtyProcess::flushOutputBatchEnd()
{
    if (m_callbacks.m_on_output_batch_end) { m_callbacks.m_on_output_batch_end(); }
}

void PtyProcess::onPtyOutput(std::string_view raw_chunk)
{
    if (m_callbacks.m_on_output) { m_callbacks.m_on_output(raw_chunk); }
}

void PtyProcess::onPtyExit(pty::ExitStatus status)
{
    if (m_pending_settle.has_value()) {
        this->settlePendingResizeOnIoThread();
    } else {
        this->flushOutputBatchEnd();
    }
    m_pending_settle.reset();
    m_metadata_refresh_deadline.reset();
    m_has_metadata_refresh = false;
    double elapsed = 0.0;
    std::string label;
    {
        std::scoped_lock lock {m_mutex};
        elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - m_started_at).count();
        label = m_label;
        m_last_exit = status;
        m_active_pty_size = {0u, 0u};
        m_cached_working_directory.clear();
        m_cached_foreground_pid.reset();
        m_running.store(false, std::memory_order_release);
    }
    if (m_callbacks.m_on_exit) { m_callbacks.m_on_exit(label, status, elapsed); }
    m_idle_cv.notify_all();
    this->notifyWakeTarget();
}

void PtyProcess::postRequest(PendingRequest request)
{
    {
        std::scoped_lock lock {m_mutex};
        m_pending_request = std::move(request);
    }
    if (m_poller_host_p != nullptr) { m_poller_host_p->wake(); }
}

void PtyProcess::notifyWakeTarget() const noexcept
{
    if (m_options.m_wake_target) { m_options.m_wake_target.wake(); }
}

} // namespace lcf::console_app
