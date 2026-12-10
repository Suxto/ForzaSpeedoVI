// forza_speedo.cpp - 1:1 ReVIctory / Forza-style Vice City HUD Speedometer Mod
// for GTA VI (Xbox Series 1.0.2.1 on larp / VIctory / SandBar / Darner).
//
// Uses Windows GDI+ anti-aliased vector paths + TrueType outlined typography
// rendered into a click-through transparent layered window (zero D3D12 hooks,
// zero DLSS/FSR FrameGen conflicts, auto-hides on Pause Menu / Map / On-Foot).
//
// Hotkeys:
//   F7        : Toggle KM/H <-> MPH
//   Ctrl + F7 : Show / Hide speedometer

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <algorithm>

using namespace Gdiplus;

namespace {

// Verified GTA VI Xbox Series 1.0.2.1 offsets (read-only + verified ECS telemetry getters)
// Real vehicle telemetry RVAs (velocity, RPM, gear, throttle, brake, handbrake)
// credited to ReVIctory (title_cheats.rs, GPL-3.0-or-later).
constexpr uintptr_t OFF_SIG_CHECK        = 0x030119a0;
constexpr uintptr_t OFF_UI_FRONTEND      = 0x09848c01; // Pause / Map / Frontend
constexpr uintptr_t OFF_USER_PAUSE       = 0x0abbe2e0;
constexpr uintptr_t OFF_MENU_PAUSE       = 0x0abbe2e1;
constexpr uintptr_t OFF_SYS_PAUSE        = 0x07446278;
constexpr uintptr_t OFF_PLAYER_PED       = 0x0ab56e38;
constexpr uintptr_t OFF_PLAYER_VEH       = 0x0ab760c8;
constexpr uintptr_t OFF_ENTITY_TYPE      = 0x30;       // CVehicle == 2
constexpr uintptr_t OFF_ENTITY_FWD       = 0x50;       // float[3]
constexpr uintptr_t OFF_ENTITY_POS       = 0x70;       // float[3]
constexpr uintptr_t OFF_ENTITY_ID        = 0x9c;       // uint32_t ECS entity ID

// Verified 1.0.2.1 read-only telemetry functions (prologues checked at startup)
constexpr uintptr_t RVA_PED_VEH_SEATED   = 0x04dd7510;
constexpr uintptr_t RVA_ECS_DYN_KIND52   = 0x050bb780;
constexpr uintptr_t RVA_ENTITY_GET_VEL   = 0x04e409c0;
constexpr uintptr_t RVA_VEHICLE_PARTS    = 0x050572a0;
constexpr uintptr_t RVA_VEH_TRANSMISSION = 0x05056860;
constexpr uintptr_t RVA_VEH_CONTROLS     = 0x04ec2d10;
constexpr uintptr_t RVA_VEH_GET_THROTTLE = 0x04ec2d60;
constexpr uintptr_t RVA_VEH_GET_BRAKE    = 0x04ec2f00;
constexpr uintptr_t RVA_VEH_IS_HANDBRAKE = 0x04fcf9d0;

struct alignas(16) Vec4f {
    float v[4];
};

using FnEntityToComp = uintptr_t (__stdcall*)(uint32_t);
using FnEntityGetVel = void      (__stdcall*)(uintptr_t, Vec4f*);
using FnCtrlF32      = float     (__stdcall*)(uintptr_t);
using FnCtrlBool     = uint8_t   (__stdcall*)(uintptr_t);

int decode_gear(int cur_idx, int rev_idx, int first_fwd, int top_fwd, int num_fwd, int& max_gear_out) {
    int mg = (first_fwd >= 0 && top_fwd >= first_fwd)
        ? std::clamp(top_fwd - first_fwd + 1, 1, 20)
        : std::clamp(num_fwd, 0, 20);
    max_gear_out = mg;
    if (rev_idx >= 0 && cur_idx == rev_idx) return -1;
    if (first_fwd >= 0 && cur_idx >= first_fwd) return std::clamp(cur_idx - first_fwd + 1, 1, 20);
    return 0;
}

char gear_to_char(int gear, float speed_mps) {
    if (gear < 0) return 'R';
    if (gear == 0) return (speed_mps < 0.35f) ? 'P' : 'N';
    if (gear <= 9) return static_cast<char>('0' + gear);
    return '9';
}

constexpr uint8_t SIG_1021[16] = {
    0x48, 0x83, 0xec, 0x28, 0x48, 0x8b, 0x05, 0x8d,
    0x54, 0xb4, 0x07, 0x48, 0x85, 0xc0, 0x74, 0x26
};

constexpr float PI = 3.14159265358979323846f;
constexpr float DEG2RAD = PI / 180.0f;

volatile bool g_running = true;
HMODULE g_module = nullptr;

template <typename T>
bool safe_read(uintptr_t addr, T& out) {
    if (addr < 0x10000) return false;
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(addr), &out, sizeof(T), &got) && got == sizeof(T);
}

bool safe_read_bytes(uintptr_t addr, void* out, size_t len) {
    if (addr < 0x10000) return false;
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(addr), out, len, &got) && got == len;
}

uintptr_t find_game_base() {
    MEMORY_BASIC_INFORMATION mbi{};
    uintptr_t addr = 0x10000;
    const uintptr_t max_addr = 0x7FFFFFFFFFFFULL;

    while (addr < max_addr && VirtualQuery(reinterpret_cast<LPCVOID>(addr), &mbi, sizeof(mbi)) == sizeof(mbi)) {
        uintptr_t region_base = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
        uintptr_t next = region_base + mbi.RegionSize;
        if (next <= addr) break;
        addr = next;

        if (mbi.State != MEM_COMMIT) continue;
        if (mbi.Protect == PAGE_NOACCESS || (mbi.Protect & PAGE_GUARD)) continue;

        uintptr_t alloc = reinterpret_cast<uintptr_t>(mbi.AllocationBase);
        if (alloc == region_base) {
            uint16_t mz = 0;
            if (safe_read(alloc, mz) && mz == 0x5A4D) {
                uint8_t sig[16]{};
                if (safe_read_bytes(alloc + OFF_SIG_CHECK, sig, sizeof(sig)) &&
                    std::memcmp(sig, SIG_1021, sizeof(sig)) == 0) {
                    return alloc;
                }
            }
        }
    }
    return 0;
}

bool is_in_play(uintptr_t base) {
    uint8_t fe = 1, up = 1, mp = 1, sp = 1;
    if (!safe_read(base + OFF_UI_FRONTEND, fe) || fe != 0) return false;
    if (!safe_read(base + OFF_USER_PAUSE, up)  || up != 0) return false;
    if (!safe_read(base + OFF_MENU_PAUSE, mp)  || mp != 0) return false;
    if (!safe_read(base + OFF_SYS_PAUSE, sp)   || sp != 0) return false;
    return true;
}

struct FindWinCtx {
    DWORD pid;
    HWND best;
    int best_area;
};

BOOL CALLBACK enum_game_windows(HWND hwnd, LPARAM lp) {
    auto* ctx = reinterpret_cast<FindWinCtx*>(lp);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != ctx->pid) return TRUE;
    if (!IsWindowVisible(hwnd)) return TRUE;

    wchar_t cls[64]{};
    GetClassNameW(hwnd, cls, 64);
    if (std::wcscmp(cls, L"ForzaSpeedoOverlayWnd") == 0) return TRUE;

    RECT r{};
    if (!GetClientRect(hwnd, &r)) return TRUE;
    int w = r.right - r.left;
    int h = r.bottom - r.top;
    if (w < 400 || h < 300) return TRUE;
    int area = w * h;
    if (area > ctx->best_area) {
        ctx->best_area = area;
        ctx->best = hwnd;
    }
    return TRUE;
}

HWND find_game_window() {
    FindWinCtx ctx{ GetCurrentProcessId(), nullptr, 0 };
    EnumWindows(enum_game_windows, reinterpret_cast<LPARAM>(&ctx));
    return ctx.best;
}

inline Color rgba_f(uint8_t r, uint8_t g, uint8_t b, float a) {
    int ia = static_cast<int>(std::clamp(a, 0.0f, 1.0f) * 255.0f + 0.5f);
    return Color(static_cast<BYTE>(ia), r, g, b);
}

// Draw an anti-aliased arc band (ring sector) between startDeg and endDeg (clockwise)
void draw_arc_band(Graphics& g, float cx, float cy, float r_in, float r_out,
                   float start_deg, float sweep_deg, const Color& col) {
    if (sweep_deg <= 0.1f) return;
    float mid_r = 0.5f * (r_in + r_out);
    float thick = r_out - r_in;
    Pen pen(col, thick);
    pen.SetStartCap(LineCapFlat);
    pen.SetEndCap(LineCapFlat);
    g.DrawArc(&pen, cx - mid_r, cy - mid_r, mid_r * 2.0f, mid_r * 2.0f, start_deg, sweep_deg);
}

// Draw outlined TrueType text using GraphicsPath (razor sharp, zero jaggedness)
void draw_outlined_text(Graphics& g, const FontFamily& fam, INT style, float em_size,
                        const wchar_t* text, float x, float y,
                        StringAlignment align_h, StringAlignment align_v,
                        const Color& fill_col, const Color& outline_col, float outline_w) {
    StringFormat fmt;
    fmt.SetAlignment(align_h);
    fmt.SetLineAlignment(align_v);
    fmt.SetFormatFlags(StringFormatFlagsNoWrap);

    GraphicsPath path;
    path.AddString(text, -1, &fam, style, em_size, PointF(x, y), &fmt);

    if (outline_w > 0.0f) {
        Pen pen(outline_col, outline_w * 2.0f);
        pen.SetLineJoin(LineJoinRound);
        g.DrawPath(&pen, &path);
    }
    SolidBrush brush(fill_col);
    g.FillPath(&brush, &path);
}

void draw_rounded_rect(Graphics& g, float x, float y, float w, float h, float r,
                       const Color& fill_col, const Color& stroke_col, float stroke_w) {
    GraphicsPath path;
    float d = r * 2.0f;
    path.AddArc(x, y, d, d, 180.0f, 90.0f);
    path.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
    path.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    path.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();

    SolidBrush fill(fill_col);
    g.FillPath(&fill, &path);
    if (stroke_w > 0.0f) {
        Pen pen(stroke_col, stroke_w);
        g.DrawPath(&pen, &path);
    }
}

void estimate_telemetry(float speed_mps, float fwd_mps, float accel_mps2,
                        char& gear_out, float& rpm_out, float& throttle_out, float& brake_out, bool& hb_out) {
    hb_out = false;
    if (speed_mps < 0.35f) {
        gear_out = 'P';
        rpm_out = 0.13f;
        throttle_out = 0.0f;
        brake_out = 0.0f;
        return;
    }
    if (fwd_mps < -0.5f) {
        gear_out = 'R';
        rpm_out = std::clamp(0.18f + (speed_mps / 18.0f) * 0.78f, 0.18f, 0.96f);
        throttle_out = (accel_mps2 > 0.2f) ? std::clamp(accel_mps2 / 6.0f, 0.0f, 1.0f) : 0.25f;
        brake_out = 0.0f;
        return;
    }
    // 6-speed shift curve (m/s)
    static const float TOPS[6] = { 12.5f, 23.5f, 35.5f, 48.5f, 63.5f, 86.0f };
    int g = 0;
    while (g < 5 && speed_mps > TOPS[g]) ++g;
    gear_out = static_cast<char>('1' + g);
    float lo = (g == 0) ? 0.0f : TOPS[g - 1] * 0.56f;
    float hi = TOPS[g];
    float frac = (speed_mps - lo) / std::max(1.0f, hi - lo);
    rpm_out = std::clamp(0.15f + frac * 0.79f, 0.15f, 0.97f);

    if (accel_mps2 > 0.3f) {
        throttle_out = std::clamp(accel_mps2 / 7.5f, 0.12f, 1.0f);
        brake_out = 0.0f;
    } else if (accel_mps2 < -1.2f) {
        throttle_out = 0.0f;
        brake_out = std::clamp((-accel_mps2 - 1.0f) / 10.0f, 0.15f, 1.0f);
        hb_out = (-accel_mps2 > 11.0f);
    } else {
        throttle_out = std::clamp(speed_mps / 45.0f * 0.35f, 0.0f, 0.35f);
        brake_out = 0.0f;
    }
}

void render_revi_speedo(HDC mem_dc, int w, int h, float scale,
                        float speed_disp, float rpm_frac, char gear_char,
                        float throttle, float brake, bool handbrake,
                        bool reversing, bool metric) {
    Graphics g(mem_dc);
    g.Clear(Color(0, 0, 0, 0));
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
    g.SetPixelOffsetMode(PixelOffsetModeHighQuality);
    g.ScaleTransform(scale, scale);

    // Choose crisp built-in Windows modern HUD font (Bahnschrift -> Segoe UI fallback)
    FontFamily fam_ui(L"Bahnschrift");
    FontFamily fam_fallback(L"Segoe UI");
    const FontFamily& fam = (fam_ui.GetLastStatus() == Ok) ? fam_ui : fam_fallback;

    // Exact ReVIctory GTA VI Vice City HUD palette
    const Color hud_outline     = rgba_f(16, 18, 24, 0.95f);
    const Color hud_medallion   = rgba_f(34, 36, 44, 0.92f);
    const Color hud_mint        = rgba_f(104, 240, 212, 1.0f);
    const Color hud_pastel_pink = rgba_f(245, 162, 194, 1.0f);
    const Color hud_hot_pink    = rgba_f(240, 68, 128, 1.0f);
    const Color hud_white       = rgba_f(250, 251, 253, 1.0f);
    const Color hud_white_dim   = rgba_f(220, 224, 234, 0.34f);
    const Color hud_muted       = rgba_f(198, 204, 216, 0.78f);

    // Exact ReVIctory geometry on 226 x 206 logical canvas
    const float cx = 102.0f;
    const float cy = 102.0f;
    const float r_outer    = 84.0f;
    const float r_band_in  = 73.0f;
    const float r_ticks_in = 69.0f;
    const float r_nums     = 57.5f;
    const float r_hub      = 23.0f;

    const float a_start = 130.0f; // bottom-left
    const float a_end   = 356.0f; // right (open bottom-right cutout for speed)
    const float a_span  = a_end - a_start; // 226 deg
    const float redline_frac = 0.84f;
    const float a_red = a_start + a_span * redline_frac;
    const float dial_frac = std::clamp(rpm_frac, 0.0f, 1.0f);
    const float a_cur = a_start + a_span * dial_frac;
    const bool redlining  = dial_frac >= 0.88f;
    const bool shift_warn = dial_frac >= 0.82f;

    // 1. Soft frameless dual-layer dark scrim behind dial (zero box borders)
    {
        SolidBrush scrim1(rgba_f(14, 16, 22, 0.28f));
        float r1 = r_outer + 8.0f;
        g.FillEllipse(&scrim1, cx - r1, cy - r1, r1 * 2.0f, r1 * 2.0f);

        SolidBrush scrim2(rgba_f(14, 16, 22, 0.38f));
        float r2 = r_outer - 2.0f;
        g.FillEllipse(&scrim2, cx - r2, cy - r2, r2 * 2.0f, r2 * 2.0f);
    }

    // 2. Tachometer arc track + Vice Hot Pink redline zone + live sweep fill
    draw_arc_band(g, cx, cy, r_band_in, r_outer, a_start, a_red - a_start, rgba_f(32, 34, 42, 0.76f));
    draw_arc_band(g, cx, cy, r_band_in, r_outer, a_red, a_end - a_red,
                  redlining ? hud_hot_pink : rgba_f(240, 68, 128, 0.58f));

    if (dial_frac > 0.005f) {
        float sweep_norm_end = std::min(a_cur, a_red);
        if (sweep_norm_end > a_start) {
            float a_mid = a_start + (a_red - a_start) * 0.65f;
            float seg1 = std::min(sweep_norm_end, a_mid);
            draw_arc_band(g, cx, cy, r_band_in + 1.0f, r_outer - 1.0f, a_start, seg1 - a_start,
                          rgba_f(232, 238, 244, 0.88f));
            if (sweep_norm_end > a_mid) {
                draw_arc_band(g, cx, cy, r_band_in + 1.0f, r_outer - 1.0f, a_mid, sweep_norm_end - a_mid, hud_mint);
            }
        }
        if (a_cur > a_red) {
            draw_arc_band(g, cx, cy, r_band_in + 1.0f, r_outer - 1.0f, a_red, a_cur - a_red, hud_hot_pink);
        }
    }

    // 3. Major & minor tick marks (0..8, 16 steps) + outlined RPM numbers
    for (int step = 0; step <= 16; ++step) {
        bool is_major = (step % 2 == 0);
        float frac = step / 16.0f;
        float ang = (a_start + a_span * frac) * DEG2RAD;
        float ca = std::cos(ang);
        float sa = std::sin(ang);
        bool in_red = frac >= redline_frac - 0.001f;
        bool lit = frac <= dial_frac + 0.005f;

        float t_in  = is_major ? r_ticks_in : (r_band_in - 1.0f);
        float t_out = r_outer;
        float t_w   = is_major ? 2.0f : 1.1f;
        Color t_col = in_red ? hud_hot_pink : (lit ? hud_white : rgba_f(200, 206, 218, 0.55f));
        Pen tick_pen(t_col, t_w);
        g.DrawLine(&tick_pen, cx + ca * t_in, cy + sa * t_in, cx + ca * t_out, cy + sa * t_out);

        if (is_major) {
            wchar_t num_buf[4];
            std::swprintf(num_buf, 4, L"%d", step / 2);
            Color num_col = in_red ? hud_hot_pink : (lit ? hud_white : hud_muted);
            draw_outlined_text(g, fam, FontStyleBold, 11.5f, num_buf,
                               cx + ca * r_nums, cy + sa * r_nums,
                               StringAlignmentCenter, StringAlignmentCenter,
                               num_col, rgba_f(12, 14, 18, 0.85f), 1.0f);
        }
    }

    // 4. Tapered glowing RPM needle with dark drop shadow
    {
        float ang = a_cur * DEG2RAD;
        float ca = std::cos(ang);
        float sa = std::sin(ang);
        float nx = -sa;
        float ny = ca;
        float r_base = r_hub + 2.0f;
        float r_tip  = r_outer + 2.5f;
        float w_base = 2.4f;
        float w_tip  = 0.7f;

        auto draw_needle = [&](float dx, float dy, float inf, const Color& col) {
            float wb = w_base + inf;
            float wt = w_tip + inf * 0.5f;
            PointF pts[4] = {
                PointF(cx + ca * r_base + nx * wb + dx, cy + sa * r_base + ny * wb + dy),
                PointF(cx + ca * r_tip  + nx * wt + dx, cy + sa * r_tip  + ny * wt + dy),
                PointF(cx + ca * r_tip  - nx * wt + dx, cy + sa * r_tip  - ny * wt + dy),
                PointF(cx + ca * r_base - nx * wb + dx, cy + sa * r_base - ny * wb + dy),
            };
            SolidBrush b(col);
            g.FillPolygon(&b, pts, 4);
        };
        draw_needle(0.0f, 1.5f, 0.9f, rgba_f(10, 12, 16, 0.85f));
        draw_needle(0.0f, 0.0f, 0.0f, redlining ? hud_pastel_pink : hud_white);
    }

    // 5. Curved Throttle (right, Vice Mint) & Brake (left, Vice Hot Pink) micro-arcs
    {
        float r_ped = r_hub + 5.5f;
        Pen trk_pen(rgba_f(34, 36, 44, 0.55f), 2.5f);
        g.DrawArc(&trk_pen, cx - r_ped, cy - r_ped, r_ped * 2.0f, r_ped * 2.0f, -58.0f, 116.0f);
        g.DrawArc(&trk_pen, cx - r_ped, cy - r_ped, r_ped * 2.0f, r_ped * 2.0f, 122.0f, 116.0f);

        if (throttle > 0.01f) {
            float sw = 116.0f * std::clamp(throttle, 0.0f, 1.0f);
            Pen t_pen(hud_mint, 2.8f);
            g.DrawArc(&t_pen, cx - r_ped, cy - r_ped, r_ped * 2.0f, r_ped * 2.0f, 58.0f - sw, sw);
        }
        if (brake > 0.01f) {
            float sw = 116.0f * std::clamp(brake, 0.0f, 1.0f);
            Pen b_pen(hud_hot_pink, 2.8f);
            g.DrawArc(&b_pen, cx - r_ped, cy - r_ped, r_ped * 2.0f, r_ped * 2.0f, 122.0f, sw);
        }
    }

    // 6. Center Circular Gear Medallion
    {
        Color ring_col = (reversing || redlining) ? hud_hot_pink : (shift_warn ? hud_pastel_pink : hud_mint);
        SolidBrush halo(rgba_f(14, 16, 22, 0.85f));
        float rh = r_hub + 2.5f;
        g.FillEllipse(&halo, cx - rh, cy - rh, rh * 2.0f, rh * 2.0f);

        SolidBrush disc(hud_medallion);
        g.FillEllipse(&disc, cx - r_hub, cy - r_hub, r_hub * 2.0f, r_hub * 2.0f);

        Pen out_p(hud_outline, 2.0f);
        g.DrawEllipse(&out_p, cx - r_hub, cy - r_hub, r_hub * 2.0f, r_hub * 2.0f);

        Pen in_p(ring_col, 2.0f);
        float ri = r_hub - 4.0f;
        g.DrawEllipse(&in_p, cx - ri, cy - ri, ri * 2.0f, ri * 2.0f);

        wchar_t gbuf[2] = { static_cast<wchar_t>(gear_char), 0 };
        Color g_col = (gear_char == 'P' || gear_char == 'N') ? hud_muted : ring_col;
        draw_outlined_text(g, fam, FontStyleBold, 21.0f, gbuf, cx, cy + 0.5f,
                           StringAlignmentCenter, StringAlignmentCenter, g_col, hud_outline, 1.2f);
    }

    // 7. Compact HB & BRK pill badges on the left side of the dial
    auto draw_badge = [&](float bx, float by, const wchar_t* label, bool active, const Color& active_col) {
        float bw = 24.0f, bh = 12.5f;
        Color fill = active
            ? Color(static_cast<BYTE>(75), active_col.GetR(), active_col.GetG(), active_col.GetB())
            : rgba_f(22, 24, 30, 0.52f);
        Color stroke = active ? active_col : rgba_f(160, 168, 182, 0.32f);
        Color tcol   = active ? active_col : rgba_f(168, 176, 190, 0.42f);
        draw_rounded_rect(g, bx - bw * 0.5f, by - bh * 0.5f, bw, bh, 3.0f, fill, stroke, 1.0f);
        draw_outlined_text(g, fam, FontStyleBold, 7.8f, label, bx, by + 0.3f,
                           StringAlignmentCenter, StringAlignmentCenter, tcol, Color(0, 0, 0, 0), 0.0f);
    };
    draw_badge(cx - 42.5f, cy - 7.5f, L"HB",  handbrake, hud_hot_pink);
    draw_badge(cx - 42.5f, cy + 8.5f, L"BRK", brake > 0.08f, hud_pastel_pink);

    // 8. Big Bold 3-digit Fixed-Width Digital Speed Readout in bottom-right cutout
    const float canvas_w = 226.0f;
    const wchar_t* unit_str = reversing ? (metric ? L"REV · KM/H" : L"REV · MPH") : (metric ? L"KM/H" : L"MPH");
    draw_outlined_text(g, fam, FontStyleBold, 11.5f, unit_str,
                       canvas_w - 10.0f, cy + 12.0f,
                       StringAlignmentFar, StringAlignmentCenter,
                       reversing ? hud_hot_pink : hud_muted, hud_outline, 1.0f);

    int spd_int = static_cast<int>(std::round(std::clamp(speed_disp, 0.0f, 999.0f)));
    int d[3] = { (spd_int / 100) % 10, (spd_int / 10) % 10, spd_int % 10 };
    bool active_d[3] = { spd_int >= 100, spd_int >= 10, true };
    const float digit_step = 28.0f;
    const float base_x = canvas_w - 22.0f;
    const float speed_y = cy + 49.0f;
    for (int i = 0; i < 3; ++i) {
        float x = base_x - (2 - i) * digit_step;
        wchar_t dbuf[2] = { static_cast<wchar_t>(L'0' + d[i]), 0 };
        Color col = active_d[i] ? hud_white : hud_white_dim;
        Color out = active_d[i] ? hud_outline : rgba_f(14, 16, 22, 0.42f);
        draw_outlined_text(g, fam, FontStyleBold, 44.0f, dbuf, x, speed_y,
                           StringAlignmentCenter, StringAlignmentCenter, col, out, 1.9f);
    }

    (void)w;
    (void)h;
}

LRESULT CALLBACK overlay_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    return DefWindowProcW(hwnd, msg, wp, lp);
}

DWORD WINAPI speedo_thread(LPVOID) {
    uintptr_t game_base = 0;
    for (int i = 0; i < 120 && g_running && game_base == 0; ++i) {
        game_base = find_game_base();
        if (game_base == 0) Sleep(500);
    }
    if (!g_running || game_base == 0) return 0;

    GdiplusStartupInput gdip_in;
    ULONG_PTR gdip_token = 0;
    if (GdiplusStartup(&gdip_token, &gdip_in, nullptr) != Ok) return 0;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = overlay_wnd_proc;
    wc.hInstance = g_module;
    wc.lpszClassName = L"ForzaSpeedoOverlayWnd";
    RegisterClassExW(&wc);

    int cur_w = 226, cur_h = 206;
    HWND overlay = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
        L"ForzaSpeedoOverlayWnd", L"",
        WS_POPUP, 0, 0, cur_w, cur_h,
        nullptr, nullptr, g_module, nullptr);
    if (!overlay) {
        GdiplusShutdown(gdip_token);
        return 0;
    }

    HDC screen_dc = GetDC(nullptr);
    HDC mem_dc = CreateCompatibleDC(screen_dc);
    HBITMAP dib = nullptr;

    auto recreate_dib = [&](int w, int h) {
        if (dib) { DeleteObject(dib); dib = nullptr; }
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = w;
        bmi.bmiHeader.biHeight = -h;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        dib = CreateDIBSection(mem_dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (dib) SelectObject(mem_dc, dib);
        cur_w = w;
        cur_h = h;
    };
    recreate_dib(cur_w, cur_h);

    bool enabled = true;
    bool metric = true;
    bool f7_was_down = false;
    bool visible = false;

    // Verify key telemetry function prologues once before enabling direct engine telemetry
    auto check_sig = [&](uintptr_t rva, const uint8_t* expect, size_t n) -> bool {
        uint8_t buf[16]{};
        return safe_read_bytes(game_base + rva, buf, n) && std::memcmp(buf, expect, n) == 0;
    };
    const uint8_t sig_trans[16] = { 0x89,0xc8,0x25,0x00,0x00,0x3e,0x00,0x3d,0x00,0x00,0x04,0x00,0x75,0x3a,0x81,0xe1 };
    const uint8_t sig_thr[16]   = { 0x48,0x83,0xec,0x28,0x48,0x8d,0x54,0x24,0x20,0x49,0xb8,0x00,0x00,0x00,0x00,0xdc };
    const uint8_t sig_brk[16]   = { 0x48,0x83,0xec,0x28,0x48,0x8d,0x54,0x24,0x20,0x49,0xb8,0x00,0x00,0x00,0x00,0x3c };
    const uint8_t sig_hb[16]    = { 0x56,0x48,0x83,0xec,0x30,0x48,0x8d,0x74,0x24,0x28,0x49,0xb8,0x00,0x00,0x00,0x00 };
    const bool has_real_telem =
        check_sig(RVA_VEH_TRANSMISSION, sig_trans, 16) &&
        check_sig(RVA_VEH_GET_THROTTLE, sig_thr, 16) &&
        check_sig(RVA_VEH_GET_BRAKE,    sig_brk, 16) &&
        check_sig(RVA_VEH_IS_HANDBRAKE, sig_hb, 16);

    auto fn_ped_veh_seated = reinterpret_cast<FnEntityToComp>(game_base + RVA_PED_VEH_SEATED);
    auto fn_ecs_dyn52      = reinterpret_cast<FnEntityToComp>(game_base + RVA_ECS_DYN_KIND52);
    auto fn_entity_get_vel = reinterpret_cast<FnEntityGetVel>(game_base + RVA_ENTITY_GET_VEL);
    auto fn_veh_parts      = reinterpret_cast<FnEntityToComp>(game_base + RVA_VEHICLE_PARTS);
    auto fn_veh_trans      = reinterpret_cast<FnEntityToComp>(game_base + RVA_VEH_TRANSMISSION);
    auto fn_veh_controls   = reinterpret_cast<FnEntityToComp>(game_base + RVA_VEH_CONTROLS);
    auto fn_get_throttle   = reinterpret_cast<FnCtrlF32>(game_base + RVA_VEH_GET_THROTTLE);
    auto fn_get_brake      = reinterpret_cast<FnCtrlF32>(game_base + RVA_VEH_GET_BRAKE);
    auto fn_is_handbrake   = reinterpret_cast<FnCtrlBool>(game_base + RVA_VEH_IS_HANDBRAKE);

    LARGE_INTEGER freq{}, start_qpc{};
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&start_qpc);
    auto now_sec = [&]() -> double {
        LARGE_INTEGER cur{};
        QueryPerformanceCounter(&cur);
        return static_cast<double>(cur.QuadPart - start_qpc.QuadPart) / static_cast<double>(freq.QuadPart);
    };

    float smooth_speed = 0.0f;
    float smooth_fwd = 0.0f;
    float smooth_rpm = 0.13f;
    float live_throttle = 0.0f;
    float live_brake = 0.0f;
    bool  live_hb = false;
    char  live_gear = 'P';
    bool  live_has_gear = false;
    bool  live_has_rpm = false;
    bool  live_has_ctrl = false;
    double last_render_t = now_sec();

    while (g_running) {
        MSG msg;
        while (PeekMessageW(&msg, overlay, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        bool f7_down = (GetAsyncKeyState(VK_F7) & 0x8000) != 0;
        if (f7_down && !f7_was_down) {
            if (GetAsyncKeyState(VK_CONTROL) & 0x8000) {
                enabled = !enabled;
            } else {
                metric = !metric;
            }
        }
        f7_was_down = f7_down;

        double t = now_sec();
        HWND game_hwnd = find_game_window();
        bool focused = (game_hwnd != nullptr) && (GetForegroundWindow() == game_hwnd);
        bool in_play = enabled && focused && is_in_play(game_base);

        bool show_now = false;
        uintptr_t ped = 0, veh = 0;
        if (in_play && safe_read(game_base + OFF_PLAYER_PED, ped) && ped != 0) {
            uint32_t ped_id = 0, veh_id = 0;
            if (has_real_telem && safe_read(ped + OFF_ENTITY_ID, ped_id) && ped_id != 0) {
                veh = fn_ped_veh_seated(ped_id);
            }
            if (veh != 0 && safe_read(veh + OFF_ENTITY_ID, veh_id) && veh_id != 0) {
                uint8_t etype = 0;
                float vfwd[3]{};
                if (safe_read(veh + OFF_ENTITY_TYPE, etype) && etype == 2 &&
                    safe_read(veh + OFF_ENTITY_FWD, vfwd)) {
                    show_now = true;
                    float render_dt = std::clamp(static_cast<float>(t - last_render_t), 0.004f, 0.15f);
                    last_render_t = t;

                    // 1. Real 3D linear velocity from physics component (zero lag, zero jitter)
                    float speed_mps = 0.0f;
                    float fwd_mps = 0.0f;
                    uintptr_t dyn52 = fn_ecs_dyn52(veh_id);
                    if (dyn52 != 0) {
                        Vec4f vel{};
                        fn_entity_get_vel(dyn52, &vel);
                        float vx = std::isfinite(vel.v[0]) ? vel.v[0] : 0.0f;
                        float vy = std::isfinite(vel.v[1]) ? vel.v[1] : 0.0f;
                        float vz = std::isfinite(vel.v[2]) ? vel.v[2] : 0.0f;
                        speed_mps = std::sqrt(vx * vx + vy * vy + vz * vz);
                        fwd_mps = vx * vfwd[0] + vy * vfwd[1] + vz * vfwd[2];
                    }
                    // Light 45ms smoothing for crisp, jitter-free numerals that match in-car dash
                    float spd_alpha = 1.0f - std::exp(-render_dt * 22.0f);
                    smooth_speed += (speed_mps - smooth_speed) * spd_alpha;
                    smooth_fwd   += (fwd_mps   - smooth_fwd)   * spd_alpha;
                    if (smooth_speed < 0.08f && speed_mps < 0.08f) smooth_speed = 0.0f;

                    // 2. Real Engine RPM (cur_rad / max_rad)
                    live_has_rpm = false;
                    float target_rpm = 0.13f;
                    uintptr_t parts = fn_veh_parts(veh_id);
                    if (parts != 0) {
                        uint32_t eng_count = 0;
                        uintptr_t eng_ptr = 0;
                        if (safe_read(parts + 0xec, eng_count) && eng_count > 0 &&
                            safe_read(parts + 0xf0, eng_ptr) && eng_ptr != 0) {
                            uintptr_t best_eng = eng_ptr;
                            float best_rad = -1.0f;
                            uint32_t lim = std::min<uint32_t>(eng_count, 4u);
                            for (uint32_t i = 0; i < lim; ++i) {
                                uintptr_t eng = eng_ptr + static_cast<uintptr_t>(i) * 0x120;
                                float cur = 0.0f;
                                if (safe_read(eng + 0x34, cur) && std::isfinite(cur) && cur > best_rad) {
                                    best_rad = cur;
                                    best_eng = eng;
                                }
                            }
                            float cur_rad = 0.0f, max_rad = 0.0f;
                            if (safe_read(best_eng + 0x34, cur_rad) && safe_read(best_eng + 0x70, max_rad) &&
                                std::isfinite(cur_rad) && std::isfinite(max_rad) && max_rad > 10.0f) {
                                live_has_rpm = true;
                                target_rpm = std::clamp(cur_rad / max_rad, 0.0f, 1.0f);
                            }
                        }
                    }

                    // 3. Real Transmission Gear (R / N / P / 1..N)
                    live_has_gear = false;
                    uintptr_t trans = fn_veh_trans(veh_id);
                    if (trans != 0) {
                        int32_t cur_idx = 0, num_fwd = 0, top_fwd = 0, rev_idx = -1, first_fwd = 1;
                        if (safe_read(trans + 0xd4, cur_idx) &&
                            safe_read(trans + 0xe4, num_fwd) &&
                            safe_read(trans + 0xe8, top_fwd) &&
                            safe_read(trans + 0xf4, rev_idx) &&
                            safe_read(trans + 0xf8, first_fwd)) {
                            int max_g = 0;
                            int g = decode_gear(cur_idx, rev_idx, first_fwd, top_fwd, num_fwd, max_g);
                            if (max_g > 0 || rev_idx >= 0) {
                                live_has_gear = true;
                                live_gear = gear_to_char(g, smooth_speed);
                            }
                        }
                    }

                    // 4. Real Controls (Throttle, Brake, Handbrake)
                    live_has_ctrl = false;
                    uintptr_t ctrl = fn_veh_controls(veh_id);
                    if (ctrl != 0) {
                        float rt = fn_get_throttle(ctrl);
                        float rb = fn_get_brake(ctrl);
                        uint8_t rhb = fn_is_handbrake(ctrl);
                        live_throttle = std::isfinite(rt) ? std::clamp(std::fabs(rt), 0.0f, 1.0f) : 0.0f;
                        live_brake    = std::isfinite(rb) ? std::clamp(std::fabs(rb), 0.0f, 1.0f) : 0.0f;
                        live_hb       = (rhb != 0);
                        live_has_ctrl = true;
                    }

                    // Fallback only for vehicles without transmission/engine (e.g., bicycles)
                    if (!live_has_gear || !live_has_rpm || !live_has_ctrl) {
                        char fg = 'P';
                        float frpm = 0.13f, fthr = 0.0f, fbrk = 0.0f;
                        bool fhb = false;
                        estimate_telemetry(smooth_speed, smooth_fwd, 0.0f, fg, frpm, fthr, fbrk, fhb);
                        if (!live_has_gear) live_gear = fg;
                        if (!live_has_rpm)  target_rpm = frpm;
                        if (!live_has_ctrl) { live_throttle = fthr; live_brake = fbrk; live_hb = fhb; }
                    }

                    float rpm_alpha = 1.0f - std::exp(-render_dt * 18.0f);
                    smooth_rpm += (target_rpm - smooth_rpm) * rpm_alpha;
                }
            }
        }

        if (!show_now) {
            smooth_speed = 0.0f;
            smooth_fwd = 0.0f;
            smooth_rpm = 0.13f;
            live_throttle = 0.0f;
            live_brake = 0.0f;
            live_hb = false;
            live_gear = 'P';
            if (visible) {
                ShowWindow(overlay, SW_HIDE);
                visible = false;
            }
            Sleep(50);
            continue;
        }

        RECT rc{};
        if (GetClientRect(game_hwnd, &rc)) {
            POINT tl{ rc.left, rc.top };
            POINT br{ rc.right, rc.bottom };
            ClientToScreen(game_hwnd, &tl);
            ClientToScreen(game_hwnd, &br);
            int gh = br.y - tl.y;

            float scale = std::clamp(gh / 1080.0f, 0.75f, 2.0f);
            int want_w = static_cast<int>(std::ceil(226.0f * scale));
            int want_h = static_cast<int>(std::ceil(206.0f * scale));
            if (std::abs(want_w - cur_w) > 2 || std::abs(want_h - cur_h) > 2) {
                recreate_dib(want_w, want_h);
            }

            if (dib) {
                bool rev = (live_gear == 'R');
                float disp = metric ? (smooth_speed * 3.6f) : (smooth_speed * 2.2369363f);
                render_revi_speedo(mem_dc, cur_w, cur_h, scale, disp, smooth_rpm, live_gear,
                                   live_throttle, live_brake, live_hb, rev, metric);

                int mx = static_cast<int>(28.0f * scale);
                int my = static_cast<int>(24.0f * scale);
                POINT dst_pt{ br.x - cur_w - mx, br.y - cur_h - my };
                SIZE wnd_sz{ cur_w, cur_h };
                POINT src_pt{ 0, 0 };
                BLENDFUNCTION bf{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };

                if (!visible) {
                    ShowWindow(overlay, SW_SHOWNOACTIVATE);
                    visible = true;
                }
                UpdateLayeredWindow(overlay, screen_dc, &dst_pt, &wnd_sz, mem_dc, &src_pt, 0, &bf, ULW_ALPHA);
            }
        }

        Sleep(16);
    }

    if (dib) DeleteObject(dib);
    DeleteDC(mem_dc);
    ReleaseDC(nullptr, screen_dc);
    DestroyWindow(overlay);
    GdiplusShutdown(gdip_token);
    return 0;
}

} // namespace

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = hinst;
        DisableThreadLibraryCalls(hinst);
        HANDLE h = CreateThread(nullptr, 0, speedo_thread, nullptr, 0, nullptr);
        if (h) CloseHandle(h);
    } else if (reason == DLL_PROCESS_DETACH) {
        g_running = false;
    }
    return TRUE;
}
