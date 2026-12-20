#include "app/smoke_test.h"

#include "app/app_session.h"

#include <console/Console.h>
#include <vterm/ScreenBuffer.h>

#include <chrono>
#include <cstdint>
#include <format>
#include <iostream>
#include <memory_resource>
#include <string>
#include <string_view>

namespace lcf::console_app {

namespace con = lcf::console;
namespace vt = lcf::vterm;

namespace {

bool read_buffer_contains(const con::ReadBuffer & buffer, std::string_view needle)
{
    for (const con::StyledLine & line : buffer) {
        std::string text;
        for (const con::TextSegment & segment : line.getSegments()) { text.append(segment.getText()); }
        if (text.find(needle) != std::string::npos) { return true; }
    }
    return false;
}

} // namespace

int run_smoke_test(AppSession & session)
{
    (void)session.m_display.dispatchOsEvents();
    con::Console & console = session.m_console_host.getConsole();

    console.setInputText("/");
    const auto slash_comp = console.queryCompletions();
    const bool slash_comp_ok = slash_comp.getCandidates().size() > 6u;

    console.setInputText("/lo");
    const auto comp = console.queryCompletions();
    const bool comp_ok = not comp.getCandidates().empty()
        and comp.getCandidates().front().getLabel() == "/log";

    console.setInputText("!gi");
    const auto bang_comp = console.queryCompletions();
    const bool bang_comp_ok = not bang_comp.getCandidates().empty()
        and bang_comp.getCandidates().front().getLabel().starts_with("!git");

    const bool help_cmd_ok = session.m_input_router.executeLine("/help");
    const bool cmd_ok = session.m_input_router.executeLine("/log info Smoke check via lcf::cli");
    const bool pty_cmd_ok = session.m_input_router.executeLine("!echo CONSOLE_APP_PTY_SMOKE_OK");
    const bool pty_finished = session.m_console_pty_pipeline.waitForIdle(std::chrono::seconds(5));
    const auto pty_exit = session.m_console_pty_pipeline.getLastExitStatus();

    session.m_console_host.drainReadyIo();
    con::ReadBuffer lines;
    (void)lines.reserve(console.getReadBufferCapacity());
    (void)console.readLines(lines);
    const bool help_ok = help_cmd_ok
        and read_buffer_contains(lines, "Usage:")
        and read_buffer_contains(lines, "/quit")
        and read_buffer_contains(lines, "Tip: prefix any shell command");
    const bool pty_output_ok = read_buffer_contains(lines, "CONSOLE_APP_PTY_SMOKE_OK");

    session.m_terminal_pipeline.startShellCommand("echo CONSOLE_APP_VTERM_SMOKE_OK", "smoke");
    const bool vterm_finished = session.m_terminal_pipeline.waitForIdle(std::chrono::seconds(5));
    const TerminalStatus vterm_status = session.m_terminal_pipeline.getViewStatus();
    vt::ScreenBuffer vterm_screen;
    (void)vterm_screen.reserve(session.m_terminal_pipeline.getEmulator().getScreenBufferCapacity());
    (void)session.m_terminal_pipeline.getEmulator().readScreen(vterm_screen);
    std::pmr::string vterm_text;
    if (vterm_screen.getRows() > 0u and vterm_screen.getCols() > 0u) {
        (void)vterm_screen.extractText(
            {0u, 0u},
            {static_cast<std::uint16_t>(vterm_screen.getRows() - 1u), static_cast<std::uint16_t>(vterm_screen.getCols() - 1u)},
            vterm_text);
    }
    const bool vterm_output_ok = vterm_text.find("CONSOLE_APP_VTERM_SMOKE_OK") != std::pmr::string::npos;
    const bool vterm_exit_ok = vterm_status.m_last_exit_code.has_value() and *vterm_status.m_last_exit_code == 0;

    session.shutdownSubsystems();

    const bool all_ok = slash_comp_ok and comp_ok and bang_comp_ok and help_ok and cmd_ok and pty_cmd_ok
        and pty_finished and pty_exit.has_value() and pty_exit->getCode() == 0 and pty_output_ok
        and vterm_finished and vterm_exit_ok and vterm_output_ok;
    if (not all_ok) {
        int pty_code = -1;
        if (pty_exit.has_value()) { pty_code = pty_exit->getCode(); }
        int vterm_code = -1;
        if (vterm_status.m_last_exit_code.has_value()) { vterm_code = *vterm_status.m_last_exit_code; }
        std::cerr << std::format(
            "Smoke verification failed (slash_comp={}, comp={}, bang={}, help={}, cmd={}, pty_cmd={}, finished={}, exit={}, output={}, vterm_fin={}, vterm_exit={}, vterm_out={}).\n",
            slash_comp_ok, comp_ok, bang_comp_ok, help_ok, cmd_ok, pty_cmd_ok, pty_finished, pty_code, pty_output_ok,
            vterm_finished, vterm_code, vterm_output_ok);
        return 1;
    }
    std::cout << "console_app smoke test succeeded (including lcf::pty and lcf::vterm end-to-end checks).\n";
    return 0;
}

} // namespace lcf::console_app
