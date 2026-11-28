// Emu SC-88 Poly / Emu SC-88 Pro Poly - front panel (included by editor_win32.cpp in
// 88emu builds, after editor_sc88.inc; used for the SC-88 and the SC-88 Pro).
//
// Background: the 88emu SC-88 / SC-88 Pro panel art (The Usual Suspects, GPLv3), prepared at
// build time by tools/make_sc88orig_panel.py (918x280, branding replaced, playlist -> VOICES,
// VOLUME -> GAIN). The controls are the player's sprites (tools/make_sc88orig_sprites.py)
// at the positions of its skin. The switches drive unit 0's own panel: the firmware runs
// the LCD and the lamps, and the plugin passes panel edits on to the other units
// (NukedSc55::E88EditPump). The two panels share their layout and switch bits; on the
// SC-88 Pro the tone map keys, MUTE and PREVIEW stay plugin functions (all units, state),
// and the lamp at the USER INST / SELECT keys is the three-colour EFX lamp.

extern "C" const unsigned char nk_panel88o_b[] asm("nk_panel88o_b");
extern "C" const unsigned char nk_panel88o_e[] asm("nk_panel88o_e");
extern "C" const unsigned char nk_sprites88o_b[] asm("nk_sprites88o_b");
extern "C" const unsigned char nk_sprites88o_e[] asm("nk_sprites88o_e");
#ifdef NUKED_SC55_MULTI
// multi plug-in: the SC-88 Pro art as a blob of its own (the SC-88 one is nk_panel88o)
extern "C" const unsigned char nk_panel88p_b[] asm("nk_panel88p_b");
extern "C" const unsigned char nk_panel88p_e[] asm("nk_panel88p_e");
#endif

void ShowSetupMenu(Editor& e); // editor_win32.cpp

namespace {

constexpr RECT E88O_SETUP = P88_SETUP_LEFT;
constexpr int E88O_BIT_PREVIEW = 7;
constexpr DWORD E88O_MIN_HOLD_MS = 80; // a short click still reaches the panel scan

// Sprite order of make_sc88orig_sprites.py
constexpr int S88O_MODE = 0, S88O_PART = 16, S88O_PREVIEW = 20, S88O_PLAIN = 22, S88O_ROCKER = 26,
              S88O_SELECT_LED = 66, S88O_EDIT_LED = 72, S88O_KNOB = 74, S88O_EFX_GREEN = 105,
              S88O_EFX_AMBER = 106, S88O_COUNT = 107;
// SC-88 Pro switches handled by the plugin itself (pressed tint only, not given to unit 0):
// SC-88 MAP, SC-55 MAP, MUTE, PREVIEW. The SC-88 gives every switch to the firmware.
constexpr uint32_t E88O_PRO_PLUGIN_BITS = (1u << 1) | (1u << 2) | (1u << 5) | (1u << E88O_BIT_PREVIEW);
inline uint32_t E88oPluginBits(const NukedSc55& p) { return p.Is88Pro() ? E88O_PRO_PLUGIN_BITS : 0u; }

// Panel switches: box (dp, player skin), 88emu SC-88 button bit, lamp bit (-1 = none),
// shape (0 = round, 1 = rocker half / plain key), first sprite (normal; +1 pressed)
struct E88oBtn { float l, t, w, h; uint8_t bit; int8_t led; uint8_t rect; uint8_t sprite; };
constexpr E88oBtn E88O_BTNS[] = {
    {420, 14, 15, 15, 6, 0, 0, S88O_MODE + 0},   // ALL
    {420, 40, 15, 15, 5, 1, 0, S88O_MODE + 4},   // MUTE
    {420, 66, 15, 15, 2, 2, 0, S88O_MODE + 8},   // INST MAP (SC-88 Pro: SC-55 MAP)
    {420, 92, 15, 15, 1, 3, 0, S88O_MODE + 12},  // EQ (SC-88 Pro: SC-88 MAP)
    {472, 14, 13, 13, 22, -1, 0, S88O_PART + 0}, // PART <
    {500, 14, 13, 13, 14, -1, 0, S88O_PART + 2}, // PART >
    {311, 166, 27, 9, 24, -1, 1, S88O_PLAIN + 0}, // USER INST EDIT ON/OFF
    {339, 166, 27, 9, 25, -1, 1, S88O_PLAIN + 2}, // SELECT
    {538, 17, 27, 9, 3, -1, 1, S88O_ROCKER + 0},  {566, 17, 27, 9, 4, -1, 1, S88O_ROCKER + 2},   // INSTRUMENT
    {465, 43, 27, 9, 20, -1, 1, S88O_ROCKER + 4}, {493, 43, 27, 9, 21, -1, 1, S88O_ROCKER + 6},  // LEVEL
    {538, 43, 27, 9, 12, -1, 1, S88O_ROCKER + 8}, {566, 43, 27, 9, 13, -1, 1, S88O_ROCKER + 10}, // PAN
    {465, 69, 27, 9, 18, -1, 1, S88O_ROCKER + 12}, {493, 69, 27, 9, 19, -1, 1, S88O_ROCKER + 14}, // REVERB
    {538, 69, 27, 9, 10, -1, 1, S88O_ROCKER + 16}, {566, 69, 27, 9, 11, -1, 1, S88O_ROCKER + 18}, // CHORUS
    {465, 95, 27, 9, 16, -1, 1, S88O_ROCKER + 20}, {493, 95, 27, 9, 17, -1, 1, S88O_ROCKER + 22}, // KEY SHIFT
    {538, 95, 27, 9, 8, -1, 1, S88O_ROCKER + 24},  {566, 95, 27, 9, 9, -1, 1, S88O_ROCKER + 26},  // MIDI CH
    // SC-88: VIB RATE / DELAY, VIB DEPTH / INSTRUMENT, VIB DELAY / VARIATION;
    // SC-88 Pro: EFX TYPE (VIB RATE, ATTACK), EFX PARAM (VIB DEPTH, CUTOFF, DECAY), EFX VALUE (VIB DELAY, RESONANCE, RELEASE)
    {392, 166, 27, 9, 26, -1, 1, S88O_ROCKER + 28}, {420, 166, 27, 9, 27, -1, 1, S88O_ROCKER + 30},
    {465, 166, 27, 9, 28, -1, 1, S88O_ROCKER + 32}, {493, 166, 27, 9, 29, -1, 1, S88O_ROCKER + 34},
    {538, 166, 27, 9, 30, -1, 1, S88O_ROCKER + 36}, {566, 166, 27, 9, 31, -1, 1, S88O_ROCKER + 38},
    {116, 78, 20, 20, E88O_BIT_PREVIEW, -1, 0, S88O_PREVIEW},                                     // PREVIEW
};
constexpr int E88O_NBTN = sizeof(E88O_BTNS) / sizeof(E88O_BTNS[0]);
// Hit ids: 1..E88O_NBTN switches, then:
constexpr int E88O_HIT_GAIN = E88O_NBTN + 1, E88O_HIT_SETUP = E88O_NBTN + 2;

// Sprite sheet: the blob's sprites stacked in one DIB
struct Sprite88o { short x, y, w, h; int sy; };
Sprite88o g_sp88o[S88O_COUNT];
HDC g_sp88o_dc = nullptr;

void BuildSprites88o()
{
    if (g_sp88o_dc) return;
    int n = 0, sheet_w = 1, sheet_h = 0;
    for (const uint8_t* p = nk_sprites88o_b; p + 8 <= nk_sprites88o_e && n < S88O_COUNT; ++n) {
        Sprite88o& s = g_sp88o[n];
        std::memcpy(&s.x, p, 2);
        std::memcpy(&s.y, p + 2, 2);
        uint16_t w = 0, h = 0;
        std::memcpy(&w, p + 4, 2);
        std::memcpy(&h, p + 6, 2);
        s.w = static_cast<short>(w);
        s.h = static_cast<short>(h);
        s.sy = sheet_h;
        sheet_h += h;
        sheet_w = std::max(sheet_w, int(w));
        p += 8 + size_t(w) * h * 4;
    }
    HDC screen = GetDC(nullptr);
    g_sp88o_dc = CreateCompatibleDC(screen);
    ReleaseDC(nullptr, screen);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize        = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth       = sheet_w;
    bi.bmiHeader.biHeight      = -std::max(sheet_h, 1);
    bi.bmiHeader.biPlanes      = 1;
    bi.bmiHeader.biBitCount    = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits  = nullptr;
    HBITMAP bmp = CreateDIBSection(g_sp88o_dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    SelectObject(g_sp88o_dc, bmp);
    auto* dst = static_cast<uint8_t*>(bits);
    std::memset(dst, 0, size_t(sheet_w) * std::max(sheet_h, 1) * 4);
    const uint8_t* p = nk_sprites88o_b;
    for (int i = 0; i < n; ++i) {
        const Sprite88o& s = g_sp88o[i];
        p += 8;
        for (int y = 0; y < s.h; ++y, p += size_t(s.w) * 4)
            std::memcpy(dst + (size_t(s.sy + y) * sheet_w) * 4, p, size_t(s.w) * 4);
    }
    for (int i = n; i < S88O_COUNT; ++i) g_sp88o[i] = {};
}

void Blend88o(HDC dc, int id)
{
    BuildSprites88o();
    const Sprite88o& s = g_sp88o[id];
    if (s.w <= 0 || s.h <= 0) return;
    BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    AlphaBlend(dc, s.x, s.y, s.w, s.h, g_sp88o_dc, 0, s.sy, s.w, s.h, bf);
}

int Hit88o(int x, int y)
{
    for (int i = 0; i < E88O_NBTN; ++i) {
        const auto& b = E88O_BTNS[i];
        const double l = b.l * 1.5, t = b.t * 1.5, w = b.w * 1.5, h = b.h * 1.5;
        if (b.rect) {
            if (x >= l && x < l + w && y >= t - 2 && y < t + h + 2) return i + 1;
        } else {
            const double cx = l + w / 2, cy = t + h / 2, r = w / 2 + 1;
            if ((x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r) return i + 1;
        }
    }
    if (InCircle(P88_GAIN, P88_GAIN_R, x, y)) return E88O_HIT_GAIN;
    if (InRect(E88O_SETUP, x, y)) return E88O_HIT_SETUP;
    return 0;
}

void BuildBackground88o(Editor& e)
{
    HDC screen = GetDC(nullptr);
    e.bg_dc    = CreateCompatibleDC(screen);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize        = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth       = Width;
    bi.bmiHeader.biHeight      = -Height;
    bi.bmiHeader.biPlanes      = 1;
    bi.bmiHeader.biBitCount    = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    e.bg_bmp   = CreateDIBSection(e.bg_dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    e.bg_old   = SelectObject(e.bg_dc, e.bg_bmp);
    ReleaseDC(nullptr, screen);
    const size_t need = static_cast<size_t>(Width) * Height * 4;
    const unsigned char* art = nk_panel88o_b;
    size_t have              = static_cast<size_t>(nk_panel88o_e - nk_panel88o_b);
#ifdef NUKED_SC55_MULTI
    if (e.plugin->Is88Pro()) art = nk_panel88p_b, have = static_cast<size_t>(nk_panel88p_e - nk_panel88p_b);
#endif
    std::memcpy(bits, art, std::min(need, have));
    lcdview::DrawGlass(e.bg_dc, P88_LCD); // LCD glass with its printed labels
}

// Dark recessed slot (like the UNITS slot of the art) with centred orange text
void Slot88o(Editor& e, HDC dc, const RECT& r, const char* s)
{
    Fill(dc, r.left, r.top, r.right - r.left, r.bottom - r.top, RGB(0x1c, 0x1d, 0x20));
    Fill(dc, r.left, r.top, r.right - r.left, 1, RGB(0x0a, 0x0a, 0x0c));
    Fill(dc, r.left, r.bottom - 1, r.right - r.left, 1, RGB(0x8c, 0x8e, 0x92));
    Box88(e, dc, r, s, C88_LED, true);
}

void Draw88o(Editor& e, HDC dc)
{
    NukedSc55& p = *e.plugin;
    if (!e.bg_dc) BuildBackground88o(e);
    BitBlt(dc, 0, 0, Width, Height, e.bg_dc, 0, 0, SRCCOPY);
    {   // LCD as driven by unit 0's firmware; level meters of all units. The selected part
        // (MUTE, PREVIEW of the SC-88 Pro) follows the part the firmware shows ("A01".."B16").
        lcdview::View view;
        if (GatherLcd(p, view)) {
            lcdview::DrawDots(dc, P88_LCD, view, e.lcd_cache);
            if (const int lp = LcdPart88(view.dd); lp >= 0 && lp != e.lcd_part) e.lcd_part = e.part = lp;
        }
    }

    // Switches and lamps as the firmware lights them, darker while held
    uint32_t leds = p.PanelLeds();
    if (p.Is88Pro()) { // lamps of the plugin's own switches: MUTE of the selected part, the active tone map
        const int tm = p.tone_map.load();
        leds &= ~0x0eu;
        if ((p.mute_mask.load() >> e.part) & 1u) leds |= 1u << 1;
        if (tm == 0) leds |= 1u << 2;
        if (tm == 1) leds |= 1u << 3;
    }
    for (const auto& b : E88O_BTNS) {
        const bool held = ((e.held85 | e.latch85) >> b.bit) & 1u;
        const int lit   = (b.led >= 0 && ((leds >> b.led) & 1u)) ? 2 : 0;
        Blend88o(dc, b.sprite + lit + (held ? 1 : 0));
    }
    for (int i = 0; i < 3; ++i) Blend88o(dc, S88O_SELECT_LED + 2 * i + ((leds >> (4 + i)) & 1u));
    if (p.Is88Pro()) {
        // EFX lamp: bit 7 green, bit 8 red, both = amber (like the player)
        switch ((leds >> 7) & 3u) {
        case 1: Blend88o(dc, S88O_EFX_GREEN); break;
        case 2: Blend88o(dc, S88O_EDIT_LED + 1); break;
        case 3: Blend88o(dc, S88O_EFX_AMBER); break;
        default: Blend88o(dc, S88O_EDIT_LED); break;
        }
    } else {
        Blend88o(dc, S88O_EDIT_LED + ((leds >> 7) & 1u));
    }
    const float gain = p.gain_db.load();
    Blend88o(dc, S88O_KNOB + GainKnobFrame(gain));
    {   // GAIN readout under the knob
        char g[16];
        std::snprintf(g, sizeof(g), "%+.1f dB", std::fabs(gain) < 0.05f ? 0.0f : gain);
        Text(dc, e.f_tiny, RGB(0xd8, 0xdc, 0xe2), P88_GAIN.x - 30, P88_GAIN_TEXT_Y, g, DT_CENTER, 60, 12);
    }

    DrawVoices88(e, dc, P88_VOICES, P88_UNITS);
    Slot88o(e, dc, E88O_SETUP, e.menu_open ? "SETUP  \x85" : "SETUP  >");
}

// Mouse input of the SC-88 panel; true = handled. Switches are held while the mouse
// button is down (the firmware sees press and release and repeats like the hardware).
bool Mouse88o(Editor& e, HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    NukedSc55& p = *e.plugin;
    const uint32_t plugin_bits = E88oPluginBits(p);
    const auto send = [&] { p.ui_panel_buttons = (e.held85 | e.latch85) & ~plugin_bits; };
    switch (msg) {
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK: {
        const int x = (short)LOWORD(lp), y = (short)HIWORD(lp);
        const int h = Hit88o(x, y);
        if (h >= 1 && h <= E88O_NBTN && ((plugin_bits >> E88O_BTNS[h - 1].bit) & 1u)) {
            switch (E88O_BTNS[h - 1].bit) {
            case 2: // SC-55 MAP: toggles SC-55 <-> SC-88 Pro like the hardware
            case 1: { // SC-88 MAP: toggles SC-88 <-> SC-88 Pro
                const int key = E88O_BTNS[h - 1].bit == 2 ? 0 : 1;
                p.tone_map    = (p.tone_map.load() == key) ? 2 : key;
                p.NotifyStateChanged();
                break;
            }
            case 5: // MUTE: selected part on/off (all units; not stored, like on the device)
                p.mute_mask.fetch_xor(uint64_t{1} << e.part);
                break;
            default: // PREVIEW: note of the selected part while held (shared release code)
                p.ui_preview_part = e.part;
                p.ui_preview      = 1;
                e.preview_down    = true;
                break;
            }
        }
        if (h >= 1 && h <= E88O_NBTN) {
            // a button still held only for the minimum time is released by the new press
            e.held85 = (e.release85 ? 0u : e.held85) | 1u << E88O_BTNS[h - 1].bit;
            e.release85 = false;
            e.press85   = GetTickCount();
            send();
            SetCapture(hwnd);
        } else if (h == E88O_HIT_GAIN) { // drag; double-click = 0 dB
            if (msg == WM_LBUTTONDBLCLK) {
                p.gain_db = 0.0f;
                p.NotifyStateChanged();
            } else {
                e.drag_vol = true;
                e.drag_x   = x;
                e.drag_y   = y;
                e.drag_v0  = p.gain_db.load();
                SetCapture(hwnd);
            }
        } else if (h == E88O_HIT_SETUP) {
            ShowSetupMenu(e);
        }
        return true;
    }
    case WM_RBUTTONDOWN: { // right click: hold the switch until the next left-click switch (key combinations)
        const int h = Hit88o((short)LOWORD(lp), (short)HIWORD(lp));
        if (h >= 1 && h <= E88O_NBTN && !((plugin_bits >> E88O_BTNS[h - 1].bit) & 1u)) {
            e.latch85 ^= 1u << E88O_BTNS[h - 1].bit;
            send();
        }
        return true;
    }
    case WM_LBUTTONUP:
    case WM_CAPTURECHANGED:
        if (e.held85 && !e.release85) { // released by the timer once held long enough
            e.release85 = true;
            if (GetTickCount() - e.press85 >= E88O_MIN_HOLD_MS) {
                e.held85  = 0;
                e.latch85 = 0;
                send();
            }
            if (msg == WM_LBUTTONUP) ReleaseCapture();
        }
        return false; // GAIN drag: shared code
    case WM_TIMER:
        if (e.release85 && e.held85 && GetTickCount() - e.press85 >= E88O_MIN_HOLD_MS) {
            e.held85  = 0;
            e.latch85 = 0;
            send();
        }
        return false;
    case WM_MOUSEWHEEL: {
        POINT pt{(short)LOWORD(lp), (short)HIWORD(lp)};
        ScreenToClient(hwnd, &pt);
        if (Hit88o(pt.x, pt.y) == E88O_HIT_GAIN) { // 0.1 dB per notch
            p.gain_db = GainWheelStep(p.gain_db.load(), GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 1 : -1);
            p.NotifyStateChanged();
        }
        return true;
    }
    }
    return false;
}

} // namespace
