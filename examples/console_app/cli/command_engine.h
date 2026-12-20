#pragma once

#include <cli/cli.h>

#include <array>
#include <cstddef>
#include <functional>
#include <memory_resource>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lcf::console_app {

struct CommandHandler
{
    std::function<void(std::string_view text)> m_on_help {};
    std::function<void(std::string_view level, std::string_view message)> m_on_log {};
    std::function<void(std::string_view text)> m_on_stdout {};
    std::function<void(std::string_view text)> m_on_stderr {};
    std::function<void()> m_on_colors {};
    std::function<void(int steps, int delay_ms)> m_on_progress {};
    std::function<void(std::string_view command_line)> m_on_run_shell {};
    std::function<void(std::string_view program, const std::vector<std::string> & args, std::string_view label)> m_on_attach {};
    std::function<void()> m_on_detach {};
    std::function<void()> m_on_eof {};
    std::function<void(std::string_view target)> m_on_cd {};
    std::function<void()> m_on_pwd {};
    std::function<void()> m_on_clear {};
    std::function<void()> m_on_quit {};
    std::function<std::string()> m_get_working_directory {};
};

struct CommandExecuteResult
{
    bool m_ok = true;
    bool m_quit_requested = false;
    bool m_help_requested = false;
    std::string m_message {};
};

// Layer 1 (lcf::cli only): pure slash-command grammar, validation, help formatting, and completion engine.
// Dispatches semantic intents via CommandHandler with zero console, pty, vterm, or log dependencies.
class CommandEngine
{
public:
    CommandEngine() = default;
    CommandEngine(const CommandEngine &) = delete;
    CommandEngine & operator=(const CommandEngine &) = delete;

    void init(CommandHandler handler);
    CommandExecuteResult executeCommand(std::string_view line);
    lcf::cli::CompletionResult complete(std::string_view input, std::size_t cursor_byte_offset) const;
private:
    void registerProcessCommands(lcf::cli::CommandRegistry & registry);
    void completeDirectoryArg(std::string_view prefix, std::vector<lcf::cli::CompletionCandidate> & out) const;
private:
    // Declared before m_registry so the PMR registry is destroyed before its backing arena.
    std::array<std::byte, 24576> m_arena_storage {};
    std::pmr::monotonic_buffer_resource m_arena {m_arena_storage.data(), m_arena_storage.size()};
    std::optional<lcf::cli::CommandRegistry> m_registry {};
    CommandHandler m_handler {};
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
