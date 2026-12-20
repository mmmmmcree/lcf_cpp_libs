#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace lcf::console_app {

// Bridges raw ConPTY/POSIX PTY byte streams to lcf::console's 1D ANSI SGR model.
// Unlike TerminalSession (which feeds raw bytes straight into 2D lcf::vterm), this adapter keeps SGR colors,
// '\r' progress overwrites, and '\n' line breaks while skipping OSC/cursor noise and answering DSR/DA queries.
class VtStreamAdapter
{
public:
    using emit_fn_t = std::function<void(std::string_view)>;
    using reply_fn_t = std::function<void(std::string_view)>;
public:
    void setEmitCallback(emit_fn_t callback) noexcept { m_emit = std::move(callback); }
    void setReplyCallback(reply_fn_t callback) noexcept { m_reply = std::move(callback); }
    void reset() noexcept;
    void feed(std::string_view raw_bytes);
private:
    enum class Mode : std::uint8_t
    {
        eGround = 0,
        eEscape,
        eCsi,
        eOsc,
        eOscEscape,
    };

    void flushOut();
    void handleGroundChar(char ch);
    void handleEscapeChar(char ch);
    void handleCsiChar(char ch);
    void finishCsi(char final_byte);
    void handleCursorPosition();
    void handleEraseDisplay();
private:
    emit_fn_t m_emit {};
    reply_fn_t m_reply {};
    Mode m_mode = Mode::eGround;
    std::string m_out {};
    std::string m_csi_raw {};
    std::array<std::uint16_t, 8> m_csi_params {};
    std::size_t m_csi_param_count = 0;
    bool m_csi_has_digit = false;
    bool m_csi_private = false;
    bool m_seen_visible_output = false;
    std::uint16_t m_last_row = 1u;
};

} // namespace lcf::console_app
