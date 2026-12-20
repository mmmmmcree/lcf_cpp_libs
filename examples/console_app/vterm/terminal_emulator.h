#pragma once

#include <vterm/VirtualTerminal.h>

#include <cstddef>
#include <expected>
#include <functional>
#include <memory_resource>
#include <string>
#include <string_view>
#include <system_error>

namespace lcf::console_app {

// Layer 1 (lcf::vterm only): pure 2D VT state machine wrapper.
// Atomic resizeAndFeed() and copyWorkingDirectory() live directly in lcf::vterm::VirtualTerminal.
// Zero knowledge of PTY processes, threads, logs, or UI widgets.
class TerminalEmulator
{
public:
    TerminalEmulator() = default;
    TerminalEmulator(const TerminalEmulator &) = delete;
    TerminalEmulator & operator=(const TerminalEmulator &) = delete;
public:
    std::expected<void, std::error_code> init(
        lcf::vterm::TerminalSize initial_size,
        lcf::vterm::TerminalSize max_size,
        lcf::vterm::utils::AnyWakeableRef screen_wake_target);
    void shutdown() noexcept;

    void resetForSize(lcf::vterm::TerminalSize size);
    void clearScreen();
    void flushSynchronizedOutput();
    void feed(std::string_view raw_bytes, const std::function<void(std::string_view)> & reply_sink = {});
    void resizeAndFeed(
        lcf::vterm::TerminalSize size,
        std::string_view settled_bytes,
        const std::function<void(std::string_view)> & reply_sink = {});

    lcf::vterm::EncodedInput encodeKey(lcf::vterm::KeyEvent event) const noexcept;
    lcf::vterm::EncodedInput encodeMouse(lcf::vterm::MouseEvent event) const noexcept;
    lcf::vterm::EncodedInput encodeFocus(bool focused) const noexcept;
    std::expected<void, std::error_code> encodePaste(std::string_view utf8_text, std::pmr::string & out) const;

    std::string copyWorkingDirectory() const;
    lcf::vterm::ScreenBufferCapacity getScreenBufferCapacity() const noexcept;
    std::expected<lcf::vterm::EReadStatus, std::error_code> readScreen(
        lcf::vterm::ScreenBuffer & target, std::size_t scroll_offset = 0u) const noexcept;
    explicit operator bool() const noexcept { return static_cast<bool>(m_vterm); }
private:
    lcf::vterm::VirtualTerminal m_vterm {};
};

} // namespace lcf::console_app
