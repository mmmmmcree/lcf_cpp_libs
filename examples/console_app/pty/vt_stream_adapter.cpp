#include "pty/vt_stream_adapter.h"

#include <algorithm>
#include <cstddef>

namespace lcf::console_app {

namespace {

constexpr std::uint16_t k_max_csi_param = 65535u;
constexpr std::size_t k_max_space_fill = 16u;
constexpr std::size_t k_max_osc_bytes = 256u;
constexpr std::string_view k_dsr_cursor_reply = "\x1B[1;1R";
constexpr std::string_view k_da1_reply = "\x1B[?1;2c";

bool is_csi_final(char ch) noexcept
{
    const auto byte = static_cast<unsigned char>(ch);
    return byte >= 0x40u and byte <= 0x7Eu;
}

} // namespace

void VtStreamAdapter::reset() noexcept
{
    m_mode = Mode::eGround;
    m_out.clear();
    m_csi_raw.clear();
    m_osc_raw.clear();
    m_csi_params.fill(0u);
    m_csi_param_count = 0u;
    m_csi_has_digit = false;
    m_csi_private = false;
    m_seen_visible_output = false;
    m_last_row = 1u;
}

void VtStreamAdapter::feed(std::string_view raw_bytes)
{
    m_out.clear();
    m_out.reserve(raw_bytes.size());
    for (const char ch : raw_bytes) {
        switch (m_mode) {
            case Mode::eGround: { this->handleGroundChar(ch); } break;
            case Mode::eEscape: { this->handleEscapeChar(ch); } break;
            case Mode::eCsi: { this->handleCsiChar(ch); } break;
            case Mode::eOsc: { this->handleOscChar(ch); } break;
            case Mode::eOscEscape: {
                if (ch == '\\') { this->finishOsc(); }
                else { m_mode = Mode::eOsc; }
            } break;
        }
    }
    this->flushOut();
}

void VtStreamAdapter::flushOut()
{
    if (m_out.empty() or not m_emit) { m_out.clear(); return; }
    m_emit(m_out);
    m_out.clear();
}

void VtStreamAdapter::handleGroundChar(char ch)
{
    if (ch == '\x1B') { m_mode = Mode::eEscape; return; }
    if (ch == '\n') {
        m_out.push_back('\n');
        ++m_last_row;
        return;
    }
    if (ch == '\r' or ch == '\t') {
        m_out.push_back(ch);
        return;
    }
    if (static_cast<unsigned char>(ch) < 0x20u) { return; }
    if (ch != ' ') { m_seen_visible_output = true; }
    m_out.push_back(ch);
}

void VtStreamAdapter::handleEscapeChar(char ch)
{
    if (ch == '[') {
        m_mode = Mode::eCsi;
        m_csi_raw.assign("\x1B[");
        m_csi_params.fill(0u);
        m_csi_param_count = 0u;
        m_csi_has_digit = false;
        m_csi_private = false;
        return;
    }
    if (ch == ']') {
        m_mode = Mode::eOsc;
        m_osc_raw.clear();
        return;
    }
    m_mode = Mode::eGround;
}

void VtStreamAdapter::handleCsiChar(char ch)
{
    if (m_csi_raw.size() < 64u) { m_csi_raw.push_back(ch); }
    if (ch >= '0' and ch <= '9') {
        if (m_csi_param_count < m_csi_params.size()) {
            const unsigned digit = static_cast<unsigned>(ch - '0');
            auto & value = m_csi_params[m_csi_param_count];
            value = static_cast<std::uint16_t>(std::min<unsigned>(k_max_csi_param, value * 10u + digit));
            m_csi_has_digit = true;
        }
        return;
    }
    if (ch == ';' or ch == ':') {
        if (m_csi_param_count + 1u < m_csi_params.size()) { ++m_csi_param_count; }
        m_csi_has_digit = true;
        return;
    }
    if (ch == '?' or ch == '>' or ch == '<' or ch == '=') {
        m_csi_private = true;
        return;
    }
    if (not is_csi_final(ch)) { return; }

    if (m_csi_has_digit and m_csi_param_count < m_csi_params.size()) { ++m_csi_param_count; }
    this->finishCsi(ch);
    m_mode = Mode::eGround;
}

void VtStreamAdapter::finishCsi(char final_byte)
{
    if (m_csi_private) { return; }

    switch (final_byte) {
        case 'm': { m_out.append(m_csi_raw); } break;
        case 'K': { m_out.append(m_csi_raw); } break;
        case 'J': { this->handleEraseDisplay(); } break;
        case 'H':
        case 'f': { this->handleCursorPosition(); } break;
        case 'B':
        case 'E': {
            if (m_seen_visible_output) {
                m_out.push_back('\n');
                m_last_row = static_cast<std::uint16_t>(m_last_row + std::max<std::uint16_t>(1u, m_csi_params[0]));
            }
        } break;
        case 'G': {
            if (m_csi_params[0] <= 1u) { m_out.push_back('\r'); }
        } break;
        case 'C': {
            const std::size_t spaces = std::min<std::size_t>(std::max<std::uint16_t>(1u, m_csi_params[0]), k_max_space_fill);
            if (m_seen_visible_output) { m_out.append(spaces, ' '); }
        } break;
        case 'n': {
            if (m_csi_params[0] == 6u and m_reply) { m_reply(k_dsr_cursor_reply); }
        } break;
        case 'c': {
            if (m_csi_params[0] == 0u and m_reply) { m_reply(k_da1_reply); }
        } break;
        default: break;
    }
}

void VtStreamAdapter::handleCursorPosition()
{
    const std::uint16_t row = std::max<std::uint16_t>(1u, m_csi_params[0]);
    const std::uint16_t col = std::max<std::uint16_t>(1u, m_csi_params[1]);
    if (not m_seen_visible_output) {
        m_last_row = row;
        return;
    }
    if (row > m_last_row) {
        m_out.push_back('\n');
    } else if (row == m_last_row and col == 1u) {
        m_out.push_back('\r');
    }
    m_last_row = row;
}

void VtStreamAdapter::handleEraseDisplay()
{
    // Ignore ConPTY's initial clear-screen noise before visible output so existing console logs stay intact.
    if (not m_seen_visible_output) { return; }
    if (m_csi_params[0] == 2u or m_csi_params[0] == 3u) { m_out.append(m_csi_raw); }
}

void VtStreamAdapter::handleOscChar(char ch)
{
    if (ch == '\x07') { this->finishOsc(); return; }
    if (ch == '\x1B') { m_mode = Mode::eOscEscape; return; }
    if (m_osc_raw.size() < k_max_osc_bytes) { m_osc_raw.push_back(ch); }
}

void VtStreamAdapter::finishOsc()
{
    m_mode = Mode::eGround;
    if (not m_on_title) { return; }
    const std::size_t sep = m_osc_raw.find(';');
    if (sep == std::string::npos) { return; }
    const std::string_view code {m_osc_raw.data(), sep};
    if (code == "0" or code == "2") {
        m_on_title(std::string_view {m_osc_raw}.substr(sep + 1u));
    }
}

} // namespace lcf::console_app
