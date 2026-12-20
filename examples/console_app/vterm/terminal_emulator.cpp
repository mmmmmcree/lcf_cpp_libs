#include "vterm/terminal_emulator.h"

#include <array>
#include <mutex>
#include <utility>

namespace lcf::console_app {

namespace vt = lcf::vterm;

namespace {

void drain_replies(vt::VirtualTerminal & vterm, const std::function<void(std::string_view)> & reply_sink)
{
    if (not reply_sink) { return; }
    std::array<char, 512> reply_buf {};
    while (const std::size_t count = vterm.readReplies(reply_buf)) {
        reply_sink(std::string_view {reply_buf.data(), count});
    }
}

} // namespace

std::expected<void, std::error_code> TerminalEmulator::init(
    vt::TerminalSize initial_size, vt::TerminalSize max_size, vt::utils::AnyWakeableRef screen_wake_target)
{
    vt::VirtualTerminalOptions options;
    options.setSize(initial_size).setMaxSize(max_size);
    if (screen_wake_target) { options.setWakeTarget(vt::WakeTargetKind::eScreen, screen_wake_target); }
    auto expected_vterm = vt::make_virtual_terminal(options);
    if (not expected_vterm) { return std::unexpected(expected_vterm.error()); }
    m_vterm = std::move(*expected_vterm);
    return {};
}

void TerminalEmulator::shutdown() noexcept
{
    std::unique_lock gate {m_screen_gate_mutex};
    m_vterm = {};
}

void TerminalEmulator::resetForSize(vt::TerminalSize size)
{
    std::unique_lock gate {m_screen_gate_mutex};
    if (not m_vterm) { return; }
    m_vterm.reset();
    (void)m_vterm.resize(size);
}

void TerminalEmulator::clearScreen()
{
    std::unique_lock gate {m_screen_gate_mutex};
    if (not m_vterm) { return; }
    m_vterm.clearScrollback();
    m_vterm.feed("\x1B[2J\x1B[H");
}

void TerminalEmulator::flushSynchronizedOutput()
{
    if (not m_vterm) { return; }
    m_vterm.flushSynchronizedOutput();
}

void TerminalEmulator::feed(std::string_view raw_bytes, const std::function<void(std::string_view)> & reply_sink)
{
    if (not m_vterm or raw_bytes.empty()) { return; }
    m_vterm.feed(raw_bytes);
    drain_replies(m_vterm, reply_sink);
}

void TerminalEmulator::resizeAndFeed(
    vt::TerminalSize size, std::string_view settled_bytes, const std::function<void(std::string_view)> & reply_sink)
{
    {
        std::unique_lock gate {m_screen_gate_mutex};
        if (not m_vterm) { return; }
        (void)m_vterm.resize(size);
        if (not settled_bytes.empty()) { m_vterm.feed(settled_bytes); }
    }
    drain_replies(m_vterm, reply_sink);
}

vt::EncodedInput TerminalEmulator::encodeKey(vt::KeyEvent event) const noexcept
{
    if (not m_vterm) { return {}; }
    return m_vterm.encodeKey(event);
}

vt::EncodedInput TerminalEmulator::encodeMouse(vt::MouseEvent event) const noexcept
{
    if (not m_vterm) { return {}; }
    return m_vterm.encodeMouse(event);
}

vt::EncodedInput TerminalEmulator::encodeFocus(bool focused) const noexcept
{
    if (not m_vterm) { return {}; }
    return m_vterm.encodeFocus(focused);
}

std::expected<void, std::error_code> TerminalEmulator::encodePaste(std::string_view utf8_text, std::pmr::string & out) const
{
    if (not m_vterm) { return {}; }
    const std::error_code ec = m_vterm.encodePaste(utf8_text, out);
    if (ec) { return std::unexpected(ec); }
    return {};
}

vt::ScreenBufferCapacity TerminalEmulator::getScreenBufferCapacity() const noexcept
{
    if (not m_vterm) { return {}; }
    return m_vterm.getScreenBufferCapacity();
}

std::expected<vt::ReadStatus, std::error_code> TerminalEmulator::readScreen(
    vt::ScreenBuffer & target, std::size_t scroll_offset) const noexcept
{
    std::shared_lock gate {m_screen_gate_mutex};
    if (not m_vterm) { return vt::ReadStatus::eUnchanged; }
    return m_vterm.readScreen(target, scroll_offset);
}

} // namespace lcf::console_app
