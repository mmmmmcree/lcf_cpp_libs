#include "cli/command_engine.h"

#include <cli/tokenizer.h>

#include <array>
#include <expected>
#include <filesystem>
#include <format>
#include <utility>

namespace lcf::console_app {

namespace cli = lcf::cli;
namespace fs = std::filesystem;

namespace {

constexpr std::array<cli::ChoiceSpec, 5> k_log_level_choices {{
    {"trace", "Trace verbosity"},
    {"debug", "Debug verbosity"},
    {"info", "Informational message"},
    {"warn", "Warning message"},
    {"error", "Error message"},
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

std::expected<void, std::string> validate_int_range(std::string_view raw, int min_val, int max_val, std::string_view name)
{
    const auto parsed = cli::utils::value_traits<int>::parse(raw);
    if (not parsed or *parsed < min_val or *parsed > max_val) {
        return std::unexpected(std::format("{} must be between {} and {}", name, min_val, max_val));
    }
    return {};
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

} // namespace

void CommandEngine::init(CommandHandler handler)
{
    m_handler = std::move(handler);
    auto & registry = m_registry.emplace(
        cli::RegistryOptions {}
            .setName("console_app")
            .setDescription("Interactive developer console powered by lcf::console + lcf::cli + lcf::log + lcf::pty + lcf::vterm + lcf::win.")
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
        if (not m_handler.m_on_help) { return; }
        if (auto sub = m_registry->findCommand(m_help_target); not m_help_target.empty() and sub) {
            m_handler.m_on_help(std::format("\n{}", sub.formatHelp()));
            return;
        }
        m_handler.m_on_help(std::format(
            "\n{}Tip: prefix any shell command with '!' (e.g. !git status), or use /attach python -i.",
            m_registry->formatHelp()));
    });

    auto log_cmd = registry.addCommand("/log", "Emit a log entry via lcf::log");
    log_cmd.addPositional("level", m_log_level, "Severity level").setRequired(true).setChoices(k_log_level_choices);
    log_cmd.addPositional("message", m_log_message, "Log message body").setRequired(true).setRestOfLine(true);
    log_cmd.setCallback([this] {
        if (m_handler.m_on_log) { m_handler.m_on_log(m_log_level, m_log_message); }
    });

    auto cout_cmd = registry.addCommand("/cout", "Write directly to std::cout");
    cout_cmd.addPositional("text", m_stream_text, "Text to write").setRequired(true).setRestOfLine(true);
    cout_cmd.setCallback([this] {
        if (m_handler.m_on_stdout) { m_handler.m_on_stdout(m_stream_text); }
    });

    auto cerr_cmd = registry.addCommand("/cerr", "Write directly to std::cerr");
    cerr_cmd.addPositional("text", m_stream_text, "Text to write").setRequired(true).setRestOfLine(true);
    cerr_cmd.setCallback([this] {
        if (m_handler.m_on_stderr) { m_handler.m_on_stderr(m_stream_text); }
    });

    registry.addCommand("/colors", "Demo TrueColor gradient via lcf::log")
        .setCallback([this] {
            if (m_handler.m_on_colors) { m_handler.m_on_colors(); }
        });

    auto progress_cmd = registry.addCommand("/progress", "Demo interruptible \\r progress bar (Ctrl+C to cancel)");
    progress_cmd.addOption("-s,--steps", m_progress_steps, "Number of progress updates")
        .setValidator([](std::string_view raw) { return validate_int_range(raw, 1, 100, "steps"); });
    progress_cmd.addOption("-d,--delay-ms", m_progress_delay_ms, "Delay between steps in ms")
        .setValidator([](std::string_view raw) { return validate_int_range(raw, 0, 1000, "delay-ms"); });
    progress_cmd.setCallback([this] {
        if (m_handler.m_on_progress) { m_handler.m_on_progress(m_progress_steps, m_progress_delay_ms); }
    });

    this->registerProcessCommands(registry);

    registry.addCommand("/clear", "Clear console screen (ESC[2J])")
        .setCallback([this] {
            if (m_handler.m_on_clear) { m_handler.m_on_clear(); }
        });

    registry.addCommand("/quit", "Exit application")
        .addAlias("/exit")
        .setCallback([this] {
            m_quit_requested = true;
            if (m_handler.m_on_quit) { m_handler.m_on_quit(); }
        });
}

void CommandEngine::registerProcessCommands(cli::CommandRegistry & registry)
{
    auto run_cmd = registry.addCommand("/run", "Run a shell command inside lcf::pty (shorthand: !<cmd>)");
    run_cmd.addAlias("/sh");
    run_cmd.addPositional("command", m_shell_command, "Shell command line").setRequired(true).setRestOfLine(true);
    run_cmd.setCallback([this] {
        if (m_handler.m_on_run_shell) { m_handler.m_on_run_shell(m_shell_command); }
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
        if (not m_handler.m_on_attach) { return; }
        const std::vector<std::string> args = split_attach_args(m_attach_args);
        std::string label = m_attach_program;
        if (not m_attach_args.empty()) { label = std::format("{} {}", m_attach_program, m_attach_args); }
        m_handler.m_on_attach(m_attach_program, args, label);
    });

    registry.addCommand("/detach", "Stop and detach the active PTY process")
        .addAlias("/kill")
        .setCallback([this] {
            if (m_handler.m_on_detach) { m_handler.m_on_detach(); }
        });

    registry.addCommand("/eof", "Send Ctrl+D (EOF) to the active PTY process")
        .setCallback([this] {
            if (m_handler.m_on_eof) { m_handler.m_on_eof(); }
        });

    auto cd_cmd = registry.addCommand("/cd", "Change working directory for PTY commands");
    cd_cmd.addPositional("path", m_cd_target, "Target directory").setRestOfLine(true)
        .setCompleter([this](std::string_view prefix, std::vector<cli::CompletionCandidate> & out) {
            this->completeDirectoryArg(prefix, out);
        });
    cd_cmd.setCallback([this] {
        if (m_handler.m_on_cd) { m_handler.m_on_cd(m_cd_target); }
    });

    registry.addCommand("/pwd", "Print current PTY working directory")
        .setCallback([this] {
            if (m_handler.m_on_pwd) { m_handler.m_on_pwd(); }
        });
}

CommandExecuteResult CommandEngine::executeCommand(std::string_view line)
{
    m_quit_requested = false;
    // lcf::cli automatically restores every bound variable to its initial default before each parse.
    const auto result = m_registry->parseLine(line);
    if (not result) {
        return CommandExecuteResult {.m_ok = false, .m_message = std::string {result.error().getMessage()}};
    }
    if (result->isHelpRequested()) {
        return CommandExecuteResult {
            .m_ok = true,
            .m_help_requested = true,
            .m_message = std::string {result->getHelpText()},
        };
    }
    return CommandExecuteResult {.m_ok = true, .m_quit_requested = m_quit_requested};
}

cli::CompletionResult CommandEngine::complete(std::string_view input, std::size_t cursor_byte_offset) const
{
    return m_registry->complete(input, cursor_byte_offset);
}

void CommandEngine::completeDirectoryArg(std::string_view prefix, std::vector<cli::CompletionCandidate> & out) const
{
    std::string cwd = ".";
    if (m_handler.m_get_working_directory) { cwd = m_handler.m_get_working_directory(); }
    const fs::path base {cwd};
    const fs::path partial {prefix};
    fs::path parent_rel {};
    if (partial.has_parent_path()) { parent_rel = partial.parent_path(); }
    const std::string leaf_prefix = partial.filename().string();
    fs::path scan_dir = base / parent_rel;
    if (partial.is_absolute()) { scan_dir = parent_rel; }

    std::error_code ec;
    if (not fs::is_directory(scan_dir, ec)) { return; }
    for (const fs::directory_entry & entry : fs::directory_iterator(scan_dir, ec)) {
        if (out.size() >= 12u) { break; }
        if (not entry.is_directory(ec)) { continue; }
        const std::string name = entry.path().filename().string();
        if (not name.starts_with(leaf_prefix)) { continue; }
        fs::path candidate_path {name};
        if (not parent_rel.empty()) { candidate_path = parent_rel / name; }
        out.push_back(cli::CompletionCandidate {
            .m_insert_text = candidate_path.generic_string(),
            .m_label = name + "/",
            .m_description = "Directory",
            .m_kind = cli::CompletionKind::ePositional,
        });
    }
}

} // namespace lcf::console_app
