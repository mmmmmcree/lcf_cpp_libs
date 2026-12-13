#include "commands/app_commands.h"

#include <log/log.h>

#include <array>
#include <expected>
#include <format>
#include <iostream>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>

namespace lcf::console_app {

namespace cli = lcf::cli;
namespace con = lcf::console;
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
    const auto parsed = cli::ValueTraits<int>::parse(raw);
    if (not parsed or *parsed < min_val or *parsed > max_val) {
        return std::unexpected(std::format("{} must be between {} and {}", name, min_val, max_val));
    }
    return {};
}

} // namespace

void AppCommands::init(const con::Console & console, CommandCallbacks callbacks)
{
    m_callbacks = std::move(callbacks);
    m_history_buffer.reserve(console.getHistoryBufferCapacity());

    auto & registry = m_registry.emplace(
        cli::RegistryOptions {}
            .setName("console_app")
            .setDescription("Interactive developer console powered by lcf::console + lcf::cli + lcf::log + lcf::win.")
            .setMemoryResource(m_arena));
    registry.root().setRequireSubcommand(true);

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
        } else {
            log::info("\n{}", m_registry->formatHelp());
        }
    });

    auto log_cmd = registry.addCommand("/log", "Emit a log entry via lcf::log");
    log_cmd.addPositional("level", m_log_level, "Severity level")
        .setRequired(true)
        .setChoices(k_log_level_choices);
    log_cmd.addPositional("message", m_log_message, "Log message body")
        .setRequired(true)
        .setRestOfLine(true);
    log_cmd.setCallback([this] { dispatch_log_message(m_log_level, m_log_message); });

    auto cout_cmd = registry.addCommand("/cout", "Write directly to std::cout");
    cout_cmd.addPositional("text", m_stream_text, "Text to write")
        .setRequired(true)
        .setRestOfLine(true);
    cout_cmd.setCallback([this] { std::cout << m_stream_text << '\n' << std::flush; });

    auto cerr_cmd = registry.addCommand("/cerr", "Write directly to std::cerr");
    cerr_cmd.addPositional("text", m_stream_text, "Text to write")
        .setRequired(true)
        .setRestOfLine(true);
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

bool AppCommands::executeLine(std::string_view line)
{
    if (line.empty()) { return true; }
    if (line.front() != '/') {
        log::info("[stdin] {}", line);
        return true;
    }

    m_quit_requested = false;
    const auto result = m_registry->parseLine(line);
    if (not result) {
        log::warn("{}", result.error().getMessage());
        return true;
    }
    if (result->isHelpRequested()) {
        log::info("\n{}", result->getHelpText());
        return true;
    }
    return not m_quit_requested;
}

con::CompletionResult AppCommands::completeInput(const con::Console & console, con::CompletionContext ctx)
{
    const std::string_view input = ctx.getInput();
    const std::size_t cursor = ctx.getCursorByteOffset();
    const std::string_view prefix = input.substr(0u, cursor);

    con::CompletionResult out {};
    if (prefix.empty()) { return out; }

    if (prefix.front() == '/') {
        const cli::CompletionResult cli_res = m_registry->complete(input, cursor);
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

    if (cursor == input.size() and out.m_inline_hint.empty() and console.readHistory(m_history_buffer)) {
        for (const std::string_view entry : m_history_buffer | stdv::reverse) {
            if (entry.size() > prefix.size() and entry.starts_with(prefix)) {
                out.m_inline_hint.assign(entry.substr(prefix.size()));
                break;
            }
        }
    }
    return out;
}

} // namespace lcf::console_app
