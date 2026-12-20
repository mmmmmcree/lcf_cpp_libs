#include "app/console_pty_pipeline.h"

#include <log/log.h>

#include <format>
#include <utility>

namespace lcf::console_app {

namespace con = lcf::console;
namespace log = lcf::log;
namespace pty = lcf::pty;

namespace {

constexpr std::string_view k_default_prompt = "> ";
constexpr std::uint64_t k_shell_spawn_tag = 0u;
constexpr std::uint64_t k_attach_spawn_tag = 1u;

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

bool ConsolePtyPipeline::init(
    PtyPollerHost & poller_host,
    con::Console & console,
    WorkspaceState & workspace,
    pty::utils::AnyWakeableRef ui_wake_target)
{
    m_console_p = &console;
    m_workspace_p = &workspace;
    m_attached_repl.store(false, std::memory_order_release);

    m_adapter.setEmitCallback([this](std::string_view text) {
        if (m_console_p) { m_console_p->write(con::EStreamKind::Stdout, text); }
    });
    m_adapter.setReplyCallback([this](std::string_view reply) {
        (void)m_pty.write(reply);
    });

    PtyProcessOptions options {
        .m_initial_size = {100u, 30u},
        .m_resize_settle_delay = std::chrono::milliseconds(0),
        .m_restart_if_running = false,
        .m_wake_target = ui_wake_target,
    };
    PtyCallbacks callbacks {
        .m_on_pre_spawn = [this](pty::TerminalSize) { m_adapter.reset(); },
        .m_on_started = [this](std::string_view label, pty::TerminalSize, std::uint64_t spawn_tag) {
            const bool attached = (spawn_tag == k_attach_spawn_tag);
            m_attached_repl.store(attached, std::memory_order_release);
            if (not m_console_p) { return; }
            (void)m_console_p->setInputPrompt(build_session_prompt(label, attached));
            if (attached) {
                m_console_p->writeLine(con::EStreamKind::System,
                    std::format("[pty] attached: {} (Ctrl+C interrupt, /eof Ctrl+D, /detach stop)", label));
            } else {
                m_console_p->writeLine(con::EStreamKind::System, std::format("[pty] $ {}", label));
            }
        },
        .m_on_spawn_failed = [this](std::string_view label, std::error_code ec) {
            m_attached_repl.store(false, std::memory_order_release);
            if (m_console_p) {
                m_console_p->writeLine(con::EStreamKind::Stderr, std::format("[pty] spawn failed ({}): {}", label, ec.message()));
            }
        },
        .m_on_output = [this](std::string_view chunk) { m_adapter.feed(chunk); },
        .m_on_stopped = [this](std::string_view label) {
            m_attached_repl.store(false, std::memory_order_release);
            if (not m_console_p) { return; }
            (void)m_console_p->setInputPrompt(k_default_prompt);
            m_console_p->writeLine(con::EStreamKind::System, std::format("[pty] detached: {}", label));
        },
        .m_on_exit = [this](std::string_view label, pty::ExitStatus status, double elapsed) {
            m_attached_repl.store(false, std::memory_order_release);
            if (not m_console_p) { return; }
            (void)m_console_p->setInputPrompt(k_default_prompt);
            con::EStreamKind kind = con::EStreamKind::Stderr;
            if (status.getCode() == 0) { kind = con::EStreamKind::System; }
            m_console_p->writeLine(kind, std::format("[pty] {} exited with code {} ({:.2f}s)", label, status.getCode(), elapsed));
        },
    };

    const auto result = m_pty.init(poller_host, std::move(options), std::move(callbacks));
    if (not result) {
        log::error("make_pseudo_terminal failed: {}", result.error().message());
        return false;
    }
    return true;
}

void ConsolePtyPipeline::shutdown()
{
    m_pty.shutdown();
    m_attached_repl.store(false, std::memory_order_release);
    m_console_p = nullptr;
    m_workspace_p = nullptr;
}

void ConsolePtyPipeline::runShellCommand(std::string_view command_line)
{
    if (command_line.empty() or not m_workspace_p) { return; }
    pty::SpawnOptions options = pty::make_shell_command_options(command_line, m_workspace_p->getWorkingDirectory());
    if (not m_pty.spawn(std::move(options), std::string {command_line}, k_shell_spawn_tag)) {
        log::warn("A PTY process is already running or starting ({}). Press Ctrl+C or run /detach first.", m_pty.getStatus().m_label);
    }
}

void ConsolePtyPipeline::attachProcess(std::string_view program, std::span<const std::string> args, std::string_view label)
{
    if (program.empty() or not m_workspace_p) { return; }
    pty::SpawnOptions options;
    options.setProgram(program).setWorkingDirectory(m_workspace_p->getWorkingDirectory());
    for (const std::string & arg : args) { options.addArg(arg); }

    std::string request_label {label};
    if (request_label.empty()) { request_label.assign(program); }
    if (not m_pty.spawn(std::move(options), std::move(request_label), k_attach_spawn_tag)) {
        log::warn("A PTY process is already running or starting ({}). Press Ctrl+C or run /detach first.", m_pty.getStatus().m_label);
    }
}

void ConsolePtyPipeline::detach()
{
    m_pty.stop();
}

bool ConsolePtyPipeline::writeLine(std::string_view utf8_line)
{
    if (not this->isRunning()) { return false; }
    const std::error_code ec = m_pty.writeLine(utf8_line);
    if (ec) {
        log::warn("[pty] stdin write failed: {}", ec.message());
        return false;
    }
    return true;
}

bool ConsolePtyPipeline::sendInterrupt()
{
    if (not this->isRunning()) { return false; }
    const std::error_code ec = m_pty.sendSignal(pty::EControlSignal::Interrupt);
    if (ec) {
        log::warn("[pty] interrupt failed: {}", ec.message());
        return false;
    }
    if (m_console_p) { m_console_p->writeLine(con::EStreamKind::System, "[pty] ^C"); }
    return true;
}

bool ConsolePtyPipeline::sendEof()
{
    if (not this->isRunning()) { return false; }
    const std::error_code ec = m_pty.sendSignal(pty::EControlSignal::Eof);
    if (ec) {
        log::warn("[pty] EOF signal failed: {}", ec.message());
        return false;
    }
    if (m_console_p) { m_console_p->writeLine(con::EStreamKind::System, "[pty] ^D"); }
    return true;
}

void ConsolePtyPipeline::resize(GridDimensions size)
{
    if (size.isEmpty()) { return; }
    m_pty.resize({size.m_cols, size.m_rows});
}

ConsoleProcessStatus ConsolePtyPipeline::getViewStatus() const
{
    const PtyStatusSnapshot snap = m_pty.getStatus();
    std::string cwd {};
    if (m_workspace_p) { cwd = m_workspace_p->getWorkingDirectory(); }
    return ConsoleProcessStatus {
        .m_running = snap.m_running,
        .m_attached_repl = m_attached_repl.load(std::memory_order_acquire),
        .m_label = snap.m_label,
        .m_working_directory = std::move(cwd),
        .m_grid_size = {.m_cols = snap.m_size.getCols(), .m_rows = snap.m_size.getRows()},
        .m_elapsed_seconds = snap.m_elapsed_seconds,
    };
}

} // namespace lcf::console_app
