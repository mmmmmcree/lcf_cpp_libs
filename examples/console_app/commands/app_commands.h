#pragma once

#include <cli/cli.h>
#include <console/Console.h>

#include <array>
#include <cstddef>
#include <functional>
#include <memory_resource>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lcf::console_app {

class PtyRunner;
class TerminalSession;

struct AppHost
{
    lcf::console::Console & m_console;
    PtyRunner & m_pty;
    TerminalSession & m_terminal;
    std::function<void()> m_request_quit {};
    std::function<void(int steps, int delay_ms)> m_run_progress {};
};

// Registers slash-commands (/help, /log, /run, /attach, /cd, ...) in lcf::cli::CommandRegistry
// and bridges tab completion + line execution with lcf::console and PtyRunner.
class AppCommands
{
public:
    AppCommands() = default;
    AppCommands(const AppCommands &) = delete;
    AppCommands & operator=(const AppCommands &) = delete;

    void init(AppHost host);
    bool executeLine(std::string_view line);
    lcf::console::CompletionResult completeInput(const lcf::console::Console & console, lcf::console::CompletionContext ctx);
private:
    void registerPtyCommands(lcf::cli::CommandRegistry & registry);
    void completeBangCommand(std::string_view prefix, lcf::console::CompletionResult & out) const;
    void completeDirectoryArg(std::string_view prefix, std::vector<lcf::cli::CompletionCandidate> & out) const;
private:
    std::array<std::byte, 24576> m_arena_storage {};
    std::pmr::monotonic_buffer_resource m_arena {m_arena_storage.data(), m_arena_storage.size()};
    std::optional<lcf::cli::CommandRegistry> m_registry {};
    lcf::console::HistoryBuffer m_history_buffer {};
    PtyRunner * m_pty_p = nullptr;
    TerminalSession * m_terminal_p = nullptr;
    std::function<void()> m_request_quit {};
    std::function<void(int steps, int delay_ms)> m_run_progress {};
    std::string m_help_target {};
    std::string m_log_level {};
    std::string m_log_message {};
    std::string m_stream_text {};
    std::string m_shell_command {};
    std::string m_attach_program {};
    std::string m_attach_args {};
    std::string m_cd_target {};
    int m_progress_steps = 20;
    int m_progress_delay_ms = 60;
    bool m_quit_requested = false;
};

} // namespace lcf::console_app
