#include "app/smoke_test.h"

#include "app/app_session.h"

#include <console/Console.h>
#include <vterm/ScreenBuffer.h>

#include <chrono>
#include <cstdint>
#include <format>
#include <iostream>
#include <memory_resource>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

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

bool console_contains(con::Console & console, std::string_view needle)
{
    con::ReadBuffer lines;
    if (lines.reserve(console.getReadBufferCapacity())) { return false; }
    (void)console.readLines(lines);
    return read_buffer_contains(lines, needle);
}

bool run_vterm_pane_command_and_verify(TerminalPipeline & pane, std::string_view command, std::string_view marker)
{
    pane.startShellCommand(command, "smoke");
    const bool finished = pane.waitForIdle(std::chrono::seconds(5));
    const TerminalStatus status = pane.getViewStatus();
    vt::ScreenBuffer vterm_screen;
    (void)vterm_screen.reserve(pane.getEmulator().getScreenBufferCapacity());
    (void)pane.getEmulator().readScreen(vterm_screen);
    std::pmr::string vterm_text;
    if (vterm_screen.getRows() > 0u and vterm_screen.getCols() > 0u) {
        (void)vterm_screen.extractText(
            {0u, 0u},
            {static_cast<std::uint16_t>(vterm_screen.getRows() - 1u), static_cast<std::uint16_t>(vterm_screen.getCols() - 1u)},
            vterm_text);
    }
    return finished and status.m_last_exit_code.has_value() and *status.m_last_exit_code == 0
        and vterm_text.find(marker) != std::pmr::string::npos;
}

vt::ScreenBuffer read_pane_screen(const TerminalPipeline & pane)
{
    vt::ScreenBuffer screen;
    (void)screen.reserve(pane.getEmulator().getScreenBufferCapacity());
    (void)pane.getEmulator().readScreen(screen);
    return screen;
}

bool wait_for_pane_size(const TerminalPipeline & pane, std::uint16_t expected_cols, std::uint16_t expected_rows, bool match_exact)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
    while (std::chrono::steady_clock::now() < deadline) {
        const auto size = pane.getViewStatus().m_size;
        const vt::ScreenBuffer screen = read_pane_screen(pane);
        const bool size_synced = (screen.getCols() == size.getCols() and screen.getRows() == size.getRows());
        if (match_exact) {
            if (size_synced and size.getCols() == expected_cols and size.getRows() == expected_rows) { return true; }
        } else {
            if (size_synced and size.getCols() > 0u and size.getCols() < expected_cols) { return true; }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
}

SplitNodeId find_root_split_id(const TerminalWorkspace & workspace, WindowKey window_key, TerminalTabId tab_id)
{
    WorkspaceRenderView view {};
    workspace.populateRenderView(window_key, view);
    for (const TerminalTabView & tab : view.m_terminal_tabs) {
        if (tab.m_id == tab_id and tab.m_layout_p != nullptr and not tab.m_layout_p->isLeaf()) {
            return tab.m_layout_p->m_id;
        }
    }
    return 0u;
}

} // namespace

bool pump_gui_frames(AppSession & session, int frame_count)
{
    for (int i = 0; i < frame_count; ++i) {
        (void)session.m_display.dispatchOsEvents();
        session.drainPendingWorkspaceCommands();
        const auto snap = session.m_main_host.m_window.getStateSnapshot();
        if (snap.isMinimized() or snap.getPixelSize().isEmpty()) { return false; }

        std::vector<AppSession::CollectedWindowActions> frame_actions;
        {
            const ConsoleRenderSnapshot console_snapshot = session.m_console_tree.snapshotRenderView();
            if (not console_snapshot.m_root_view.has_value()) { return false; }
            frame_actions = session.renderFrame(1.0f / 60.0f, *console_snapshot.m_root_view, false, nullptr);
        }

        bool want_toggle_detach = false;
        std::vector<WindowKey> windows_to_close;
        for (const auto & [window_key, actions] : frame_actions) {
            session.handleUiActions(window_key, actions, want_toggle_detach, windows_to_close);
        }
        for (const WindowKey key : windows_to_close) { session.closeExtraWindow(key); }
        if (want_toggle_detach) { session.toggleDetachedConsole(); }
    }
    return true;
}

int run_smoke_test(AppSession & session)
{
    const bool hide_windows = not session.m_config.m_visible_smoke;
    bool gui_frames_ok = pump_gui_frames(session, 2);
    bool slash_comp_ok = false;
    bool comp_ok = false;
    bool bang_comp_ok = false;
    bool help_ok = false;
    bool cmd_ok = false;
    bool pty_cmd_ok = false;
    bool pty_finished = false;
    std::optional<lcf::pty::ExitStatus> pty_exit {};
    bool pty_output_ok = false;
    bool tree_shape_ok = false;
    bool shifted_comp_ok = false;
    bool mirror_help_ok = false;
    bool mirror_pty_ok = false;
    bool wildcard_tree_ok = false;
    bool close_ok = false;

    // Scope all shared_ptr<ConsoleNode> locals so refcounts hit 0 before shutdownSubsystems() restores stdout/stderr.
    {
        const auto root = session.m_console_tree.acquireRoot();
        if (not root) { return 1; }
        con::Console & root_console = root->m_console_host.getConsole();
        const ConsoleNodeId root_id = root->m_id;

        root_console.setInputText("/");
        slash_comp_ok = root_console.queryCompletions().getCandidates().size() > 6u;

        root_console.setInputText("/lo");
        const auto comp = root_console.queryCompletions();
        comp_ok = not comp.getCandidates().empty()
            and comp.getCandidates().front().getLabel() == "/log";

        root_console.setInputText("!gi");
        const auto bang_comp = root_console.queryCompletions();
        bang_comp_ok = not bang_comp.getCandidates().empty()
            and bang_comp.getCandidates().front().getLabel().starts_with("!git");

        const bool help_cmd_ok = session.m_input_router.executeLine(root_id, "/help");
        cmd_ok = session.m_input_router.executeLine(root_id, "/log info Smoke check via lcf::cli");
        pty_cmd_ok = session.m_input_router.executeLine(root_id, "!echo CONSOLE_APP_PTY_SMOKE_OK");
        pty_finished = root->m_console_pty.waitForIdle(std::chrono::seconds(5));
        pty_exit = root->m_console_pty.getLastExitStatus();

        session.m_console_tree.drainRootIo();
        help_ok = help_cmd_ok
            and console_contains(root_console, "Usage:")
            and console_contains(root_console, "/quit")
            and console_contains(root_console, "Tip: prefix '!'");
        pty_output_ok = console_contains(root_console, "CONSOLE_APP_PTY_SMOKE_OK");
        gui_frames_ok = gui_frames_ok and pump_gui_frames(session, 2);

        // Recursive console fission + detached console window rendering + routing + safe teardown.
        const bool fission_ok = session.m_input_router.executeLine(root_id, "/fission 2")
            and session.m_input_router.executeLine(root_id, "[0]/fission 2");
        gui_frames_ok = gui_frames_ok and pump_gui_frames(session, 2);

        session.toggleDetachedConsole();
        gui_frames_ok = gui_frames_ok and session.m_detached_host.isValid() and pump_gui_frames(session, 2);
        session.toggleDetachedConsole();
        gui_frames_ok = gui_frames_ok and not session.m_detached_host.isValid() and pump_gui_frames(session, 1);

        const auto child0_route = session.m_console_tree.resolveRoute(root_id, "[0] x");
        const auto child01_route = session.m_console_tree.resolveRoute(root_id, "[0, 1] x");
        tree_shape_ok = fission_ok and child0_route.m_ok and child0_route.m_targets.size() == 1u
            and child01_route.m_ok and child01_route.m_targets.size() == 1u;

        if (tree_shape_ok) {
            const auto child0 = session.m_console_tree.acquireNode(child0_route.m_targets.front());
            const auto child01 = session.m_console_tree.acquireNode(child01_route.m_targets.front());
            root_console.setInputText("[0, 1]/lo");
            const auto shifted = root_console.queryCompletions();
            shifted_comp_ok = not shifted.getCandidates().empty()
                and shifted.getCandidates().front().getReplaceBegin() == 6u
                and shifted.getCandidates().front().getReplaceEnd() == 9u
                and shifted.getCandidates().front().getLabel() == "/log";

            (void)session.m_input_router.executeLine(root_id, "[0, 1]/help");
            mirror_help_ok = child0 and child01
                and console_contains(child01->m_console_host.getConsole(), "Usage:")
                and console_contains(child0->m_console_host.getConsole(), "[1] Usage:")
                and console_contains(root_console, "[0, 1] Usage:");

            (void)session.m_input_router.executeLine(root_id, "[0, 1]!echo RECURSIVE_PTY_OK");
            const bool child_pty_done = child01 and child01->m_console_pty.waitForIdle(std::chrono::seconds(5));
            std::optional<lcf::pty::ExitStatus> child_pty_exit {};
            if (child01) { child_pty_exit = child01->m_console_pty.getLastExitStatus(); }
            mirror_pty_ok = child_pty_done and child_pty_exit.has_value() and child_pty_exit->getCode() == 0
                and console_contains(child01->m_console_host.getConsole(), "RECURSIVE_PTY_OK")
                and console_contains(root_console, "RECURSIVE_PTY_OK");

            (void)session.m_input_router.executeLine(root_id, "[*]/pwd");
            (void)session.m_input_router.executeLine(root_id, "/tree");
            wildcard_tree_ok = child0 and console_contains(child0->m_console_host.getConsole(), "cwd:")
                and console_contains(root_console, "Console tree:");
            gui_frames_ok = gui_frames_ok and pump_gui_frames(session, 2);

            (void)session.m_input_router.executeLine(root_id, "[0]/close");
            const auto closed_check = session.m_console_tree.resolveRoute(root_id, "[0, 1] x");
            close_ok = not closed_check.m_ok;
            gui_frames_ok = gui_frames_ok and pump_gui_frames(session, 1);
        }
    }

    // Exercise live Terminal UI rendering: Split R (horizontal), nested Split D (vertical), ratio update, tabs, and extra window.
    const WindowKey main_key = session.m_main_host.getKey();
    const TerminalTabId main_tab_id = session.m_terminal_workspace.getActiveTab(main_key);
    const TerminalPaneId main_pane_id = session.m_terminal_workspace.getActivePane(main_key);
    TerminalPipeline * main_pane_p = session.m_terminal_workspace.findPane(main_pane_id);
    const bool vterm_ok = main_pane_p != nullptr
        and run_vterm_pane_command_and_verify(*main_pane_p, "echo CONSOLE_APP_VTERM_SMOKE_OK", "CONSOLE_APP_VTERM_SMOKE_OK");
    session.m_main_host.m_surface->selectTerminalTab(main_tab_id, main_pane_id);
    gui_frames_ok = gui_frames_ok and pump_gui_frames(session, 2);
    const std::uint16_t main_cols_before_split = main_pane_p->getViewStatus().m_size.getCols();

    const TerminalPaneId split_r_id = session.m_terminal_workspace.splitPane(main_tab_id, main_pane_id, ESplitAxis::Horizontal);
    TerminalPipeline * split_r_p = session.m_terminal_workspace.findPane(split_r_id);
    session.m_main_host.m_surface->selectTerminalTab(main_tab_id, split_r_id);
    gui_frames_ok = gui_frames_ok and pump_gui_frames(session, 2);
    const bool split_size_ok = split_r_p != nullptr
        and main_cols_before_split > 0u
        and wait_for_pane_size(*split_r_p, main_cols_before_split, 0u, false);

    bool resize_settle_ok = false;
    if (split_r_p != nullptr) {
        TerminalInputActions resize_actions {};
        resize_actions.m_resize = vt::TerminalSize {50u, 24u};
        split_r_p->applyInputActions(resize_actions);
        const bool settled = wait_for_pane_size(*split_r_p, 50u, 24u, true);
        const vt::ScreenBuffer resized_screen = read_pane_screen(*split_r_p);
        const vt::GridPosition cursor_pos = resized_screen.getCursor().getPosition();
        resize_settle_ok = settled
            and resized_screen.getCols() == 50u
            and resized_screen.getRows() == 24u
            and cursor_pos.getRow() < resized_screen.getRows()
            and cursor_pos.getCol() < resized_screen.getCols();
    }

    const bool split_r_ok = split_r_p != nullptr
        and run_vterm_pane_command_and_verify(*split_r_p, "echo SPLIT_PANE_OK", "SPLIT_PANE_OK");

    const TerminalPaneId split_d_id = session.m_terminal_workspace.splitPane(main_tab_id, split_r_id, ESplitAxis::Vertical);
    const bool split_d_ok = split_d_id != 0u;
    session.m_main_host.m_surface->selectTerminalTab(main_tab_id, split_d_id);
    gui_frames_ok = gui_frames_ok and pump_gui_frames(session, 2);

    if (const SplitNodeId root_split_id = find_root_split_id(session.m_terminal_workspace, main_key, main_tab_id)) {
        session.m_terminal_workspace.setSplitRatio(main_tab_id, root_split_id, 0.38f);
        gui_frames_ok = gui_frames_ok and pump_gui_frames(session, 1);
    }

    const auto [extra_tab_id, extra_pane_id] = session.m_terminal_workspace.createTab(main_key, {}, false);
    const auto [dup_tab_id, dup_pane_id] = session.m_terminal_workspace.duplicateTab(main_key, main_tab_id);
    session.m_main_host.m_surface->selectTerminalTab(dup_tab_id, dup_pane_id);
    gui_frames_ok = gui_frames_ok and pump_gui_frames(session, 2);
    session.m_main_host.m_surface->selectTerminalTab(main_tab_id, main_pane_id);
    gui_frames_ok = gui_frames_ok and pump_gui_frames(session, 1);
    const bool tab_ok = extra_tab_id != 0u and extra_pane_id != 0u and dup_tab_id != 0u
        and session.m_terminal_workspace.closeTab(main_key, dup_tab_id)
        and session.m_terminal_workspace.closeTab(main_key, extra_tab_id)
        and session.m_terminal_workspace.closePane(main_key, main_tab_id, split_d_id);
    gui_frames_ok = gui_frames_ok and pump_gui_frames(session, 2);

    const WindowKey extra_win_key = session.duplicateTerminalWindow({}, hide_windows);
    const bool dup_win_ok = extra_win_key != 0u;
    double avg_frame_ms = 0.0;
    bool frame_time_ok = false;
    if (dup_win_ok) {
        const TerminalTabId extra_win_tab = session.m_terminal_workspace.getActiveTab(extra_win_key);
        const TerminalPaneId extra_win_pane = session.m_terminal_workspace.getActivePane(extra_win_key);
        const TerminalPaneId extra_split_r = session.m_terminal_workspace.splitPane(extra_win_tab, extra_win_pane, ESplitAxis::Horizontal);
        (void)session.m_terminal_workspace.splitPane(extra_win_tab, extra_split_r, ESplitAxis::Vertical);
        // Warm up frame 1/2 (deferred shell spawns + initial layout), then measure steady-state multi-terminal render cost.
        gui_frames_ok = gui_frames_ok and pump_gui_frames(session, 2);
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
        constexpr int k_timed_frames = 12;
        const auto t_start = std::chrono::steady_clock::now();
        gui_frames_ok = gui_frames_ok and pump_gui_frames(session, k_timed_frames);
        const auto t_end = std::chrono::steady_clock::now();
        avg_frame_ms = std::chrono::duration<double, std::milli>(t_end - t_start).count() / static_cast<double>(k_timed_frames);
        frame_time_ok = avg_frame_ms < 40.0;
        session.closeExtraWindow(extra_win_key);
        gui_frames_ok = gui_frames_ok and pump_gui_frames(session, 1);
    }

    session.shutdownSubsystems();

    const bool all_ok = gui_frames_ok and slash_comp_ok and comp_ok and bang_comp_ok and help_ok and cmd_ok and pty_cmd_ok
        and pty_finished and pty_exit.has_value() and pty_exit->getCode() == 0 and pty_output_ok
        and tree_shape_ok and shifted_comp_ok and mirror_help_ok and mirror_pty_ok and wildcard_tree_ok and close_ok
        and vterm_ok and split_size_ok and resize_settle_ok and split_r_ok and split_d_ok and tab_ok and dup_win_ok and frame_time_ok;
    if (not all_ok) {
        std::cerr << std::format(
            "Smoke verification failed (gui={}, slash_comp={}, comp={}, bang={}, help={}, cmd={}, pty={}, tree={}, shift={}, mirror_help={}, mirror_pty={}, wildcard={}, close={}, vterm={}, split_size={}, resize_settle={}, split_r={}, split_d={}, tab={}, dup_win={}, frame_time={} avg_ms={:.2f}).\n",
            gui_frames_ok, slash_comp_ok, comp_ok, bang_comp_ok, help_ok, cmd_ok, pty_output_ok,
            tree_shape_ok, shifted_comp_ok, mirror_help_ok, mirror_pty_ok, wildcard_tree_ok, close_ok,
            vterm_ok, split_size_ok, resize_settle_ok, split_r_ok, split_d_ok, tab_ok, dup_win_ok, frame_time_ok, avg_frame_ms);
        return 1;
    }
    std::cout << std::format(
        "console_app smoke test succeeded (avg_frame_ms={:.2f}, GUI frames, fission, routing, shiftRanges, Split R/D, resize settle, tabs, detached & extra windows).\n",
        avg_frame_ms);
    return 0;
}

} // namespace lcf::console_app
