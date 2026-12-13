#include "ui/ui_backend.h"

#include "ui/imgui/imgui_console_view.h"
#include "ui/imgui/imgui_lcf_win.h"
#include "ui/imgui/renderer.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <memory>

namespace lcf::console_app {

namespace {

namespace ib = imgui_backend;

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
        return ImGui::GetIO().WantTextInput;
    }

    MainHostActions renderMainWindow(
        const lcf::win::WindowStateSnapshot & snap, float dt,
        lcf::console::Console & console, bool has_detached_window, bool show_overlay) override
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
        ImGui::End();

        if (not has_detached_window and show_overlay) {
            const float scale = std::max(1.0f, snap.getScale().getX());
            const ImVec2 disp_sz = ImGui::GetIO().DisplaySize;
            const float pad = 16.0f;
            const float top_y = std::min(disp_sz.y * 0.25f, 130.0f * scale);
            ImGui::SetNextWindowPos(ImVec2(pad, top_y), ImGuiCond_FirstUseEver);
            ImGui::SetNextWindowSize(
                ImVec2(std::max(320.0f, disp_sz.x - pad * 2.0f), std::max(240.0f, disp_sz.y - top_y - pad)),
                ImGuiCond_FirstUseEver);
            if (ImGui::Begin("Console (In-Window)")) {
                const auto widget_actions = m_console_view.draw(console, false);
                actions.m_request_toggle_detach |= widget_actions.m_request_toggle_detach;
                actions.m_request_close_overlay |= widget_actions.m_request_close_overlay;
            }
            ImGui::End();
        }
        m_renderer->endFrame();
        return actions;
    }

    bool renderDetachedConsole(
        const lcf::win::WindowStateSnapshot & snap, float dt,
        lcf::console::Console & console) override
    {
        if (not this->beginSurfaceFrame(snap, dt, {0.07f, 0.08f, 0.10f})) { return false; }

        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
        constexpr ImGuiWindowFlags k_fill =
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse;
        bool want_toggle_detach = false;
        if (ImGui::Begin("##detached_console", nullptr, k_fill)) {
            want_toggle_detach = m_console_view.draw(console, true).m_request_toggle_detach;
        }
        ImGui::End();
        m_renderer->endFrame();
        return want_toggle_detach;
    }
private:
    bool beginSurfaceFrame(const lcf::win::WindowStateSnapshot & snap, float dt, std::array<float, 3> rgb)
    {
        if (not m_renderer or snap.isMinimized() or snap.getPixelSize().isEmpty()) { return false; }
        ib::begin_imgui_window_frame(m_renderer->getImGuiContext(), snap, dt);
        return m_renderer->beginFrame(rgb[0], rgb[1], rgb[2]);
    }
private:
    std::unique_ptr<ib::WindowRenderer> m_renderer {};
    ib::ConsoleWidget m_console_view {};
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
