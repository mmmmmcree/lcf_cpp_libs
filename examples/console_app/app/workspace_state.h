#pragma once

#include <expected>
#include <filesystem>
#include <format>
#include <mutex>
#include <string>
#include <string_view>

namespace lcf::console_app {

// Single thread-safe source of truth for the working directory shared by ConsolePtyPipeline, TerminalPipeline, and /cd.
class WorkspaceState
{
public:
    WorkspaceState()
    {
        std::error_code ec;
        const std::filesystem::path current = std::filesystem::current_path(ec);
        if (ec) { m_working_directory = "."; }
        else { m_working_directory = current.string(); }
    }

    std::string getWorkingDirectory() const
    {
        std::scoped_lock lock {m_mutex};
        return m_working_directory;
    }

    std::expected<std::string, std::string> changeWorkingDirectory(std::string_view path)
    {
        const std::filesystem::path base = this->getWorkingDirectory();
        const std::filesystem::path requested {path};
        std::filesystem::path candidate = base / requested;
        if (requested.is_absolute()) { candidate = requested; }

        std::error_code ec;
        const std::filesystem::path resolved = std::filesystem::weakly_canonical(candidate, ec);
        if (ec or not std::filesystem::is_directory(resolved, ec)) {
            return std::unexpected(std::format("Directory not found: {}", candidate.string()));
        }

        std::string normalized = resolved.string();
        {
            std::scoped_lock lock {m_mutex};
            m_working_directory = normalized;
        }
        return normalized;
    }
private:
    mutable std::mutex m_mutex {};
    std::string m_working_directory {};
};

} // namespace lcf::console_app
