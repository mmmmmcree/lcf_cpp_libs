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

namespace lcf::console_app {

struct CommandCallbacks
{
    std::function<void()> m_request_quit {};
    std::function<void(int steps, int delay_ms)> m_run_progress {};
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
    std::array<std::byte, 16384> m_arena_storage {};
    std::pmr::monotonic_buffer_resource m_arena {m_arena_storage.data(), m_arena_storage.size()};
    std::optional<lcf::cli::CommandRegistry> m_registry {};
    lcf::console::HistoryBuffer m_history_buffer {};
    CommandCallbacks m_callbacks {};
    std::string m_help_target {};
    std::string m_log_level {};
    std::string m_log_message {};
    std::string m_stream_text {};
    int m_progress_steps = 20;
    int m_progress_delay_ms = 60;
    bool m_quit_requested = false;
};

} // namespace lcf::console_app
