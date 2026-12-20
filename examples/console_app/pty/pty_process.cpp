#include "pty/pty_process.h"

#include <pty/error.h>

#include <cstdlib>
#include <filesystem>
#include <utility>

#if defined(_WIN32)
    #include <windows.h>
#endif

namespace lcf::console_app {

namespace fs = std::filesystem;
namespace pty = lcf::pty;

pty::SpawnOptions make_default_shell_options(std::string_view working_directory, std::string & label_out)
{
    pty::SpawnOptions options;
    if (not working_directory.empty()) { options.setWorkingDirectory(working_directory); }
    options.setEnvironment("TERM", "xterm-256color");
    options.setEnvironment("COLORTERM", "truecolor");
#if defined(_WIN32)
    if (SearchPathW(nullptr, L"pwsh.exe", nullptr, 0u, nullptr, nullptr) != 0u) {
        label_out = "pwsh";
        options.setProgram("pwsh.exe").addArg("-NoLogo");
        return options;
    }
    if (SearchPathW(nullptr, L"powershell.exe", nullptr, 0u, nullptr, nullptr) != 0u) {
        label_out = "powershell";
        options.setProgram("powershell.exe").addArg("-NoLogo");
        return options;
    }
    label_out = "cmd";
    options.setProgram("cmd.exe").addArg("/d").addArg("/k");
    return options;
#else
    const char * shell = std::getenv("SHELL");
    std::string_view prog = "/bin/bash";
    if (shell != nullptr and *shell != '\0') { prog = shell; }
    label_out = fs::path {prog}.filename().string();
    options.setProgram(prog);
    return options;
#endif
}

std::expected<void, std::error_code> PtyProcess::init(PtyProcessOptions options, PtyCallbacks callbacks)
{
    this->shutdown();

    m_options = std::move(options);
    m_callbacks = std::move(callbacks);
    m_target_size = m_options.m_initial_size;
    m_active_pty_size = {0u, 0u};
    m_last_exit.reset();
    m_label.clear();
    m_started_once = false;
    m_request_in_flight = false;
    m_pending_request = std::monostate {};
    m_pending_resize.reset();

    pty::PseudoTerminalOptions pty_options;
    pty_options.setInitialSize(m_target_size);
    auto expected_pty = pty::make_pseudo_terminal(pty_options);
    if (not expected_pty) { return std::unexpected(expected_pty.error()); }
    m_pty = std::move(*expected_pty);

    m_pty.setOutputCallback([this](std::string_view chunk) { this->onPtyOutput(chunk); });
    m_pty.setExitCallback([this](pty::ExitStatus status) { this->onPtyExit(status); });

    m_stopping.store(false, std::memory_order_release);
    m_io_thread = std::thread([this] { this->ioThreadMain(); });
    return {};
}

void PtyProcess::shutdown()
{
    if (not m_io_thread.joinable()) { return; }
    m_stopping.store(true, std::memory_order_release);
    if (m_pty) { m_pty.requestStop(); }
    m_io_thread.join();
    m_pty = {};
    m_callbacks = {};
    m_options.m_wake_target.reset();
}

bool PtyProcess::spawn(pty::SpawnOptions options, std::string label, std::uint64_t spawn_tag)
{
    if (not m_io_thread.joinable()) { return false; }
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
    m_pty.wake();
    return true;
}

void PtyProcess::stop()
{
    if (not m_io_thread.joinable() or not this->isRunning()) { return; }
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

std::error_code PtyProcess::sendSignal(pty::ControlSignal signal)
{
    if (not this->isRunning()) { return {}; }
    return m_pty.sendSignal(signal);
}

void PtyProcess::resize(pty::TerminalSize size)
{
    if (size.isEmpty() or not m_io_thread.joinable()) { return; }
    {
        std::scoped_lock lock {m_mutex};
        m_pending_resize = size;
    }
    m_pty.wake();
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

bool PtyProcess::waitForIdle(std::chrono::milliseconds timeout)
{
    std::unique_lock lock {m_mutex};
    return m_idle_cv.wait_for(lock, timeout, [this] {
        return not m_running.load(std::memory_order_acquire) and not m_request_in_flight
            and std::holds_alternative<std::monostate>(m_pending_request);
    });
}

void PtyProcess::ioThreadMain()
{
    while (not m_stopping.load(std::memory_order_acquire)) {
        this->processPendingRequest();
        this->processPendingResize();
        m_pty.drainReadyIo();
        this->flushOutputBatchEnd();
        if (m_stopping.load(std::memory_order_acquire)) { break; }
        if (m_pty.canWait()) { (void)m_pty.wait(); }
    }
    m_pty.close();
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

void PtyProcess::executeSpawn(SpawnRequest request)
{
    if (m_running.load(std::memory_order_acquire)) {
        if (not m_options.m_restart_if_running) { return; }
        m_pty.close();
    }

    pty::TerminalSize spawn_size {};
    {
        std::scoped_lock lock {m_mutex};
        if (const auto queued_resize = std::exchange(m_pending_resize, std::nullopt)) { m_target_size = *queued_resize; }
        spawn_size = m_target_size;
        m_active_pty_size = {0u, 0u};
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
    if (queued_resize.has_value() and *queued_resize != spawn_size) {
        this->executeResize(*queued_resize);
        return;
    }
    this->notifyWakeTarget();
}

void PtyProcess::executeStop()
{
    if (not m_running.load(std::memory_order_acquire)) { return; }
    m_pty.close();
    std::string label;
    {
        std::scoped_lock lock {m_mutex};
        label = m_label;
        m_active_pty_size = {0u, 0u};
        m_running.store(false, std::memory_order_release);
    }
    if (m_callbacks.m_on_stopped) { m_callbacks.m_on_stopped(label); }
    m_idle_cv.notify_all();
    this->notifyWakeTarget();
}

void PtyProcess::executeResize(pty::TerminalSize size)
{
    if (size.isEmpty()) { return; }
    this->flushOutputBatchEnd();

    if (not m_running.load(std::memory_order_acquire)) {
        {
            std::scoped_lock lock {m_mutex};
            if (m_target_size == size) { return; }
            m_target_size = size;
        }
        if (m_callbacks.m_on_resize_settled) { m_callbacks.m_on_resize_settled(size, false); }
        this->notifyWakeTarget();
        return;
    }

    {
        std::scoped_lock lock {m_mutex};
        if (m_active_pty_size == size and m_target_size == size) { return; }
    }
    if (m_pty.resize(size)) { return; }

    if (m_options.m_resize_settle_delay.count() > 0) {
        const auto settle_deadline = pty::PseudoTerminal::clock_t::now() + m_options.m_resize_settle_delay;
        if (m_pty.canWait()) { (void)m_pty.waitUntil(settle_deadline); }
        m_pty.drainReadyIo();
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
    this->flushOutputBatchEnd();
    double elapsed = 0.0;
    std::string label;
    {
        std::scoped_lock lock {m_mutex};
        elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - m_started_at).count();
        label = m_label;
        m_last_exit = status;
        m_active_pty_size = {0u, 0u};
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
    m_pty.wake();
}

void PtyProcess::notifyWakeTarget() const noexcept
{
    if (m_options.m_wake_target) { m_options.m_wake_target.wake(); }
}

} // namespace lcf::console_app
