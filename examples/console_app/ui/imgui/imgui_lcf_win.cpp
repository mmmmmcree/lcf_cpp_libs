#include "imgui_lcf_win.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace win = lcf::win;

namespace lcf::console_app::imgui_backend {

namespace {

// Endpoint assertions guard the contiguous, identically ordered key ranges in win::EKeyCode and ImGuiKey.
static_assert(std::to_underlying(win::EKeyCode::Z) - std::to_underlying(win::EKeyCode::A) == ImGuiKey_Z - ImGuiKey_A);
static_assert(std::to_underlying(win::EKeyCode::Digit9) - std::to_underlying(win::EKeyCode::Digit0) == ImGuiKey_9 - ImGuiKey_0);
static_assert(std::to_underlying(win::EKeyCode::F12) - std::to_underlying(win::EKeyCode::F1) == ImGuiKey_F12 - ImGuiKey_F1);
static_assert(std::to_underlying(win::EKeyCode::Kp9) - std::to_underlying(win::EKeyCode::Kp0) == ImGuiKey_Keypad9 - ImGuiKey_Keypad0);

template <win::EKeyCode First, ImGuiKey Base>
constexpr ImGuiKey map_key_range(win::EKeyCode key) noexcept
{
    return static_cast<ImGuiKey>(static_cast<int>(Base) + (std::to_underlying(key) - std::to_underlying(First)));
}

ImGuiKey to_imgui_key(win::EKeyCode key) noexcept
{
    if (key >= win::EKeyCode::A and key <= win::EKeyCode::Z) {
        return map_key_range<win::EKeyCode::A, ImGuiKey_A>(key);
    }
    if (key >= win::EKeyCode::Digit0 and key <= win::EKeyCode::Digit9) {
        return map_key_range<win::EKeyCode::Digit0, ImGuiKey_0>(key);
    }
    if (key >= win::EKeyCode::F1 and key <= win::EKeyCode::F12) {
        return map_key_range<win::EKeyCode::F1, ImGuiKey_F1>(key);
    }
    if (key >= win::EKeyCode::Kp0 and key <= win::EKeyCode::Kp9) {
        return map_key_range<win::EKeyCode::Kp0, ImGuiKey_Keypad0>(key);
    }

    switch (key) {
        case win::EKeyCode::Tab: { return ImGuiKey_Tab; }
        case win::EKeyCode::Left: { return ImGuiKey_LeftArrow; }
        case win::EKeyCode::Right: { return ImGuiKey_RightArrow; }
        case win::EKeyCode::Up: { return ImGuiKey_UpArrow; }
        case win::EKeyCode::Down: { return ImGuiKey_DownArrow; }
        case win::EKeyCode::PageUp: { return ImGuiKey_PageUp; }
        case win::EKeyCode::PageDown: { return ImGuiKey_PageDown; }
        case win::EKeyCode::Home: { return ImGuiKey_Home; }
        case win::EKeyCode::End: { return ImGuiKey_End; }
        case win::EKeyCode::Insert: { return ImGuiKey_Insert; }
        case win::EKeyCode::Delete: { return ImGuiKey_Delete; }
        case win::EKeyCode::Backspace: { return ImGuiKey_Backspace; }
        case win::EKeyCode::Space: { return ImGuiKey_Space; }
        case win::EKeyCode::Enter: { return ImGuiKey_Enter; }
        case win::EKeyCode::Escape: { return ImGuiKey_Escape; }
        case win::EKeyCode::Apostrophe: { return ImGuiKey_Apostrophe; }
        case win::EKeyCode::Comma: { return ImGuiKey_Comma; }
        case win::EKeyCode::Minus: { return ImGuiKey_Minus; }
        case win::EKeyCode::Period: { return ImGuiKey_Period; }
        case win::EKeyCode::Slash: { return ImGuiKey_Slash; }
        case win::EKeyCode::Semicolon: { return ImGuiKey_Semicolon; }
        case win::EKeyCode::Equal: { return ImGuiKey_Equal; }
        case win::EKeyCode::LeftBracket: { return ImGuiKey_LeftBracket; }
        case win::EKeyCode::Backslash: { return ImGuiKey_Backslash; }
        case win::EKeyCode::RightBracket: { return ImGuiKey_RightBracket; }
        case win::EKeyCode::Grave: { return ImGuiKey_GraveAccent; }
        case win::EKeyCode::CapsLock: { return ImGuiKey_CapsLock; }
        case win::EKeyCode::ScrollLock: { return ImGuiKey_ScrollLock; }
        case win::EKeyCode::NumLock: { return ImGuiKey_NumLock; }
        case win::EKeyCode::PrintScreen: { return ImGuiKey_PrintScreen; }
        case win::EKeyCode::Pause: { return ImGuiKey_Pause; }
        case win::EKeyCode::KpDecimal: { return ImGuiKey_KeypadDecimal; }
        case win::EKeyCode::KpDivide: { return ImGuiKey_KeypadDivide; }
        case win::EKeyCode::KpMultiply: { return ImGuiKey_KeypadMultiply; }
        case win::EKeyCode::KpSubtract: { return ImGuiKey_KeypadSubtract; }
        case win::EKeyCode::KpAdd: { return ImGuiKey_KeypadAdd; }
        case win::EKeyCode::KpEnter: { return ImGuiKey_KeypadEnter; }
        case win::EKeyCode::KpEqual: { return ImGuiKey_KeypadEqual; }
        case win::EKeyCode::LeftShift: { return ImGuiKey_LeftShift; }
        case win::EKeyCode::LeftControl: { return ImGuiKey_LeftCtrl; }
        case win::EKeyCode::LeftAlt: { return ImGuiKey_LeftAlt; }
        case win::EKeyCode::LeftSuper: { return ImGuiKey_LeftSuper; }
        case win::EKeyCode::RightShift: { return ImGuiKey_RightShift; }
        case win::EKeyCode::RightControl: { return ImGuiKey_RightCtrl; }
        case win::EKeyCode::RightAlt: { return ImGuiKey_RightAlt; }
        case win::EKeyCode::RightSuper: { return ImGuiKey_RightSuper; }
        case win::EKeyCode::Menu: { return ImGuiKey_Menu; }
        default: { return ImGuiKey_None; }
    }
}

int to_imgui_mouse_button(win::EMouseButton button) noexcept
{
    switch (button) {
        case win::EMouseButton::Left: { return 0; }
        case win::EMouseButton::Right: { return 1; }
        case win::EMouseButton::Middle: { return 2; }
        case win::EMouseButton::X1: { return 3; }
        case win::EMouseButton::X2: { return 4; }
        default: { return -1; }
    }
}

void sync_mods(ImGuiIO & io, win::EKeyModifierFlags mods) noexcept
{
    io.AddKeyEvent(ImGuiMod_Ctrl, win::utils::has_flags(mods, win::EKeyModifierFlags::Control));
    io.AddKeyEvent(ImGuiMod_Shift, win::utils::has_flags(mods, win::EKeyModifierFlags::Shift));
    io.AddKeyEvent(ImGuiMod_Alt, win::utils::has_flags(mods, win::EKeyModifierFlags::Alt));
    io.AddKeyEvent(ImGuiMod_Super, win::utils::has_flags(mods, win::EKeyModifierFlags::Super));
}

const ImWchar * terminal_base_glyph_ranges() noexcept
{
    static constexpr std::array<ImWchar, 17> k_ranges {{
        0x0020, 0x00FF, // Basic Latin + Latin-1 Supplement
        0x0100, 0x024F, // Latin Extended-A/B
        0x0370, 0x03FF, // Greek and Coptic
        0x2000, 0x206F, // General Punctuation
        0x2190, 0x22FF, // Arrows + Mathematical Operators
        0x2300, 0x23FF, // Misc Technical / IEC Power
        0x2500, 0x28FF, // Box Drawing, Block Elements, Geometric, Misc Symbols, Dingbats, Braille
        0x2B00, 0x2BFF, // Misc Symbols & Arrows
        0,
    }};
    return k_ranges.data();
}

const ImWchar * terminal_nerd_glyph_ranges() noexcept
{
    static constexpr std::array<ImWchar, 11> k_ranges {{
        0x2300, 0x23FF, // Misc Technical / IEC Power
        0x2500, 0x28FF, // Box Drawing, Geometric, Misc Symbols, Dingbats, Braille
        0x2B00, 0x2BFF, // Misc Symbols & Arrows
        0xE000, 0xF8FF, // Nerd Font / Powerline BMP Private Use Area
        0xF0000, 0xF1AF0, // Nerd Font v3 Material Design Icons
        0,
    }};
    return k_ranges.data();
}

const ImWchar * terminal_symbol_glyph_ranges() noexcept
{
    static constexpr std::array<ImWchar, 15> k_ranges {{
        0x2000, 0x206F, // General Punctuation
        0x2190, 0x22FF, // Arrows + Mathematical Operators
        0x2300, 0x23FF, // Misc Technical
        0x2500, 0x28FF, // Box Drawing, Block Elements, Geometric, Misc Symbols, Dingbats, Braille
        0x2B00, 0x2BFF, // Misc Symbols & Arrows
        0xE0A0, 0xE0D4, // Powerline fallback (e.g. Segoe UI Symbol)
        0x1F300, 0x1FAFF, // Emoji & Pictographs
        0,
    }};
    return k_ranges.data();
}

std::string ascii_lower(std::string_view text)
{
    std::string out;
    out.reserve(text.size());
    for (const unsigned char ch : text) {
        out.push_back(static_cast<char>(std::tolower(ch)));
    }
    return out;
}

std::string path_to_utf8(const std::filesystem::path & path)
{
    const std::u8string u8 = path.u8string();
    return std::string {reinterpret_cast<const char *>(u8.data()), u8.size()};
}

std::string get_env_string(const char * name)
{
#if defined(_WIN32)
    char * raw = nullptr;
    std::size_t len = 0;
    if (_dupenv_s(&raw, &len, name) != 0 or not raw) { return {}; }
    std::string out {raw};
    std::free(raw);
    return out;
#else
    const char * raw = std::getenv(name);
    if (raw == nullptr) { return {}; }
    return std::string {raw};
#endif
}

int score_nerd_font_filename(std::string_view lower_name) noexcept
{
    if (not lower_name.ends_with(".ttf") and not lower_name.ends_with(".otf")) { return -1; }
    if (lower_name.find("nerdfont") == std::string_view::npos and lower_name.find("nerd font") == std::string_view::npos) {
        return -1;
    }

    int score = 100;
    if (lower_name.find("symbols") != std::string_view::npos) { score += 80; }
    if (lower_name.find("nerdfontmono") != std::string_view::npos or lower_name.find("nerd font mono") != std::string_view::npos) {
        score += 100;
    } else if (lower_name.find("propo") != std::string_view::npos) {
        score -= 30;
    }
    if (lower_name.find("regular") != std::string_view::npos) { score += 40; }
    if (lower_name.find("italic") != std::string_view::npos or lower_name.find("oblique") != std::string_view::npos) {
        score -= 15;
    }
    if (lower_name.find("bold") != std::string_view::npos or lower_name.find("light") != std::string_view::npos
        or lower_name.find("thin") != std::string_view::npos) {
        score -= 20;
    }
    return score;
}

std::string find_best_nerd_font(std::span<const std::filesystem::path> search_dirs)
{
    std::string best_path;
    int best_score = -1;
    for (const std::filesystem::path & dir : search_dirs) {
        std::error_code ec;
        if (dir.empty() or not std::filesystem::is_directory(dir, ec)) { continue; }
        for (const auto & entry : std::filesystem::recursive_directory_iterator(
                 dir, std::filesystem::directory_options::skip_permission_denied, ec)) {
            if (ec or not entry.is_regular_file(ec)) { continue; }
            const int score = score_nerd_font_filename(ascii_lower(path_to_utf8(entry.path().filename())));
            if (score > best_score) {
                best_score = score;
                best_path = path_to_utf8(entry.path());
            }
        }
    }
    return best_path;
}

std::string find_existing_font(std::span<const char * const> candidates)
{
    std::error_code ec;
    for (const char * path : candidates) {
        if (path and std::filesystem::exists(path, ec)) { return std::string {path}; }
    }
    return {};
}

void merge_font_file(
    ImGuiIO & io, std::string_view path, float font_px, const ImWchar * ranges, int oversample_h = 1)
{
    if (path.empty()) { return; }
    std::error_code ec;
    const std::filesystem::path fs_path {std::u8string_view {reinterpret_cast<const char8_t *>(path.data()), path.size()}};
    if (not std::filesystem::exists(fs_path, ec)) { return; }
    ImFontConfig merge_cfg {};
    merge_cfg.MergeMode = true;
    merge_cfg.OversampleH = oversample_h;
    merge_cfg.OversampleV = 1;
    (void)io.Fonts->AddFontFromFileTTF(std::string {path}.c_str(), font_px, &merge_cfg, ranges);
}

struct TerminalFontPaths
{
    std::string m_primary {};
    std::string m_nerd {};
    std::vector<std::string> m_symbols {};
    std::string m_cjk {};
};

const TerminalFontPaths & resolve_terminal_font_paths()
{
    static const TerminalFontPaths k_paths = [] {
        TerminalFontPaths paths {};
        std::vector<std::filesystem::path> nerd_dirs;
#if defined(_WIN32)
        nerd_dirs.emplace_back("C:/Windows/Fonts");
        if (const std::string local_app_data = get_env_string("LOCALAPPDATA"); not local_app_data.empty()) {
            nerd_dirs.push_back(std::filesystem::path {local_app_data} / "Microsoft" / "Windows" / "Fonts");
        }
        constexpr std::array<const char *, 2> k_mono {{"C:/Windows/Fonts/CascadiaMono.ttf", "C:/Windows/Fonts/consola.ttf"}};
        constexpr std::array<const char *, 2> k_sym {{"C:/Windows/Fonts/seguisym.ttf", "C:/Windows/Fonts/seguiemj.ttf"}};
        constexpr std::array<const char *, 1> k_cjk {{"C:/Windows/Fonts/msyh.ttc"}};
#elif defined(__APPLE__)
        if (const std::string home = get_env_string("HOME"); not home.empty()) {
            nerd_dirs.push_back(std::filesystem::path {home} / "Library" / "Fonts");
        }
        nerd_dirs.emplace_back("/Library/Fonts");
        constexpr std::array<const char *, 1> k_mono {{"/System/Library/Fonts/Menlo.ttc"}};
        constexpr std::array<const char *, 1> k_sym {{"/System/Library/Fonts/Apple Symbols.ttf"}};
        constexpr std::array<const char *, 1> k_cjk {{"/System/Library/Fonts/PingFang.ttc"}};
#elif defined(__linux__)
        if (const std::string home = get_env_string("HOME"); not home.empty()) {
            nerd_dirs.push_back(std::filesystem::path {home} / ".local" / "share" / "fonts");
        }
        nerd_dirs.emplace_back("/usr/share/fonts");
        constexpr std::array<const char *, 2> k_mono {{
            "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
            "/usr/share/fonts/truetype/liberation/LiberationMono-Regular.ttf",
        }};
        constexpr std::array<const char *, 1> k_sym {{"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"}};
        constexpr std::array<const char *, 1> k_cjk {{"/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc"}};
#else
        constexpr std::array<const char *, 0> k_mono {};
        constexpr std::array<const char *, 0> k_sym {};
        constexpr std::array<const char *, 0> k_cjk {};
#endif

        paths.m_nerd = find_best_nerd_font(nerd_dirs);
        paths.m_primary = find_existing_font(k_mono);
        if (paths.m_primary.empty()) { paths.m_primary = paths.m_nerd; }
        std::error_code ec;
        for (const char * sym_path : k_sym) {
            if (sym_path and paths.m_primary != sym_path and std::filesystem::exists(sym_path, ec)) {
                paths.m_symbols.emplace_back(sym_path);
            }
        }
        paths.m_cjk = find_existing_font(k_cjk);
        return paths;
    }();
    return k_paths;
}

bool load_terminal_fonts(ImGuiIO & io, float font_px)
{
    const TerminalFontPaths & paths = resolve_terminal_font_paths();
    if (paths.m_primary.empty()) { return false; }

    io.Fonts->Flags |= ImFontAtlasFlags_NoPowerOfTwoHeight;

    ImFontConfig primary_cfg {};
    primary_cfg.OversampleH = 1;
    primary_cfg.OversampleV = 1;
    if (io.Fonts->AddFontFromFileTTF(paths.m_primary.c_str(), font_px, &primary_cfg, terminal_base_glyph_ranges()) == nullptr) {
        return false;
    }
    merge_font_file(io, paths.m_nerd, font_px, terminal_nerd_glyph_ranges(), 1);
    for (const std::string & sym_path : paths.m_symbols) {
        merge_font_file(io, sym_path, font_px, terminal_symbol_glyph_ranges(), 1);
    }
    merge_font_file(io, paths.m_cjk, font_px, io.Fonts->GetGlyphRangesChineseSimplifiedCommon(), 1);
    return true;
}

} // namespace

void init_imgui_style_and_fonts(ImGuiIO & io, float dpi_scale)
{
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigWindowsMoveFromTitleBarOnly = true;
    io.IniFilename = nullptr;

    ImGui::StyleColorsDark();
    ImGuiStyle & style = ImGui::GetStyle();
    style.WindowRounding = 6.0f;
    style.FrameRounding = 4.0f;
    style.ScrollbarRounding = 4.0f;
    style.Colors[ImGuiCol_WindowBg] = ImVec4(0.09f, 0.10f, 0.12f, 0.94f);
    style.Colors[ImGuiCol_ChildBg] = ImVec4(0.07f, 0.08f, 0.10f, 1.00f);

    const float scale = std::max(1.0f, dpi_scale);
    const float font_px = std::round(16.0f * scale);
#if defined(_WIN32)
    style.ScaleAllSizes(scale);
#endif
    if (not load_terminal_fonts(io, font_px)) { io.Fonts->AddFontDefault(); }
#if defined(_WIN32)
    io.FontGlobalScale = 1.0f;
#else
    io.FontGlobalScale = 1.0f / scale;
#endif
}

void feed_window_event_to_imgui(ImGuiContext * ctx, const win::Event & ev, float dpi_scale)
{
    (void)dpi_scale;
    if (not ctx) { return; }
    ImGui::SetCurrentContext(ctx);
    ImGuiIO & io = ImGui::GetIO();

    std::visit([&](const auto & payload) {
        using T = std::decay_t<decltype(payload)>;
        if constexpr (std::is_same_v<T, win::CursorMoveEvent>) {
            io.AddMousePosEvent(payload.getX(), payload.getY());
        } else if constexpr (std::is_same_v<T, win::CursorLeaveEvent>) {
            io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        } else if constexpr (std::is_same_v<T, win::MouseButtonPressedEvent>) {
            sync_mods(io, payload.getModifiers());
            if (const int btn = to_imgui_mouse_button(payload.getButton()); btn >= 0) {
                io.AddMousePosEvent(payload.getX(), payload.getY());
                io.AddMouseButtonEvent(btn, true);
            }
        } else if constexpr (std::is_same_v<T, win::MouseButtonReleasedEvent>) {
            sync_mods(io, payload.getModifiers());
            if (const int btn = to_imgui_mouse_button(payload.getButton()); btn >= 0) {
                io.AddMousePosEvent(payload.getX(), payload.getY());
                io.AddMouseButtonEvent(btn, false);
            }
        } else if constexpr (std::is_same_v<T, win::MouseScrollEvent>) {
            sync_mods(io, payload.getModifiers());
            io.AddMouseWheelEvent(payload.getDeltaX(), payload.getDeltaY());
        } else if constexpr (std::is_same_v<T, win::FocusGainedEvent>) {
            io.AddFocusEvent(true);
        } else if constexpr (std::is_same_v<T, win::FocusLostEvent>) {
            io.AddFocusEvent(false);
        } else if constexpr (std::is_same_v<T, win::KeyPressedEvent>) {
            sync_mods(io, payload.getModifiers());
            if (const ImGuiKey ik = to_imgui_key(payload.getKey()); ik != ImGuiKey_None) {
                io.AddKeyEvent(ik, true);
            }
        } else if constexpr (std::is_same_v<T, win::KeyReleasedEvent>) {
            sync_mods(io, payload.getModifiers());
            if (const ImGuiKey ik = to_imgui_key(payload.getKey()); ik != ImGuiKey_None) {
                io.AddKeyEvent(ik, false);
            }
        } else if constexpr (std::is_same_v<T, win::TextInputEvent>) {
            std::array<char, 24> nul_term {};
            const auto sv = payload.getText();
            std::copy_n(sv.data(), sv.size(), nul_term.data());
            io.AddInputCharactersUTF8(nul_term.data());
        }
    }, ev.getPayload());
}

void begin_imgui_window_frame(ImGuiContext * ctx, const win::WindowStateSnapshot & snap, float delta_seconds)
{
    if (not ctx) { return; }
    ImGui::SetCurrentContext(ctx);
    ImGuiIO & io = ImGui::GetIO();
    const auto [pw, ph] = snap.getPixelSize();
#if defined(_WIN32)
    // ImGui DX11 renders directly in pixel space (viewport = DisplaySize, ignoring FramebufferScale).
    io.DisplaySize = ImVec2(static_cast<float>(std::max(1u, pw)), static_cast<float>(std::max(1u, ph)));
    io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
#else
    const auto [lw, lh] = snap.getLogicalSize();
    io.DisplaySize = ImVec2(static_cast<float>(std::max(1u, lw)), static_cast<float>(std::max(1u, lh)));
    float scale_x = 1.0f;
    if (lw > 0u) { scale_x = static_cast<float>(pw) / static_cast<float>(lw); }
    float scale_y = 1.0f;
    if (lh > 0u) { scale_y = static_cast<float>(ph) / static_cast<float>(lh); }
    io.DisplayFramebufferScale = ImVec2(scale_x, scale_y);
#endif
    io.DeltaTime = std::clamp(delta_seconds, 1.0f / 240.0f, 0.1f);
}

} // namespace lcf::console_app::imgui_backend
