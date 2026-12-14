#include "ui/ui_backend.h"

#include "ui/imgui/imgui_console_view.h"
#include "ui/imgui/imgui_lcf_win.h"
#include "ui/imgui/imgui_terminal_view.h"
#include "ui/imgui/renderer.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <format>
#include <memory>
#include <string>

namespace lcf::console_app {

namespace {

namespace ib = imgui_backend;

void draw_pty_quick_tasks(const PtyViewStatus & pty_status, MainHostActions & actions)
{
    ImGui::Separator();
    const std::string cwd_line = std::format(
        "PTY ({}x{})  |  CWD: {}",
        pty_status.m_size.getCols(), pty_status.m_size.getRows(), pty_status.m_working_directory);
    ImGui::TextUnformatted(cwd_line.c_str());

    if (pty_status.m_running) {
        const std::string active = std::format("Running: {} ({:.1f}s)", pty_status.m_label, pty_status.m_elapsed_seconds);
        ImGui::TextColored(ImVec4(0.45f, 0.90f, 0.55f, 1.0f), "%s", active.c_str());
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.72f, 0.24f, 0.24f, 1.0f));
        if (ImGui::Button("Stop (Ctrl+C)")) { actions.m_stop_pty = true; }
        ImGui::PopStyleColor();
        ImGui::SameLine();
        if (ImGui::Button("Kill / Detach")) { actions.m_kill_pty = true; }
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
    ImGui::TextUnformatted("Interactive Terminal (lcf::vterm + lcf::pty):");
    ImGui::SameLine();
    if (ImGui::Button("Open Shell")) { actions.m_open_terminal_shell = true; }
    ImGui::SameLine();
    if (ImGui::Button("Launch agy")) { actions.m_open_terminal_agy = true; }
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
        if (m_renderer) {
            ib::feed_window_event_to_imgui(m_renderer->getImGuiContext(), ev, dpi_scale);
        }
    }

    bool wantsTextInput() const noexcept override
    {
        if (not m_renderer) { return false; }
        ImGui::SetCurrentContext(m_renderer->getImGuiContext());
        return ImGui::GetIO().WantTextInput or m_terminal_view.wantsKeyboard();
    }

    void selectTerminalTab(bool focus_canvas) noexcept override
    {
        m_select_terminal_tab = true;
        if (focus_canvas) { m_terminal_view.requestFocus(); }
    }

    MainHostActions renderMainWindow(
        const lcf::win::WindowStateSnapshot & snap, float dt,
        lcf::console::Console & console, const PtyViewStatus & pty_status,
        TerminalSession & terminal_session,
        bool has_detached_window, bool show_overlay) override
    {
        MainHostActions actions {};
        if (not this->beginSurfaceFrame(snap, dt, {0.08f, 0.11f, 0.16f})) { return actions; }

        ImGui::SetNextWindowPos(ImVec2(16.0f, 16.0f), ImGuiCond_FirstUseEver);
        ImGui::Begin("Console App Host", nullptr, ImGuiWindowFlags_AlwaysAutoResize);
        ImGui::Text("F11: Toggle Borderless Fullscreen  |  ~: Toggle In-Window Console");
        if (ImGui::Button("Log Info")) { actions.m_log_info = true; }
        ImGui::SameLine();
        if (ImGui::Button("Log Warn")) { actions.m_log_warn = true; }
        ImGui::SameLine();
        if (ImGui::Button("Log Error")) { actions.m_log_error = true; }
        ImGui::SameLine();
        if (ImGui::Button("Log Rainbow")) { actions.m_log_rainbow = true; }
        ImGui::SameLine();
        if (ImGui::Button(has_detached_window ? "Dock Console" : "Pop Out Console")) {
            actions.m_request_toggle_detach = true;
        }
        draw_pty_quick_tasks(pty_status, actions);
        ImGui::End();

        if (not has_detached_window and show_overlay) {
            const float scale = std::max(1.0f, snap.getScale().getX());
            const ImVec2 disp_sz = ImGui::GetIO().DisplaySize;
            const float pad = 16.0f;
            const float top_y = std::min(disp_sz.y * 0.34f, 220.0f * scale);
            ImGui::SetNextWindowPos(ImVec2(pad, top_y), ImGuiCond_FirstUseEver);
            ImGui::SetNextWindowSize(
                ImVec2(std::max(360.0f, disp_sz.x - pad * 2.0f), std::max(240.0f, disp_sz.y - top_y - pad)),
                ImGuiCond_FirstUseEver);
            if (ImGui::Begin("Console / Terminal (In-Window)")) {
                this->drawTabbedPanel(console, pty_status, terminal_session, false, actions);
            } else {
                m_terminal_view.clearFocus(terminal_session);
            }
            ImGui::End();
        } else {
            m_terminal_view.clearFocus(terminal_session);
        }
        this->syncKeyboardNavFlag();
        m_renderer->endFrame();
        return actions;
    }

    DetachedConsoleActions renderDetachedConsole(
        const lcf::win::WindowStateSnapshot & snap, float dt,
        lcf::console::Console & console, const PtyViewStatus & pty_status,
        TerminalSession & terminal_session) override
    {
        DetachedConsoleActions actions {};
        if (not this->beginSurfaceFrame(snap, dt, {0.07f, 0.08f, 0.10f})) { return actions; }

        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
        constexpr ImGuiWindowFlags k_fill =
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse;
        if (ImGui::Begin("##detached_console", nullptr, k_fill)) {
            MainHostActions tab_actions {};
            this->drawTabbedPanel(console, pty_status, terminal_session, true, tab_actions);
            actions.m_request_toggle_detach = tab_actions.m_request_toggle_detach;
            actions.m_stop_pty = tab_actions.m_stop_pty;
            actions.m_kill_pty = tab_actions.m_kill_pty;
            actions.m_pty_resize = tab_actions.m_pty_resize;
        }
        ImGui::End();
        this->syncKeyboardNavFlag();
        m_renderer->endFrame();
        return actions;
    }
private:
    void drawTabbedPanel(
        lcf::console::Console & console, const PtyViewStatus & pty_status,
        TerminalSession & terminal_session, bool is_detached, MainHostActions & actions)
    {
        if (not ImGui::BeginTabBar("##console_tabs")) { return; }

        if (ImGui::BeginTabItem("App Console")) {
            m_terminal_view.clearFocus(terminal_session);
            const auto view_actions = m_console_view.draw(console, pty_status, is_detached);
            actions.m_request_toggle_detach |= view_actions.m_request_toggle_detach;
            actions.m_request_close_overlay |= view_actions.m_request_close_overlay;
            actions.m_stop_pty |= view_actions.m_stop_pty;
            actions.m_kill_pty |= view_actions.m_kill_pty;
            if (view_actions.m_pty_resize.has_value()) { actions.m_pty_resize = view_actions.m_pty_resize; }
            ImGui::EndTabItem();
        }

        const ImGuiTabItemFlags term_flags = m_select_terminal_tab ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
        m_select_terminal_tab = false;
        if (ImGui::BeginTabItem("Terminal", nullptr, term_flags)) {
            if (not terminal_session.getStatus().m_started_once) {
                terminal_session.startDefaultShell();
                m_terminal_view.requestFocus();
            }
            const auto term_actions = m_terminal_view.draw(terminal_session, is_detached);
            actions.m_request_toggle_detach |= term_actions.m_request_toggle_detach;
            actions.m_request_close_overlay |= term_actions.m_request_close_overlay;
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }

    void syncKeyboardNavFlag() const noexcept
    {
        ImGuiIO & io = ImGui::GetIO();
        if (m_terminal_view.wantsKeyboard()) {
            io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard;
        } else {
            io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        }
    }

    bool beginSurfaceFrame(const lcf::win::WindowStateSnapshot & snap, float dt, std::array<float, 3> rgb)
    {
        if (not m_renderer or snap.isMinimized() or snap.getPixelSize().isEmpty()) { return false; }
        ib::begin_imgui_window_frame(m_renderer->getImGuiContext(), snap, dt);
        return m_renderer->beginFrame(rgb[0], rgb[1], rgb[2]);
    }
private:
    std::unique_ptr<ib::WindowRenderer> m_renderer {};
    ib::ImGuiConsoleView m_console_view {};
    ib::ImGuiTerminalView m_terminal_view {};
    bool m_select_terminal_tab = false;
};

class ImGuiUiBackend final : public UiBackend
{
public:
    std::unique_ptr<UiSurface> createSurface(
        const lcf::win::platform::WindowHandle & handle,
        lcf::win::PixelSize pixel_size,
        float dpi_scale) override
    {
        auto renderer = ib::WindowRenderer::create(handle, pixel_size, dpi_scale);
        if (not renderer) { return nullptr; }
        return std::make_unique<ImGuiUiSurface>(std::move(renderer));
    }
};

} // namespace

std::unique_ptr<UiBackend> make_default_ui_backend()
{
    return std::make_unique<ImGuiUiBackend>();
}

} // namespace lcf::console_app
