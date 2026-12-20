#include "app/terminal_pipeline.h"

#include <log/log.h>

#include <array>
#include <filesystem>
#include <format>
#include <utility>

namespace lcf::console_app {

namespace fs = std::filesystem;
namespace log = lcf::log;
namespace pty = lcf::pty;
namespace vt = lcf::vterm;

bool TerminalPipeline::init(
    PtyPollerHost & poller_host,
    WorkspaceState & workspace,
    vt::utils::AnyWakeableRef screen_wake_target,
    pty::utils::AnyWakeableRef pty_wake_target)
{
    m_workspace_p = &workspace;
    constexpr vt::TerminalSize k_initial_size {100u, 32u};
    constexpr vt::TerminalSize k_max_size {320u, 160u};

    const auto vt_result = m_emulator.init(k_initial_size, k_max_size, screen_wake_target);
    if (not vt_result) {
        log::error("make_virtual_terminal failed: {}", vt_result.error().message());
        return false;
    }

    m_output_batch.reserve(16384u);
    PtyProcessOptions pty_options {
        .m_initial_size = {k_initial_size.getCols(), k_initial_size.getRows()},
        // Let ConPTY's immediate repaint chunk (~0.3ms) land before flipping vterm size, so UI jumps cleanly in 1 frame.
        .m_resize_settle_delay = std::chrono::milliseconds(8),
        .m_restart_if_running = true,
        .m_track_process_metadata = true,
        .m_wake_target = pty_wake_target,
    };
    PtyCallbacks callbacks {
        .m_on_pre_spawn = [this](pty::TerminalSize spawn_size) {
            m_output_batch.clear();
            m_emulator.resetForSize({spawn_size.getCols(), spawn_size.getRows()});
        },
        .m_on_spawn_failed = [this](std::string_view label, std::error_code ec) {
            m_emulator.feed(std::format("\x1B[31m[terminal] failed to start '{}': {}\x1B[0m\r\n", label, ec.message()));
        },
        .m_on_output = [this](std::string_view raw_bytes) {
            m_output_batch.append(raw_bytes);
        },
        .m_on_output_batch_end = [this] {
            this->flushOutputBatch();
        },
        .m_on_resize_settled = [this](pty::TerminalSize new_size, bool was_running) {
            m_emulator.resizeAndFeed(
                {new_size.getCols(), new_size.getRows()},
                m_output_batch,
                [this, was_running](std::string_view reply) {
                    if (was_running and m_pty.isRunning()) { (void)m_pty.write(reply); }
                });
            m_output_batch.clear();
        },
        .m_on_stopped = [this](std::string_view) {
            m_output_batch.clear();
            m_emulator.feed("\r\n\x1B[90m[terminal session stopped]\x1B[0m\r\n");
        },
        .m_on_exit = [this](std::string_view, pty::ExitStatus status, double) {
            m_emulator.flushSynchronizedOutput();
            m_emulator.feed(std::format("\r\n\x1B[90m[process exited with code {}]\x1B[0m\r\n", status.getCode()));
        },
    };

    const auto pty_result = m_pty.init(poller_host, std::move(pty_options), std::move(callbacks));
    if (not pty_result) {
        log::error("make_pseudo_terminal (terminal tab) failed: {}", pty_result.error().message());
        m_emulator.shutdown();
        return false;
    }
    return true;
}

void TerminalPipeline::shutdown()
{
    m_pty.shutdown();
    m_emulator.shutdown();
    m_initial_cwd.clear();
    m_output_batch.clear();
    m_workspace_p = nullptr;
}

void TerminalPipeline::setInitialWorkingDirectory(std::string_view cwd)
{
    m_initial_cwd.assign(cwd);
}

void TerminalPipeline::startDefaultShell(std::string_view cwd_override)
{
    if (not m_workspace_p) { return; }
    const std::string cwd = this->resolveWorkingDirectory(cwd_override);
    pty::SpawnOptions options = pty::make_default_shell_options(cwd);
    std::string label = fs::path {options.getProgram()}.stem().string();
    if (label.empty()) { label = "shell"; }
    (void)m_pty.spawn(std::move(options), std::move(label));
}

void TerminalPipeline::startShellCommand(std::string_view command_line, std::string_view label, std::string_view cwd_override)
{
    if (command_line.empty() or not m_workspace_p) { return; }
    const std::string cwd = this->resolveWorkingDirectory(cwd_override);
    pty::SpawnOptions options = pty::make_shell_command_options(command_line, cwd);
    options.setEnvironment("TERM", "xterm-256color");
    options.setEnvironment("COLORTERM", "truecolor");
    std::string request_label {label};
    if (request_label.empty()) { request_label.assign(command_line); }
    (void)m_pty.spawn(std::move(options), std::move(request_label));
}

void TerminalPipeline::stop()
{
    m_pty.stop();
}

void TerminalPipeline::clearScreen()
{
    m_emulator.clearScreen();
}

void TerminalPipeline::applyInputActions(const TerminalInputActions & actions)
{
    if (actions.m_resize.has_value()) {
        m_pty.resize({actions.m_resize->getCols(), actions.m_resize->getRows()});
    }
    if (actions.m_start_default_shell) { this->startDefaultShell(); }
    if (actions.m_stop) { this->stop(); }
    if (actions.m_clear_screen) { this->clearScreen(); }
    if (actions.m_focus_changed.has_value()) { this->sendFocus(*actions.m_focus_changed); }
    for (const vt::KeyEvent & key : actions.m_keys) { this->sendKey(key); }
    if (not actions.m_text.empty()) { this->sendText(actions.m_text); }
    if (actions.m_paste.has_value()) { this->sendPaste(*actions.m_paste); }
    for (const vt::MouseEvent & mouse : actions.m_mouse_events) { this->sendMouse(mouse); }
}

std::string TerminalPipeline::resolveWorkingDirectory(std::string_view cwd_override) const
{
    std::error_code ec;
    if (not cwd_override.empty() and fs::is_directory(fs::path {cwd_override}, ec)) {
        return std::string {cwd_override};
    }
    if (const std::string osc_cwd = m_emulator.copyWorkingDirectory(); not osc_cwd.empty()) {
        ec.clear();
        if (fs::is_directory(fs::path {osc_cwd}, ec)) { return osc_cwd; }
    }
    if (const auto live_cwd = m_pty.getWorkingDirectory(); live_cwd.has_value() and not live_cwd->empty()) {
        ec.clear();
        if (fs::is_directory(fs::path {*live_cwd}, ec)) { return *live_cwd; }
    }
    if (not m_initial_cwd.empty()) {
        ec.clear();
        if (fs::is_directory(fs::path {m_initial_cwd}, ec)) { return m_initial_cwd; }
    }
    if (m_workspace_p != nullptr) { return m_workspace_p->getWorkingDirectory(); }
    return ".";
}

TerminalStatus TerminalPipeline::getViewStatus() const
{
    const PtyStatusSnapshot snap = m_pty.getStatus();
    std::optional<int> exit_code {};
    if (snap.m_last_exit.has_value()) { exit_code = snap.m_last_exit->getCode(); }
    std::string cwd = m_emulator.copyWorkingDirectory();
    if (cwd.empty()) { cwd = snap.m_working_directory; }
    if (cwd.empty()) { cwd = m_initial_cwd; }
    if (cwd.empty() and m_workspace_p != nullptr) { cwd = m_workspace_p->getWorkingDirectory(); }
    return TerminalStatus {
        .m_running = snap.m_running,
        .m_started_once = snap.m_started_once,
        .m_label = snap.m_label,
        .m_working_directory = std::move(cwd),
        .m_foreground_pid = snap.m_foreground_pid,
        .m_size = {snap.m_size.getCols(), snap.m_size.getRows()},
        .m_last_exit_code = exit_code,
    };
}

void TerminalPipeline::sendKey(vt::KeyEvent event)
{
    if (not m_pty.isRunning() or not m_emulator) { return; }
    const vt::EncodedInput encoded = m_emulator.encodeKey(event);
    if (not encoded.isEmpty()) { (void)m_pty.write(encoded.view()); }
}

void TerminalPipeline::sendText(std::string_view utf8_text)
{
    if (not m_pty.isRunning() or utf8_text.empty()) { return; }
    (void)m_pty.write(utf8_text);
}

void TerminalPipeline::sendPaste(std::string_view utf8_text)
{
    if (not m_pty.isRunning() or not m_emulator or utf8_text.empty()) { return; }
    std::array<char, 4096> stack_buf;
    std::pmr::monotonic_buffer_resource scratch {stack_buf.data(), stack_buf.size()};
    std::pmr::string encoded {&scratch};
    if (m_emulator.encodePaste(utf8_text, encoded) and not encoded.empty()) {
        (void)m_pty.write(encoded);
    }
}

void TerminalPipeline::sendMouse(vt::MouseEvent event)
{
    if (not m_pty.isRunning() or not m_emulator) { return; }
    const vt::EncodedInput encoded = m_emulator.encodeMouse(event);
    if (not encoded.isEmpty()) { (void)m_pty.write(encoded.view()); }
}

void TerminalPipeline::sendFocus(bool focused)
{
    if (not m_pty.isRunning() or not m_emulator) { return; }
    const vt::EncodedInput encoded = m_emulator.encodeFocus(focused);
    if (not encoded.isEmpty()) { (void)m_pty.write(encoded.view()); }
}

void TerminalPipeline::flushOutputBatch()
{
    if (m_output_batch.empty() or not m_emulator) { return; }
    m_emulator.feed(m_output_batch, [this](std::string_view reply) {
        if (m_pty.isRunning()) { (void)m_pty.write(reply); }
    });
    m_output_batch.clear();
}

} // namespace lcf::console_app
