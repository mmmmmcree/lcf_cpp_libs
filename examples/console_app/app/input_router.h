#pragma once

#include "app/console_pty_pipeline.h"
#include "app/workspace_state.h"
#include "cli/command_engine.h"

#include <console/Console.h>

#include <functional>
#include <string_view>

namespace lcf::console_app {

struct InputRouterHost
{
    lcf::console::Console & m_console;
    ConsolePtyPipeline & m_console_pty;
    WorkspaceState & m_workspace;
    std::function<void()> m_on_workspace_changed {};
    std::function<void()> m_on_quit_requested {};
    std::function<void(int steps, int delay_ms)> m_on_run_progress {};
};

// Layer 2 input/completion router: combines pure CommandEngine (lcf::cli), active ConsolePtyPipeline stdin,
// '!' shell shorthand, and lcf::console::HistoryBuffer ghost hints.
class InputRouter
{
public:
    InputRouter() = default;
    InputRouter(const InputRouter &) = delete;
    InputRouter & operator=(const InputRouter &) = delete;

    void init(InputRouterHost host);
    bool executeLine(std::string_view line);
    lcf::console::CompletionResult completeInput(const lcf::console::Console & console, lcf::console::CompletionContext ctx);
private:
    void completeBangCommand(std::string_view prefix, lcf::console::CompletionResult & out) const;
private:
    CommandEngine m_commands {};
    lcf::console::HistoryBuffer m_history_buffer {};
    lcf::console::Console * m_console_p = nullptr;
    ConsolePtyPipeline * m_console_pty_p = nullptr;
    WorkspaceState * m_workspace_p = nullptr;
    std::function<void()> m_on_workspace_changed {};
    std::function<void()> m_on_quit_requested {};
    std::function<void(int steps, int delay_ms)> m_on_run_progress {};
};

} // namespace lcf::console_app
