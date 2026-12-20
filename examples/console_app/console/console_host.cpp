#include "console/console_host.h"

#include <utility>

namespace lcf::console_app {

namespace con = lcf::console;

std::expected<void, std::error_code> ConsoleHost::init(const ConsoleHostOptions & options)
{
    this->shutdown();

    con::ConsoleOptions console_options {};
    if (options.m_compact) { console_options = con::ConsoleOptions::make_compact(); }
    if (options.m_redirect_streams != con::EStandardStreamFlags::None) {
        console_options.addRedirectStreams(options.m_redirect_streams);
    }
    if (options.m_flags != con::EConsoleFlags::None) {
        console_options.addFlags(options.m_flags);
    }
    if (options.m_output_wake_target) {
        console_options.setWakeTarget(con::EWakeTargetKind::Output, options.m_output_wake_target);
    }
    if (options.m_input_wake_target) {
        console_options.setWakeTarget(con::EWakeTargetKind::Input, options.m_input_wake_target);
    }

    auto expected_console = con::make_console(console_options);
    if (not expected_console) { return std::unexpected(expected_console.error()); }
    m_console = std::move(*expected_console);

    if (options.m_start_io_thread and options.m_redirect_streams != con::EStandardStreamFlags::None) {
        m_io_thread = std::thread([this] {
            while (not m_console.isStopRequested()) {
                m_console.drainReadyIo();
                if (m_console.canWait()) { m_console.wait(); }
            }
            m_console.drainReadyIo();
        });
    }
    return {};
}

void ConsoleHost::shutdown()
{
    if (m_console) { m_console.requestStop(); }
    if (m_io_thread.joinable()) { m_io_thread.join(); }
    if (m_console) {
        m_console.detachStandardStreams();
        m_console = {};
    }
}

void ConsoleHost::drainReadyIo()
{
    if (m_console) { m_console.drainReadyIo(); }
}

} // namespace lcf::console_app
