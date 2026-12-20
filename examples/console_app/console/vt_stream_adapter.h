#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace lcf::console_app {

// Layer 1 (zero lcf dependencies): simplifies raw VT byte streams to lcf::console's 1D ANSI SGR model.
// Unlike 2D lcf::vterm, this adapter preserves SGR colors, '\r' overwrites, and '\n' line breaks while skipping
// OSC/cursor noise and answering DSR/DA queries so interactive CLI tools remain usable inside the 1D console.
class VtStreamAdapter
{
public:
    using emit_fn_t = std::function<void(std::string_view)>;
    using reply_fn_t = std::function<void(std::string_view)>;
public:
    void setEmitCallback(emit_fn_t callback) noexcept { m_emit_callback = std::move(callback); }
    void setReplyCallback(reply_fn_t callback) noexcept { m_reply_callback = std::move(callback); }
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

    void flushOutputBuffer();
    void handleGroundChar(char ch);
    void handleEscapeChar(char ch);
    void handleCsiChar(char ch);
    void finishCsi(char final_byte);
    void handleCursorPosition();
    void handleEraseDisplay();
private:
    emit_fn_t m_emit_callback {};
    reply_fn_t m_reply_callback {};
    Mode m_mode = Mode::eGround;
    std::string m_output_buffer {};
    std::string m_csi_raw {};
    std::array<std::uint16_t, 8> m_csi_params {};
    std::size_t m_csi_param_count = 0;
    bool m_csi_has_digit = false;
    bool m_csi_is_private = false;
    bool m_seen_visible_output = false;
    std::uint16_t m_last_row = 1u;
};

} // namespace lcf::console_app
