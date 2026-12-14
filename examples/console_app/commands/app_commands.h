#pragma once

#include <cli/cli.h>
#include <console/Console.h>

#include <array>
#include <cstddef>
#include <expected>
#include <functional>
#include <memory_resource>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace lcf::console_app {

struct CommandCallbacks
{
    std::function<void()> m_request_quit {};
    std::function<void(int steps, int delay_ms)> m_run_progress {};
    std::function<bool()> m_is_pty_running {};
    std::function<void(std::string_view command_line)> m_run_shell {};
    std::function<void(std::string_view program, std::span<const std::string> args, std::string_view label)> m_attach_process {};
    std::function<void()> m_detach_pty {};
    std::function<void()> m_send_pty_eof {};
    std::function<void(std::string_view line)> m_send_pty_line {};
    std::function<std::expected<std::string, std::string>(std::string_view path)> m_set_cwd {};
    std::function<std::string()> m_get_cwd {};
};

class AppCommands
{
public:
    AppCommands() = default;
    AppCommands(const AppCommands &) = delete;
    AppCommands & operator=(const AppCommands &) = delete;

    void init(const lcf::console::Console & console, CommandCallbacks callbacks);
    bool executeLine(std::string_view line);
    lcf::console::CompletionResult completeInput(
        const lcf::console::Console & console, lcf::console::CompletionContext ctx);
private:
    void registerPtyCommands(lcf::cli::CommandRegistry & registry);
    void completeBangCommand(std::string_view prefix, lcf::console::CompletionResult & out) const;
    void completeDirectoryArg(std::string_view prefix, std::vector<lcf::cli::CompletionCandidate> & out) const;
private:
    std::array<std::byte, 24576> m_arena_storage {};
    std::pmr::monotonic_buffer_resource m_arena {m_arena_storage.data(), m_arena_storage.size()};
    std::optional<lcf::cli::CommandRegistry> m_registry {};
    lcf::console::HistoryBuffer m_history_buffer {};
    CommandCallbacks m_callbacks {};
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
