#pragma once

#include "app/console_tree.h"
#include "cli/command_engine.h"

#include <console/Console.h>

#include <functional>
#include <string_view>

namespace lcf::console_app {

struct InputRouterHost
{
    ConsoleTree & m_console_tree;
    std::function<void()> m_on_workspace_changed {};
    std::function<void()> m_on_quit_requested {};
    std::function<void(ConsoleNodeId node_id, int steps, int delay_ms)> m_on_run_progress {};
    std::function<void(std::string_view direction)> m_on_split_terminal {};
    std::function<void(std::string_view action)> m_on_tab_action {};
    std::function<void(std::string_view action)> m_on_window_action {};
};

// Layer 2 input/completion router: owns one immutable CommandEngine (lcf::cli) and routes
// commands/completions across the recursive ConsoleTree using bracket prefixes + shiftRanges().
class InputRouter
{
public:
    InputRouter() = default;
    InputRouter(const InputRouter &) = delete;
    InputRouter & operator=(const InputRouter &) = delete;

    void init(InputRouterHost host);
    bool executeLine(ConsoleNodeId origin_id, std::string_view line);
    lcf::console::CompletionResult completeInput(
        ConsoleNodeId origin_id, const lcf::console::Console & console, lcf::console::CompletionContext ctx) const;
private:
    CommandHandler makeCommandHandler(ConsoleNode & node, bool & closed_self);
    lcf::console::CompletionResult completeBracketInput(
        ConsoleNodeId origin_id, std::string_view input, std::size_t cursor) const;
    void completeBangCommand(std::string_view prefix, lcf::console::CompletionResult & out) const;
private:
    CommandEngine m_commands {};
    ConsoleTree * m_console_tree_p = nullptr;
    std::function<void()> m_on_workspace_changed {};
    std::function<void()> m_on_quit_requested {};
    std::function<void(ConsoleNodeId node_id, int steps, int delay_ms)> m_on_run_progress {};
    std::function<void(std::string_view direction)> m_on_split_terminal {};
    std::function<void(std::string_view action)> m_on_tab_action {};
    std::function<void(std::string_view action)> m_on_window_action {};
};

} // namespace lcf::console_app
