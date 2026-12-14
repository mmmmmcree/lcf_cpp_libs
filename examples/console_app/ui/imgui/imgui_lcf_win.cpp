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
#include <variant>
#include <vector>

namespace win = lcf::win;

namespace lcf::console_app::imgui_backend {

namespace {

ImGuiKey to_imgui_key(win::KeyCode key) noexcept
{
    switch (key) {
        case win::KeyCode::eTab: { return ImGuiKey_Tab; }
        case win::KeyCode::eLeft: { return ImGuiKey_LeftArrow; }
        case win::KeyCode::eRight: { return ImGuiKey_RightArrow; }
        case win::KeyCode::eUp: { return ImGuiKey_UpArrow; }
        case win::KeyCode::eDown: { return ImGuiKey_DownArrow; }
        case win::KeyCode::ePageUp: { return ImGuiKey_PageUp; }
        case win::KeyCode::ePageDown: { return ImGuiKey_PageDown; }
        case win::KeyCode::eHome: { return ImGuiKey_Home; }
        case win::KeyCode::eEnd: { return ImGuiKey_End; }
        case win::KeyCode::eInsert: { return ImGuiKey_Insert; }
        case win::KeyCode::eDelete: { return ImGuiKey_Delete; }
        case win::KeyCode::eBackspace: { return ImGuiKey_Backspace; }
        case win::KeyCode::eSpace: { return ImGuiKey_Space; }
        case win::KeyCode::eEnter: { return ImGuiKey_Enter; }
        case win::KeyCode::eEscape: { return ImGuiKey_Escape; }
        case win::KeyCode::eApostrophe: { return ImGuiKey_Apostrophe; }
        case win::KeyCode::eComma: { return ImGuiKey_Comma; }
        case win::KeyCode::eMinus: { return ImGuiKey_Minus; }
        case win::KeyCode::ePeriod: { return ImGuiKey_Period; }
        case win::KeyCode::eSlash: { return ImGuiKey_Slash; }
        case win::KeyCode::eSemicolon: { return ImGuiKey_Semicolon; }
        case win::KeyCode::eEqual: { return ImGuiKey_Equal; }
        case win::KeyCode::eLeftBracket: { return ImGuiKey_LeftBracket; }
        case win::KeyCode::eBackslash: { return ImGuiKey_Backslash; }
        case win::KeyCode::eRightBracket: { return ImGuiKey_RightBracket; }
        case win::KeyCode::eGrave: { return ImGuiKey_GraveAccent; }
        case win::KeyCode::eCapsLock: { return ImGuiKey_CapsLock; }
        case win::KeyCode::eScrollLock: { return ImGuiKey_ScrollLock; }
        case win::KeyCode::eNumLock: { return ImGuiKey_NumLock; }
        case win::KeyCode::ePrintScreen: { return ImGuiKey_PrintScreen; }
        case win::KeyCode::ePause: { return ImGuiKey_Pause; }
        case win::KeyCode::eKp0: { return ImGuiKey_Keypad0; }
        case win::KeyCode::eKp1: { return ImGuiKey_Keypad1; }
        case win::KeyCode::eKp2: { return ImGuiKey_Keypad2; }
        case win::KeyCode::eKp3: { return ImGuiKey_Keypad3; }
        case win::KeyCode::eKp4: { return ImGuiKey_Keypad4; }
        case win::KeyCode::eKp5: { return ImGuiKey_Keypad5; }
        case win::KeyCode::eKp6: { return ImGuiKey_Keypad6; }
        case win::KeyCode::eKp7: { return ImGuiKey_Keypad7; }
        case win::KeyCode::eKp8: { return ImGuiKey_Keypad8; }
        case win::KeyCode::eKp9: { return ImGuiKey_Keypad9; }
        case win::KeyCode::eKpDecimal: { return ImGuiKey_KeypadDecimal; }
        case win::KeyCode::eKpDivide: { return ImGuiKey_KeypadDivide; }
        case win::KeyCode::eKpMultiply: { return ImGuiKey_KeypadMultiply; }
        case win::KeyCode::eKpSubtract: { return ImGuiKey_KeypadSubtract; }
        case win::KeyCode::eKpAdd: { return ImGuiKey_KeypadAdd; }
        case win::KeyCode::eKpEnter: { return ImGuiKey_KeypadEnter; }
        case win::KeyCode::eKpEqual: { return ImGuiKey_KeypadEqual; }
        case win::KeyCode::eLeftShift: { return ImGuiKey_LeftShift; }
        case win::KeyCode::eLeftControl: { return ImGuiKey_LeftCtrl; }
        case win::KeyCode::eLeftAlt: { return ImGuiKey_LeftAlt; }
        case win::KeyCode::eLeftSuper: { return ImGuiKey_LeftSuper; }
        case win::KeyCode::eRightShift: { return ImGuiKey_RightShift; }
        case win::KeyCode::eRightControl: { return ImGuiKey_RightCtrl; }
        case win::KeyCode::eRightAlt: { return ImGuiKey_RightAlt; }
        case win::KeyCode::eRightSuper: { return ImGuiKey_RightSuper; }
        case win::KeyCode::eMenu: { return ImGuiKey_Menu; }
        case win::KeyCode::eDigit0: { return ImGuiKey_0; }
        case win::KeyCode::eDigit1: { return ImGuiKey_1; }
        case win::KeyCode::eDigit2: { return ImGuiKey_2; }
        case win::KeyCode::eDigit3: { return ImGuiKey_3; }
        case win::KeyCode::eDigit4: { return ImGuiKey_4; }
        case win::KeyCode::eDigit5: { return ImGuiKey_5; }
        case win::KeyCode::eDigit6: { return ImGuiKey_6; }
        case win::KeyCode::eDigit7: { return ImGuiKey_7; }
        case win::KeyCode::eDigit8: { return ImGuiKey_8; }
        case win::KeyCode::eDigit9: { return ImGuiKey_9; }
        case win::KeyCode::eA: { return ImGuiKey_A; }
        case win::KeyCode::eB: { return ImGuiKey_B; }
        case win::KeyCode::eC: { return ImGuiKey_C; }
        case win::KeyCode::eD: { return ImGuiKey_D; }
        case win::KeyCode::eE: { return ImGuiKey_E; }
        case win::KeyCode::eF: { return ImGuiKey_F; }
        case win::KeyCode::eG: { return ImGuiKey_G; }
        case win::KeyCode::eH: { return ImGuiKey_H; }
        case win::KeyCode::eI: { return ImGuiKey_I; }
        case win::KeyCode::eJ: { return ImGuiKey_J; }
        case win::KeyCode::eK: { return ImGuiKey_K; }
        case win::KeyCode::eL: { return ImGuiKey_L; }
        case win::KeyCode::eM: { return ImGuiKey_M; }
        case win::KeyCode::eN: { return ImGuiKey_N; }
        case win::KeyCode::eO: { return ImGuiKey_O; }
        case win::KeyCode::eP: { return ImGuiKey_P; }
        case win::KeyCode::eQ: { return ImGuiKey_Q; }
        case win::KeyCode::eR: { return ImGuiKey_R; }
        case win::KeyCode::eS: { return ImGuiKey_S; }
        case win::KeyCode::eT: { return ImGuiKey_T; }
        case win::KeyCode::eU: { return ImGuiKey_U; }
        case win::KeyCode::eV: { return ImGuiKey_V; }
        case win::KeyCode::eW: { return ImGuiKey_W; }
        case win::KeyCode::eX: { return ImGuiKey_X; }
        case win::KeyCode::eY: { return ImGuiKey_Y; }
        case win::KeyCode::eZ: { return ImGuiKey_Z; }
        case win::KeyCode::eF1: { return ImGuiKey_F1; }
        case win::KeyCode::eF2: { return ImGuiKey_F2; }
        case win::KeyCode::eF3: { return ImGuiKey_F3; }
        case win::KeyCode::eF4: { return ImGuiKey_F4; }
        case win::KeyCode::eF5: { return ImGuiKey_F5; }
        case win::KeyCode::eF6: { return ImGuiKey_F6; }
        case win::KeyCode::eF7: { return ImGuiKey_F7; }
        case win::KeyCode::eF8: { return ImGuiKey_F8; }
        case win::KeyCode::eF9: { return ImGuiKey_F9; }
        case win::KeyCode::eF10: { return ImGuiKey_F10; }
        case win::KeyCode::eF11: { return ImGuiKey_F11; }
        case win::KeyCode::eF12: { return ImGuiKey_F12; }
        default: { return ImGuiKey_None; }
    }
}

int to_imgui_mouse_button(win::MouseButton button) noexcept
{
    switch (button) {
        case win::MouseButton::eLeft: { return 0; }
        case win::MouseButton::eRight: { return 1; }
        case win::MouseButton::eMiddle: { return 2; }
        case win::MouseButton::eX1: { return 3; }
        case win::MouseButton::eX2: { return 4; }
        default: { return -1; }
    }
}

void sync_mods(ImGuiIO & io, win::KeyModFlags mods) noexcept
{
    io.AddKeyEvent(ImGuiMod_Ctrl, win::has_flags(mods, win::KeyModFlags::eControl));
    io.AddKeyEvent(ImGuiMod_Shift, win::has_flags(mods, win::KeyModFlags::eShift));
    io.AddKeyEvent(ImGuiMod_Alt, win::has_flags(mods, win::KeyModFlags::eAlt));
    io.AddKeyEvent(ImGuiMod_Super, win::has_flags(mods, win::KeyModFlags::eSuper));
}

const ImWchar * terminal_base_glyph_ranges() noexcept
{
    static constexpr std::array<ImWchar, 15> k_ranges {{
        0x0020, 0x00FF, // Basic Latin + Latin-1 Supplement
        0x2000, 0x206F, // General Punctuation
        0x2190, 0x21FF, // Arrows
        0x2300, 0x23FF, // Misc Technical / IEC Power
        0x2500, 0x28FF, // Box Drawing, Block Elements, Geometric, Misc Symbols, Dingbats, Braille
        0x2B00, 0x2BFF, // Misc Symbols & Arrows
        0xE000, 0xF8FF, // Nerd Font / Powerline BMP Private Use Area
        0,
    }};
    return k_ranges.data();
}

const ImWchar * terminal_nerd_ext_glyph_ranges() noexcept
{
    static constexpr std::array<ImWchar, 3> k_ranges {{
        0xF0001, 0xF1AF0, // Nerd Font v3 Material Design Icons
        0,
    }};
    return k_ranges.data();
}

const ImWchar * terminal_symbol_glyph_ranges() noexcept
{
    static constexpr std::array<ImWchar, 11> k_ranges {{
        0x2000, 0x206F, // General Punctuation
        0x2190, 0x21FF, // Arrows
        0x2300, 0x23FF, // Misc Technical
        0x2500, 0x28FF, // Box Drawing, Block Elements, Geometric, Misc Symbols, Dingbats, Braille
        0x2B00, 0x2BFF, // Misc Symbols & Arrows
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
    return raw ? std::string {raw} : std::string {};
#endif
}

int score_nerd_font_filename(std::string_view lower_name) noexcept
{
    if (not lower_name.ends_with(".ttf") and not lower_name.ends_with(".otf")) { return -1; }
    if (lower_name.find("nerdfont") == std::string_view::npos and lower_name.find("nerd font") == std::string_view::npos) {
        return -1;
    }
    if (lower_name.find("bold") != std::string_view::npos or lower_name.find("italic") != std::string_view::npos
        or lower_name.find("oblique") != std::string_view::npos or lower_name.find("light") != std::string_view::npos
        or lower_name.find("thin") != std::string_view::npos) {
        return -1;
    }

    int score = 10;
    if (lower_name.find("regular") != std::string_view::npos) { score += 40; }
    if (lower_name.find("nerdfontmono") != std::string_view::npos or lower_name.find("nerd font mono") != std::string_view::npos) {
        score += 100;
    } else if (lower_name.find("propo") != std::string_view::npos) {
        score -= 30;
    }
    if (lower_name.find("caskaydia") != std::string_view::npos or lower_name.find("cascadia") != std::string_view::npos) {
        score += 25;
    } else if (lower_name.find("jetbrains") != std::string_view::npos or lower_name.find("meslo") != std::string_view::npos) {
        score += 20;
    } else if (lower_name.find("firacode") != std::string_view::npos or lower_name.find("hack") != std::string_view::npos) {
        score += 15;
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
        for (const auto & entry : std::filesystem::directory_iterator(dir, ec)) {
            if (ec or not entry.is_regular_file(ec)) { continue; }
            const std::string lower = ascii_lower(entry.path().filename().string());
            const int score = score_nerd_font_filename(lower);
            if (score > best_score) {
                best_score = score;
                best_path = entry.path().string();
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
    if (not std::filesystem::exists(path, ec)) { return; }
    ImFontConfig merge_cfg {};
    merge_cfg.MergeMode = true;
    merge_cfg.OversampleH = oversample_h;
    merge_cfg.OversampleV = 1;
    (void)io.Fonts->AddFontFromFileTTF(std::string {path}.c_str(), font_px, &merge_cfg, ranges);
}

bool load_terminal_fonts(ImGuiIO & io, float font_px)
{
    std::vector<std::filesystem::path> nerd_dirs;
#if defined(_WIN32)
    nerd_dirs.emplace_back("C:/Windows/Fonts");
    if (const std::string local_app_data = get_env_string("LOCALAPPDATA"); not local_app_data.empty()) {
        nerd_dirs.push_back(std::filesystem::path {local_app_data} / "Microsoft" / "Windows" / "Fonts");
    }
    constexpr std::array<const char *, 2> k_mono {{"C:/Windows/Fonts/CascadiaMono.ttf", "C:/Windows/Fonts/consola.ttf"}};
    constexpr std::array<const char *, 3> k_sym {{
        "C:/Windows/Fonts/CascadiaMono.ttf",
        "C:/Windows/Fonts/seguisym.ttf",
        "C:/Windows/Fonts/seguiemj.ttf",
    }};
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

    const std::string nerd_path = find_best_nerd_font(nerd_dirs);
    const std::string primary_path = not nerd_path.empty() ? nerd_path : find_existing_font(k_mono);
    if (primary_path.empty()) { return false; }

    ImFontConfig primary_cfg {};
    primary_cfg.OversampleH = 1;
    primary_cfg.OversampleV = 1;
    if (io.Fonts->AddFontFromFileTTF(primary_path.c_str(), font_px, &primary_cfg, terminal_base_glyph_ranges()) == nullptr) {
        return false;
    }
    if (not nerd_path.empty()) {
        merge_font_file(io, nerd_path, font_px, terminal_nerd_ext_glyph_ranges(), 1);
    }
    for (const char * sym_path : k_sym) {
        if (sym_path and primary_path != sym_path) {
            merge_font_file(io, sym_path, font_px, terminal_symbol_glyph_ranges(), 1);
        }
    }
    if (const std::string cjk_path = find_existing_font(k_cjk); not cjk_path.empty()) {
        merge_font_file(io, cjk_path, font_px, io.Fonts->GetGlyphRangesChineseFull(), 1);
    }
    return true;
}

} // namespace

void init_imgui_style_and_fonts(ImGuiIO & io, float dpi_scale)
{
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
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
        if constexpr (std::is_same_v<T, win::PointerMoveEvent>) {
            io.AddMousePosEvent(payload.getX(), payload.getY());
        } else if constexpr (std::is_same_v<T, win::PointerLeaveEvent>) {
            io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        } else if constexpr (std::is_same_v<T, win::MouseButtonPressedEvent>) {
            sync_mods(io, payload.getMods());
            if (const int btn = to_imgui_mouse_button(payload.getButton()); btn >= 0) {
                io.AddMousePosEvent(payload.getX(), payload.getY());
                io.AddMouseButtonEvent(btn, true);
            }
        } else if constexpr (std::is_same_v<T, win::MouseButtonReleasedEvent>) {
            sync_mods(io, payload.getMods());
            if (const int btn = to_imgui_mouse_button(payload.getButton()); btn >= 0) {
                io.AddMousePosEvent(payload.getX(), payload.getY());
                io.AddMouseButtonEvent(btn, false);
            }
        } else if constexpr (std::is_same_v<T, win::MouseScrollEvent>) {
            sync_mods(io, payload.getMods());
            io.AddMouseWheelEvent(payload.getDeltaX(), payload.getDeltaY());
        } else if constexpr (std::is_same_v<T, win::FocusGainedEvent>) {
            io.AddFocusEvent(true);
        } else if constexpr (std::is_same_v<T, win::FocusLostEvent>) {
            io.AddFocusEvent(false);
        } else if constexpr (std::is_same_v<T, win::KeyPressedEvent>) {
            sync_mods(io, payload.getMods());
            if (const ImGuiKey ik = to_imgui_key(payload.getKey()); ik != ImGuiKey_None) {
                io.AddKeyEvent(ik, true);
            }
        } else if constexpr (std::is_same_v<T, win::KeyReleasedEvent>) {
            sync_mods(io, payload.getMods());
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
    io.DisplayFramebufferScale = ImVec2(
        lw > 0u ? static_cast<float>(pw) / static_cast<float>(lw) : 1.0f,
        lh > 0u ? static_cast<float>(ph) / static_cast<float>(lh) : 1.0f);
#endif
    io.DeltaTime = std::clamp(delta_seconds, 1.0f / 240.0f, 0.1f);
}

} // namespace lcf::console_app::imgui_backend
