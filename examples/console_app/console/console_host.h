#pragma once

#include <console/Console.h>

#include <expected>
#include <system_error>
#include <thread>

namespace lcf::console_app {

struct ConsoleHostOptions
{
    lcf::console::EStandardStreamFlags m_redirect_streams = lcf::console::EStandardStreamFlags::All;
    lcf::console::EConsoleFlags m_flags = lcf::console::EConsoleFlags::None;
    lcf::console::utils::AnyWakeableRef m_output_wake_target {};
    lcf::console::utils::AnyWakeableRef m_input_wake_target {};
    bool m_compact = false;
    bool m_start_io_thread = true;
};

// Layer 1 (lcf::console only): owns a Console instance and its redirected stdio I/O thread.
class ConsoleHost
{
public:
    ConsoleHost() = default;
    ~ConsoleHost() { this->shutdown(); }
    ConsoleHost(const ConsoleHost &) = delete;
    ConsoleHost & operator=(const ConsoleHost &) = delete;
public:
    std::expected<void, std::error_code> init(const ConsoleHostOptions & options);
    void shutdown();
    void drainReadyIo();

    lcf::console::Console & getConsole() noexcept { return m_console; }
    const lcf::console::Console & getConsole() const noexcept { return m_console; }
    explicit operator bool() const noexcept { return static_cast<bool>(m_console); }
private:
    lcf::console::Console m_console {};
    std::thread m_io_thread {};
};

} // namespace lcf::console_app
