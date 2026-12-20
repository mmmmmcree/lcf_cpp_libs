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

struct CommandContext
{
    CommandHandler & m_handler;
    const cli::CommandRegistry & m_registry;
    bool m_quit_requested = false;
};

// Thread-local completion cwd so const CommandEngine::complete() stays race-free across sessions.
thread_local std::string_view g_completion_cwd = ".";

struct ScopedCompletionCwd
{
    std::string_view m_previous;

    explicit ScopedCompletionCwd(std::string_view cwd) noexcept :
        m_previous(std::exchange(g_completion_cwd, cwd)) {}
    ~ScopedCompletionCwd() noexcept { g_completion_cwd = m_previous; }
};

constexpr std::array<cli::ChoiceSpec, 5> k_log_level_choices {{
    {"trace", "Trace verbosity"},
    {"debug", "Debug verbosity"},
    {"info", "Informational message"},
    {"warn", "Warning message"},
    {"error", "Error message"},
}};

constexpr std::array<cli::ChoiceSpec, 4> k_split_choices {{
    {"right", "Split pane to the right"},
    {"down", "Split pane downward"},
    {"h", "Shorthand for right"},
    {"v", "Shorthand for down"},
}};

constexpr std::array<cli::ChoiceSpec, 3> k_tab_choices {{
    {"new", "Open a new terminal tab"},
    {"dup", "Duplicate current terminal tab"},
    {"close", "Close active terminal tab"},
}};

constexpr std::array<cli::ChoiceSpec, 2> k_window_choices {{
    {"dup", "Duplicate terminal into a new OS window"},
    {"close", "Close current secondary window"},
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

void complete_directory_arg(std::string_view prefix, std::vector<cli::CompletionCandidate> & out)
{
    std::string_view cwd = g_completion_cwd;
    if (cwd.empty()) { cwd = "."; }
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

} // namespace

void CommandEngine::init()
{
    auto & registry = m_registry.emplace(
        cli::RegistryOptions {}
            .setName("console_app")
            .setDescription("Interactive developer console powered by lcf::console + lcf::cli + lcf::log + lcf::pty + lcf::vterm + lcf::win.")
            .setMemoryResource(m_arena));
    registry.getRoot().setRequireSubcommand(true);

    auto help_cmd = registry.addCommand("/help", "Show available commands or subcommand usage");
    help_cmd.addPositional<std::string>("command", "Optional command name")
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
    help_cmd.setCallback<CommandContext>([](const cli::ParseResult & res, CommandContext & ctx) {
        if (not ctx.m_handler.m_on_help) { return; }
        const std::string target = res.getValueOr<std::string>("command", "");
        if (const cli::CommandView sub = ctx.m_registry.findCommand(target); not target.empty() and sub) {
            ctx.m_handler.m_on_help(sub.formatHelp());
            return;
        }
        ctx.m_handler.m_on_help(std::format(
            "{}Tip: prefix '!' for shell, or '[0]/cmd', '[0, 1]/cmd', '[*]/cmd' for child routing.",
            ctx.m_registry.formatHelp()));
    });

    auto log_cmd = registry.addCommand("/log", "Emit a log entry via lcf::log");
    log_cmd.addPositional<std::string>("level", "Severity level").setRequired(true).setChoices(k_log_level_choices);
    log_cmd.addPositional<std::string>("message", "Log message body").setRequired(true).setRestOfLine(true);
    log_cmd.setCallback<CommandContext>([](const cli::ParseResult & res, CommandContext & ctx) {
        if (not ctx.m_handler.m_on_log) { return; }
        ctx.m_handler.m_on_log(
            res.getValueOr<std::string>("level", "info"),
            res.getValueOr<std::string>("message", ""));
    });

    auto cout_cmd = registry.addCommand("/cout", "Write directly to std::cout");
    cout_cmd.addPositional<std::string>("text", "Text to write").setRequired(true).setRestOfLine(true);
    cout_cmd.setCallback<CommandContext>([](const cli::ParseResult & res, CommandContext & ctx) {
        if (ctx.m_handler.m_on_stdout) { ctx.m_handler.m_on_stdout(res.getValueOr<std::string>("text", "")); }
    });

    auto cerr_cmd = registry.addCommand("/cerr", "Write directly to std::cerr");
    cerr_cmd.addPositional<std::string>("text", "Text to write").setRequired(true).setRestOfLine(true);
    cerr_cmd.setCallback<CommandContext>([](const cli::ParseResult & res, CommandContext & ctx) {
        if (ctx.m_handler.m_on_stderr) { ctx.m_handler.m_on_stderr(res.getValueOr<std::string>("text", "")); }
    });

    registry.addCommand("/colors", "Demo TrueColor gradient via lcf::log")
        .setCallback<CommandContext>([](CommandContext & ctx) {
            if (ctx.m_handler.m_on_colors) { ctx.m_handler.m_on_colors(); }
        });

    auto progress_cmd = registry.addCommand("/progress", "Demo interruptible \\r progress bar (Ctrl+C to cancel)");
    progress_cmd.addOption<int>("-s,--steps", "Number of progress updates", 20)
        .setValidator([](std::string_view raw) { return validate_int_range(raw, 1, 100, "steps"); });
    progress_cmd.addOption<int>("-d,--delay-ms", "Delay between steps in ms", 60)
        .setValidator([](std::string_view raw) { return validate_int_range(raw, 0, 1000, "delay-ms"); });
    progress_cmd.setCallback<CommandContext>([](const cli::ParseResult & res, CommandContext & ctx) {
        if (not ctx.m_handler.m_on_progress) { return; }
        ctx.m_handler.m_on_progress(res.getValueOr<int>("--steps", 20), res.getValueOr<int>("--delay-ms", 60));
    });

    this->registerProcessCommands(registry);
    this->registerWorkspaceCommands(registry);

    registry.addCommand("/clear", "Clear console screen (ESC[2J])")
        .setCallback<CommandContext>([](CommandContext & ctx) {
            if (ctx.m_handler.m_on_clear) { ctx.m_handler.m_on_clear(); }
        });

    registry.addCommand("/quit", "Exit application")
        .addAlias("/exit")
        .setCallback<CommandContext>([](CommandContext & ctx) {
            ctx.m_quit_requested = true;
            if (ctx.m_handler.m_on_quit) { ctx.m_handler.m_on_quit(); }
        });

    (void)registry.validate();
}

void CommandEngine::registerProcessCommands(cli::CommandRegistry & registry)
{
    auto run_cmd = registry.addCommand("/run", "Run a shell command inside lcf::pty (shorthand: !<cmd>)");
    run_cmd.addAlias("/sh");
    run_cmd.addPositional<std::string>("command", "Shell command line").setRequired(true).setRestOfLine(true);
    run_cmd.setCallback<CommandContext>([](const cli::ParseResult & res, CommandContext & ctx) {
        if (ctx.m_handler.m_on_run_shell) { ctx.m_handler.m_on_run_shell(res.getValueOr<std::string>("command", "")); }
    });

    auto attach_cmd = registry.addCommand("/attach", "Attach an interactive process or REPL via lcf::pty");
    attach_cmd.addPositional<std::string>("program", "Executable name or path")
        .setRequired(true)
        .setCompleter([](std::string_view prefix, std::vector<cli::CompletionCandidate> & out) {
            for (const auto & [program, description] : k_attach_presets) {
                if (not program.starts_with(prefix)) { continue; }
                out.push_back(cli::CompletionCandidate {
                    .m_insert_text = std::string {program},
                    .m_label = std::string {program},
                    .m_description = std::string {description},
                    .m_kind = cli::CompletionKind::ePositional,
                });
            }
        });
    attach_cmd.addPositional<std::string>("args", "Optional arguments").setRestOfLine(true);
    attach_cmd.setCallback<CommandContext>([](const cli::ParseResult & res, CommandContext & ctx) {
        if (not ctx.m_handler.m_on_attach) { return; }
        const std::string program = res.getValueOr<std::string>("program", "");
        const std::string raw_args = res.getValueOr<std::string>("args", "");
        const std::vector<std::string> args = split_attach_args(raw_args);
        std::string label = program;
        if (not raw_args.empty()) { label = std::format("{} {}", program, raw_args); }
        ctx.m_handler.m_on_attach(program, args, label);
    });

    registry.addCommand("/detach", "Stop and detach the active PTY process")
        .addAlias("/kill")
        .setCallback<CommandContext>([](CommandContext & ctx) {
            if (ctx.m_handler.m_on_detach) { ctx.m_handler.m_on_detach(); }
        });

    registry.addCommand("/eof", "Send Ctrl+D (EOF) to the active PTY process")
        .setCallback<CommandContext>([](CommandContext & ctx) {
            if (ctx.m_handler.m_on_eof) { ctx.m_handler.m_on_eof(); }
        });

    auto cd_cmd = registry.addCommand("/cd", "Change working directory for PTY commands");
    cd_cmd.addPositional<std::string>("path", "Target directory").setRestOfLine(true)
        .setCompleter(complete_directory_arg);
    cd_cmd.setCallback<CommandContext>([](const cli::ParseResult & res, CommandContext & ctx) {
        if (ctx.m_handler.m_on_cd) { ctx.m_handler.m_on_cd(res.getValueOr<std::string>("path", "")); }
    });

    registry.addCommand("/pwd", "Print current PTY working directory")
        .setCallback<CommandContext>([](CommandContext & ctx) {
            if (ctx.m_handler.m_on_pwd) { ctx.m_handler.m_on_pwd(); }
        });
}

void CommandEngine::registerWorkspaceCommands(cli::CommandRegistry & registry)
{
    auto fission_cmd = registry.addCommand("/fission", "Fission this console into child consoles");
    fission_cmd.addPositional<int>("count", "Number of child consoles (1..8)", 2)
        .setValidator([](std::string_view raw) { return validate_int_range(raw, 1, 8, "count"); });
    fission_cmd.setCallback<CommandContext>([](const cli::ParseResult & res, CommandContext & ctx) {
        if (ctx.m_handler.m_on_fission) { ctx.m_handler.m_on_fission(res.getValueOr<int>("count", 2)); }
    });

    auto split_cmd = registry.addCommand("/split", "Split active terminal pane (right|down|h|v)");
    split_cmd.addPositional<std::string>("direction", "Split direction", "right").setChoices(k_split_choices);
    split_cmd.setCallback<CommandContext>([](const cli::ParseResult & res, CommandContext & ctx) {
        if (ctx.m_handler.m_on_split) { ctx.m_handler.m_on_split(res.getValueOr<std::string>("direction", "right")); }
    });

    auto tab_cmd = registry.addCommand("/tab", "Manage terminal tabs (new|dup|close)");
    tab_cmd.addPositional<std::string>("action", "Tab action", "new").setChoices(k_tab_choices);
    tab_cmd.setCallback<CommandContext>([](const cli::ParseResult & res, CommandContext & ctx) {
        if (ctx.m_handler.m_on_tab) { ctx.m_handler.m_on_tab(res.getValueOr<std::string>("action", "new")); }
    });

    auto win_cmd = registry.addCommand("/window", "Duplicate or close secondary terminal window (dup|close)");
    win_cmd.addPositional<std::string>("action", "Window action", "dup").setChoices(k_window_choices);
    win_cmd.setCallback<CommandContext>([](const cli::ParseResult & res, CommandContext & ctx) {
        if (ctx.m_handler.m_on_window) { ctx.m_handler.m_on_window(res.getValueOr<std::string>("action", "dup")); }
    });

    registry.addCommand("/tree", "Show recursive console fission tree")
        .setCallback<CommandContext>([](CommandContext & ctx) {
            if (ctx.m_handler.m_on_tree) { ctx.m_handler.m_on_tree(); }
        });

    registry.addCommand("/close", "Close this child console node")
        .setCallback<CommandContext>([](CommandContext & ctx) {
            if (ctx.m_handler.m_on_close) { ctx.m_handler.m_on_close(); }
        });
}

CommandExecuteResult CommandEngine::executeCommand(std::string_view line, CommandHandler & handler) const
{
    if (not m_registry.has_value()) {
        return CommandExecuteResult {.m_ok = false, .m_message = "command registry not initialized"};
    }
    const cli::CommandRegistry & const_reg = *m_registry;
    CommandContext ctx {.m_handler = handler, .m_registry = const_reg};
    const auto result = const_reg.parseLine(line, ctx);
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
    return CommandExecuteResult {.m_ok = true, .m_quit_requested = ctx.m_quit_requested};
}

cli::CompletionResult CommandEngine::complete(
    std::string_view input, std::size_t cursor_byte_offset, std::string_view working_directory) const
{
    if (not m_registry.has_value()) { return {}; }
    const ScopedCompletionCwd cwd_guard {working_directory};
    return m_registry->complete(input, cursor_byte_offset);
}

} // namespace lcf::console_app
