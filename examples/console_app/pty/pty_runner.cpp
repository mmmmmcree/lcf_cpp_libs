#include "pty/pty_runner.h"

#include <log/log.h>

#include <algorithm>
#include <filesystem>
#include <format>
#include <utility>

namespace lcf::console_app {

namespace con = lcf::console;
namespace fs = std::filesystem;
namespace pty = lcf::pty;

namespace {

constexpr std::string_view k_default_prompt = "> ";

std::string build_session_prompt(std::string_view label, bool attached_repl)
{
    if (not attached_repl) { return "pty> "; }
    std::string short_label {label};
    if (const std::size_t space = short_label.find(' '); space != std::string::npos) {
        short_label.resize(space);
    }
    if (short_label.size() > 16u) { short_label.resize(16u); }
    return short_label + "> ";
}

} // namespace

bool PtyRunner::init(con::Console & console, pty::utils::AnyWakeableRef ui_wake)
{
    m_console_p = &console;
    m_ui_wake = ui_wake;

    std::error_code fs_ec;
    const fs::path current = fs::current_path(fs_ec);
    m_working_directory = fs_ec ? std::string {"."} : current.string();

    pty::PseudoTerminalOptions options;
    options.setInitialSize(m_size);
    auto expected_terminal = pty::make_pseudo_terminal(options);
    if (not expected_terminal) {
        log::error("make_pseudo_terminal failed: {}", expected_terminal.error().message());
        return false;
    }
    m_terminal = std::move(*expected_terminal);

    m_adapter.setEmitCallback([this](std::string_view text) {
        if (m_console_p) { m_console_p->write(con::StreamKind::eStdout, text); }
    });
    m_adapter.setReplyCallback([this](std::string_view reply) {
        (void)m_terminal.write(reply);
    });

    m_terminal.setOutputCallback([this](std::string_view chunk) { this->onPtyOutput(chunk); });
    m_terminal.setExitCallback([this](pty::ExitStatus status) { this->onPtyExit(status); });

    m_stopping.store(false, std::memory_order_release);
    m_io_thread = std::thread([this] { this->ioThreadMain(); });
    return true;
}

void PtyRunner::shutdown()
{
    if (not m_io_thread.joinable()) { return; }
    m_stopping.store(true, std::memory_order_release);
    if (m_terminal) { m_terminal.requestStop(); }
    m_io_thread.join();
    m_terminal = {};
    m_console_p = nullptr;
    m_ui_wake.reset();
}

void PtyRunner::runShellCommand(std::string_view command_line)
{
    if (command_line.empty()) { return; }
    if (this->isRunning()) {
        log::warn("A PTY process is already running ({}). Press Ctrl+C or run /detach first.", this->getStatus().m_label);
        return;
    }
    SpawnRequest request {
        .m_options = pty::make_shell_command_options(command_line, this->getWorkingDirectory()),
        .m_label = std::string {command_line},
        .m_attached_repl = false,
    };
    request.m_options.setSize(this->getStatus().m_size);
    this->postRequest(std::move(request));
}

void PtyRunner::attachProcess(std::string_view program, std::span<const std::string> args, std::string_view label)
{
    if (program.empty()) { return; }
    if (this->isRunning()) {
        log::warn("A PTY process is already running ({}). Press Ctrl+C or run /detach first.", this->getStatus().m_label);
        return;
    }
    pty::SpawnOptions options;
    options.setProgram(program).setWorkingDirectory(this->getWorkingDirectory()).setSize(this->getStatus().m_size);
    for (const std::string & arg : args) { options.addArg(arg); }

    SpawnRequest request {
        .m_options = std::move(options),
        .m_label = label.empty() ? std::string {program} : std::string {label},
        .m_attached_repl = true,
    };
    this->postRequest(std::move(request));
}

void PtyRunner::detach()
{
    if (not this->isRunning()) { return; }
    this->postRequest(DetachRequest {});
}

bool PtyRunner::writeLine(std::string_view utf8_line)
{
    if (not this->isRunning()) { return false; }
    const std::error_code ec = m_terminal.writeLine(utf8_line);
    if (ec) {
        log::warn("[pty] stdin write failed: {}", ec.message());
        return false;
    }
    return true;
}

bool PtyRunner::sendInterrupt()
{
    if (not this->isRunning()) { return false; }
    const std::error_code ec = m_terminal.sendSignal(pty::ControlSignal::eInterrupt);
    if (ec) {
        log::warn("[pty] interrupt failed: {}", ec.message());
        return false;
    }
    if (m_console_p) { m_console_p->writeLine(con::StreamKind::eSystem, "[pty] ^C"); }
    return true;
}

bool PtyRunner::sendEof()
{
    if (not this->isRunning()) { return false; }
    const std::error_code ec = m_terminal.sendSignal(pty::ControlSignal::eEof);
    if (ec) {
        log::warn("[pty] EOF signal failed: {}", ec.message());
        return false;
    }
    if (m_console_p) { m_console_p->writeLine(con::StreamKind::eSystem, "[pty] ^D"); }
    return true;
}

void PtyRunner::resize(pty::TerminalSize size)
{
    if (size.isEmpty()) { return; }
    {
        std::scoped_lock lock {m_state_mutex};
        if (m_size == size) { return; }
        m_size = size;
    }
    if (this->isRunning()) { (void)m_terminal.resize(size); }
}

std::expected<std::string, std::string> PtyRunner::setWorkingDirectory(std::string_view path)
{
    const fs::path base = this->getWorkingDirectory();
    const fs::path requested {path};
    const fs::path candidate = requested.is_absolute() ? requested : (base / requested);

    std::error_code ec;
    const fs::path resolved = fs::weakly_canonical(candidate, ec);
    if (ec or not fs::is_directory(resolved, ec)) {
        return std::unexpected(std::format("Directory not found: {}", candidate.string()));
    }

    std::string normalized = resolved.string();
    {
        std::scoped_lock lock {m_state_mutex};
        m_working_directory = normalized;
    }
    this->notifyUi();
    return normalized;
}

std::string PtyRunner::getWorkingDirectory() const
{
    std::scoped_lock lock {m_state_mutex};
    return m_working_directory;
}

PtyViewStatus PtyRunner::getStatus() const
{
    std::scoped_lock lock {m_state_mutex};
    const bool running = m_running.load(std::memory_order_acquire);
    double elapsed = 0.0;
    if (running) {
        elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - m_started_at).count();
    }
    return PtyViewStatus {
        .m_running = running,
        .m_attached_repl = m_attached_repl,
        .m_label = m_label,
        .m_working_directory = m_working_directory,
        .m_size = m_size,
        .m_elapsed_seconds = elapsed,
    };
}

std::optional<pty::ExitStatus> PtyRunner::getLastExitStatus() const noexcept
{
    std::scoped_lock lock {m_state_mutex};
    return m_last_exit_status;
}

bool PtyRunner::waitForIdle(std::chrono::milliseconds timeout)
{
    std::unique_lock lock {m_state_mutex};
    return m_idle_cv.wait_for(lock, timeout, [this] {
        std::scoped_lock req_lock {m_request_mutex};
        return not m_running.load(std::memory_order_acquire) and not m_request_in_flight and
            std::holds_alternative<std::monostate>(m_pending_request);
    });
}

void PtyRunner::ioThreadMain()
{
    while (not m_stopping.load(std::memory_order_acquire)) {
        this->processPendingRequest();
        m_terminal.drainReadyIo();
        if (m_stopping.load(std::memory_order_acquire)) { break; }
        if (m_terminal.canWait()) { (void)m_terminal.wait(); }
    }
    m_terminal.close();
}

void PtyRunner::processPendingRequest()
{
    PendingRequest request {};
    {
        std::scoped_lock lock {m_request_mutex};
        request = std::exchange(m_pending_request, std::monostate {});
        m_request_in_flight = not std::holds_alternative<std::monostate>(request);
    }
    if (const auto * spawn_p = std::get_if<SpawnRequest>(&request)) {
        this->executeSpawn(*spawn_p);
    } else if (std::holds_alternative<DetachRequest>(request)) {
        this->executeDetach();
    }
    if (not std::holds_alternative<std::monostate>(request)) {
        {
            std::scoped_lock lock {m_request_mutex};
            m_request_in_flight = false;
        }
        m_idle_cv.notify_all();
    }
}

void PtyRunner::executeSpawn(const SpawnRequest & request)
{
    m_adapter.reset();
    {
        std::scoped_lock lock {m_state_mutex};
        m_last_exit_status.reset();
    }

    const std::error_code ec = m_terminal.spawn(request.m_options);
    if (ec) {
        if (m_console_p) {
            m_console_p->writeLine(con::StreamKind::eStderr, std::format("[pty] spawn failed ({}): {}", request.m_label, ec.message()));
        }
        m_idle_cv.notify_all();
        this->notifyUi();
        return;
    }

    {
        std::scoped_lock lock {m_state_mutex};
        m_label = request.m_label;
        m_attached_repl = request.m_attached_repl;
        m_started_at = std::chrono::steady_clock::now();
        m_running.store(true, std::memory_order_release);
    }

    if (m_console_p) {
        (void)m_console_p->setInputPrompt(build_session_prompt(request.m_label, request.m_attached_repl));
        if (request.m_attached_repl) {
            m_console_p->writeLine(con::StreamKind::eSystem,
                std::format("[pty] attached: {} (Ctrl+C interrupt, /eof Ctrl+D, /detach stop)", request.m_label));
        } else {
            m_console_p->writeLine(con::StreamKind::eSystem, std::format("[pty] $ {}", request.m_label));
        }
    }
    this->notifyUi();
}

void PtyRunner::executeDetach()
{
    if (not m_running.load(std::memory_order_acquire)) { return; }
    m_terminal.close();
    std::string label;
    {
        std::scoped_lock lock {m_state_mutex};
        label = m_label;
        m_running.store(false, std::memory_order_release);
        m_attached_repl = false;
    }
    if (m_console_p) {
        (void)m_console_p->setInputPrompt(k_default_prompt);
        m_console_p->writeLine(con::StreamKind::eSystem, std::format("[pty] detached: {}", label));
    }
    m_idle_cv.notify_all();
    this->notifyUi();
}

void PtyRunner::onPtyOutput(std::string_view raw_chunk)
{
    m_adapter.feed(raw_chunk);
}

void PtyRunner::onPtyExit(pty::ExitStatus status)
{
    double elapsed = 0.0;
    std::string label;
    {
        std::scoped_lock lock {m_state_mutex};
        elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - m_started_at).count();
        label = m_label;
        m_last_exit_status = status;
        m_running.store(false, std::memory_order_release);
        m_attached_repl = false;
    }
    if (m_console_p) {
        (void)m_console_p->setInputPrompt(k_default_prompt);
        const auto kind = (status.getCode() == 0) ? con::StreamKind::eSystem : con::StreamKind::eStderr;
        m_console_p->writeLine(kind, std::format("[pty] {} exited with code {} ({:.2f}s)", label, status.getCode(), elapsed));
    }
    m_idle_cv.notify_all();
    this->notifyUi();
}

void PtyRunner::postRequest(PendingRequest request)
{
    {
        std::scoped_lock lock {m_request_mutex};
        m_pending_request = std::move(request);
    }
    m_terminal.wake();
}

void PtyRunner::notifyUi() const noexcept
{
    m_ui_wake.wake();
}

} // namespace lcf::console_app
