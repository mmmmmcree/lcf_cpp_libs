#include "commands/app_commands.h"

#include <cli/tokenizer.h>
#include <log/log.h>

#include <algorithm>
#include <array>
#include <expected>
#include <filesystem>
#include <format>
#include <iostream>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace lcf::console_app {

namespace cli = lcf::cli;
namespace con = lcf::console;
namespace fs = std::filesystem;
namespace log = lcf::log;
namespace stdv = std::views;

namespace {

constexpr std::array<cli::ChoiceSpec, 5> k_log_level_choices {{
    {"trace", "Trace verbosity"},
    {"debug", "Debug verbosity"},
    {"info", "Informational message"},
    {"warn", "Warning message"},
    {"error", "Error message"},
}};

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

struct AttachPreset
{
    std::string_view m_program;
    std::string_view m_description;
};

constexpr std::array<AttachPreset, 5> k_attach_presets {{
    {"python", "Attach interactive Python REPL (use: /attach python -i)"},
#if defined(_WIN32)
    {"cmd", "Attach interactive Windows command shell"},
    {"pwsh", "Attach PowerShell (use: /attach pwsh -NoLogo)"},
#else
    {"sh", "Attach interactive POSIX shell"},
    {"bash", "Attach interactive Bash shell"},
#endif
    {"node", "Attach interactive Node.js REPL"},
    {"lua", "Attach interactive Lua REPL"},
}};

void dispatch_log_message(std::string_view level, std::string_view message)
{
    if (level == "trace") { log::trace("{}", message); }
    else if (level == "debug") { log::debug("{}", message); }
    else if (level == "warn") { log::warn("{}", message); }
    else if (level == "error") { log::error("{}", message); }
    else { log::info("{}", message); }
}

std::expected<void, std::string> validate_int_range(
    std::string_view raw, int min_val, int max_val, std::string_view name)
{
    const auto parsed = cli::utils::value_traits<int>::parse(raw);
    if (not parsed or *parsed < min_val or *parsed > max_val) {
        return std::unexpected(std::format("{} must be between {} and {}", name, min_val, max_val));
    }
    return {};
}

std::string_view trim_leading_spaces(std::string_view text) noexcept
{
    while (not text.empty() and (text.front() == ' ' or text.front() == '\t')) { text.remove_prefix(1u); }
    return text;
}

std::vector<std::string> split_attach_args(std::string_view raw_args)
{
    std::vector<std::string> out;
    if (raw_args.empty()) { return out; }
    const auto tokenized = cli::split_command_line(raw_args);
    if (not tokenized) {
        out.emplace_back(raw_args);
        return out;
    }
    out.reserve(tokenized->size());
    for (const cli::TokenSpan & token : *tokenized) { out.emplace_back(token.getText()); }
    return out;
}

void append_cli_completions(
    const cli::CompletionResult & cli_res, con::CompletionResult & out)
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

void AppCommands::init(const con::Console & console, CommandCallbacks callbacks)
{
    m_callbacks = std::move(callbacks);
    m_history_buffer.reserve(console.getHistoryBufferCapacity());

    auto & registry = m_registry.emplace(
        cli::RegistryOptions {}
            .setName("console_app")
            .setDescription("Interactive developer console powered by lcf::console + lcf::cli + lcf::log + lcf::pty + lcf::win.")
            .setMemoryResource(m_arena));
    registry.getRoot().setRequireSubcommand(true);

    auto help_cmd = registry.addCommand("/help", "Show available commands or subcommand usage");
    help_cmd.addPositional("command", m_help_target, "Optional command name")
        .setCompleter([this](std::string_view prefix, std::vector<cli::CompletionCandidate> & out) {
            const auto root_comp = m_registry->complete(prefix, prefix.size());
            for (const cli::CompletionCandidate & cand : root_comp.getCandidates()) {
                out.push_back(cli::CompletionCandidate {
                    .m_insert_text = std::string {cand.getLabel()},
                    .m_label = std::string {cand.getLabel()},
                    .m_description = std::string {cand.getDescription()},
                    .m_kind = cli::CompletionKind::ePositional,
                });
            }
        });
    help_cmd.setCallback([this] {
        if (auto sub = m_registry->findCommand(m_help_target); not m_help_target.empty() and sub) {
            log::info("\n{}", sub.formatHelp());
            return;
        }
        log::info("\n{}Tip: prefix any shell command with '!' (e.g. !git status), or use /attach python -i.",
            m_registry->formatHelp());
    });

    auto log_cmd = registry.addCommand("/log", "Emit a log entry via lcf::log");
    log_cmd.addPositional("level", m_log_level, "Severity level").setRequired(true).setChoices(k_log_level_choices);
    log_cmd.addPositional("message", m_log_message, "Log message body").setRequired(true).setRestOfLine(true);
    log_cmd.setCallback([this] { dispatch_log_message(m_log_level, m_log_message); });

    auto cout_cmd = registry.addCommand("/cout", "Write directly to std::cout");
    cout_cmd.addPositional("text", m_stream_text, "Text to write").setRequired(true).setRestOfLine(true);
    cout_cmd.setCallback([this] { std::cout << m_stream_text << '\n' << std::flush; });

    auto cerr_cmd = registry.addCommand("/cerr", "Write directly to std::cerr");
    cerr_cmd.addPositional("text", m_stream_text, "Text to write").setRequired(true).setRestOfLine(true);
    cerr_cmd.setCallback([this] { std::cerr << m_stream_text << '\n' << std::flush; });

    registry.addCommand("/colors", "Demo TrueColor gradient via lcf::log")
        .setCallback([] { log::info<log::rainbow>("Logger TrueColor gradient via lcf::log."); });

    auto progress_cmd = registry.addCommand("/progress", "Demo interruptible \\r progress bar (Ctrl+C to cancel)");
    progress_cmd.addOption("-s,--steps", m_progress_steps, "Number of progress updates")
        .setValidator([](std::string_view raw) { return validate_int_range(raw, 1, 100, "steps"); });
    progress_cmd.addOption("-d,--delay-ms", m_progress_delay_ms, "Delay between steps in ms")
        .setValidator([](std::string_view raw) { return validate_int_range(raw, 0, 1000, "delay-ms"); });
    progress_cmd.setCallback([this] {
        if (m_callbacks.m_run_progress) { m_callbacks.m_run_progress(m_progress_steps, m_progress_delay_ms); }
    });

    this->registerPtyCommands(registry);

    registry.addCommand("/clear", "Clear console screen (ESC[2J])")
        .setCallback([] { std::cout << "\x1b[2J" << std::flush; });

    registry.addCommand("/quit", "Exit application")
        .addAlias("/exit")
        .setCallback([this] {
            log::info("Shutdown requested from CLI.");
            m_quit_requested = true;
            if (m_callbacks.m_request_quit) { m_callbacks.m_request_quit(); }
        });
}

void AppCommands::registerPtyCommands(cli::CommandRegistry & registry)
{
    auto run_cmd = registry.addCommand("/run", "Run a shell command inside lcf::pty (shorthand: !<cmd>)");
    run_cmd.addAlias("/sh");
    run_cmd.addPositional("command", m_shell_command, "Shell command line").setRequired(true).setRestOfLine(true);
    run_cmd.setCallback([this] {
        if (m_callbacks.m_run_shell) { m_callbacks.m_run_shell(m_shell_command); }
    });

    auto attach_cmd = registry.addCommand("/attach", "Attach an interactive process or REPL via lcf::pty");
    attach_cmd.addPositional("program", m_attach_program, "Executable name or path")
        .setRequired(true)
        .setCompleter([](std::string_view prefix, std::vector<cli::CompletionCandidate> & out) {
            for (const AttachPreset & preset : k_attach_presets) {
                if (not preset.m_program.starts_with(prefix)) { continue; }
                out.push_back(cli::CompletionCandidate {
                    .m_insert_text = std::string {preset.m_program},
                    .m_label = std::string {preset.m_program},
                    .m_description = std::string {preset.m_description},
                    .m_kind = cli::CompletionKind::ePositional,
                });
            }
        });
    attach_cmd.addPositional("args", m_attach_args, "Optional arguments").setRestOfLine(true);
    attach_cmd.setCallback([this] {
        if (not m_callbacks.m_attach_process) { return; }
        const std::vector<std::string> args = split_attach_args(m_attach_args);
        const std::string label = m_attach_args.empty()
            ? m_attach_program
            : std::format("{} {}", m_attach_program, m_attach_args);
        m_callbacks.m_attach_process(m_attach_program, args, label);
    });

    registry.addCommand("/detach", "Stop and detach the active PTY process")
        .addAlias("/kill")
        .setCallback([this] {
            if (not m_callbacks.m_is_pty_running or not m_callbacks.m_is_pty_running()) {
                log::info("No PTY process is currently running.");
                return;
            }
            if (m_callbacks.m_detach_pty) { m_callbacks.m_detach_pty(); }
        });

    registry.addCommand("/eof", "Send Ctrl+D (EOF) to the active PTY process")
        .setCallback([this] {
            if (not m_callbacks.m_is_pty_running or not m_callbacks.m_is_pty_running()) {
                log::info("No PTY process is currently running.");
                return;
            }
            if (m_callbacks.m_send_pty_eof) { m_callbacks.m_send_pty_eof(); }
        });

    auto cd_cmd = registry.addCommand("/cd", "Change working directory for PTY commands");
    cd_cmd.addPositional("path", m_cd_target, "Target directory").setRestOfLine(true)
        .setCompleter([this](std::string_view prefix, std::vector<cli::CompletionCandidate> & out) {
            this->completeDirectoryArg(prefix, out);
        });
    cd_cmd.setCallback([this] {
        if (m_cd_target.empty()) {
            if (m_callbacks.m_get_cwd) { log::info("cwd: {}", m_callbacks.m_get_cwd()); }
            return;
        }
        if (not m_callbacks.m_set_cwd) { return; }
        if (const auto updated = m_callbacks.m_set_cwd(m_cd_target)) {
            log::info("cwd: {}", *updated);
        } else {
            log::warn("{}", updated.error());
        }
    });

    registry.addCommand("/pwd", "Print current PTY working directory")
        .setCallback([this] {
            if (m_callbacks.m_get_cwd) { log::info("cwd: {}", m_callbacks.m_get_cwd()); }
        });
}

bool AppCommands::executeLine(std::string_view line)
{
    if (line.empty()) {
        if (m_callbacks.m_is_pty_running and m_callbacks.m_is_pty_running() and m_callbacks.m_send_pty_line) {
            m_callbacks.m_send_pty_line(line);
        }
        return true;
    }

    if (line.front() == '/') {
        m_quit_requested = false;
        m_attach_args.clear();
        m_cd_target.clear();
        const auto result = m_registry->parseLine(line);
        if (not result) { log::warn("{}", result.error().getMessage()); return true; }
        if (result->isHelpRequested()) { log::info("\n{}", result->getHelpText()); return true; }
        return not m_quit_requested;
    }

    if (m_callbacks.m_is_pty_running and m_callbacks.m_is_pty_running()) {
        if (m_callbacks.m_send_pty_line) { m_callbacks.m_send_pty_line(line); }
        return true;
    }

    if (line.front() == '!') {
        const std::string_view cmd = trim_leading_spaces(line.substr(1u));
        if (not cmd.empty() and m_callbacks.m_run_shell) { m_callbacks.m_run_shell(cmd); }
        return true;
    }

    log::info("[stdin] {}", line);
    return true;
}

con::CompletionResult AppCommands::completeInput(const con::Console & console, con::CompletionContext ctx)
{
    const std::string_view input = ctx.getInput();
    const std::size_t cursor = ctx.getCursorByteOffset();
    const std::string_view prefix = input.substr(0u, cursor);

    con::CompletionResult out {};
    if (prefix.empty()) { return out; }

    if (prefix.front() == '/') {
        append_cli_completions(m_registry->complete(input, cursor), out);
    } else if (prefix.front() == '!' and cursor == input.size()) {
        this->completeBangCommand(prefix, out);
    }

    if (cursor == input.size() and out.m_inline_hint.empty()) {
        append_history_hint(console, m_history_buffer, prefix, out);
    }
    return out;
}

void AppCommands::completeBangCommand(std::string_view prefix, con::CompletionResult & out) const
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

void AppCommands::completeDirectoryArg(std::string_view prefix, std::vector<cli::CompletionCandidate> & out) const
{
    if (not m_callbacks.m_get_cwd) { return; }
    const fs::path base = m_callbacks.m_get_cwd();
    const fs::path partial {prefix};
    const fs::path parent_rel = partial.has_parent_path() ? partial.parent_path() : fs::path {};
    const std::string leaf_prefix = partial.filename().string();
    const fs::path scan_dir = partial.is_absolute() ? parent_rel : (base / parent_rel);

    std::error_code ec;
    if (not fs::is_directory(scan_dir, ec)) { return; }
    for (const fs::directory_entry & entry : fs::directory_iterator(scan_dir, ec)) {
        if (out.size() >= 12u) { break; }
        if (not entry.is_directory(ec)) { continue; }
        const std::string name = entry.path().filename().string();
        if (not name.starts_with(leaf_prefix)) { continue; }
        const fs::path candidate_path = parent_rel.empty() ? fs::path {name} : (parent_rel / name);
        out.push_back(cli::CompletionCandidate {
            .m_insert_text = candidate_path.generic_string(),
            .m_label = name + "/",
            .m_description = "Directory",
            .m_kind = cli::CompletionKind::ePositional,
        });
    }
}

} // namespace lcf::console_app
