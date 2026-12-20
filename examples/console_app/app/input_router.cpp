#include "app/input_router.h"

#include <log/log.h>

#include <array>
#include <iostream>
#include <ranges>
#include <string>
#include <utility>

namespace lcf::console_app {

namespace cli = lcf::cli;
namespace con = lcf::console;
namespace log = lcf::log;
namespace stdv = std::views;

namespace {

struct BangPreset
{
    std::string_view m_command;
    std::string_view m_description;
};

constexpr std::array<BangPreset, 6> k_bang_presets {{
    {"!git status", "Show working tree status (ANSI colored)"},
    {"!git log -n 8 --oneline --graph --color=always", "Show recent commit graph"},
    {"!git diff --stat", "Show diff summary"},
    {"!cmake --version", "Show installed CMake version"},
#if defined(_WIN32)
    {"!ping -n 5 127.0.0.1", "Run live ping stream (Ctrl+C to interrupt)"},
#else
    {"!ping -c 5 127.0.0.1", "Run live ping stream (Ctrl+C to interrupt)"},
#endif
    {"!python --version", "Check Python availability"},
}};

void emit_help_text(con::Console * console_p, std::string_view text)
{
    while (not text.empty() and (text.front() == '\n' or text.front() == '\r')) { text.remove_prefix(1u); }
    while (not text.empty() and (text.back() == '\n' or text.back() == '\r')) { text.remove_suffix(1u); }
    if (text.empty() or not console_p) { return; }
    console_p->writeLine(con::StreamKind::eSystem, text);
}

void dispatch_log_message(std::string_view level, std::string_view message)
{
    if (level == "trace") { log::trace("{}", message); }
    else if (level == "debug") { log::debug("{}", message); }
    else if (level == "warn") { log::warn("{}", message); }
    else if (level == "error") { log::error("{}", message); }
    else { log::info("{}", message); }
}

std::string_view trim_leading_spaces(std::string_view text) noexcept
{
    while (not text.empty() and (text.front() == ' ' or text.front() == '\t')) { text.remove_prefix(1u); }
    return text;
}

void append_cli_completions(const cli::CompletionResult & cli_res, con::CompletionResult & out)
{
    out.m_candidates.reserve(cli_res.getCandidates().size());
    for (const cli::CompletionCandidate & cand : cli_res.getCandidates()) {
        out.m_candidates.push_back(con::CompletionCandidate {
            .m_replace_begin = cand.getReplaceBegin(),
            .m_replace_end = cand.getReplaceEnd(),
            .m_insert_text = std::string {cand.getInsertText()},
            .m_label = std::string {cand.getLabel()},
            .m_description = std::string {cand.getDescription()},
        });
    }
    out.m_inline_hint.assign(cli_res.getInlineHint());
}

void append_history_hint(
    const con::Console & console, con::HistoryBuffer & history_buffer,
    std::string_view prefix, con::CompletionResult & out)
{
    if (not console.readHistory(history_buffer)) { return; }
    for (const std::string_view entry : history_buffer | stdv::reverse) {
        if (entry.size() <= prefix.size() or not entry.starts_with(prefix)) { continue; }
        out.m_inline_hint.assign(entry.substr(prefix.size()));
        return;
    }
}

} // namespace

void InputRouter::init(InputRouterHost host)
{
    m_console_p = &host.m_console;
    m_console_pty_p = &host.m_console_pty;
    m_workspace_p = &host.m_workspace;
    m_on_workspace_changed = std::move(host.m_on_workspace_changed);
    m_on_quit_requested = std::move(host.m_on_quit_requested);
    m_on_run_progress = std::move(host.m_on_run_progress);
    m_history_buffer.reserve(host.m_console.getHistoryBufferCapacity());

    m_commands.init(CommandHandler {
        .m_on_help = [this](std::string_view text) { emit_help_text(m_console_p, text); },
        .m_on_log = [](std::string_view level, std::string_view message) { dispatch_log_message(level, message); },
        .m_on_stdout = [](std::string_view text) { std::cout << text << '\n' << std::flush; },
        .m_on_stderr = [](std::string_view text) { std::cerr << text << '\n' << std::flush; },
        .m_on_colors = [] { log::info<log::rainbow>("Logger TrueColor gradient via lcf::log."); },
        .m_on_progress = [this](int steps, int delay_ms) {
            if (m_on_run_progress) { m_on_run_progress(steps, delay_ms); }
        },
        .m_on_run_shell = [this](std::string_view command_line) { m_console_pty_p->runShellCommand(command_line); },
        .m_on_attach = [this](std::string_view program, const std::vector<std::string> & args, std::string_view label) {
            m_console_pty_p->attachProcess(program, args, label);
        },
        .m_on_detach = [this] {
            if (not m_console_pty_p->isRunning()) {
                log::info("No PTY process is currently running.");
                return;
            }
            m_console_pty_p->detach();
        },
        .m_on_eof = [this] {
            if (not m_console_pty_p->isRunning()) {
                log::info("No PTY process is currently running.");
                return;
            }
            (void)m_console_pty_p->sendEof();
        },
        .m_on_cd = [this](std::string_view target) {
            if (target.empty()) {
                log::info("cwd: {}", m_workspace_p->getWorkingDirectory());
                return;
            }
            if (const auto updated = m_workspace_p->changeWorkingDirectory(target)) {
                if (m_on_workspace_changed) { m_on_workspace_changed(); }
                log::info("cwd: {}", *updated);
            } else {
                log::warn("{}", updated.error());
            }
        },
        .m_on_pwd = [this] { log::info("cwd: {}", m_workspace_p->getWorkingDirectory()); },
        .m_on_clear = [] { std::cout << "\x1b[2J" << std::flush; },
        .m_on_quit = [this] {
            log::info("Shutdown requested from CLI.");
            if (m_on_quit_requested) { m_on_quit_requested(); }
        },
        .m_get_working_directory = [this] { return m_workspace_p->getWorkingDirectory(); },
    });
}

bool InputRouter::executeLine(std::string_view line)
{
    if (line.empty()) {
        if (m_console_pty_p->isRunning()) { (void)m_console_pty_p->writeLine(line); }
        return true;
    }

    if (line.front() == '/') {
        const CommandExecuteResult result = m_commands.executeCommand(line);
        if (not result.m_ok) { log::warn("{}", result.m_message); return true; }
        if (result.m_help_requested) { emit_help_text(m_console_p, result.m_message); return true; }
        return not result.m_quit_requested;
    }

    if (m_console_pty_p->isRunning()) {
        (void)m_console_pty_p->writeLine(line);
        return true;
    }

    if (line.front() == '!') {
        if (const std::string_view cmd = trim_leading_spaces(line.substr(1u)); not cmd.empty()) {
            m_console_pty_p->runShellCommand(cmd);
        }
        return true;
    }

    log::info("[stdin] {}", line);
    return true;
}

con::CompletionResult InputRouter::completeInput(const con::Console & console, con::CompletionContext ctx)
{
    const std::string_view input = ctx.getInput();
    const std::size_t cursor = ctx.getCursorByteOffset();
    const std::string_view prefix = input.substr(0u, cursor);

    con::CompletionResult out {};
    if (prefix.empty()) { return out; }

    if (prefix.front() == '/') {
        append_cli_completions(m_commands.complete(input, cursor), out);
    } else if (prefix.front() == '!' and cursor == input.size()) {
        this->completeBangCommand(prefix, out);
    }

    if (cursor == input.size() and out.m_inline_hint.empty()) {
        append_history_hint(console, m_history_buffer, prefix, out);
    }
    return out;
}

void InputRouter::completeBangCommand(std::string_view prefix, con::CompletionResult & out) const
{
    for (const BangPreset & preset : k_bang_presets) {
        if (not preset.m_command.starts_with(prefix)) { continue; }
        out.m_candidates.push_back(con::CompletionCandidate {
            .m_replace_begin = 0u,
            .m_replace_end = prefix.size(),
            .m_insert_text = std::string {preset.m_command},
            .m_label = std::string {preset.m_command},
            .m_description = std::string {preset.m_description},
        });
    }
}

} // namespace lcf::console_app
