#pragma once

#include <console/Console.h>
#include <window/Display.h>

#include <memory>

namespace lcf::console_app {

struct MainHostActions
{
    bool m_request_toggle_detach = false;
    bool m_request_close_overlay = false;
    bool m_log_info = false;
    bool m_log_warn = false;
    bool m_log_error = false;
    bool m_log_rainbow = false;
};

class UiSurface
{
public:
    virtual ~UiSurface() noexcept = default;
    virtual void resize(lcf::win::PixelSize pixel_size) = 0;
    virtual void feedEvent(const lcf::win::Event & ev, float dpi_scale) = 0;
    virtual bool wantsTextInput() const noexcept = 0;
    virtual MainHostActions renderMainWindow(
        const lcf::win::WindowStateSnapshot & snap, float dt,
        lcf::console::Console & console, bool has_detached_window, bool show_overlay) = 0;
    virtual bool renderDetachedConsole(
        const lcf::win::WindowStateSnapshot & snap, float dt,
        lcf::console::Console & console) = 0;
};

class UiBackend
{
public:
    virtual ~UiBackend() noexcept = default;
    [[nodiscard]] virtual std::unique_ptr<UiSurface> createSurface(
        const lcf::win::platform::WindowHandle & handle,
        lcf::win::PixelSize pixel_size,
        float dpi_scale) = 0;
};

// Swappable factory point: backed by Dear ImGui today, replaceable by lcf::gui without changing app or command logic.
[[nodiscard]] std::unique_ptr<UiBackend> make_default_ui_backend();

} // namespace lcf::console_app
