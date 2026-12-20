#include "ui/ui_surface.h"

#include "ui/imgui/imgui_console_view.h"
#include "ui/imgui/imgui_lcf_win.h"
#include "ui/imgui/imgui_split_layout.h"
#include "ui/imgui/imgui_terminal_view.h"
#include "ui/imgui/renderer.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <format>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace lcf::console_app {

namespace {

namespace ib = imgui_backend;

void draw_console_pty_quick_tasks(const ConsoleProcessStatus & status, std::size_t extra_window_count, UiActions & actions)
{
    ImGui::Separator();
    const std::string cwd_line = std::format(
        "PTY ({}x{})  |  CWD: {}  |  Extra Windows: {}",
        status.m_grid_size.m_cols, status.m_grid_size.m_rows, status.m_working_directory, extra_window_count);
    ImGui::TextUnformatted(cwd_line.c_str());

    if (status.m_running) {
        const std::string active = std::format("Running: {} ({:.1f}s)", status.m_label, status.m_elapsed_seconds);
        ImGui::TextColored(ImVec4(0.45f, 0.90f, 0.55f, 1.0f), "%s", active.c_str());
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.72f, 0.24f, 0.24f, 1.0f));
        if (ImGui::Button("Stop (Ctrl+C)")) { actions.m_stop_console_pty = true; }
        ImGui::PopStyleColor();
        ImGui::SameLine();
        if (ImGui::Button("Kill / Detach")) { actions.m_kill_console_pty = true; }
        return;
    }

    if (ImGui::Button("Git Status")) { actions.m_run_shell_command = "git status"; }
    ImGui::SameLine();
    if (ImGui::Button("Git Log")) { actions.m_run_shell_command = "git log -n 8 --oneline --graph --color=always"; }
    ImGui::SameLine();
#if defined(_WIN32)
    if (ImGui::Button("Ping (Ctrl+C)")) { actions.m_run_shell_command = "ping -n 6 127.0.0.1"; }
#else
    if (ImGui::Button("Ping (Ctrl+C)")) { actions.m_run_shell_command = "ping -c 6 127.0.0.1"; }
#endif
    ImGui::SameLine();
    if (ImGui::Button("Attach Python")) { actions.m_attach_python = true; }

    ImGui::Separator();
    ImGui::TextUnformatted("Terminal Workspace (Ctrl+Shift+D/E Split, T Tab, N Window):");
    ImGui::SameLine();
    if (ImGui::Button("Open Shell")) { actions.m_open_terminal_shell = true; }
    ImGui::SameLine();
    if (ImGui::Button("New Terminal Win")) { actions.m_duplicate_terminal_window = true; }
}

void draw_host_toolbar(const ConsoleProcessStatus & host_status, bool has_detached_window, std::size_t extra_window_count, UiActions & actions)
{
    ImGui::SetNextWindowPos(ImVec2(16.0f, 16.0f), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Console App Host", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("F11: Borderless Fullscreen  |  ~: Toggle Console  |  Ctrl+Shift+D/E/T/N/W: Split/Tab/Win");
        if (ImGui::Button("Log Info")) { actions.m_log_info = true; }
        ImGui::SameLine();
        if (ImGui::Button("Log Warn")) { actions.m_log_warn = true; }
        ImGui::SameLine();
        if (ImGui::Button("Log Error")) { actions.m_log_error = true; }
        ImGui::SameLine();
        if (ImGui::Button("Log Rainbow")) { actions.m_log_rainbow = true; }
        ImGui::SameLine();
        const char * detach_label = "Pop Out Console";
        if (has_detached_window) { detach_label = "Dock Console"; }
        if (ImGui::Button(detach_label)) { actions.m_toggle_detach = true; }
        draw_console_pty_quick_tasks(host_status, extra_window_count, actions);
    }
    ImGui::End();
}

void collect_tab_pane_ids(const SplitLayoutNode * node_p, std::unordered_set<TerminalPaneId> & out)
{
    if (node_p == nullptr) { return; }
    if (node_p->isLeaf()) { out.insert(node_p->m_pane_id); return; }
    collect_tab_pane_ids(node_p->m_first.get(), out);
    collect_tab_pane_ids(node_p->m_second.get(), out);
}

class ImGuiUiSurface final : public UiSurface
{
public:
    explicit ImGuiUiSurface(std::unique_ptr<ib::WindowRenderer> renderer) noexcept :
        m_renderer(std::move(renderer)) {}

    void resize(lcf::win::PixelSize pixel_size) override
    {
        if (m_renderer) { m_renderer->resize(pixel_size); }
    }

    void feedEvent(const lcf::win::Event & ev, float dpi_scale) override
    {
        if (m_renderer) { ib::feed_window_event_to_imgui(m_renderer->getImGuiContext(), ev, dpi_scale); }
    }

    bool wantsTextInput() const noexcept override
    {
        if (not m_renderer) { return false; }
        ImGui::SetCurrentContext(m_renderer->getImGuiContext());
        if (ImGui::GetIO().WantTextInput) { return true; }
        return this->anyTerminalWantsKeyboard();
    }

    void selectTerminalTab(TerminalTabId tab_id, TerminalPaneId focus_pane_id) noexcept override
    {
        m_pending_select_tab_id = tab_id;
        m_pending_focus_pane_id = focus_pane_id;
        if (focus_pane_id == 0u) { return; }
        if (const auto it = m_terminal_views.find(focus_pane_id); it != m_terminal_views.end() and it->second) {
            it->second->requestFocus();
        }
    }

    UiActions renderMainWindow(
        const lcf::win::WindowStateSnapshot & snap, float dt,
        const ConsoleProcessStatus & host_status, const WorkspaceRenderView & workspace,
        bool has_detached_window, bool show_overlay, std::size_t extra_window_count, bool vsync) override
    {
        UiActions actions {};
        if (not this->beginSurfaceFrame(snap, dt, {0.08f, 0.11f, 0.16f})) { return actions; }

        this->collectLiveIds(workspace);
        draw_host_toolbar(host_status, has_detached_window, extra_window_count, actions);

        if (show_overlay) {
            this->drawMainOverlay(snap, workspace, actions);
        } else {
            this->clearAllTerminalFocus(actions);
        }
        this->pruneUnusedViews();
        this->syncKeyboardNavFlag();
        m_renderer->endFrame(vsync);
        return actions;
    }

    UiActions renderSecondaryWindow(
        const lcf::win::WindowStateSnapshot & snap, float dt,
        const WorkspaceRenderView & workspace, bool is_detached_console, bool vsync) override
    {
        UiActions actions {};
        if (not this->beginSurfaceFrame(snap, dt, {0.07f, 0.08f, 0.10f})) { return actions; }

        this->collectLiveIds(workspace);
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
        constexpr ImGuiWindowFlags k_fill =
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse;
        if (ImGui::Begin("##secondary_workspace", nullptr, k_fill)) {
            if (is_detached_console and workspace.m_console_root_p != nullptr) {
                this->drawConsoleTree(*workspace.m_console_root_p, true, actions);
            } else if (not is_detached_console) {
                this->drawWorkspaceTabs(workspace, true, actions);
            }
        }
        ImGui::End();
        this->pruneUnusedViews();
        this->syncKeyboardNavFlag();
        m_renderer->endFrame(vsync);
        return actions;
    }
private:
    void drawMainOverlay(const lcf::win::WindowStateSnapshot & snap, const WorkspaceRenderView & workspace, UiActions & actions)
    {
        const float scale = std::max(1.0f, snap.getContentScale().getX());
        const ImVec2 disp_sz = ImGui::GetIO().DisplaySize;
        const float pad = 16.0f;
        const float top_y = std::min(disp_sz.y * 0.34f, 220.0f * scale);
        ImGui::SetNextWindowPos(ImVec2(pad, top_y), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(
            ImVec2(std::max(360.0f, disp_sz.x - pad * 2.0f), std::max(240.0f, disp_sz.y - top_y - pad)),
            ImGuiCond_FirstUseEver);
        if (ImGui::Begin("Console / Terminal (In-Window)")) {
            this->drawWorkspaceTabs(workspace, false, actions);
        } else {
            this->clearAllTerminalFocus(actions);
        }
        ImGui::End();
    }

    void drawConsoleTree(const ConsoleNodeView & root, bool is_detached, UiActions & actions)
    {
        ib::draw_console_fission_tree(
            root, true, is_detached,
            [&](const ConsoleNodeView & leaf, bool is_root, bool detached) {
                auto & view = m_console_views[leaf.m_id];
                if (not view) {
                    view = std::make_unique<ib::ImGuiConsoleView>();
                    if (is_root) { view->requestFocus(); }
                }
                TargetedConsoleAction & node_action = actions.consoleActionFor(leaf.m_id);
                view->draw(leaf, is_root, detached, node_action, actions);
            });
    }

    void drawWorkspaceTabs(const WorkspaceRenderView & workspace, bool is_detached, UiActions & actions)
    {
        if (not ImGui::BeginTabBar("##workspace_tabs", ImGuiTabBarFlags_AutoSelectNewTabs | ImGuiTabBarFlags_Reorderable)) {
            return;
        }
        TerminalTabId rendered_tab_id = 0u;
        if (workspace.m_console_root_p != nullptr) {
            this->drawConsoleTab(*workspace.m_console_root_p, is_detached, actions);
        }
        const TerminalTabId pending_tab = std::exchange(m_pending_select_tab_id, 0u);
        const bool can_close_tab = workspace.m_terminal_tabs.size() > 1u or workspace.m_console_root_p == nullptr;
        for (const TerminalTabView & tab : workspace.m_terminal_tabs) {
            this->drawTerminalTab(workspace, tab, pending_tab, can_close_tab, is_detached, rendered_tab_id, actions);
        }
        this->drawTabTrailingButtons(workspace, actions);
        ImGui::EndTabBar();
        this->clearInactiveTabTerminalFocus(workspace, rendered_tab_id, actions);
    }

    void drawConsoleTab(const ConsoleNodeView & root, bool is_detached, UiActions & actions)
    {
        if (not ImGui::BeginTabItem("App Console")) { return; }
        this->drawConsoleTree(root, is_detached, actions);
        ImGui::EndTabItem();
    }

    void drawTerminalTab(
        const WorkspaceRenderView & workspace,
        const TerminalTabView & tab,
        TerminalTabId pending_tab,
        bool can_close_tab,
        bool is_detached,
        TerminalTabId & rendered_tab_id,
        UiActions & actions)
    {
        bool keep_open = true;
        bool * open_p = nullptr;
        if (can_close_tab) { open_p = &keep_open; }
        ImGuiTabItemFlags tab_flags = ImGuiTabItemFlags_None;
        if (pending_tab == tab.m_id) { tab_flags = ImGuiTabItemFlags_SetSelected; }
        const std::string label = std::format("{}##tab_{}", tab.m_title, tab.m_id);
        if (ImGui::BeginTabItem(label.c_str(), open_p, tab_flags)) {
            rendered_tab_id = tab.m_id;
            if (workspace.m_active_terminal_tab_id != tab.m_id and pending_tab == 0u) {
                actions.m_select_terminal_tab = tab.m_id;
            }
            if (tab.m_layout_p != nullptr) {
                const bool can_close_pane = tab.m_pane_count > 1u;
                ib::draw_terminal_split_tree(
                    *tab.m_layout_p, tab.m_id, tab.m_active_pane_id, can_close_pane,
                    [&](TerminalPaneId pane_id, bool is_active, bool can_close) {
                        this->drawTerminalPane(workspace, tab.m_id, pane_id, is_active, can_close, is_detached, actions);
                    },
                    actions);
            }
            ImGui::EndTabItem();
        }
        if (not keep_open) { actions.m_close_terminal_tab = tab.m_id; }
    }

    void drawTerminalPane(
        const WorkspaceRenderView & workspace,
        TerminalTabId tab_id,
        TerminalPaneId pane_id,
        bool is_active,
        bool can_close,
        bool is_detached,
        UiActions & actions)
    {
        const TerminalPaneView * pane_p = workspace.findPane(pane_id);
        if (pane_p == nullptr) { return; }
        auto & view = m_terminal_views[pane_id];
        if (not view) { view = std::make_unique<ib::ImGuiTerminalView>(); }
        if (m_pending_focus_pane_id == pane_id) {
            view->requestFocus();
            m_pending_focus_pane_id = 0u;
        }
        TargetedTerminalAction & ta = actions.terminalActionFor(pane_id);
        view->draw(*pane_p, tab_id, is_active, can_close, is_detached, ta.m_input, actions);
    }

    void drawTabTrailingButtons(const WorkspaceRenderView & workspace, UiActions & actions) const
    {
        if (ImGui::TabItemButton("+", ImGuiTabItemFlags_Trailing | ImGuiTabItemFlags_NoTooltip)) {
            actions.m_new_terminal_tab = true;
        }
        if (workspace.m_active_terminal_tab_id == 0u) { return; }
        if (ImGui::TabItemButton("Dup Tab", ImGuiTabItemFlags_Trailing | ImGuiTabItemFlags_NoTooltip)) {
            actions.m_duplicate_terminal_tab = workspace.m_active_terminal_tab_id;
        }
    }

    void clearInactiveTabTerminalFocus(const WorkspaceRenderView & workspace, TerminalTabId rendered_tab_id, UiActions & actions)
    {
        if (rendered_tab_id == 0u) {
            this->clearAllTerminalFocus(actions);
            return;
        }
        std::unordered_set<TerminalPaneId> active_panes;
        for (const TerminalTabView & tab : workspace.m_terminal_tabs) {
            if (tab.m_id == rendered_tab_id) { collect_tab_pane_ids(tab.m_layout_p, active_panes); break; }
        }
        for (auto & [id, view] : m_terminal_views) {
            if (view and view->wantsKeyboard() and not active_panes.contains(id)) {
                view->clearFocus(actions.terminalActionFor(id).m_input);
            }
        }
    }

    bool anyTerminalWantsKeyboard() const noexcept
    {
        for (const auto & [id, view] : m_terminal_views) {
            if (view and view->wantsKeyboard()) { return true; }
        }
        return false;
    }

    void clearAllTerminalFocus(UiActions & actions)
    {
        for (auto & [id, view] : m_terminal_views) {
            if (view and view->wantsKeyboard()) {
                view->clearFocus(actions.terminalActionFor(id).m_input);
            }
        }
    }

    static void mark_console_ids(const ConsoleNodeView & node, std::unordered_set<ConsoleNodeId> & out)
    {
        out.insert(node.m_id);
        for (const ConsoleNodeView & child : node.m_children) { mark_console_ids(child, out); }
    }

    void collectLiveIds(const WorkspaceRenderView & workspace)
    {
        m_seen_console_ids.clear();
        m_seen_pane_ids.clear();
        if (workspace.m_console_root_p != nullptr) { mark_console_ids(*workspace.m_console_root_p, m_seen_console_ids); }
        for (const TerminalPaneView & pane : workspace.m_terminal_panes) { m_seen_pane_ids.insert(pane.m_id); }
    }

    void pruneUnusedViews()
    {
        for (auto it = m_console_views.begin(); it != m_console_views.end();) {
            if (m_seen_console_ids.contains(it->first)) { ++it; }
            else { it = m_console_views.erase(it); }
        }
        for (auto it = m_terminal_views.begin(); it != m_terminal_views.end();) {
            if (m_seen_pane_ids.contains(it->first)) { ++it; }
            else { it = m_terminal_views.erase(it); }
        }
        if (m_pending_focus_pane_id != 0u and not m_seen_pane_ids.contains(m_pending_focus_pane_id)) {
            m_pending_focus_pane_id = 0u;
        }
    }

    void syncKeyboardNavFlag() const noexcept
    {
        ImGuiIO & io = ImGui::GetIO();
        if (this->anyTerminalWantsKeyboard()) { io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard; }
        else { io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard; }
    }

    bool beginSurfaceFrame(const lcf::win::WindowStateSnapshot & snap, float dt, std::array<float, 3> rgb)
    {
        if (not m_renderer or snap.isMinimized() or snap.getPixelSize().isEmpty()) { return false; }
        ib::begin_imgui_window_frame(m_renderer->getImGuiContext(), snap, dt);
        return m_renderer->beginFrame(rgb[0], rgb[1], rgb[2]);
    }
private:
    std::unique_ptr<ib::WindowRenderer> m_renderer {};
    std::unordered_map<ConsoleNodeId, std::unique_ptr<ib::ImGuiConsoleView>> m_console_views {};
    std::unordered_map<TerminalPaneId, std::unique_ptr<ib::ImGuiTerminalView>> m_terminal_views {};
    std::unordered_set<ConsoleNodeId> m_seen_console_ids {};
    std::unordered_set<TerminalPaneId> m_seen_pane_ids {};
    TerminalTabId m_pending_select_tab_id = 0u;
    TerminalPaneId m_pending_focus_pane_id = 0u;
};

} // namespace

std::unique_ptr<UiSurface> make_ui_surface(
    const lcf::win::platform::WindowHandle & handle,
    lcf::win::PixelSize pixel_size,
    float dpi_scale)
{
    auto renderer = ib::WindowRenderer::create(handle, pixel_size, dpi_scale);
    if (not renderer) { return nullptr; }
    return std::make_unique<ImGuiUiSurface>(std::move(renderer));
}

} // namespace lcf::console_app
