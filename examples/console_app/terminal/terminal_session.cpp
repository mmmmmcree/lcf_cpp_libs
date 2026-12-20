#include "terminal/terminal_session.h"

#include <log/log.h>

#include <array>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <utility>

#if defined(_WIN32)
    #include <windows.h>
#endif

namespace lcf::console_app {

namespace fs = std::filesystem;
namespace pty = lcf::pty;
namespace vt = lcf::vterm;

namespace {

pty::SpawnOptions build_default_shell_options(std::string_view cwd, std::string & label_out)
{
    pty::SpawnOptions options;
    if (not cwd.empty()) { options.setWorkingDirectory(cwd); }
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

} // namespace

bool TerminalSession::init(vt::utils::AnyWakeableRef ui_wake)
{
    m_ui_wake = ui_wake;

    std::error_code fs_ec;
    const fs::path current = fs::current_path(fs_ec);
    if (fs_ec) { m_working_directory = "."; }
    else { m_working_directory = current.string(); }

    vt::VirtualTerminalOptions vt_opts;
    vt_opts
        .setSize(m_size)
        .setMaxSize({320u, 160u})
        .setWakeTarget(vt::WakeTargetKind::eScreen, ui_wake);
    auto expected_vterm = vt::make_virtual_terminal(vt_opts);
    if (not expected_vterm) {
        log::error("make_virtual_terminal failed: {}", expected_vterm.error().message());
        return false;
    }
    m_vterm = std::move(*expected_vterm);

    pty::PseudoTerminalOptions pty_opts;
    pty_opts.setInitialSize({m_size.getCols(), m_size.getRows()});
    auto expected_pty = pty::make_pseudo_terminal(pty_opts);
    if (not expected_pty) {
        log::error("make_pseudo_terminal (terminal tab) failed: {}", expected_pty.error().message());
        return false;
    }
    m_pty = std::move(*expected_pty);

    m_pty.setOutputCallback([this](std::string_view chunk) { this->onPtyOutput(chunk); });
    m_pty.setExitCallback([this](pty::ExitStatus status) { this->onPtyExit(status); });

    m_output_batch.reserve(16384u);
    m_stopping.store(false, std::memory_order_release);
    m_io_thread = std::thread([this] { this->ioThreadMain(); });
    return true;
}

void TerminalSession::shutdown()
{
    if (not m_io_thread.joinable()) { return; }
    m_stopping.store(true, std::memory_order_release);
    if (m_pty) { m_pty.requestStop(); }
    m_io_thread.join();
    m_pty = {};
    m_vterm = {};
    m_ui_wake.reset();
}

void TerminalSession::startDefaultShell()
{
    std::string label;
    pty::SpawnOptions opts = build_default_shell_options(this->getWorkingDirectory(), label);
    const vt::TerminalSize sz = this->getStatus().m_size;
    opts.setSize({sz.getCols(), sz.getRows()});
    this->postRequest(SpawnRequest {.m_options = std::move(opts), .m_label = std::move(label)});
}

void TerminalSession::startShellCommand(std::string_view command_line, std::string_view label)
{
    if (command_line.empty()) { return; }
    pty::SpawnOptions opts = pty::make_shell_command_options(command_line, this->getWorkingDirectory());
    const vt::TerminalSize sz = this->getStatus().m_size;
    opts.setSize({sz.getCols(), sz.getRows()});
    opts.setEnvironment("TERM", "xterm-256color");
    opts.setEnvironment("COLORTERM", "truecolor");
    std::string request_label {label};
    if (request_label.empty()) { request_label.assign(command_line); }
    this->postRequest(SpawnRequest {
        .m_options = std::move(opts),
        .m_label = std::move(request_label),
    });
}

void TerminalSession::stop()
{
    this->postRequest(StopRequest {});
}

void TerminalSession::clearScreen()
{
    if (not m_vterm) { return; }
    m_vterm.clearScrollback();
    m_vterm.feed("\x1B[2J\x1B[H");
}

void TerminalSession::sendKey(vt::KeyEvent event)
{
    if (not this->isRunning() or not m_vterm) { return; }
    const vt::EncodedInput encoded = m_vterm.encodeKey(event);
    if (not encoded.isEmpty()) { (void)m_pty.write(encoded.view()); }
}

void TerminalSession::sendText(std::string_view utf8_text)
{
    if (not this->isRunning() or utf8_text.empty()) { return; }
    (void)m_pty.write(utf8_text);
}

void TerminalSession::sendPaste(std::string_view utf8_text)
{
    if (not this->isRunning() or not m_vterm or utf8_text.empty()) { return; }
    std::array<char, 4096> stack_buf;
    std::pmr::monotonic_buffer_resource scratch {stack_buf.data(), stack_buf.size()};
    std::pmr::string encoded {&scratch};
    if (not m_vterm.encodePaste(utf8_text, encoded) and not encoded.empty()) {
        (void)m_pty.write(encoded);
    }
}

void TerminalSession::sendMouse(vt::MouseEvent event)
{
    if (not this->isRunning() or not m_vterm) { return; }
    const vt::EncodedInput encoded = m_vterm.encodeMouse(event);
    if (not encoded.isEmpty()) { (void)m_pty.write(encoded.view()); }
}

void TerminalSession::sendFocus(bool focused)
{
    if (not this->isRunning() or not m_vterm) { return; }
    const vt::EncodedInput encoded = m_vterm.encodeFocus(focused);
    if (not encoded.isEmpty()) { (void)m_pty.write(encoded.view()); }
}

void TerminalSession::resize(vt::TerminalSize size)
{
    if (size.isEmpty()) { return; }
    if (this->isRunning()) {
        {
            std::scoped_lock lock {m_mutex};
            m_pending_resize = size;
        }
        m_pty.wake();
        return;
    }
    {
        std::scoped_lock lock {m_mutex};
        if (m_size == size) { return; }
        m_size = size;
    }
    if (m_vterm) { (void)m_vterm.resize(size); }
}

void TerminalSession::setWorkingDirectory(std::string_view dir)
{
    std::scoped_lock lock {m_mutex};
    m_working_directory.assign(dir);
}

std::string TerminalSession::getWorkingDirectory() const
{
    std::scoped_lock lock {m_mutex};
    return m_working_directory;
}

TerminalViewStatus TerminalSession::getStatus() const
{
    std::scoped_lock lock {m_mutex};
    return TerminalViewStatus {
        .m_running = m_running.load(std::memory_order_acquire),
        .m_started_once = m_started_once,
        .m_label = m_label,
        .m_size = m_size,
        .m_last_exit = m_last_exit,
    };
}

vt::ScreenBufferCapacity TerminalSession::getScreenBufferCapacity() const noexcept
{
    if (not m_vterm) { return {}; }
    return m_vterm.getScreenBufferCapacity();
}

std::expected<vt::ReadStatus, std::error_code> TerminalSession::readScreen(
    vt::ScreenBuffer & target, std::size_t scroll_offset) const noexcept
{
    if (not m_vterm) { return vt::ReadStatus::eUnchanged; }
    std::shared_lock gate {m_screen_gate_mutex};
    return m_vterm.readScreen(target, scroll_offset);
}

bool TerminalSession::waitForIdle(std::chrono::milliseconds timeout)
{
    std::unique_lock lock {m_mutex};
    return m_idle_cv.wait_for(lock, timeout, [this] {
        return not m_running.load(std::memory_order_acquire) and not m_request_in_flight
            and std::holds_alternative<std::monostate>(m_pending_request);
    });
}

void TerminalSession::ioThreadMain()
{
    while (not m_stopping.load(std::memory_order_acquire)) {
        this->processPendingRequest();
        this->processPendingResize();
        m_pty.drainReadyIo();
        this->flushOutputBatch();
        if (m_stopping.load(std::memory_order_acquire)) { break; }
        if (m_pty.canWait()) { (void)m_pty.wait(); }
    }
    m_pty.close();
}

void TerminalSession::processPendingResize()
{
    std::optional<vt::TerminalSize> pending {};
    {
        std::scoped_lock lock {m_mutex};
        pending = std::exchange(m_pending_resize, std::nullopt);
    }
    if (pending.has_value()) { this->executeResize(*pending); }
}

void TerminalSession::processPendingRequest()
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

void TerminalSession::executeSpawn(SpawnRequest request)
{
    if (m_running.load(std::memory_order_acquire)) { m_pty.close(); }
    m_output_batch.clear();

    vt::TerminalSize spawn_size {};
    {
        std::scoped_lock lock {m_mutex};
        if (const auto queued_resize = std::exchange(m_pending_resize, std::nullopt)) { m_size = *queued_resize; }
        spawn_size = m_size;
        m_pty_size = {0u, 0u};
        m_last_exit.reset();
        m_started_once = true;
    }
    m_vterm.reset();
    (void)m_vterm.resize(spawn_size);

    request.m_options.setSize({spawn_size.getCols(), spawn_size.getRows()});
    const std::error_code ec = m_pty.spawn(request.m_options);
    if (ec) {
        m_running.store(false, std::memory_order_release);
        m_vterm.feed(std::format("\x1B[31m[terminal] failed to start '{}': {}\x1B[0m\r\n", request.m_label, ec.message()));
        this->notifyUi();
        return;
    }

    vt::TerminalSize latest_size {};
    {
        std::scoped_lock lock {m_mutex};
        m_label = request.m_label;
        m_pty_size = spawn_size;
        m_running.store(true, std::memory_order_release);
        latest_size = m_size;
    }
    if (latest_size != spawn_size) {
        this->executeResize(latest_size);
        return;
    }
    this->notifyUi();
}

void TerminalSession::executeStop()
{
    if (not m_running.load(std::memory_order_acquire)) { return; }
    m_pty.close();
    m_output_batch.clear();
    {
        std::scoped_lock lock {m_mutex};
        m_pty_size = {0u, 0u};
        m_running.store(false, std::memory_order_release);
    }
    m_vterm.feed("\r\n\x1B[90m[terminal session stopped]\x1B[0m\r\n");
    this->notifyUi();
}

void TerminalSession::executeResize(vt::TerminalSize size)
{
    if (size.isEmpty()) { return; }
    this->flushOutputBatch();

    if (not m_running.load(std::memory_order_acquire)) {
        {
            std::scoped_lock lock {m_mutex};
            if (m_size == size) { return; }
            m_size = size;
        }
        (void)m_vterm.resize(size);
        this->notifyUi();
        return;
    }

    {
        std::scoped_lock lock {m_mutex};
        if (m_pty_size == size and m_size == size) { return; }
    }
    if (m_pty.resize({size.getCols(), size.getRows()})) { return; }

    // Let ConPTY's immediate repaint chunk (~0.3ms) land before flipping vterm size, so UI jumps cleanly in 1 frame.
    const auto settle_deadline = pty::PseudoTerminal::clock_t::now() + std::chrono::milliseconds(8);
    if (m_pty.canWait()) { (void)m_pty.waitUntil(settle_deadline); }
    m_pty.drainReadyIo();

    {
        std::unique_lock gate {m_screen_gate_mutex};
        (void)m_vterm.resize(size);
        if (not m_output_batch.empty() and m_vterm) {
            m_vterm.feed(m_output_batch);
            m_output_batch.clear();
        }
    }
    if (m_running.load(std::memory_order_acquire)) {
        std::array<char, 512> reply_buf {};
        while (const std::size_t n = m_vterm.readReplies(reply_buf)) {
            (void)m_pty.write(std::string_view {reply_buf.data(), n});
        }
    }
    {
        std::scoped_lock lock {m_mutex};
        m_size = size;
        m_pty_size = size;
    }
    this->notifyUi();
}

void TerminalSession::flushOutputBatch()
{
    if (m_output_batch.empty() or not m_vterm) { return; }
    m_vterm.feed(m_output_batch);
    m_output_batch.clear();
    if (not m_running.load(std::memory_order_acquire)) { return; }
    std::array<char, 512> reply_buf {};
    while (const std::size_t n = m_vterm.readReplies(reply_buf)) {
        (void)m_pty.write(std::string_view {reply_buf.data(), n});
    }
}

void TerminalSession::onPtyOutput(std::string_view raw_bytes)
{
    m_output_batch.append(raw_bytes);
}

void TerminalSession::onPtyExit(pty::ExitStatus status)
{
    this->flushOutputBatch();
    {
        std::scoped_lock lock {m_mutex};
        m_last_exit = status;
        m_pty_size = {0u, 0u};
        m_running.store(false, std::memory_order_release);
    }
    m_vterm.flushSynchronizedOutput();
    m_vterm.feed(std::format("\r\n\x1B[90m[process exited with code {}]\x1B[0m\r\n", status.getCode()));
    m_idle_cv.notify_all();
    this->notifyUi();
}

void TerminalSession::postRequest(PendingRequest request)
{
    {
        std::scoped_lock lock {m_mutex};
        if (std::holds_alternative<SpawnRequest>(request)) { m_started_once = true; }
        m_pending_request = std::move(request);
    }
    m_pty.wake();
}

void TerminalSession::notifyUi() const noexcept
{
    m_ui_wake.wake();
}

} // namespace lcf::console_app
