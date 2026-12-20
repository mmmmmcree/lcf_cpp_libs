#include "app/input_router.h"

#include "app/route_address.h"

#include <log/log.h>

#include <array>
#include <format>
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

void emit_help_text(con::Console & console, std::string_view text)
{
    while (not text.empty() and (text.front() == '\n' or text.front() == '\r')) { text.remove_prefix(1u); }
    while (not text.empty() and (text.back() == '\n' or text.back() == '\r')) { text.remove_suffix(1u); }
    if (text.empty()) { return; }
    console.writeLine(con::EStreamKind::System, text);
}

void emit_node_message(ConsoleNode & node, bool is_root, con::EStreamKind kind, std::string_view text)
{
    if (is_root) {
        if (kind == con::EStreamKind::Stderr) { log::warn("{}", text); }
        else { log::info("{}", text); }
        return;
    }
    node.m_console_host.getConsole().writeLine(kind, text);
}

void dispatch_log_message(ConsoleNode & node, bool is_root, std::string_view level, std::string_view message)
{
    if (is_root) {
        if (level == "trace") { log::trace("{}", message); }
        else if (level == "debug") { log::debug("{}", message); }
        else if (level == "warn") { log::warn("{}", message); }
        else if (level == "error") { log::error("{}", message); }
        else { log::info("{}", message); }
        return;
    }
    con::EStreamKind kind = con::EStreamKind::Stdout;
    if (level == "warn" or level == "error") { kind = con::EStreamKind::Stderr; }
    node.m_console_host.getConsole().writeLine(kind, std::format("[{}] {}", level, message));
}

void handle_cd_command(
    ConsoleNode & node, bool is_root, std::string_view target, const std::function<void()> & on_workspace_changed)
{
    if (target.empty()) {
        emit_node_message(node, is_root, con::EStreamKind::System, std::format("cwd: {}", node.m_workspace.getWorkingDirectory()));
        return;
    }
    const auto updated = node.m_workspace.changeWorkingDirectory(target);
    if (not updated) {
        emit_node_message(node, is_root, con::EStreamKind::Stderr, updated.error());
        return;
    }
    if (on_workspace_changed) { on_workspace_changed(); }
    emit_node_message(node, is_root, con::EStreamKind::System, std::format("cwd: {}", *updated));
}

void handle_fission_command(
    ConsoleTree & tree, ConsoleNode & node, ConsoleNodeId node_id, bool is_root, int count,
    const std::function<void()> & on_workspace_changed)
{
    const auto children = tree.fissionNode(node_id, count);
    if (children.empty()) {
        emit_node_message(node, is_root, con::EStreamKind::Stderr, "Failed to fission console node.");
        return;
    }
    if (on_workspace_changed) { on_workspace_changed(); }
    emit_node_message(node, is_root, con::EStreamKind::System,
        std::format("Fissioned [{}] +{} child console(s). Use '[0]/help' or '[*]/pwd'.",
            tree.getAddress(node_id), children.size()));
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

void append_history_hint(const con::Console & console, std::string_view prefix, con::CompletionResult & out)
{
    con::HistoryBuffer history_buffer;
    if (history_buffer.reserve(console.getHistoryBufferCapacity())) { return; }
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
    m_console_tree_p = &host.m_console_tree;
    m_on_workspace_changed = std::move(host.m_on_workspace_changed);
    m_on_quit_requested = std::move(host.m_on_quit_requested);
    m_on_run_progress = std::move(host.m_on_run_progress);
    m_on_split_terminal = std::move(host.m_on_split_terminal);
    m_on_tab_action = std::move(host.m_on_tab_action);
    m_on_window_action = std::move(host.m_on_window_action);
    m_commands.init();
}

CommandHandler InputRouter::makeCommandHandler(ConsoleNode & node, bool & closed_self)
{
    const ConsoleNodeId node_id = node.m_id;
    const bool is_root = (node_id == m_console_tree_p->getRootId());
    con::Console & console = node.m_console_host.getConsole();

    return CommandHandler {
        .m_on_help = [&console](std::string_view text) { emit_help_text(console, text); },
        .m_on_log = [&node, is_root](std::string_view level, std::string_view message) {
            dispatch_log_message(node, is_root, level, message);
        },
        .m_on_stdout = [&node, is_root](std::string_view text) {
            if (is_root) { std::cout << text << '\n' << std::flush; }
            else { node.m_console_host.getConsole().writeLine(con::EStreamKind::Stdout, text); }
        },
        .m_on_stderr = [&node, is_root](std::string_view text) {
            if (is_root) { std::cerr << text << '\n' << std::flush; }
            else { node.m_console_host.getConsole().writeLine(con::EStreamKind::Stderr, text); }
        },
        .m_on_colors = [&node, is_root] {
            if (is_root) { log::info<log::rainbow>("Logger TrueColor gradient via lcf::log."); }
            else { node.m_console_host.getConsole().writeLine(con::EStreamKind::System, "Use /colors on root console for log rainbow demo."); }
        },
        .m_on_progress = [this, node_id](int steps, int delay_ms) {
            if (m_on_run_progress) { m_on_run_progress(node_id, steps, delay_ms); }
        },
        .m_on_run_shell = [&node](std::string_view command_line) { node.m_console_pty.runShellCommand(command_line); },
        .m_on_attach = [&node](std::string_view program, const std::vector<std::string> & args, std::string_view label) {
            node.m_console_pty.attachProcess(program, args, label);
        },
        .m_on_detach = [&node, is_root] {
            if (not node.m_console_pty.isRunning()) {
                emit_node_message(node, is_root, con::EStreamKind::System, "No PTY process is currently running.");
                return;
            }
            node.m_console_pty.detach();
        },
        .m_on_eof = [&node, is_root] {
            if (not node.m_console_pty.isRunning()) {
                emit_node_message(node, is_root, con::EStreamKind::System, "No PTY process is currently running.");
                return;
            }
            (void)node.m_console_pty.sendEof();
        },
        .m_on_cd = [this, &node, is_root](std::string_view target) {
            handle_cd_command(node, is_root, target, m_on_workspace_changed);
        },
        .m_on_pwd = [&node, is_root] {
            emit_node_message(node, is_root, con::EStreamKind::System, std::format("cwd: {}", node.m_workspace.getWorkingDirectory()));
        },
        .m_on_clear = [&console] { console.clear(con::EConsoleClearFlags::Output); },
        .m_on_quit = [this] {
            log::info("Shutdown requested from CLI.");
            if (m_on_quit_requested) { m_on_quit_requested(); }
        },
        .m_on_fission = [this, &node, is_root, node_id](int count) {
            handle_fission_command(*m_console_tree_p, node, node_id, is_root, count, m_on_workspace_changed);
        },
        .m_on_split = [this](std::string_view direction) {
            if (m_on_split_terminal) { m_on_split_terminal(direction); }
        },
        .m_on_tab = [this](std::string_view action) {
            if (m_on_tab_action) { m_on_tab_action(action); }
        },
        .m_on_window = [this](std::string_view action) {
            if (m_on_window_action) { m_on_window_action(action); }
        },
        .m_on_tree = [this, &console, node_id] {
            console.writeLine(con::EStreamKind::System, m_console_tree_p->formatTreeSummary(node_id));
        },
        .m_on_close = [this, &node, is_root, node_id, &closed_self] {
            if (is_root) {
                emit_node_message(node, true, con::EStreamKind::Stderr, "Cannot close root console; use /quit to exit.");
                return;
            }
            closed_self = m_console_tree_p->closeNode(node_id);
            if (closed_self and m_on_workspace_changed) { m_on_workspace_changed(); }
        },
    };
}

bool InputRouter::executeLine(ConsoleNodeId origin_id, std::string_view line)
{
    if (m_console_tree_p == nullptr) { return false; }
    const auto origin = m_console_tree_p->acquireNode(origin_id);
    if (not origin) { return true; }
    const bool is_root = (origin_id == m_console_tree_p->getRootId());
    con::Console & console = origin->m_console_host.getConsole();

    if (line.empty()) {
        if (origin->m_console_pty.isRunning()) { (void)origin->m_console_pty.writeLine(line); }
        return true;
    }

    if (line.front() == '[') {
        const RouteParseResult route = m_console_tree_p->resolveRoute(origin_id, line);
        if (not route.m_ok) {
            emit_node_message(*origin, is_root, con::EStreamKind::Stderr, route.m_error);
            return true;
        }
        for (const ConsoleNodeId target_id : route.m_targets) {
            const auto target = m_console_tree_p->acquireNode(target_id);
            if (not target) { continue; }
            target->m_console_host.getConsole().writeLine(con::EStreamKind::InputEcho, std::format("> {}", route.m_command));
            if (not this->executeLine(target_id, route.m_command)) { return false; }
        }
        return true;
    }

    if (line.front() == '/') {
        bool closed_self = false;
        CommandHandler handler = this->makeCommandHandler(*origin, closed_self);
        const CommandExecuteResult result = m_commands.executeCommand(line, handler);
        if (closed_self) { return true; }
        if (not result.m_ok) { emit_node_message(*origin, is_root, con::EStreamKind::Stderr, result.m_message); return true; }
        if (result.m_help_requested) { emit_help_text(console, result.m_message); return true; }
        return not result.m_quit_requested;
    }

    if (origin->m_console_pty.isRunning()) {
        (void)origin->m_console_pty.writeLine(line);
        return true;
    }

    if (line.front() == '!') {
        if (const std::string_view cmd = trim_route_leading_spaces(line.substr(1u)); not cmd.empty()) {
            origin->m_console_pty.runShellCommand(cmd);
        }
        return true;
    }

    emit_node_message(*origin, is_root, con::EStreamKind::System, std::format("[stdin] {}", line));
    return true;
}

con::CompletionResult InputRouter::completeInput(
    ConsoleNodeId origin_id, const con::Console & console, con::CompletionContext ctx) const
{
    const std::string_view input = ctx.getInput();
    const std::size_t cursor = ctx.getCursorByteOffset();
    const std::string_view prefix = input.substr(0u, cursor);

    con::CompletionResult out {};
    if (prefix.empty() or m_console_tree_p == nullptr) { return out; }
    if (prefix.front() == '[') { return this->completeBracketInput(origin_id, input, cursor); }

    if (prefix.front() == '/') {
        std::string cwd = ".";
        if (const auto origin = m_console_tree_p->acquireNode(origin_id)) {
            cwd = origin->m_workspace.getWorkingDirectory();
        }
        append_cli_completions(m_commands.complete(input, cursor, cwd), out);
    } else if (prefix.front() == '!' and cursor == input.size()) {
        this->completeBangCommand(prefix, out);
    }

    if (cursor == input.size() and out.m_inline_hint.empty()) {
        append_history_hint(console, prefix, out);
    }
    return out;
}

con::CompletionResult InputRouter::completeBracketInput(
    ConsoleNodeId origin_id, std::string_view input, std::size_t cursor) const
{
    con::CompletionResult out {};
    const std::string_view prefix = input.substr(0u, cursor);
    const std::optional<std::size_t> cmd_offset = find_bracket_command_offset(input, cursor);
    if (not cmd_offset.has_value()) {
        if (prefix.find(']') == std::string_view::npos) {
            m_console_tree_p->completeRouteAddress(origin_id, prefix, out);
        }
        return out;
    }

    const std::size_t close_pos = input.find(']');
    const std::string probe = std::format("{} x", input.substr(0u, close_pos + 1u));
    const RouteParseResult route = m_console_tree_p->resolveRoute(origin_id, probe);
    if (not route.m_ok or route.m_targets.size() != 1u) { return out; }
    const auto target = m_console_tree_p->acquireNode(route.m_targets.front());
    if (not target) { return out; }

    const con::CompletionContext sub_ctx {input.substr(*cmd_offset), cursor - *cmd_offset};
    return this->completeInput(target->m_id, target->m_console_host.getConsole(), sub_ctx).shiftRanges(*cmd_offset);
}

void InputRouter::completeBangCommand(std::string_view prefix, con::CompletionResult & out) const
{
    for (const auto & [command, description] : k_bang_presets) {
        if (not command.starts_with(prefix)) { continue; }
        out.m_candidates.push_back(con::CompletionCandidate {
            .m_replace_begin = 0u,
            .m_replace_end = prefix.size(),
            .m_insert_text = std::string {command},
            .m_label = std::string {command},
            .m_description = std::string {description},
        });
    }
}

} // namespace lcf::console_app
