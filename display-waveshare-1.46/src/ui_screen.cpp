#include "ui_screen.h"
#include "display_driver.h"
#include "portafilter_icon.h"
#include "sound_fx.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

// =============================================================================
// SmartBrew Simplified Round UI — Waveshare 1.46" Round (412x412)
//
// Navigation (no swipes):
//   SCR_MAIN     — Full-screen brew button showing active profile.
//                  Quick 1-tap starts brew (emerald) or stops brew (crimson).
//                  Hold 0.65 s when idle (silent first 300 ms, white outer
//                  ring sweep 300 -> 650 ms) opens SCR_MENU.
//   SCR_MENU     — Borderless wheel picker (Profile, Flush, Tare, System)
//                    PROFILE -> SCR_PROFILES (wheel picker -> SCR_MAIN)
//                    FLUSH   -> SCR_FLUSH    (1-tap Start / full-circle Stop)
//                    TARE    -> SCR_TARE     (live weight + 1-tap Tare Scale)
//                    SYSTEM  -> SCR_SYSTEM   (wheel picker + live action pill)
//   SCR_SYSTEM   — Find Controller (host_modal), Wi-Fi Setup / Reset (SCR_WIFI),
//                  Brightness, Sound, Screen Rotation, Simulation.
//   SCR_WIFI     — Current SSID status, 1-tap Setup Portal, two-tap Reset Wi-Fi.
// =============================================================================

// Palette
static constexpr uint32_t kColBg          = 0x07090e;
static constexpr uint32_t kColSurface     = 0x0d131f;
static constexpr uint32_t kColSurfaceAlt  = 0x111827;
static constexpr uint32_t kColBorderLight = 0x334155;
static constexpr uint32_t kColDim         = 0x94a3b8;
static constexpr uint32_t kColMuted       = 0x64748b;
static constexpr uint32_t kColSubtle      = 0xcbd5e1;
static constexpr uint32_t kColCyan        = 0x00f0ff;
static constexpr uint32_t kColCyanDark    = 0x0e7490;
static constexpr uint32_t kColCyanDeep    = 0x155e75;
static constexpr uint32_t kColCyanPale    = 0xa5f3fc;
static constexpr uint32_t kColEmerald     = 0x059669;
static constexpr uint32_t kColEmeraldDark = 0x047857;
static constexpr uint32_t kColEmeraldHi   = 0x34d399;
static constexpr uint32_t kColEmeraldSoft = 0xa7f3d0;
static constexpr uint32_t kColEmeraldPale = 0xd1fae5;
static constexpr uint32_t kColRose        = 0xf43f5e;
static constexpr uint32_t kColCrimson     = 0xbe123c;
static constexpr uint32_t kColCrimsonDark = 0x9f1239;
static constexpr uint32_t kColRoseHi      = 0xfb7185;
static constexpr uint32_t kColRoseSoft    = 0xfda4af;
static constexpr uint32_t kColRosePale    = 0xfecdd3;
static constexpr uint32_t kColAmber       = 0xf59e0b;
static constexpr uint32_t kColGold        = 0xfde047;
static constexpr uint32_t kColSky         = 0x38bdf8;
static constexpr uint32_t kColSkyDark     = 0x0284c7;
static constexpr uint32_t kColSkyDeep     = 0x0369a1;
static constexpr uint32_t kColSkyPale     = 0xbae6fd;
static constexpr uint32_t kColPurpleDark  = 0x7e22ce;
static constexpr uint32_t kColPurpleDeep  = 0x6b21a8;
static constexpr uint32_t kColPurpleLight = 0xc084fc;
static constexpr uint32_t kColPurplePale  = 0xe9d5ff;
static constexpr uint32_t kColIndigo      = 0x4f46e5;
static constexpr uint32_t kColIndigoDark  = 0x4338ca;
static constexpr uint32_t kColIndigoLight = 0x818cf8;
static constexpr uint32_t kColIndigoPale  = 0xe0e7ff;

static constexpr lv_coord_t kHeroDia           = 394;
static constexpr lv_coord_t kHeroOffset        = (SCREEN_WIDTH - kHeroDia) / 2; // 9 px
static constexpr float      kFlushDurationS    = 5.0f;
static constexpr uint32_t   kMenuHoldDelayMs   = 300;
static constexpr uint32_t   kMenuHoldTriggerMs = 650;
static constexpr lv_coord_t kTapDriftMaxPx     = 32;
static constexpr uint32_t   kResetArmTimeoutMs = 5000;
static constexpr lv_coord_t kWheelDragPx       = 18;
static constexpr lv_coord_t kWheelCenterHalfH  = 44;

enum UiScreen : uint8_t {
    SCR_MAIN     = 0,
    SCR_MENU     = 1,
    SCR_PROFILES = 2,
    SCR_FLUSH    = 3,
    SCR_TARE     = 4,
    SCR_SYSTEM   = 5,
    SCR_WIFI     = 6
};

// -----------------------------------------------------------------------------
// Fixed Top-Layer Overlays
// -----------------------------------------------------------------------------
static lv_obj_t* arc_progress       = nullptr;
static lv_obj_t* status_pill        = nullptr;
static lv_obj_t* img_mcu            = nullptr;
static lv_obj_t* dot_scale          = nullptr;
static lv_obj_t* lbl_scale_status   = nullptr;
static lv_obj_t* lbl_sim_badge      = nullptr;

// -----------------------------------------------------------------------------
// Screen Containers
// -----------------------------------------------------------------------------
static lv_obj_t* scr_main           = nullptr;
static lv_obj_t* scr_menu           = nullptr;
static lv_obj_t* scr_profiles       = nullptr;
static lv_obj_t* scr_flush          = nullptr;
static lv_obj_t* scr_tare           = nullptr;
static lv_obj_t* scr_system         = nullptr;
static lv_obj_t* scr_wifi           = nullptr;

// SCR_MAIN handles
static lv_obj_t* btn_brew           = nullptr;
static lv_obj_t* brew_idle_box      = nullptr;
static lv_obj_t* lbl_prof_name      = nullptr;
static lv_obj_t* lbl_brew_idle_sub  = nullptr;

static lv_obj_t* brew_live_box      = nullptr;
static lv_obj_t* lbl_brew_prof      = nullptr;
static lv_obj_t* lbl_brew_time      = nullptr;
static lv_obj_t* lbl_brew_wt        = nullptr;
static lv_obj_t* lbl_brew_tgt       = nullptr;
static lv_obj_t* lbl_brew_pres      = nullptr;

// SCR_MENU handles
static lv_obj_t* lbl_menu_header    = nullptr;
static lv_obj_t* menu_roller        = nullptr;
static lv_obj_t* lbl_menu_detail    = nullptr;
static lv_obj_t* btn_menu_act       = nullptr;
static lv_obj_t* lbl_menu_act       = nullptr;

// SCR_PROFILES handles
static lv_obj_t* lbl_prof_header    = nullptr;
static lv_obj_t* prof_roller        = nullptr;
static lv_obj_t* lbl_prof_empty     = nullptr;
static lv_obj_t* lbl_prof_hint      = nullptr;
static lv_obj_t* btn_prof_select    = nullptr;

// SCR_FLUSH handles
static lv_obj_t* flush_card         = nullptr;
static lv_obj_t* flush_idle_box     = nullptr;
static lv_obj_t* flush_live_btn     = nullptr;
static lv_obj_t* lbl_flush_timer    = nullptr;

// SCR_TARE handles
static lv_obj_t* lbl_tare_wt        = nullptr;
static lv_obj_t* lbl_tare_btn       = nullptr;

// SCR_SYSTEM handles
static lv_obj_t* lbl_sys_header     = nullptr;
static lv_obj_t* sys_roller         = nullptr;
static lv_obj_t* lbl_sys_detail     = nullptr;
static lv_obj_t* btn_sys_act        = nullptr;
static lv_obj_t* lbl_sys_act        = nullptr;

// SCR_WIFI handles
static lv_obj_t* lbl_wifi_status    = nullptr;
static lv_obj_t* btn_wifi_reset     = nullptr;
static lv_obj_t* lbl_wifi_reset     = nullptr;

// Modals
static lv_obj_t* host_modal         = nullptr;
static lv_obj_t* lbl_host_status    = nullptr;
static lv_obj_t* host_list          = nullptr;
static lv_obj_t* btn_host_scan      = nullptr;
static lv_obj_t* lbl_host_scan      = nullptr;
static ControllerScanState s_scan_cache;

static lv_obj_t* portal_modal       = nullptr;
static lv_obj_t* lbl_portal_ssid    = nullptr;

// -----------------------------------------------------------------------------
// Internal State
// -----------------------------------------------------------------------------
static UiScreen s_screen                 = SCR_MAIN;

// Main screen 1-tap vs hold-for-menu state
static bool       s_brew_press_active    = false;
static bool       s_brew_press_was_brew  = false;
static bool       s_brew_press_drifted   = false;
static bool       s_menu_hold_visual     = false;
static bool       s_menu_hold_fired      = false;
static uint32_t   s_brew_press_start_ms  = 0;
static lv_point_t s_brew_press_start_pt  = {0, 0};

// Brew / flush / tare / wifi reset state
static bool     is_brewing_active        = false;
static bool     is_flushing_active       = false;
static bool     s_mcu_flush_seen         = false;
static uint32_t s_local_stop_pending_ms  = 0;
static uint32_t s_flush_start_ms         = 0;
static uint32_t s_tare_flash_until_ms    = 0;
static bool     s_tare_showing_flash     = false;
static bool     s_reset_wifi_armed       = false;
static uint32_t s_reset_wifi_armed_ms    = 0;

// Shot hold & smoothing
static bool     s_hold_shot_weight       = false;
static float    s_held_weight            = 0.0f;
static bool     s_hold_shot_time         = false;
static float    s_held_time              = 0.0f;
static float    s_smooth_wt              = 0.0f;
static float    s_smooth_p               = 0.0f;
static float    s_max_shot_weight        = 0.0f;
static float    s_max_shot_time_observed = 0.0f;

// Wheel picker tap-vs-spin tracker
static uint16_t   s_wheel_press_idx      = 0;
static lv_point_t s_wheel_press_pt       = {0, 0};
static bool       s_wheel_dragged        = false;
static int        s_menu_wheel_idx       = 0;
static int        s_prof_wheel_idx       = 0;
static int        s_sys_wheel_idx        = 0;

// Shared UI telemetry snapshot (Core 1 only — keeps ~2.2 KB struct off LVGL call stack)
static TelemetryData s_ui_snap;

// Render diff caches
static float    s_last_disp_wt           = -999.0f;
static float    s_last_disp_p            = -999.0f;
static int      s_last_arc_val           = -1;
static uint32_t s_last_arc_color         = 0;
static bool     s_last_mcu_conn          = false;
static bool     s_last_mcu_init          = false;
static bool     s_last_scale_conn        = false;
static bool     s_last_scale_init        = false;
static bool     s_last_sim_badge         = false;
static bool     s_last_portal_mode       = false;
static char     s_last_profile_id[40]    = "";
static char     s_last_profile_name[48]  = "";
static int      s_last_prof_idx          = -1;
static int      s_last_prof_total        = -1;
static char     s_last_time_text[16]     = "";
static char     s_last_idle_sub[40]      = "";
static char     s_last_tgt_text[20]      = "";
static uint32_t s_last_wt_color          = 0;
static char     s_last_tare_wt[24]       = "";
static uint32_t s_last_tare_wt_color     = 0;
static int      s_last_menu_key          = -1;
static char     s_last_flush_timer[16]   = "";
static int      s_last_sys_key           = -1;
static int      s_last_wifi_key          = -1;
static uint32_t s_last_prof_sig          = 0;
static int      s_last_prof_meta_key     = -1;

// -----------------------------------------------------------------------------
// Forward Declarations
// -----------------------------------------------------------------------------
static void showScreen(UiScreen next);
static void refreshMenuWheelMeta(const TelemetryData& snap, bool force = false);
static void rebuildProfileWheel(const TelemetryData& snap, bool resetToActive);
static void refreshProfileWheelMeta(const TelemetryData& snap, bool force = false);
static void refreshSystemWheelMeta(const TelemetryData& snap, bool force = false);
static void refreshWifiScreen(const TelemetryData& snap, bool force = false);

// -----------------------------------------------------------------------------
// Helpers
// -----------------------------------------------------------------------------
static const char* safeProfileName(const TelemetryData& data, int idx) {
    if (idx >= 0 && idx < data.total_profiles) {
        const char* pName = data.profile_names[idx];
        if (pName && pName[0] != '\0' && strcasecmp(pName, "Profile") != 0) {
            return pName;
        }
        const char* pId = data.profile_ids[idx];
        if (pId && pId[0] != '\0' && strcasecmp(pId, "Profile") != 0) {
            return pId;
        }
    }
    if (data.active_profile[0] != '\0' && strcasecmp(data.active_profile, "Profile") != 0) {
        return data.active_profile;
    }
    return "Classic 9-Bar";
}

static bool portalModalVisible() {
    return portal_modal && !lv_obj_has_flag(portal_modal, LV_OBJ_FLAG_HIDDEN);
}

static void formatTargetWeight(char* buf, size_t len, float targetWt) {
    if (std::abs(targetWt - std::round(targetWt)) < 0.05f) {
        snprintf(buf, len, "%.0fg", targetWt);
    } else {
        snprintf(buf, len, "%.1fg", targetWt);
    }
}

static void formatWheelLabel(char* dst, size_t dstSize, const char* src, lv_coord_t maxPx) {
    if (!dst || dstSize == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }

    size_t len = 0;
    for (const char* p = src; *p && len + 1 < dstSize; ++p) {
        char c = (*p == '\n' || *p == '\r') ? ' ' : *p;
        dst[len++] = c;
    }
    dst[len] = '\0';

    if (lv_txt_get_width(dst, (uint32_t)len, &lv_font_montserrat_36, 0, LV_TEXT_FLAG_NONE) <= maxPx) {
        return;
    }

    static constexpr const char* kEllipsis = "...";
    static constexpr size_t kEllLen = 3;
    while (len > 0) {
        // Step back one UTF-8 character safely
        len--;
        while (len > 0 && ((uint8_t)dst[len] & 0xC0) == 0x80) {
            len--;
        }
        if (len + kEllLen + 1 > dstSize) continue;
        memcpy(dst + len, kEllipsis, kEllLen);
        dst[len + kEllLen] = '\0';
        if (lv_txt_get_width(dst, (uint32_t)(len + kEllLen), &lv_font_montserrat_36, 0, LV_TEXT_FLAG_NONE) <= maxPx) {
            return;
        }
    }
    strlcpy(dst, kEllipsis, dstSize);
}

static uint32_t computeProfileNamesSignature(const TelemetryData& snap) {
    uint32_t h = 2166136261u;
    h = (h ^ (uint32_t)snap.total_profiles) * 16777619u;
    for (int i = 0; i < snap.total_profiles; ++i) {
        const char* name = safeProfileName(snap, i);
        for (const char* p = name; *p; ++p) {
            h = (h ^ (uint8_t)*p) * 16777619u;
        }
        h = (h ^ '|') * 16777619u;
    }
    return h;
}

static void makeTransparent(lv_obj_t* obj) {
    lv_obj_set_style_bg_opa(obj, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(obj, 0, 0);
    lv_obj_set_style_outline_width(obj, 0, 0);
    lv_obj_set_style_shadow_width(obj, 0, 0);
    lv_obj_set_style_pad_all(obj, 0, 0);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
}

static lv_obj_t* makeFullPage(lv_obj_t* parent) {
    lv_obj_t* pg = lv_obj_create(parent);
    makeTransparent(pg);
    lv_obj_set_size(pg, SCREEN_WIDTH, SCREEN_HEIGHT);
    lv_obj_set_pos(pg, 0, 0);
    return pg;
}

static lv_obj_t* makeCircleCard(lv_obj_t* parent, uint32_t bgCol, uint32_t borderCol) {
    lv_obj_t* card = lv_obj_create(parent);
    lv_obj_set_size(card, kHeroDia, kHeroDia);
    lv_obj_set_pos(card, kHeroOffset, kHeroOffset);
    lv_obj_set_style_bg_color(card, lv_color_hex(bgCol), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(borderCol), 0);
    lv_obj_set_style_border_width(card, 4, 0);
    lv_obj_set_style_radius(card, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_shadow_width(card, 0, 0);
    lv_obj_set_style_pad_all(card, 0, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    return card;
}

static lv_obj_t* makeFullCircleBtn(lv_obj_t* parent, uint32_t bgCol, uint32_t pressedCol,
                                   uint32_t borderCol) {
    lv_obj_t* btn = lv_btn_create(parent);
    lv_obj_set_size(btn, kHeroDia, kHeroDia);
    lv_obj_set_pos(btn, kHeroOffset, kHeroOffset);
    lv_obj_set_style_bg_color(btn, lv_color_hex(bgCol), 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(pressedCol), LV_STATE_PRESSED);
    lv_obj_set_style_border_color(btn, lv_color_hex(borderCol), 0);
    lv_obj_set_style_border_width(btn, 4, 0);
    lv_obj_set_style_radius(btn, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_set_style_pad_all(btn, 0, 0);
    lv_obj_clear_flag(btn, LV_OBJ_FLAG_SCROLLABLE);
    return btn;
}

static lv_obj_t* makeBackBtn(lv_obj_t* card, lv_event_cb_t cb) {
    lv_obj_t* btn = lv_btn_create(card);
    lv_obj_set_size(btn, 156, 46);
    lv_obj_align(btn, LV_ALIGN_TOP_MID, 0, 314);
    lv_obj_set_style_bg_color(btn, lv_color_hex(kColBg), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_70, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x1f2b3d), LV_STATE_PRESSED);
    lv_obj_set_style_border_color(btn, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_border_opa(btn, LV_OPA_70, 0);
    lv_obj_set_style_border_width(btn, 2, 0);
    lv_obj_set_style_radius(btn, 23, 0);
    lv_obj_set_style_pad_all(btn, 0, 0);
    lv_obj_set_ext_click_area(btn, 10);
    lv_obj_clear_flag(btn, LV_OBJ_FLAG_SCROLLABLE);
    if (cb) lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, nullptr);

    lv_obj_t* lbl = lv_label_create(btn);
    lv_label_set_text(lbl, LV_SYMBOL_LEFT "  BACK");
    lv_obj_set_style_text_font(lbl, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(0xffffff), 0);
    lv_obj_center(lbl);
    return btn;
}

static lv_obj_t* makeWheelRoller(lv_obj_t* parent, uint32_t mainTextCol, lv_opa_t mainTextOpa) {
    lv_obj_t* r = lv_roller_create(parent);
    lv_obj_set_size(r, 356, 188);
    lv_obj_align(r, LV_ALIGN_TOP_MID, 0, 78);

    lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(r, 0, LV_PART_MAIN);
    lv_obj_set_style_outline_width(r, 0, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(r, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(r, 0, LV_PART_MAIN);
    lv_obj_set_style_text_font(r, &lv_font_montserrat_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(r, lv_color_hex(mainTextCol), LV_PART_MAIN);
    lv_obj_set_style_text_opa(r, mainTextOpa, LV_PART_MAIN);
    lv_obj_set_style_text_line_space(r, 32, LV_PART_MAIN);
    lv_obj_set_style_text_align(r, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_anim_time(r, 180, LV_PART_MAIN);

    lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, LV_PART_SELECTED);
    lv_obj_set_style_border_width(r, 0, LV_PART_SELECTED);
    lv_obj_set_style_outline_width(r, 0, LV_PART_SELECTED);
    lv_obj_set_style_shadow_width(r, 0, LV_PART_SELECTED);
    lv_obj_set_style_text_font(r, &lv_font_montserrat_36, LV_PART_SELECTED);
    lv_obj_set_style_text_color(r, lv_color_hex(0xffffff), LV_PART_SELECTED);
    lv_obj_set_style_text_opa(r, LV_OPA_COVER, LV_PART_SELECTED);
    lv_obj_set_style_text_line_space(r, 32, LV_PART_SELECTED);
    return r;
}

static void makeBottomActionRow(lv_obj_t* card, const char* rightTxt,
                                uint32_t rightBg, uint32_t rightPressed, uint32_t rightBorder,
                                lv_event_cb_t backCb, lv_event_cb_t rightCb,
                                lv_obj_t** outRightBtn = nullptr, lv_obj_t** outRightLbl = nullptr) {
    lv_obj_t* row = lv_obj_create(card);
    makeTransparent(row);
    lv_obj_set_size(row, 250, 48);
    lv_obj_align(row, LV_ALIGN_TOP_MID, 0, 296);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 12, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t* btn_back = lv_btn_create(row);
    lv_obj_set_size(btn_back, 116, 46);
    lv_obj_set_style_bg_color(btn_back, lv_color_hex(kColBg), 0);
    lv_obj_set_style_bg_opa(btn_back, LV_OPA_70, 0);
    lv_obj_set_style_bg_color(btn_back, lv_color_hex(0x1f2b3d), LV_STATE_PRESSED);
    lv_obj_set_style_border_color(btn_back, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_border_opa(btn_back, LV_OPA_70, 0);
    lv_obj_set_style_border_width(btn_back, 2, 0);
    lv_obj_set_style_radius(btn_back, 23, 0);
    lv_obj_set_style_shadow_width(btn_back, 0, 0);
    lv_obj_set_style_pad_all(btn_back, 0, 0);
    lv_obj_set_ext_click_area(btn_back, 8);
    lv_obj_clear_flag(btn_back, LV_OBJ_FLAG_SCROLLABLE);
    if (backCb) lv_obj_add_event_cb(btn_back, backCb, LV_EVENT_CLICKED, nullptr);

    lv_obj_t* lbl_back = lv_label_create(btn_back);
    lv_label_set_text(lbl_back, LV_SYMBOL_LEFT " BACK");
    lv_obj_set_style_text_font(lbl_back, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(lbl_back, lv_color_hex(0xffffff), 0);
    lv_obj_center(lbl_back);

    lv_obj_t* btn_right = lv_btn_create(row);
    lv_obj_set_size(btn_right, 122, 46);
    lv_obj_set_style_bg_color(btn_right, lv_color_hex(rightBg), 0);
    lv_obj_set_style_bg_color(btn_right, lv_color_hex(rightPressed), LV_STATE_PRESSED);
    lv_obj_set_style_border_color(btn_right, lv_color_hex(rightBorder), 0);
    lv_obj_set_style_border_width(btn_right, 2, 0);
    lv_obj_set_style_radius(btn_right, 23, 0);
    lv_obj_set_style_shadow_width(btn_right, 0, 0);
    lv_obj_set_style_pad_all(btn_right, 0, 0);
    lv_obj_set_ext_click_area(btn_right, 8);
    lv_obj_clear_flag(btn_right, LV_OBJ_FLAG_SCROLLABLE);
    if (rightCb) lv_obj_add_event_cb(btn_right, rightCb, LV_EVENT_CLICKED, nullptr);

    lv_obj_t* lbl_right = lv_label_create(btn_right);
    lv_label_set_text(lbl_right, rightTxt);
    lv_obj_set_style_text_font(lbl_right, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(lbl_right, lv_color_hex(0xffffff), 0);
    lv_obj_center(lbl_right);

    if (outRightBtn) *outRightBtn = btn_right;
    if (outRightLbl) *outRightLbl = lbl_right;
}

static lv_obj_t* makeModalBackdrop(lv_obj_t* parentScr) {
    lv_obj_t* bg = lv_obj_create(parentScr);
    lv_obj_set_size(bg, SCREEN_WIDTH, SCREEN_HEIGHT);
    lv_obj_set_pos(bg, 0, 0);
    lv_obj_set_style_bg_color(bg, lv_color_hex(0x04070d), 0);
    lv_obj_set_style_bg_opa(bg, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(bg, 0, 0);
    lv_obj_set_style_radius(bg, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_all(bg, 0, 0);
    lv_obj_clear_flag(bg, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(bg, LV_OBJ_FLAG_HIDDEN);
    return bg;
}

static void setArcValueAndColor(int val, uint32_t colHex) {
    if (!arc_progress) return;
    if (val < 0) val = 0;
    if (val > 1000) val = 1000;
    if (val != s_last_arc_val) {
        s_last_arc_val = val;
        lv_arc_set_value(arc_progress, val);
    }
    if (colHex != s_last_arc_color) {
        s_last_arc_color = colHex;
        lv_obj_set_style_arc_color(arc_progress, lv_color_hex(colHex), LV_PART_INDICATOR);
    }
}

static void clearHeldShotDisplay() {
    s_hold_shot_weight = false;
    s_held_weight = 0.0f;
    s_hold_shot_time = false;
    s_held_time = 0.0f;
    s_max_shot_weight = 0.0f;
    s_max_shot_time_observed = 0.0f;
    s_smooth_wt = 0.0f;
    s_last_disp_wt = -999.0f;
    s_last_disp_p = -999.0f;
    s_last_time_text[0] = '\0';
    s_last_idle_sub[0] = '\0';
    s_last_arc_val = -1;
}

static void cancelMenuHold() {
    const bool wasVisual = s_menu_hold_visual;
    s_menu_hold_visual = false;
    if (wasVisual) {
        s_last_arc_val = -1;
        if (!is_brewing_active && !is_flushing_active) {
            setArcValueAndColor(0, kColAmber);
        }
    }
}

// -----------------------------------------------------------------------------
// Visual State Setters
// -----------------------------------------------------------------------------
static void setBrewButtonVisual(bool brewing) {
    if (!btn_brew) return;
    if (brewing) {
        lv_obj_set_style_bg_color(btn_brew, lv_color_hex(kColCrimson), 0);
        lv_obj_set_style_bg_color(btn_brew, lv_color_hex(kColCrimsonDark), LV_STATE_PRESSED);
        lv_obj_set_style_border_color(btn_brew, lv_color_hex(kColRoseHi), 0);
        if (brew_idle_box) lv_obj_add_flag(brew_idle_box, LV_OBJ_FLAG_HIDDEN);
        if (brew_live_box) lv_obj_clear_flag(brew_live_box, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_set_style_bg_color(btn_brew, lv_color_hex(kColEmerald), 0);
        lv_obj_set_style_bg_color(btn_brew, lv_color_hex(kColEmeraldDark), LV_STATE_PRESSED);
        lv_obj_set_style_border_color(btn_brew, lv_color_hex(kColEmeraldHi), 0);
        if (brew_idle_box) lv_obj_clear_flag(brew_idle_box, LV_OBJ_FLAG_HIDDEN);
        if (brew_live_box) lv_obj_add_flag(brew_live_box, LV_OBJ_FLAG_HIDDEN);
    }
}

static void setFlushVisual(bool flushing) {
    if (!flush_card) return;
    if (flushing) {
        lv_obj_set_style_bg_color(flush_card, lv_color_hex(kColCrimson), 0);
        lv_obj_set_style_border_color(flush_card, lv_color_hex(kColRoseHi), 0);
        if (flush_idle_box) lv_obj_add_flag(flush_idle_box, LV_OBJ_FLAG_HIDDEN);
        if (flush_live_btn) lv_obj_clear_flag(flush_live_btn, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_set_style_bg_color(flush_card, lv_color_hex(kColSkyDark), 0);
        lv_obj_set_style_border_color(flush_card, lv_color_hex(kColSky), 0);
        if (flush_idle_box) lv_obj_clear_flag(flush_idle_box, LV_OBJ_FLAG_HIDDEN);
        if (flush_live_btn) lv_obj_add_flag(flush_live_btn, LV_OBJ_FLAG_HIDDEN);
    }
}

// -----------------------------------------------------------------------------
// Screen Navigation
// -----------------------------------------------------------------------------
static void showScreen(UiScreen next) {
    cancelMenuHold();
    s_brew_press_active = false;
    s_screen = next;

    if (next != SCR_WIFI) {
        s_reset_wifi_armed = false;
    }

    lv_obj_t* screens[7] = {
        scr_main, scr_menu, scr_profiles, scr_flush, scr_tare, scr_system, scr_wifi
    };
    for (int i = 0; i < 7; ++i) {
        if (!screens[i]) continue;
        if (i == (int)next) lv_obj_clear_flag(screens[i], LV_OBJ_FLAG_HIDDEN);
        else                lv_obj_add_flag(screens[i], LV_OBJ_FLAG_HIDDEN);
    }

    if (next == SCR_MENU || next == SCR_PROFILES || next == SCR_SYSTEM || next == SCR_WIFI) {
        getTelemetrySnapshot(s_ui_snap);
        if (next == SCR_MENU) {
            if (menu_roller) lv_roller_set_selected(menu_roller, (uint16_t)s_menu_wheel_idx, LV_ANIM_OFF);
            refreshMenuWheelMeta(s_ui_snap, true);
        } else if (next == SCR_PROFILES) {
            rebuildProfileWheel(s_ui_snap, true);
        } else if (next == SCR_SYSTEM) {
            if (sys_roller) lv_roller_set_selected(sys_roller, (uint16_t)s_sys_wheel_idx, LV_ANIM_OFF);
            refreshSystemWheelMeta(s_ui_snap, true);
        } else if (next == SCR_WIFI) {
            refreshWifiScreen(s_ui_snap, true);
        }
    }
}

// -----------------------------------------------------------------------------
// Action Executors
// -----------------------------------------------------------------------------
static void executeStartBrew() {
    is_brewing_active = true;
    s_local_stop_pending_ms = 0;
    clearHeldShotDisplay();
    if (lbl_brew_time) lv_label_set_text(lbl_brew_time, "00:00.0");
    if (lbl_brew_wt)   lv_label_set_text(lbl_brew_wt, "0.0");
    if (lbl_brew_pres) lv_label_set_text(lbl_brew_pres, "0.0 bar");
    setArcValueAndColor(0, kColAmber);
    sendStartBrew();
    setBrewButtonVisual(true);
    soundPlay(SoundCue::START);
}

static void executeStopBrew() {
    is_brewing_active = false;
    s_local_stop_pending_ms = millis();
    if (s_last_disp_wt > 0.1f) {
        s_hold_shot_weight = true;
        s_held_weight = s_last_disp_wt;
    }
    getTelemetrySnapshot(s_ui_snap);
    float finalTime = std::max(s_ui_snap.shot_time, s_max_shot_time_observed);
    if (finalTime > 0.1f) {
        s_hold_shot_time = true;
        s_held_time = finalTime;
    }
    sendStopBrew();
    setBrewButtonVisual(false);
    soundPlay(SoundCue::STOP);
}

static void executeStartFlush() {
    is_flushing_active = true;
    s_mcu_flush_seen = false;
    s_flush_start_ms = millis();
    strlcpy(s_last_flush_timer, "", sizeof(s_last_flush_timer));
    if (lbl_flush_timer) lv_label_set_text(lbl_flush_timer, "05.0s");
    sendFlush(kFlushDurationS);
    setFlushVisual(true);
    soundPlay(SoundCue::TOUCH);
}

static void executeStopFlush() {
    is_flushing_active = false;
    s_mcu_flush_seen = false;
    sendStopBrew();
    setFlushVisual(false);
    setArcValueAndColor(0, kColAmber);
    soundPlay(SoundCue::TOUCH);
}

static void executeTare() {
    soundPlay(SoundCue::TOUCH);
    clearHeldShotDisplay();
    s_tare_flash_until_ms = millis() + 800;
    s_tare_showing_flash = true;
    if (lbl_tare_btn) lv_label_set_text(lbl_tare_btn, "TARED!");
    if (lbl_tare_wt && s_last_scale_conn) lv_label_set_text(lbl_tare_wt, "0.0 g");
    setArcValueAndColor(0, kColAmber);
    sendTare();
}

// -----------------------------------------------------------------------------
// Main Screen Hold-for-Menu & 1-Tap Brew Handler
// -----------------------------------------------------------------------------
static void updateMainMenuHold(uint32_t now) {
    if (!s_brew_press_active || s_brew_press_was_brew || s_brew_press_drifted ||
        s_menu_hold_fired || is_brewing_active || is_flushing_active ||
        s_screen != SCR_MAIN || hostModalVisible() || portalModalVisible()) {
        return;
    }

    const uint32_t elapsed = now - s_brew_press_start_ms;
    if (elapsed >= kMenuHoldDelayMs) {
        s_menu_hold_visual = true;
        float pct = (float)(elapsed - kMenuHoldDelayMs) / (float)(kMenuHoldTriggerMs - kMenuHoldDelayMs);
        if (pct > 1.0f) pct = 1.0f;
        setArcValueAndColor((int)(pct * 1000.0f + 0.5f), 0xffffff);
    }

    if (elapsed >= kMenuHoldTriggerMs) {
        s_menu_hold_fired = true;
        s_brew_press_active = false;
        s_menu_hold_visual = false;
        s_last_arc_val = -1;
        setArcValueAndColor(0, kColAmber);
        soundPlay(SoundCue::TOUCH);
        showScreen(SCR_MENU);
    }
}

static void btn_brew_event_cb(lv_event_t* e) {
    if (hostModalVisible() || portalModalVisible()) {
        s_brew_press_active = false;
        cancelMenuHold();
        return;
    }

    const lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED) {
        cancelMenuHold();
        s_brew_press_active = true;
        s_brew_press_was_brew = is_brewing_active;
        s_brew_press_drifted = false;
        s_menu_hold_fired = false;
        s_brew_press_start_ms = millis();

        lv_indev_t* indev = lv_indev_get_act();
        if (indev) lv_indev_get_point(indev, &s_brew_press_start_pt);
        else s_brew_press_start_pt = {SCREEN_WIDTH / 2, SCREEN_HEIGHT / 2};
        return;
    }

    if (code == LV_EVENT_PRESSING) {
        if (!s_brew_press_active) return;
        lv_indev_t* indev = lv_indev_get_act();
        if (indev) {
            lv_point_t pt;
            lv_indev_get_point(indev, &pt);
            const lv_coord_t dx = abs(pt.x - s_brew_press_start_pt.x);
            const lv_coord_t dy = abs(pt.y - s_brew_press_start_pt.y);
            if (dx > kTapDriftMaxPx || dy > kTapDriftMaxPx) {
                s_brew_press_drifted = true;
                cancelMenuHold();
            }
        }
        updateMainMenuHold(millis());
        return;
    }

    if (code == LV_EVENT_PRESS_LOST) {
        s_brew_press_active = false;
        cancelMenuHold();
        return;
    }

    if (code == LV_EVENT_RELEASED) {
        if (!s_brew_press_active) return;
        s_brew_press_active = false;

        const uint32_t elapsed = millis() - s_brew_press_start_ms;
        const bool wasBrew = s_brew_press_was_brew;
        const bool drifted = s_brew_press_drifted;
        const bool holdFired = s_menu_hold_fired;
        cancelMenuHold();

        if (holdFired || is_flushing_active) return;

        if (wasBrew) {
            if (is_brewing_active) executeStopBrew();
            return;
        }

        // Quick 1-tap starts brew; releasing between 300..650 ms cancels silently
        if (!drifted && elapsed < kMenuHoldDelayMs && !is_brewing_active) {
            executeStartBrew();
        }
    }
}

// -----------------------------------------------------------------------------
// Wheel Picker Handlers & Refreshers
// -----------------------------------------------------------------------------
static void refreshMenuWheelMeta(const TelemetryData& snap, bool force) {
    const char* pName = safeProfileName(snap, snap.active_profile_idx);
    int nameHash = 0;
    for (const char* p = pName; *p; ++p) nameHash = nameHash * 31 + (uint8_t)*p;
    int wtTenths = (int)std::round(snap.weight * 10.0f);

    int key = s_menu_wheel_idx * 10000000 + (snap.active_profile_idx + 1) * 100000 +
              (snap.scale_conn ? 50000 : 0) + ((wtTenths + 10000) & 0x3FFF) + ((nameHash & 0xFF) << 15);
    if (!force && key == s_last_menu_key) return;
    s_last_menu_key = key;

    if (lbl_menu_header) {
        char hdr[28];
        snprintf(hdr, sizeof(hdr), "MENU  %d / 4", s_menu_wheel_idx + 1);
        lv_label_set_text(lbl_menu_header, hdr);
    }

    char detail[64] = "";
    uint32_t detailCol = kColSubtle;
    uint32_t bgCol = kColCyanDark;
    uint32_t prCol = kColCyanDeep;
    uint32_t bdCol = kColCyan;

    switch (s_menu_wheel_idx) {
        case 0: // Profile
            strlcpy(detail, pName, sizeof(detail));
            detailCol = kColCyanPale;
            bgCol = kColCyanDark;
            prCol = kColCyanDeep;
            bdCol = kColCyan;
            break;
        case 1: // Flush
            strlcpy(detail, "Grouphead 5.0 s", sizeof(detail));
            detailCol = kColSkyPale;
            bgCol = kColSkyDark;
            prCol = kColSkyDeep;
            bdCol = kColSky;
            break;
        case 2: // Tare
            if (snap.scale_conn) {
                snprintf(detail, sizeof(detail), "Scale: %.1f g", snap.weight);
                detailCol = 0xffffff;
            } else {
                strlcpy(detail, "Scale: OFF", sizeof(detail));
                detailCol = kColPurplePale;
            }
            bgCol = kColPurpleDark;
            prCol = kColPurpleDeep;
            bdCol = kColPurpleLight;
            break;
        case 3: // System
            strlcpy(detail, "Controller, Wi-Fi, Display", sizeof(detail));
            detailCol = kColIndigoPale;
            bgCol = kColIndigo;
            prCol = kColIndigoDark;
            bdCol = kColIndigoLight;
            break;
    }

    if (lbl_menu_detail) {
        lv_label_set_text(lbl_menu_detail, detail);
        lv_obj_set_style_text_color(lbl_menu_detail, lv_color_hex(detailCol), 0);
    }
    if (btn_menu_act) {
        lv_obj_set_style_bg_color(btn_menu_act, lv_color_hex(bgCol), 0);
        lv_obj_set_style_bg_color(btn_menu_act, lv_color_hex(prCol), LV_STATE_PRESSED);
        lv_obj_set_style_border_color(btn_menu_act, lv_color_hex(bdCol), 0);
    }
}

static void executeMenuWheelItem(int idx) {
    if (menu_roller) lv_roller_set_selected(menu_roller, (uint16_t)idx, LV_ANIM_OFF);
    soundPlay(SoundCue::TOUCH);
    switch (idx) {
        case 0:
            showScreen(SCR_PROFILES);
            break;
        case 1:
            setFlushVisual(is_flushing_active);
            showScreen(SCR_FLUSH);
            break;
        case 2:
            showScreen(SCR_TARE);
            break;
        case 3:
            showScreen(SCR_SYSTEM);
            break;
    }
}

static void menu_roller_event_cb(lv_event_t* e) {
    if (!menu_roller) return;
    const lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t* indev = lv_indev_get_act();

    if (code == LV_EVENT_PRESSED) {
        s_wheel_press_idx = lv_roller_get_selected(menu_roller);
        s_wheel_dragged = false;
        if (indev) lv_indev_get_point(indev, &s_wheel_press_pt);
        else s_wheel_press_pt = {SCREEN_WIDTH / 2, SCREEN_HEIGHT / 2};
        return;
    }
    if (code == LV_EVENT_PRESSING) {
        if (indev) {
            lv_point_t pt;
            lv_indev_get_point(indev, &pt);
            if (abs(pt.x - s_wheel_press_pt.x) > kWheelDragPx ||
                abs(pt.y - s_wheel_press_pt.y) > kWheelDragPx) {
                s_wheel_dragged = true;
            }
        }
        return;
    }
    if (code == LV_EVENT_VALUE_CHANGED) {
        lv_point_t pt = s_wheel_press_pt;
        if (indev) lv_indev_get_point(indev, &pt);
        const bool dragged = s_wheel_dragged ||
                             abs(pt.x - s_wheel_press_pt.x) > kWheelDragPx ||
                             abs(pt.y - s_wheel_press_pt.y) > kWheelDragPx;
        const lv_coord_t midY = (menu_roller->coords.y1 + menu_roller->coords.y2) / 2;

        if (!dragged) {
            if (abs(s_wheel_press_pt.y - midY) <= kWheelCenterHalfH) {
                s_menu_wheel_idx = (int)s_wheel_press_idx;
                executeMenuWheelItem((int)s_wheel_press_idx);
                return;
            }
            const uint16_t cnt = lv_roller_get_option_cnt(menu_roller);
            if (cnt > 1) {
                const int step = (s_wheel_press_pt.y < midY) ? -1 : 1;
                uint16_t target = (uint16_t)(((int)s_wheel_press_idx + step + (int)cnt) % (int)cnt);
                lv_roller_set_selected(menu_roller, target, LV_ANIM_ON);
                s_menu_wheel_idx = (int)target;
                if (target != s_wheel_press_idx) {
                    soundPlay(SoundCue::TOUCH);
                }
                getTelemetrySnapshot(s_ui_snap);
                refreshMenuWheelMeta(s_ui_snap, true);
            }
            return;
        }

        uint16_t curIdx = lv_roller_get_selected(menu_roller);
        s_menu_wheel_idx = (int)curIdx;
        if (curIdx != s_wheel_press_idx) {
            soundPlay(SoundCue::TOUCH);
        }
        getTelemetrySnapshot(s_ui_snap);
        refreshMenuWheelMeta(s_ui_snap, true);
    }
}

static void btn_menu_act_cb(lv_event_t* e) {
    if (lv_event_get_code(e) != LV_EVENT_CLICKED || !menu_roller) return;
    executeMenuWheelItem((int)lv_roller_get_selected(menu_roller));
}

static void confirmProfileSelection(int idx) {
    getTelemetrySnapshot(s_ui_snap);
    if (idx < 0 || idx >= s_ui_snap.total_profiles) return;

    char nameBuf[48];
    strlcpy(nameBuf, safeProfileName(s_ui_snap, idx), sizeof(nameBuf));
    const int total = s_ui_snap.total_profiles;

    if (prof_roller) lv_roller_set_selected(prof_roller, (uint16_t)idx, LV_ANIM_OFF);
    applySelectedProfile(idx);
    clearHeldShotDisplay();
    strlcpy(s_last_profile_name, nameBuf, sizeof(s_last_profile_name));
    if (lbl_prof_name) lv_label_set_text(lbl_prof_name, nameBuf);
    if (lbl_brew_prof) lv_label_set_text(lbl_brew_prof, nameBuf);
    s_last_prof_idx = idx;
    s_last_prof_total = total;

    soundPlay(SoundCue::TOUCH);
    showScreen(SCR_MAIN);
}

static void refreshProfileWheelMeta(const TelemetryData& snap, bool force) {
    const int total = snap.total_profiles;
    const bool isActive = (total > 0 && s_prof_wheel_idx == snap.active_profile_idx);
    int key = total * 10000 + s_prof_wheel_idx * 100 + (snap.active_profile_idx + 1) + (isActive ? 0 : 1000000);
    if (!force && key == s_last_prof_meta_key) return;
    s_last_prof_meta_key = key;

    if (lbl_prof_header) {
        if (total > 0) {
            char buf[32];
            snprintf(buf, sizeof(buf), "PROFILE  %d / %d", s_prof_wheel_idx + 1, total);
            lv_label_set_text(lbl_prof_header, buf);
        } else {
            lv_label_set_text(lbl_prof_header, "PROFILE");
        }
    }

    if (lbl_prof_hint) {
        if (total <= 0) {
            lv_label_set_text(lbl_prof_hint, "");
        } else if (isActive) {
            lv_label_set_text(lbl_prof_hint, "ACTIVE PROFILE");
            lv_obj_set_style_text_color(lbl_prof_hint, lv_color_hex(kColEmeraldSoft), 0);
        } else {
            lv_label_set_text(lbl_prof_hint, "TAP CENTER OR SELECT");
            lv_obj_set_style_text_color(lbl_prof_hint, lv_color_hex(kColCyanPale), 0);
        }
    }
}

static void rebuildProfileWheel(const TelemetryData& snap, bool resetToActive) {
    if (!prof_roller) return;
    s_last_prof_sig = computeProfileNamesSignature(snap);

    const int count = snap.total_profiles;
    if (count <= 0) {
        lv_obj_add_flag(prof_roller, LV_OBJ_FLAG_HIDDEN);
        if (lbl_prof_empty) lv_obj_clear_flag(lbl_prof_empty, LV_OBJ_FLAG_HIDDEN);
        if (btn_prof_select) lv_obj_add_state(btn_prof_select, LV_STATE_DISABLED);
        s_prof_wheel_idx = 0;
        refreshProfileWheelMeta(snap, true);
        return;
    }

    lv_obj_clear_flag(prof_roller, LV_OBJ_FLAG_HIDDEN);
    if (lbl_prof_empty) lv_obj_add_flag(lbl_prof_empty, LV_OBJ_FLAG_HIDDEN);
    if (btn_prof_select) lv_obj_clear_state(btn_prof_select, LV_STATE_DISABLED);

    static char opts[MAX_DISPLAY_PROFILES * 52];
    size_t pos = 0;
    opts[0] = '\0';
    for (int i = 0; i < count; ++i) {
        char clean[48];
        formatWheelLabel(clean, sizeof(clean), safeProfileName(snap, i), 344);
        size_t len = strlen(clean);
        if (pos + len + 2 >= sizeof(opts)) break;
        if (i > 0) opts[pos++] = '\n';
        memcpy(opts + pos, clean, len);
        pos += len;
        opts[pos] = '\0';
    }

    lv_roller_set_options(prof_roller, opts,
                          count >= 3 ? LV_ROLLER_MODE_INFINITE : LV_ROLLER_MODE_NORMAL);

    if (resetToActive) {
        s_prof_wheel_idx = (snap.active_profile_idx >= 0 && snap.active_profile_idx < count)
                           ? snap.active_profile_idx : 0;
    } else if (s_prof_wheel_idx >= count) {
        s_prof_wheel_idx = count - 1;
    } else if (s_prof_wheel_idx < 0) {
        s_prof_wheel_idx = 0;
    }
    lv_roller_set_selected(prof_roller, (uint16_t)s_prof_wheel_idx, LV_ANIM_OFF);
    refreshProfileWheelMeta(snap, true);
}

static void prof_roller_event_cb(lv_event_t* e) {
    if (!prof_roller) return;
    const lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t* indev = lv_indev_get_act();

    if (code == LV_EVENT_PRESSED) {
        s_wheel_press_idx = lv_roller_get_selected(prof_roller);
        s_wheel_dragged = false;
        if (indev) lv_indev_get_point(indev, &s_wheel_press_pt);
        else s_wheel_press_pt = {SCREEN_WIDTH / 2, SCREEN_HEIGHT / 2};
        return;
    }
    if (code == LV_EVENT_PRESSING) {
        if (indev) {
            lv_point_t pt;
            lv_indev_get_point(indev, &pt);
            if (abs(pt.x - s_wheel_press_pt.x) > kWheelDragPx ||
                abs(pt.y - s_wheel_press_pt.y) > kWheelDragPx) {
                s_wheel_dragged = true;
            }
        }
        return;
    }
    if (code == LV_EVENT_VALUE_CHANGED) {
        lv_point_t pt = s_wheel_press_pt;
        if (indev) lv_indev_get_point(indev, &pt);
        const bool dragged = s_wheel_dragged ||
                             abs(pt.x - s_wheel_press_pt.x) > kWheelDragPx ||
                             abs(pt.y - s_wheel_press_pt.y) > kWheelDragPx;
        const lv_coord_t midY = (prof_roller->coords.y1 + prof_roller->coords.y2) / 2;

        if (!dragged) {
            // Case 1: Short tap inside center band -> override LVGL micro-jitter and confirm
            if (abs(s_wheel_press_pt.y - midY) <= kWheelCenterHalfH) {
                lv_roller_set_selected(prof_roller, s_wheel_press_idx, LV_ANIM_OFF);
                s_prof_wheel_idx = (int)s_wheel_press_idx;
                confirmProfileSelection((int)s_wheel_press_idx);
                return;
            }
            // Case 2: Short tap on upper or lower neighbor -> explicit +/-1 step
            const uint16_t cnt = lv_roller_get_option_cnt(prof_roller);
            if (cnt > 1) {
                const int step = (s_wheel_press_pt.y < midY) ? -1 : 1;
                uint16_t target = s_wheel_press_idx;
                if (cnt >= 3) {
                    target = (uint16_t)(((int)s_wheel_press_idx + step + (int)cnt) % (int)cnt);
                } else {
                    int next = (int)s_wheel_press_idx + step;
                    if (next < 0) next = 0;
                    if (next >= (int)cnt) next = (int)cnt - 1;
                    target = (uint16_t)next;
                }
                lv_roller_set_selected(prof_roller, target, LV_ANIM_ON);
                s_prof_wheel_idx = (int)target;
                if (target != s_wheel_press_idx) {
                    soundPlay(SoundCue::TOUCH);
                }
                getTelemetrySnapshot(s_ui_snap);
                refreshProfileWheelMeta(s_ui_snap, false);
            }
            return;
        }

        // Case 3: Deliberate drag / spin -> keep LVGL momentum-predicted selection
        uint16_t curIdx = lv_roller_get_selected(prof_roller);
        s_prof_wheel_idx = (int)curIdx;
        if (curIdx != s_wheel_press_idx) {
            soundPlay(SoundCue::TOUCH);
        }
        getTelemetrySnapshot(s_ui_snap);
        refreshProfileWheelMeta(s_ui_snap, false);
    }
}

static void btn_prof_select_cb(lv_event_t* e) {
    if (lv_event_get_code(e) != LV_EVENT_CLICKED || !prof_roller) return;
    confirmProfileSelection((int)lv_roller_get_selected(prof_roller));
}

static void refreshSystemWheelMeta(const TelemetryData& snap, bool force) {
    const int bright   = (int)getDisplayBrightness();
    const bool sndOn   = soundIsEnabled();
    const bool rot180  = getDisplayRotate180();
    const bool simOn   = snap.simulation_mode;
    const bool mcuOk   = snap.mcu_connected;
    const bool wifiOk  = isWifiConnected();
    const char* ssid   = getWifiSsid();
    int ssidHash = 0;
    if (ssid) {
        for (const char* p = ssid; *p; ++p) ssidHash = ssidHash * 31 + (uint8_t)*p;
    }

    int key = s_sys_wheel_idx * 1000000 + bright * 100 + (sndOn ? 1 : 0) +
              (rot180 ? 2 : 0) + (simOn ? 4 : 0) + (mcuOk ? 8 : 0) +
              (wifiOk ? 16 : 0) + ((ssidHash & 0x3FF) << 6);
    if (!force && key == s_last_sys_key) return;
    s_last_sys_key = key;

    if (lbl_sys_header) {
        char hdr[28];
        snprintf(hdr, sizeof(hdr), "SYSTEM  %d / 6", s_sys_wheel_idx + 1);
        lv_label_set_text(lbl_sys_header, hdr);
    }

    char detail[80] = "";
    uint32_t detailCol = kColSubtle;
    char btnTxt[20] = "OPEN";
    uint32_t bgCol = kColIndigo;
    uint32_t prCol = kColIndigoDark;
    uint32_t bdCol = kColIndigoLight;

    switch (s_sys_wheel_idx) {
        case 0: { // Find Controller
            char host[64] = "";
            getControllerHost(host, sizeof(host));
            if (mcuOk) {
                snprintf(detail, sizeof(detail), "%s (OK)", host[0] ? host : "Controller");
                detailCol = kColEmeraldSoft;
            } else {
                strlcpy(detail, "Not connected", sizeof(detail));
                detailCol = kColGold;
            }
            strlcpy(btnTxt, "SCAN", sizeof(btnTxt));
            bgCol = kColCyanDark;
            prCol = kColCyanDeep;
            bdCol = kColCyan;
            break;
        }
        case 1: { // Wi-Fi Setup
            if (wifiOk && ssid && ssid[0] != '\0') {
                snprintf(detail, sizeof(detail), "Wi-Fi: %s", ssid);
                detailCol = kColEmeraldSoft;
            } else if (ssid && ssid[0] != '\0') {
                snprintf(detail, sizeof(detail), "Wi-Fi: %s (..)", ssid);
                detailCol = kColGold;
            } else {
                strlcpy(detail, "Wi-Fi: Not set", sizeof(detail));
                detailCol = kColRosePale;
            }
            strlcpy(btnTxt, "OPEN", sizeof(btnTxt));
            bgCol = kColSkyDeep;
            prCol = 0x075985;
            bdCol = kColSky;
            break;
        }
        case 2: { // Brightness
            snprintf(detail, sizeof(detail), "Backlight: %d%%", bright);
            detailCol = 0xfde68a;
            snprintf(btnTxt, sizeof(btnTxt), "%d%%", bright);
            bgCol = 0xb45309;
            prCol = 0x92400e;
            bdCol = kColAmber;
            break;
        }
        case 3: { // Sound
            snprintf(detail, sizeof(detail), "Speaker: %s", sndOn ? "ON" : "OFF");
            detailCol = sndOn ? kColEmeraldSoft : kColDim;
            strlcpy(btnTxt, sndOn ? "ON" : "OFF", sizeof(btnTxt));
            bgCol = sndOn ? kColEmerald : 0x1e293b;
            prCol = sndOn ? kColEmeraldDark : 0x334155;
            bdCol = sndOn ? kColEmeraldHi : kColBorderLight;
            break;
        }
        case 4: { // Rotation
            strlcpy(detail, rot180 ? "USB Top (180\xC2\xB0)" : "USB Bottom (0\xC2\xB0)", sizeof(detail));
            detailCol = kColIndigoPale;
            strlcpy(btnTxt, rot180 ? "180\xC2\xB0" : "0\xC2\xB0", sizeof(btnTxt));
            bgCol = kColIndigo;
            prCol = kColIndigoDark;
            bdCol = kColIndigoLight;
            break;
        }
        case 5: { // Simulation
            snprintf(detail, sizeof(detail), "Dry-Run: %s", simOn ? "ON" : "OFF");
            detailCol = simOn ? kColCyanPale : kColDim;
            strlcpy(btnTxt, simOn ? "ON" : "OFF", sizeof(btnTxt));
            bgCol = simOn ? 0x0891b2 : 0x1e293b;
            prCol = simOn ? kColCyanDark : 0x334155;
            bdCol = simOn ? kColCyan : kColBorderLight;
            break;
        }
    }

    if (lbl_sys_detail) {
        lv_label_set_text(lbl_sys_detail, detail);
        lv_obj_set_style_text_color(lbl_sys_detail, lv_color_hex(detailCol), 0);
    }
    if (btn_sys_act) {
        lv_obj_set_style_bg_color(btn_sys_act, lv_color_hex(bgCol), 0);
        lv_obj_set_style_bg_color(btn_sys_act, lv_color_hex(prCol), LV_STATE_PRESSED);
        lv_obj_set_style_border_color(btn_sys_act, lv_color_hex(bdCol), 0);
    }
    if (lbl_sys_act) {
        lv_label_set_text(lbl_sys_act, btnTxt);
    }
}

static void executeSystemWheelItem(int idx) {
    switch (idx) {
        case 0: // Find Controller
            if (sys_roller) lv_roller_set_selected(sys_roller, (uint16_t)idx, LV_ANIM_OFF);
            soundPlay(SoundCue::TOUCH);
            if (host_modal) {
                if (host_list) lv_obj_clean(host_list);
                if (lbl_host_status) {
                    lv_label_set_text(lbl_host_status, "Scanning LAN...");
                    lv_obj_set_style_text_color(lbl_host_status, lv_color_hex(0xffffff), 0);
                }
                lv_obj_clear_flag(host_modal, LV_OBJ_FLAG_HIDDEN);
                lv_obj_move_foreground(host_modal);
                requestControllerScan();
            }
            break;
        case 1: // Wi-Fi Setup
            if (sys_roller) lv_roller_set_selected(sys_roller, (uint16_t)idx, LV_ANIM_OFF);
            soundPlay(SoundCue::TOUCH);
            showScreen(SCR_WIFI);
            break;
        case 2: { // Brightness
            soundPlay(SoundCue::TOUCH);
            uint8_t cur = getDisplayBrightness();
            uint8_t next = (cur < 55) ? 60 : (cur < 75) ? 80 : (cur < 95) ? 100 : 40;
            setDisplayBrightness(next);
            getTelemetrySnapshot(s_ui_snap);
            refreshSystemWheelMeta(s_ui_snap, true);
            break;
        }
        case 3: { // Sound
            bool next = !soundIsEnabled();
            soundSetEnabled(next);
            if (next) soundPlay(SoundCue::TOUCH);
            getTelemetrySnapshot(s_ui_snap);
            refreshSystemWheelMeta(s_ui_snap, true);
            break;
        }
        case 4: // Rotation
            soundPlay(SoundCue::TOUCH);
            setDisplayRotate180(!getDisplayRotate180());
            getTelemetrySnapshot(s_ui_snap);
            refreshSystemWheelMeta(s_ui_snap, true);
            break;
        case 5: // Simulation
            soundPlay(SoundCue::TOUCH);
            getTelemetrySnapshot(s_ui_snap);
            setSimulationMode(!s_ui_snap.simulation_mode);
            s_ui_snap.simulation_mode = !s_ui_snap.simulation_mode;
            refreshSystemWheelMeta(s_ui_snap, true);
            break;
    }
}

static void sys_roller_event_cb(lv_event_t* e) {
    if (!sys_roller) return;
    const lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t* indev = lv_indev_get_act();

    if (code == LV_EVENT_PRESSED) {
        s_wheel_press_idx = lv_roller_get_selected(sys_roller);
        s_wheel_dragged = false;
        if (indev) lv_indev_get_point(indev, &s_wheel_press_pt);
        else s_wheel_press_pt = {SCREEN_WIDTH / 2, SCREEN_HEIGHT / 2};
        return;
    }
    if (code == LV_EVENT_PRESSING) {
        if (indev) {
            lv_point_t pt;
            lv_indev_get_point(indev, &pt);
            if (abs(pt.x - s_wheel_press_pt.x) > kWheelDragPx ||
                abs(pt.y - s_wheel_press_pt.y) > kWheelDragPx) {
                s_wheel_dragged = true;
            }
        }
        return;
    }
    if (code == LV_EVENT_VALUE_CHANGED) {
        lv_point_t pt = s_wheel_press_pt;
        if (indev) lv_indev_get_point(indev, &pt);
        const bool dragged = s_wheel_dragged ||
                             abs(pt.x - s_wheel_press_pt.x) > kWheelDragPx ||
                             abs(pt.y - s_wheel_press_pt.y) > kWheelDragPx;
        const lv_coord_t midY = (sys_roller->coords.y1 + sys_roller->coords.y2) / 2;

        if (!dragged) {
            // Case 1: Short tap inside center band -> override LVGL micro-jitter and activate
            if (abs(s_wheel_press_pt.y - midY) <= kWheelCenterHalfH) {
                lv_roller_set_selected(sys_roller, s_wheel_press_idx, LV_ANIM_OFF);
                s_sys_wheel_idx = (int)s_wheel_press_idx;
                executeSystemWheelItem((int)s_wheel_press_idx);
                return;
            }
            // Case 2: Short tap on upper or lower neighbor -> explicit +/-1 step
            const uint16_t cnt = lv_roller_get_option_cnt(sys_roller);
            if (cnt > 1) {
                const int step = (s_wheel_press_pt.y < midY) ? -1 : 1;
                uint16_t target = s_wheel_press_idx;
                if (cnt >= 3) {
                    target = (uint16_t)(((int)s_wheel_press_idx + step + (int)cnt) % (int)cnt);
                } else {
                    int next = (int)s_wheel_press_idx + step;
                    if (next < 0) next = 0;
                    if (next >= (int)cnt) next = (int)cnt - 1;
                    target = (uint16_t)next;
                }
                lv_roller_set_selected(sys_roller, target, LV_ANIM_ON);
                s_sys_wheel_idx = (int)target;
                if (target != s_wheel_press_idx) {
                    soundPlay(SoundCue::TOUCH);
                }
                getTelemetrySnapshot(s_ui_snap);
                refreshSystemWheelMeta(s_ui_snap, true);
            }
            return;
        }

        // Case 3: Deliberate drag / spin -> keep LVGL momentum-predicted selection
        uint16_t curIdx = lv_roller_get_selected(sys_roller);
        s_sys_wheel_idx = (int)curIdx;
        if (curIdx != s_wheel_press_idx) {
            soundPlay(SoundCue::TOUCH);
        }
        getTelemetrySnapshot(s_ui_snap);
        refreshSystemWheelMeta(s_ui_snap, true);
    }
}

static void btn_sys_act_cb(lv_event_t* e) {
    if (lv_event_get_code(e) != LV_EVENT_CLICKED || !sys_roller) return;
    executeSystemWheelItem((int)lv_roller_get_selected(sys_roller));
}

static void refreshWifiScreen(const TelemetryData& snap, bool force) {
    (void)snap;
    if (s_reset_wifi_armed && (uint32_t)(millis() - s_reset_wifi_armed_ms) > kResetArmTimeoutMs) {
        s_reset_wifi_armed = false;
    }

    const bool wifiOk = isWifiConnected();
    const char* ssid = getWifiSsid();
    int ssidHash = 0;
    if (ssid) {
        for (const char* p = ssid; *p; ++p) ssidHash = ssidHash * 31 + (uint8_t)*p;
    }
    int key = (wifiOk ? 1 : 0) + (s_reset_wifi_armed ? 2 : 0) + (ssidHash << 2);
    if (!force && key == s_last_wifi_key) return;
    s_last_wifi_key = key;

    if (lbl_wifi_status) {
        char buf[64];
        if (wifiOk && ssid && ssid[0] != '\0') {
            snprintf(buf, sizeof(buf), "Connected: %s", ssid);
            lv_obj_set_style_text_color(lbl_wifi_status, lv_color_hex(kColEmeraldSoft), 0);
        } else if (ssid && ssid[0] != '\0') {
            snprintf(buf, sizeof(buf), "Connecting: %s", ssid);
            lv_obj_set_style_text_color(lbl_wifi_status, lv_color_hex(kColGold), 0);
        } else {
            strlcpy(buf, "Not connected", sizeof(buf));
            lv_obj_set_style_text_color(lbl_wifi_status, lv_color_hex(kColRosePale), 0);
        }
        lv_label_set_text(lbl_wifi_status, buf);
    }

    if (btn_wifi_reset && lbl_wifi_reset) {
        if (s_reset_wifi_armed) {
            lv_obj_set_style_bg_color(btn_wifi_reset, lv_color_hex(0xe11d48), 0);
            lv_obj_set_style_bg_opa(btn_wifi_reset, LV_OPA_COVER, 0);
            lv_obj_set_style_border_color(btn_wifi_reset, lv_color_hex(kColRoseHi), 0);
            lv_label_set_text(lbl_wifi_reset, "TAP AGAIN TO RESET");
            lv_obj_set_style_text_color(lbl_wifi_reset, lv_color_hex(0xffffff), 0);
        } else {
            lv_obj_set_style_bg_color(btn_wifi_reset, lv_color_hex(0x4c0519), 0);
            lv_obj_set_style_bg_opa(btn_wifi_reset, LV_OPA_90, 0);
            lv_obj_set_style_border_color(btn_wifi_reset, lv_color_hex(kColRose), 0);
            lv_label_set_text(lbl_wifi_reset, "RESET WIFI");
            lv_obj_set_style_text_color(lbl_wifi_reset, lv_color_hex(kColRosePale), 0);
        }
    }
}

// -----------------------------------------------------------------------------
// Button Callbacks
// -----------------------------------------------------------------------------
static void btn_back_to_main_cb(lv_event_t* e) {
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    soundPlay(SoundCue::TOUCH);
    showScreen(SCR_MAIN);
}

static void btn_back_to_menu_cb(lv_event_t* e) {
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    soundPlay(SoundCue::TOUCH);
    showScreen(SCR_MENU);
}

static void btn_back_to_system_cb(lv_event_t* e) {
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    soundPlay(SoundCue::TOUCH);
    showScreen(SCR_SYSTEM);
}

static void btn_flush_start_cb(lv_event_t* e) {
    if (lv_event_get_code(e) != LV_EVENT_CLICKED || is_brewing_active || is_flushing_active) return;
    executeStartFlush();
}

static void btn_flush_stop_cb(lv_event_t* e) {
    if (lv_event_get_code(e) != LV_EVENT_CLICKED || !is_flushing_active) return;
    executeStopFlush();
}

static void btn_tare_action_cb(lv_event_t* e) {
    if (lv_event_get_code(e) != LV_EVENT_CLICKED || is_brewing_active) return;
    executeTare();
}

static void btn_wifi_portal_cb(lv_event_t* e) {
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    soundPlay(SoundCue::TOUCH);
    requestStartSetupPortal();
}

static void btn_wifi_reset_cb(lv_event_t* e) {
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    soundPlay(SoundCue::TOUCH);
    getTelemetrySnapshot(s_ui_snap);
    if (!s_reset_wifi_armed || (uint32_t)(millis() - s_reset_wifi_armed_ms) > kResetArmTimeoutMs) {
        s_reset_wifi_armed = true;
        s_reset_wifi_armed_ms = millis();
        refreshWifiScreen(s_ui_snap, true);
    } else {
        s_reset_wifi_armed = false;
        showScreen(SCR_MAIN);
        requestResetWifiConfig();
    }
}

static void btn_portal_cancel_cb(lv_event_t* e) {
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    soundPlay(SoundCue::TOUCH);
    requestStopSetupPortal();
}

static void btn_host_rescan_cb(lv_event_t* e) {
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    soundPlay(SoundCue::TOUCH);
    if (lbl_host_status) {
        lv_label_set_text(lbl_host_status, "Scanning LAN...");
        lv_obj_set_style_text_color(lbl_host_status, lv_color_hex(kColCyan), 0);
    }
    requestControllerScan();
}

static void btn_host_close_cb(lv_event_t* e) {
    if (lv_event_get_code(e) == LV_EVENT_CLICKED && host_modal) {
        soundPlay(SoundCue::TOUCH);
        lv_obj_add_flag(host_modal, LV_OBJ_FLAG_HIDDEN);
    }
}

static void host_item_cb(lv_event_t* e) {
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    soundPlay(SoundCue::TOUCH);
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (idx < 0 || idx >= s_scan_cache.count) return;
    const DiscoveredController& item = s_scan_cache.items[idx];
    requestSetControllerHost(item.host, item.ip);
    if (host_modal) lv_obj_add_flag(host_modal, LV_OBJ_FLAG_HIDDEN);
}

// -----------------------------------------------------------------------------
// Screen Builders
// -----------------------------------------------------------------------------
static void createMainScreen(lv_obj_t* scr, const TelemetryData& initSnap) {
    scr_main = makeFullPage(scr);

    btn_brew = makeFullCircleBtn(scr_main, kColEmerald, kColEmeraldDark, kColEmeraldHi);
    lv_obj_add_event_cb(btn_brew, btn_brew_event_cb, LV_EVENT_PRESSED, nullptr);
    lv_obj_add_event_cb(btn_brew, btn_brew_event_cb, LV_EVENT_PRESSING, nullptr);
    lv_obj_add_event_cb(btn_brew, btn_brew_event_cb, LV_EVENT_RELEASED, nullptr);
    lv_obj_add_event_cb(btn_brew, btn_brew_event_cb, LV_EVENT_PRESS_LOST, nullptr);

    // Idle contents inside full-screen emerald circle
    brew_idle_box = makeFullPage(btn_brew);
    lv_obj_set_size(brew_idle_box, kHeroDia, kHeroDia);
    lv_obj_clear_flag(brew_idle_box, LV_OBJ_FLAG_CLICKABLE);

    lbl_prof_name = lv_label_create(brew_idle_box);
    lv_label_set_text(lbl_prof_name, safeProfileName(initSnap, initSnap.active_profile_idx));
    lv_obj_set_width(lbl_prof_name, 260);
    lv_label_set_long_mode(lbl_prof_name, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_set_style_text_align(lbl_prof_name, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(lbl_prof_name, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(lbl_prof_name, lv_color_hex(0xffffff), 0);
    lv_obj_align(lbl_prof_name, LV_ALIGN_TOP_MID, 0, 78);

    lv_obj_t* lbl_start = lv_label_create(brew_idle_box);
    lv_label_set_text(lbl_start, LV_SYMBOL_PLAY " START");
    lv_obj_set_style_text_font(lbl_start, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(lbl_start, lv_color_hex(0xffffff), 0);
    lv_obj_align(lbl_start, LV_ALIGN_CENTER, 0, -4);

    lbl_brew_idle_sub = lv_label_create(brew_idle_box);
    lv_label_set_text(lbl_brew_idle_sub, "TARGET 36g");
    lv_obj_set_style_text_font(lbl_brew_idle_sub, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(lbl_brew_idle_sub, lv_color_hex(kColEmeraldPale), 0);
    lv_obj_align(lbl_brew_idle_sub, LV_ALIGN_CENTER, 0, 56);

    lv_obj_t* lbl_menu_cue = lv_label_create(brew_idle_box);
    lv_label_set_text(lbl_menu_cue, "HOLD FOR MENU");
    lv_obj_set_style_text_font(lbl_menu_cue, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_menu_cue, lv_color_hex(kColEmeraldSoft), 0);
    lv_obj_align(lbl_menu_cue, LV_ALIGN_BOTTOM_MID, 0, -34);

    // Live brewing contents inside full-screen crimson circle
    brew_live_box = makeFullPage(btn_brew);
    lv_obj_set_size(brew_live_box, kHeroDia, kHeroDia);
    lv_obj_clear_flag(brew_live_box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(brew_live_box, LV_OBJ_FLAG_HIDDEN);

    lbl_brew_prof = lv_label_create(brew_live_box);
    lv_label_set_text(lbl_brew_prof, safeProfileName(initSnap, initSnap.active_profile_idx));
    lv_obj_set_width(lbl_brew_prof, 250);
    lv_label_set_long_mode(lbl_brew_prof, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_set_style_text_align(lbl_brew_prof, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(lbl_brew_prof, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(lbl_brew_prof, lv_color_hex(kColRosePale), 0);
    lv_obj_align(lbl_brew_prof, LV_ALIGN_TOP_MID, 0, 58);

    lbl_brew_time = lv_label_create(brew_live_box);
    lv_label_set_text(lbl_brew_time, "00:00.0");
    lv_obj_set_style_text_font(lbl_brew_time, &lv_font_montserrat_36, 0);
    lv_obj_set_style_text_color(lbl_brew_time, lv_color_hex(0xffffff), 0);
    lv_obj_align(lbl_brew_time, LV_ALIGN_TOP_MID, 0, 96);

    lv_obj_t* wt_row = lv_obj_create(brew_live_box);
    makeTransparent(wt_row);
    lv_obj_set_size(wt_row, LV_SIZE_CONTENT, 56);
    lv_obj_set_flex_flow(wt_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(wt_row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(wt_row, 6, 0);
    lv_obj_clear_flag(wt_row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(wt_row, LV_ALIGN_TOP_MID, 0, 148);

    lbl_brew_wt = lv_label_create(wt_row);
    lv_label_set_text(lbl_brew_wt, "0.0");
    lv_obj_set_style_text_font(lbl_brew_wt, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(lbl_brew_wt, lv_color_hex(0xffffff), 0);

    lbl_brew_tgt = lv_label_create(wt_row);
    lv_label_set_text(lbl_brew_tgt, "/ 36g");
    lv_obj_set_style_text_font(lbl_brew_tgt, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(lbl_brew_tgt, lv_color_hex(kColRosePale), 0);
    lv_obj_set_style_pad_bottom(lbl_brew_tgt, 6, 0);

    lbl_brew_pres = lv_label_create(brew_live_box);
    lv_label_set_text(lbl_brew_pres, "0.0 bar");
    lv_obj_set_style_text_font(lbl_brew_pres, &lv_font_montserrat_32, 0);
    lv_obj_set_style_text_color(lbl_brew_pres, lv_color_hex(0x7dd3fc), 0);
    lv_obj_align(lbl_brew_pres, LV_ALIGN_TOP_MID, 0, 218);

    lv_obj_t* lbl_stop_hint = lv_label_create(brew_live_box);
    lv_label_set_text(lbl_stop_hint, "TAP TO STOP");
    lv_obj_set_style_text_font(lbl_stop_hint, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(lbl_stop_hint, lv_color_hex(kColRoseSoft), 0);
    lv_obj_align(lbl_stop_hint, LV_ALIGN_TOP_MID, 0, 286);
}

static void createMenuScreen(lv_obj_t* scr) {
    scr_menu = makeFullPage(scr);
    lv_obj_add_flag(scr_menu, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t* card = makeCircleCard(scr_menu, kColSurface, kColBorderLight);

    lbl_menu_header = lv_label_create(card);
    lv_label_set_text(lbl_menu_header, "MENU  1 / 4");
    lv_obj_set_style_text_font(lbl_menu_header, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(lbl_menu_header, lv_color_hex(kColSubtle), 0);
    lv_obj_align(lbl_menu_header, LV_ALIGN_TOP_MID, 0, 54);

    menu_roller = makeWheelRoller(card, kColDim, LV_OPA_40);
    lv_roller_set_options(menu_roller, "Profile\nFlush\nTare\nSystem", LV_ROLLER_MODE_INFINITE);
    lv_roller_set_selected(menu_roller, 0, LV_ANIM_OFF);
    lv_obj_add_event_cb(menu_roller, menu_roller_event_cb, LV_EVENT_PRESSED, nullptr);
    lv_obj_add_event_cb(menu_roller, menu_roller_event_cb, LV_EVENT_PRESSING, nullptr);
    lv_obj_add_event_cb(menu_roller, menu_roller_event_cb, LV_EVENT_VALUE_CHANGED, nullptr);

    lbl_menu_detail = lv_label_create(card);
    lv_label_set_text(lbl_menu_detail, "");
    lv_obj_set_width(lbl_menu_detail, 280);
    lv_label_set_long_mode(lbl_menu_detail, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(lbl_menu_detail, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(lbl_menu_detail, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(lbl_menu_detail, lv_color_hex(kColCyanPale), 0);
    lv_obj_align(lbl_menu_detail, LV_ALIGN_TOP_MID, 0, 268);

    makeBottomActionRow(card, "OPEN", kColCyanDark, kColCyanDeep, kColCyan,
                        btn_back_to_main_cb, btn_menu_act_cb, &btn_menu_act, &lbl_menu_act);
}

static void createProfilesScreen(lv_obj_t* scr) {
    scr_profiles = makeFullPage(scr);
    lv_obj_add_flag(scr_profiles, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t* card = makeCircleCard(scr_profiles, kColCyanDark, kColCyan);

    lbl_prof_header = lv_label_create(card);
    lv_label_set_text(lbl_prof_header, "PROFILE");
    lv_obj_set_style_text_font(lbl_prof_header, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(lbl_prof_header, lv_color_hex(kColCyanPale), 0);
    lv_obj_align(lbl_prof_header, LV_ALIGN_TOP_MID, 0, 54);

    prof_roller = makeWheelRoller(card, kColCyanPale, LV_OPA_40);
    lv_obj_add_event_cb(prof_roller, prof_roller_event_cb, LV_EVENT_PRESSED, nullptr);
    lv_obj_add_event_cb(prof_roller, prof_roller_event_cb, LV_EVENT_PRESSING, nullptr);
    lv_obj_add_event_cb(prof_roller, prof_roller_event_cb, LV_EVENT_VALUE_CHANGED, nullptr);

    lbl_prof_empty = lv_label_create(card);
    lv_label_set_text(lbl_prof_empty, "No profiles loaded");
    lv_obj_set_style_text_font(lbl_prof_empty, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(lbl_prof_empty, lv_color_hex(kColCyanPale), 0);
    lv_obj_align(lbl_prof_empty, LV_ALIGN_TOP_MID, 0, 160);
    lv_obj_add_flag(lbl_prof_empty, LV_OBJ_FLAG_HIDDEN);

    lbl_prof_hint = lv_label_create(card);
    lv_label_set_text(lbl_prof_hint, "TAP CENTER OR SELECT");
    lv_obj_set_style_text_font(lbl_prof_hint, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_prof_hint, lv_color_hex(kColCyanPale), 0);
    lv_obj_align(lbl_prof_hint, LV_ALIGN_TOP_MID, 0, 268);

    makeBottomActionRow(card, "SELECT", kColEmerald, kColEmeraldDark, kColEmeraldHi,
                        btn_back_to_menu_cb, btn_prof_select_cb, &btn_prof_select);
}

static void createFlushScreen(lv_obj_t* scr) {
    scr_flush = makeFullPage(scr);
    lv_obj_add_flag(scr_flush, LV_OBJ_FLAG_HIDDEN);

    flush_card = makeCircleCard(scr_flush, kColSkyDark, kColSky);

    // Idle layout: title + big 1-tap START FLUSH pill + < BACK
    flush_idle_box = makeFullPage(flush_card);
    lv_obj_set_size(flush_idle_box, kHeroDia, kHeroDia);
    lv_obj_clear_flag(flush_idle_box, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t* hdr = lv_label_create(flush_idle_box);
    lv_label_set_text(hdr, "GROUPHEAD FLUSH");
    lv_obj_set_style_text_font(hdr, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(hdr, lv_color_hex(kColSkyPale), 0);
    lv_obj_align(hdr, LV_ALIGN_TOP_MID, 0, 74);

    lv_obj_t* sub = lv_label_create(flush_idle_box);
    lv_label_set_text(sub, LV_SYMBOL_TINT "  5.0 s");
    lv_obj_set_style_text_font(sub, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(sub, lv_color_hex(0xffffff), 0);
    lv_obj_align(sub, LV_ALIGN_TOP_MID, 0, 108);

    lv_obj_t* btn_start = lv_btn_create(flush_idle_box);
    lv_obj_set_size(btn_start, 244, 84);
    lv_obj_align(btn_start, LV_ALIGN_TOP_MID, 0, 174);
    lv_obj_set_style_bg_color(btn_start, lv_color_hex(kColSkyDeep), 0);
    lv_obj_set_style_bg_color(btn_start, lv_color_hex(0x075985), LV_STATE_PRESSED);
    lv_obj_set_style_border_color(btn_start, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_border_width(btn_start, 3, 0);
    lv_obj_set_style_radius(btn_start, 42, 0);
    lv_obj_set_style_shadow_width(btn_start, 0, 0);
    lv_obj_set_style_pad_all(btn_start, 0, 0);
    lv_obj_clear_flag(btn_start, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(btn_start, btn_flush_start_cb, LV_EVENT_CLICKED, nullptr);

    lv_obj_t* lbl_start = lv_label_create(btn_start);
    lv_label_set_text(lbl_start, "START FLUSH");
    lv_obj_set_style_text_font(lbl_start, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(lbl_start, lv_color_hex(0xffffff), 0);
    lv_obj_center(lbl_start);

    makeBackBtn(flush_idle_box, btn_back_to_menu_cb);

    // Active layout: whole circle is a 1-tap STOP button
    flush_live_btn = makeFullCircleBtn(scr_flush, kColCrimson, kColCrimsonDark, kColRoseHi);
    lv_obj_add_flag(flush_live_btn, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(flush_live_btn, btn_flush_stop_cb, LV_EVENT_CLICKED, nullptr);

    lv_obj_t* fl_hdr = lv_label_create(flush_live_btn);
    lv_label_set_text(fl_hdr, "FLUSHING");
    lv_obj_set_style_text_font(fl_hdr, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(fl_hdr, lv_color_hex(kColRosePale), 0);
    lv_obj_align(fl_hdr, LV_ALIGN_TOP_MID, 0, 90);

    lbl_flush_timer = lv_label_create(flush_live_btn);
    lv_label_set_text(lbl_flush_timer, "05.0s");
    lv_obj_set_style_text_font(lbl_flush_timer, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(lbl_flush_timer, lv_color_hex(0xffffff), 0);
    lv_obj_align(lbl_flush_timer, LV_ALIGN_CENTER, 0, -6);

    lv_obj_t* fl_stop = lv_label_create(flush_live_btn);
    lv_label_set_text(fl_stop, "TAP TO STOP");
    lv_obj_set_style_text_font(fl_stop, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(fl_stop, lv_color_hex(kColRoseSoft), 0);
    lv_obj_align(fl_stop, LV_ALIGN_CENTER, 0, 58);
}

static void createTareScreen(lv_obj_t* scr) {
    scr_tare = makeFullPage(scr);
    lv_obj_add_flag(scr_tare, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t* card = makeCircleCard(scr_tare, kColPurpleDark, kColPurpleLight);

    lv_obj_t* hdr = lv_label_create(card);
    lv_label_set_text(hdr, "SCALE TARE");
    lv_obj_set_style_text_font(hdr, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(hdr, lv_color_hex(kColPurplePale), 0);
    lv_obj_align(hdr, LV_ALIGN_TOP_MID, 0, 68);

    lbl_tare_wt = lv_label_create(card);
    lv_label_set_text(lbl_tare_wt, "SCALE OFF");
    lv_obj_set_style_text_font(lbl_tare_wt, &lv_font_montserrat_36, 0);
    lv_obj_set_style_text_color(lbl_tare_wt, lv_color_hex(kColPurplePale), 0);
    lv_obj_align(lbl_tare_wt, LV_ALIGN_TOP_MID, 0, 102);

    lv_obj_t* btn_tare = lv_btn_create(card);
    lv_obj_set_size(btn_tare, 244, 84);
    lv_obj_align(btn_tare, LV_ALIGN_TOP_MID, 0, 174);
    lv_obj_set_style_bg_color(btn_tare, lv_color_hex(kColPurpleDeep), 0);
    lv_obj_set_style_bg_color(btn_tare, lv_color_hex(0x581c87), LV_STATE_PRESSED);
    lv_obj_set_style_border_color(btn_tare, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_border_width(btn_tare, 3, 0);
    lv_obj_set_style_radius(btn_tare, 42, 0);
    lv_obj_set_style_shadow_width(btn_tare, 0, 0);
    lv_obj_set_style_pad_all(btn_tare, 0, 0);
    lv_obj_clear_flag(btn_tare, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(btn_tare, btn_tare_action_cb, LV_EVENT_CLICKED, nullptr);

    lbl_tare_btn = lv_label_create(btn_tare);
    lv_label_set_text(lbl_tare_btn, "TARE SCALE");
    lv_obj_set_style_text_font(lbl_tare_btn, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(lbl_tare_btn, lv_color_hex(0xffffff), 0);
    lv_obj_center(lbl_tare_btn);

    makeBackBtn(card, btn_back_to_menu_cb);
}

static void createSystemScreen(lv_obj_t* scr) {
    scr_system = makeFullPage(scr);
    lv_obj_add_flag(scr_system, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t* card = makeCircleCard(scr_system, kColSurface, kColIndigoLight);

    lbl_sys_header = lv_label_create(card);
    lv_label_set_text(lbl_sys_header, "SYSTEM  1 / 6");
    lv_obj_set_style_text_font(lbl_sys_header, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(lbl_sys_header, lv_color_hex(kColIndigoPale), 0);
    lv_obj_align(lbl_sys_header, LV_ALIGN_TOP_MID, 0, 54);

    sys_roller = makeWheelRoller(card, kColDim, LV_OPA_40);
    lv_roller_set_options(sys_roller,
                          "Find Controller\nWi-Fi Setup\nBrightness\nSound\nRotation\nSimulation",
                          LV_ROLLER_MODE_INFINITE);
    lv_roller_set_selected(sys_roller, 0, LV_ANIM_OFF);
    lv_obj_add_event_cb(sys_roller, sys_roller_event_cb, LV_EVENT_PRESSED, nullptr);
    lv_obj_add_event_cb(sys_roller, sys_roller_event_cb, LV_EVENT_PRESSING, nullptr);
    lv_obj_add_event_cb(sys_roller, sys_roller_event_cb, LV_EVENT_VALUE_CHANGED, nullptr);

    lbl_sys_detail = lv_label_create(card);
    lv_label_set_text(lbl_sys_detail, "Not connected");
    lv_obj_set_width(lbl_sys_detail, 280);
    lv_label_set_long_mode(lbl_sys_detail, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(lbl_sys_detail, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(lbl_sys_detail, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(lbl_sys_detail, lv_color_hex(kColGold), 0);
    lv_obj_align(lbl_sys_detail, LV_ALIGN_TOP_MID, 0, 268);

    makeBottomActionRow(card, "SCAN", kColCyanDark, kColCyanDeep, kColCyan,
                        btn_back_to_menu_cb, btn_sys_act_cb, &btn_sys_act, &lbl_sys_act);
}

static void createWifiScreen(lv_obj_t* scr) {
    scr_wifi = makeFullPage(scr);
    lv_obj_add_flag(scr_wifi, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t* card = makeCircleCard(scr_wifi, kColSkyDeep, kColSky);

    lv_obj_t* hdr = lv_label_create(card);
    lv_label_set_text(hdr, LV_SYMBOL_WIFI "  WI-FI");
    lv_obj_set_style_text_font(hdr, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(hdr, lv_color_hex(0xffffff), 0);
    lv_obj_align(hdr, LV_ALIGN_TOP_MID, 0, 62);

    lbl_wifi_status = lv_label_create(card);
    lv_label_set_text(lbl_wifi_status, "Not connected");
    lv_obj_set_width(lbl_wifi_status, 270);
    lv_label_set_long_mode(lbl_wifi_status, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(lbl_wifi_status, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(lbl_wifi_status, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(lbl_wifi_status, lv_color_hex(kColSkyPale), 0);
    lv_obj_align(lbl_wifi_status, LV_ALIGN_TOP_MID, 0, 96);

    lv_obj_t* btn_portal = lv_btn_create(card);
    lv_obj_set_size(btn_portal, 256, 58);
    lv_obj_align(btn_portal, LV_ALIGN_TOP_MID, 0, 146);
    lv_obj_set_style_bg_color(btn_portal, lv_color_hex(kColBg), 0);
    lv_obj_set_style_bg_opa(btn_portal, LV_OPA_70, 0);
    lv_obj_set_style_bg_color(btn_portal, lv_color_hex(0x075985), LV_STATE_PRESSED);
    lv_obj_set_style_border_color(btn_portal, lv_color_hex(kColSky), 0);
    lv_obj_set_style_border_width(btn_portal, 2, 0);
    lv_obj_set_style_radius(btn_portal, 29, 0);
    lv_obj_set_style_pad_all(btn_portal, 0, 0);
    lv_obj_clear_flag(btn_portal, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(btn_portal, btn_wifi_portal_cb, LV_EVENT_CLICKED, nullptr);

    lv_obj_t* lbl_portal = lv_label_create(btn_portal);
    lv_label_set_text(lbl_portal, "WIFI SETUP PORTAL");
    lv_obj_set_style_text_font(lbl_portal, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(lbl_portal, lv_color_hex(0xffffff), 0);
    lv_obj_center(lbl_portal);

    btn_wifi_reset = lv_btn_create(card);
    lv_obj_set_size(btn_wifi_reset, 256, 58);
    lv_obj_align(btn_wifi_reset, LV_ALIGN_TOP_MID, 0, 220);
    lv_obj_set_style_bg_color(btn_wifi_reset, lv_color_hex(0x4c0519), 0);
    lv_obj_set_style_bg_opa(btn_wifi_reset, LV_OPA_90, 0);
    lv_obj_set_style_bg_color(btn_wifi_reset, lv_color_hex(kColCrimson), LV_STATE_PRESSED);
    lv_obj_set_style_border_color(btn_wifi_reset, lv_color_hex(kColRose), 0);
    lv_obj_set_style_border_width(btn_wifi_reset, 2, 0);
    lv_obj_set_style_radius(btn_wifi_reset, 29, 0);
    lv_obj_set_style_pad_all(btn_wifi_reset, 0, 0);
    lv_obj_clear_flag(btn_wifi_reset, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(btn_wifi_reset, btn_wifi_reset_cb, LV_EVENT_CLICKED, nullptr);

    lbl_wifi_reset = lv_label_create(btn_wifi_reset);
    lv_label_set_text(lbl_wifi_reset, "RESET WIFI");
    lv_obj_set_style_text_font(lbl_wifi_reset, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(lbl_wifi_reset, lv_color_hex(kColRosePale), 0);
    lv_obj_center(lbl_wifi_reset);

    makeBackBtn(card, btn_back_to_system_cb);
}

// -----------------------------------------------------------------------------
// Modal Builders (matching full-screen 394x394 style)
// -----------------------------------------------------------------------------
static void createHostModal(lv_obj_t* scr) {
    host_modal = makeModalBackdrop(scr);

    lv_obj_t* card = makeCircleCard(host_modal, kColCyanDark, kColCyan);

    lv_obj_t* title = lv_label_create(card);
    lv_label_set_text(title, "CONTROLLERS");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(kColCyanPale), 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 52);

    lbl_host_status = lv_label_create(card);
    lv_label_set_text(lbl_host_status, "Scanning LAN...");
    lv_obj_set_width(lbl_host_status, 270);
    lv_obj_set_style_text_align(lbl_host_status, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(lbl_host_status, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(lbl_host_status, lv_color_hex(0xffffff), 0);
    lv_obj_align(lbl_host_status, LV_ALIGN_TOP_MID, 0, 74);

    host_list = lv_obj_create(card);
    lv_obj_set_size(host_list, 286, 176);
    lv_obj_align(host_list, LV_ALIGN_TOP_MID, 0, 106);
    lv_obj_set_style_bg_opa(host_list, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(host_list, 0, 0);
    lv_obj_set_style_pad_all(host_list, 4, 0);
    lv_obj_set_style_pad_row(host_list, 8, 0);
    lv_obj_set_flex_flow(host_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(host_list, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollbar_mode(host_list, LV_SCROLLBAR_MODE_AUTO);

    lv_obj_t* row = lv_obj_create(card);
    makeTransparent(row);
    lv_obj_set_size(row, 248, 48);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 12, 0);
    lv_obj_align(row, LV_ALIGN_TOP_MID, 0, 302);

    auto makeOverlayPill = [&](lv_obj_t* parent, const char* txt, lv_coord_t w, lv_coord_t h,
                               uint32_t borderCol, uint32_t txtCol, lv_event_cb_t cb,
                               lv_obj_t** outLbl = nullptr) -> lv_obj_t* {
        lv_obj_t* b = lv_btn_create(parent);
        lv_obj_set_size(b, w, h);
        lv_obj_set_style_bg_color(b, lv_color_hex(kColBg), 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_70, 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(0x1f2b3d), LV_STATE_PRESSED);
        lv_obj_set_style_border_color(b, lv_color_hex(borderCol), 0);
        lv_obj_set_style_border_width(b, 2, 0);
        lv_obj_set_style_radius(b, h / 2, 0);
        lv_obj_set_style_pad_all(b, 0, 0);
        lv_obj_set_ext_click_area(b, 8);
        lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE);
        if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, nullptr);

        lv_obj_t* l = lv_label_create(b);
        lv_label_set_text(l, txt);
        lv_obj_set_style_text_font(l, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(l, lv_color_hex(txtCol), 0);
        lv_obj_center(l);
        if (outLbl) *outLbl = l;
        return b;
    };

    btn_host_scan = makeOverlayPill(row, "RESCAN", 116, 44, kColCyan, kColCyan, btn_host_rescan_cb, &lbl_host_scan);
    makeOverlayPill(row, "BACK", 116, 44, 0xffffff, 0xffffff, btn_host_close_cb);
}

static void createPortalModal(lv_obj_t* scr) {
    portal_modal = makeModalBackdrop(scr);

    lv_obj_t* card = makeCircleCard(portal_modal, kColSkyDeep, kColSky);

    lv_obj_t* title = lv_label_create(card);
    lv_label_set_text(title, LV_SYMBOL_WIFI "  WIFI SETUP");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0xffffff), 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 60);

    lv_obj_t* sub = lv_label_create(card);
    lv_label_set_text(sub, "JOIN WI-FI NETWORK");
    lv_obj_set_style_text_font(sub, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(sub, lv_color_hex(kColSkyPale), 0);
    lv_obj_align(sub, LV_ALIGN_TOP_MID, 0, 114);

    lbl_portal_ssid = lv_label_create(card);
    lv_label_set_text(lbl_portal_ssid, "SmartBrew-Display-Setup");
    lv_obj_set_width(lbl_portal_ssid, 310);
    lv_label_set_long_mode(lbl_portal_ssid, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(lbl_portal_ssid, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(lbl_portal_ssid, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(lbl_portal_ssid, lv_color_hex(kColGold), 0);
    lv_obj_align(lbl_portal_ssid, LV_ALIGN_TOP_MID, 0, 140);

    lv_obj_t* open_lbl = lv_label_create(card);
    lv_label_set_text(open_lbl, "OPEN IN BROWSER");
    lv_obj_set_style_text_font(open_lbl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(open_lbl, lv_color_hex(kColSkyPale), 0);
    lv_obj_align(open_lbl, LV_ALIGN_TOP_MID, 0, 196);

    lv_obj_t* ip_lbl = lv_label_create(card);
    lv_label_set_text(ip_lbl, "http://192.168.4.1");
    lv_obj_set_style_text_font(ip_lbl, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(ip_lbl, lv_color_hex(0xffffff), 0);
    lv_obj_align(ip_lbl, LV_ALIGN_TOP_MID, 0, 222);

    lv_obj_t* btn_cancel = lv_btn_create(card);
    lv_obj_set_size(btn_cancel, 156, 48);
    lv_obj_align(btn_cancel, LV_ALIGN_TOP_MID, 0, 300);
    lv_obj_set_style_bg_color(btn_cancel, lv_color_hex(kColBg), 0);
    lv_obj_set_style_bg_opa(btn_cancel, LV_OPA_70, 0);
    lv_obj_set_style_bg_color(btn_cancel, lv_color_hex(kColCrimson), LV_STATE_PRESSED);
    lv_obj_set_style_border_color(btn_cancel, lv_color_hex(kColRoseHi), 0);
    lv_obj_set_style_border_width(btn_cancel, 2, 0);
    lv_obj_set_style_radius(btn_cancel, 24, 0);
    lv_obj_set_style_pad_all(btn_cancel, 0, 0);
    lv_obj_set_ext_click_area(btn_cancel, 10);
    lv_obj_clear_flag(btn_cancel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(btn_cancel, btn_portal_cancel_cb, LV_EVENT_CLICKED, nullptr);

    lv_obj_t* lbl_cancel = lv_label_create(btn_cancel);
    lv_label_set_text(lbl_cancel, "CANCEL");
    lv_obj_set_style_text_font(lbl_cancel, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(lbl_cancel, lv_color_hex(0xffffff), 0);
    lv_obj_center(lbl_cancel);
}

// -----------------------------------------------------------------------------
// Main UI Construction
// -----------------------------------------------------------------------------
void createEspressoUi() {
    lv_obj_t* scr = lv_scr_act();
    lv_obj_set_style_bg_color(scr, lv_color_hex(kColBg), 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    getTelemetrySnapshot(s_ui_snap);

    // Screens
    createMainScreen(scr, s_ui_snap);
    createMenuScreen(scr);
    createProfilesScreen(scr);
    createFlushScreen(scr);
    createTareScreen(scr);
    createSystemScreen(scr);
    createWifiScreen(scr);

    // Fixed Top-Layer Chrome (outer ring + compact status pill)
    arc_progress = lv_arc_create(scr);
    lv_obj_set_size(arc_progress, 410, 410);
    lv_obj_center(arc_progress);
    lv_arc_set_bg_angles(arc_progress, 0, 360);
    lv_arc_set_rotation(arc_progress, 270);
    lv_arc_set_range(arc_progress, 0, 1000);
    lv_arc_set_value(arc_progress, 0);
    lv_obj_remove_style(arc_progress, nullptr, LV_PART_KNOB);
    lv_obj_clear_flag(arc_progress, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_color(arc_progress, lv_color_hex(kColSurfaceAlt), LV_PART_MAIN);
    lv_obj_set_style_arc_width(arc_progress, 7, LV_PART_MAIN);
    lv_obj_set_style_arc_color(arc_progress, lv_color_hex(kColAmber), LV_PART_INDICATOR);
    lv_obj_set_style_arc_width(arc_progress, 7, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(arc_progress, true, LV_PART_INDICATOR);

    status_pill = lv_obj_create(scr);
    lv_obj_set_size(status_pill, LV_SIZE_CONTENT, 26);
    lv_obj_set_style_bg_color(status_pill, lv_color_hex(kColBg), 0);
    lv_obj_set_style_bg_opa(status_pill, LV_OPA_60, 0);
    lv_obj_set_style_border_width(status_pill, 0, 0);
    lv_obj_set_style_radius(status_pill, 13, 0);
    lv_obj_set_style_pad_hor(status_pill, 10, 0);
    lv_obj_set_style_pad_ver(status_pill, 0, 0);
    lv_obj_set_flex_flow(status_pill, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(status_pill, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(status_pill, 8, 0);
    lv_obj_clear_flag(status_pill, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(status_pill, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(status_pill, LV_ALIGN_TOP_MID, 0, 26);

    img_mcu = lv_img_create(status_pill);
    lv_img_set_src(img_mcu, &img_portafilter_icon);
    lv_obj_set_style_img_recolor(img_mcu, lv_color_hex(kColRose), LV_PART_MAIN);
    lv_obj_set_style_img_recolor_opa(img_mcu, LV_OPA_COVER, LV_PART_MAIN);

    lv_obj_t* scale_grp = lv_obj_create(status_pill);
    makeTransparent(scale_grp);
    lv_obj_set_size(scale_grp, LV_SIZE_CONTENT, 18);
    lv_obj_set_flex_flow(scale_grp, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(scale_grp, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(scale_grp, 4, 0);
    lv_obj_clear_flag(scale_grp, LV_OBJ_FLAG_CLICKABLE);

    dot_scale = lv_obj_create(scale_grp);
    lv_obj_set_size(dot_scale, 8, 8);
    lv_obj_set_style_radius(dot_scale, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(dot_scale, lv_color_hex(kColMuted), 0);
    lv_obj_set_style_border_width(dot_scale, 0, 0);
    lv_obj_clear_flag(dot_scale, LV_OBJ_FLAG_CLICKABLE);

    lbl_scale_status = lv_label_create(scale_grp);
    lv_label_set_text(lbl_scale_status, "SCALE");
    lv_obj_set_style_text_font(lbl_scale_status, &lv_font_montserrat_10, 0);
    lv_obj_set_style_text_color(lbl_scale_status, lv_color_hex(kColMuted), 0);

    lbl_sim_badge = lv_label_create(status_pill);
    lv_label_set_text(lbl_sim_badge, "SIM");
    lv_obj_set_style_text_font(lbl_sim_badge, &lv_font_montserrat_10, 0);
    lv_obj_set_style_text_color(lbl_sim_badge, lv_color_hex(kColCyan), 0);
    lv_obj_add_flag(lbl_sim_badge, LV_OBJ_FLAG_HIDDEN);

    // Modals (top-most layer)
    createHostModal(scr);
    createPortalModal(scr);

    setBrewButtonVisual(false);
    setFlushVisual(false);
    showScreen(SCR_MAIN);
}

// -----------------------------------------------------------------------------
// Controller Scan Modal Updates
// -----------------------------------------------------------------------------
bool hostModalVisible() {
    return host_modal && !lv_obj_has_flag(host_modal, LV_OBJ_FLAG_HIDDEN);
}

void updateEspressoUiControllerScan(const ControllerScanState& scan) {
    if (!hostModalVisible() || !lbl_host_status || !host_list) return;

    static uint32_t last_seq = 0;
    static bool last_scanning = false;
    if (scan.seq == last_seq && scan.scanning == last_scanning) return;
    last_seq = scan.seq;
    last_scanning = scan.scanning;
    s_scan_cache = scan;

    if (btn_host_scan) {
        if (scan.scanning) lv_obj_add_state(btn_host_scan, LV_STATE_DISABLED);
        else lv_obj_clear_state(btn_host_scan, LV_STATE_DISABLED);
    }
    if (lbl_host_scan) {
        lv_label_set_text(lbl_host_scan, scan.scanning ? "..." : "RESCAN");
    }

    if (scan.scanning) {
        lv_label_set_text(lbl_host_status, "Scanning LAN...");
        lv_obj_set_style_text_color(lbl_host_status, lv_color_hex(0xffffff), 0);
        return;
    }

    char curHost[64] = "";
    char curIp[24] = "";
    getControllerHost(curHost, sizeof(curHost));
    getControllerResolvedIp(curIp, sizeof(curIp));

    if (scan.count <= 0) {
        lv_label_set_text(lbl_host_status, "No controllers found");
        lv_obj_set_style_text_color(lbl_host_status, lv_color_hex(kColGold), 0);
    } else {
        char stBuf[40];
        snprintf(stBuf, sizeof(stBuf), "Found %d controller%s", scan.count, scan.count == 1 ? "" : "s");
        lv_label_set_text(lbl_host_status, stBuf);
        lv_obj_set_style_text_color(lbl_host_status, lv_color_hex(kColEmeraldSoft), 0);
    }

    lv_obj_clean(host_list);
    for (int i = 0; i < scan.count; ++i) {
        const DiscoveredController& item = scan.items[i];
        const bool isActive = (strcasecmp(item.host, curHost) == 0) ||
                              (curIp[0] != '\0' && strcmp(item.ip, curIp) == 0 && strcasecmp(curHost, item.ip) == 0);

        lv_obj_t* row = lv_btn_create(host_list);
        lv_obj_set_size(row, 266, 58);
        lv_obj_set_style_bg_color(row, lv_color_hex(kColBg), 0);
        lv_obj_set_style_bg_opa(row, LV_OPA_60, 0);
        lv_obj_set_style_bg_color(row, lv_color_hex(0x1f2b3d), LV_STATE_PRESSED);
        lv_obj_set_style_border_color(row, lv_color_hex(isActive ? kColEmeraldHi : kColCyanPale), 0);
        lv_obj_set_style_border_opa(row, isActive ? LV_OPA_COVER : LV_OPA_60, 0);
        lv_obj_set_style_border_width(row, 2, 0);
        lv_obj_set_style_radius(row, 29, 0);
        lv_obj_set_style_pad_hor(row, 18, 0);
        lv_obj_set_style_pad_ver(row, 6, 0);
        lv_obj_set_style_pad_row(row, 2, 0);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_event_cb(row, host_item_cb, LV_EVENT_CLICKED, (void*)(intptr_t)i);

        lv_obj_t* lh = lv_label_create(row);
        lv_label_set_text(lh, item.host);
        lv_obj_set_width(lh, 226);
        lv_label_set_long_mode(lh, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_font(lh, &lv_font_montserrat_16, 0);
        lv_obj_set_style_text_color(lh, lv_color_hex(isActive ? kColEmeraldSoft : 0xffffff), 0);

        lv_obj_t* lip = lv_label_create(row);
        lv_label_set_text(lip, item.ip);
        lv_obj_set_style_text_font(lip, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(lip, lv_color_hex(kColSubtle), 0);
    }
}

// -----------------------------------------------------------------------------
// Live Telemetry Update (~33 Hz)
// -----------------------------------------------------------------------------
void updateEspressoUiTelemetry(const TelemetryData& data) {
    const uint32_t now = millis();

    // Update main-screen hold-for-menu arc sweep
    if (s_brew_press_active && g_touch_down) {
        updateMainMenuHold(now);
    }

    // 0. Captive Portal overlay
    if (data.in_setup_portal != s_last_portal_mode) {
        s_last_portal_mode = data.in_setup_portal;
        if (portal_modal) {
            if (data.in_setup_portal) {
                if (lbl_portal_ssid) lv_label_set_text(lbl_portal_ssid, data.portal_ssid);
                lv_obj_clear_flag(portal_modal, LV_OBJ_FLAG_HIDDEN);
                lv_obj_move_foreground(portal_modal);
            } else {
                lv_obj_add_flag(portal_modal, LV_OBJ_FLAG_HIDDEN);
            }
        }
    }

    // 1. Compact connection indicators
    if (!s_last_mcu_init || data.mcu_connected != s_last_mcu_conn) {
        s_last_mcu_init = true;
        s_last_mcu_conn = data.mcu_connected;
        if (img_mcu) {
            lv_obj_set_style_img_recolor(img_mcu, lv_color_hex(data.mcu_connected ? kColEmerald : kColRose), LV_PART_MAIN);
        }
    }
    if (!s_last_scale_init || data.scale_conn != s_last_scale_conn) {
        s_last_scale_init = true;
        s_last_scale_conn = data.scale_conn;
        const uint32_t col = data.scale_conn ? kColEmerald : kColMuted;
        if (dot_scale) lv_obj_set_style_bg_color(dot_scale, lv_color_hex(col), 0);
        if (lbl_scale_status) lv_obj_set_style_text_color(lbl_scale_status, lv_color_hex(col), 0);
    }
    if (lbl_sim_badge && data.simulation_mode != s_last_sim_badge) {
        s_last_sim_badge = data.simulation_mode;
        if (data.simulation_mode) lv_obj_clear_flag(lbl_sim_badge, LV_OBJ_FLAG_HIDDEN);
        else                      lv_obj_add_flag(lbl_sim_badge, LV_OBJ_FLAG_HIDDEN);
    }

    // 2. Profile sync
    const char* pName = safeProfileName(data, data.active_profile_idx);
    if (strcmp(pName, s_last_profile_name) != 0) {
        strlcpy(s_last_profile_name, pName, sizeof(s_last_profile_name));
        if (lbl_prof_name) lv_label_set_text(lbl_prof_name, pName);
        if (lbl_brew_prof) lv_label_set_text(lbl_brew_prof, pName);
    }
    if (data.active_profile_idx != s_last_prof_idx || data.total_profiles != s_last_prof_total) {
        s_last_prof_idx = data.active_profile_idx;
        s_last_prof_total = data.total_profiles;
    }
    if (data.active_profile_id[0] != '\0' && strcasecmp(data.active_profile_id, s_last_profile_id) != 0) {
        bool hadPrev = (s_last_profile_id[0] != '\0');
        strlcpy(s_last_profile_id, data.active_profile_id, sizeof(s_last_profile_id));
        if (hadPrev && !is_brewing_active && !data.brew_active && !data.weight_settling) {
            clearHeldShotDisplay();
        }
    }
    if (s_screen == SCR_PROFILES) {
        if (computeProfileNamesSignature(data) != s_last_prof_sig) {
            rebuildProfileWheel(data, false);
        } else {
            refreshProfileWheelMeta(data, false);
        }
    }

    // 3. Synchronize Brew state (auto-jump to SCR_MAIN if started remotely)
    bool effectiveBrewActive = data.brew_active;
    if (s_local_stop_pending_ms != 0) {
        if (!data.brew_active || (uint32_t)(now - s_local_stop_pending_ms) > 2500) {
            s_local_stop_pending_ms = 0;
        } else {
            effectiveBrewActive = false;
        }
    }

    if (effectiveBrewActive && !is_brewing_active) {
        cancelMenuHold();
        is_brewing_active = true;
        clearHeldShotDisplay();
        if (host_modal) lv_obj_add_flag(host_modal, LV_OBJ_FLAG_HIDDEN);
        showScreen(SCR_MAIN);
        setBrewButtonVisual(true);
        soundPlay(SoundCue::START);
    } else if (!effectiveBrewActive && is_brewing_active) {
        is_brewing_active = false;
        if (s_last_disp_wt > 0.1f) {
            s_hold_shot_weight = true;
            s_held_weight = s_last_disp_wt;
        }
        float finalTime = std::max(data.shot_time, s_max_shot_time_observed);
        if (finalTime > 0.1f) {
            s_hold_shot_time = true;
            s_held_time = finalTime;
        }
        setBrewButtonVisual(false);
        const bool aborted = (strcmp(data.state, "ABORT") == 0 ||
                              strcmp(data.state, "FAULT") == 0 ||
                              strcmp(data.state, "STOPPED") == 0);
        soundPlay(aborted ? SoundCue::STOP : SoundCue::END);
    }

    // 4. Synchronize Flush state (auto-jump to SCR_FLUSH if started remotely)
    const bool mcuFlushing = (strcmp(data.state, "FLUSHING") == 0 || strcmp(data.state, "FLUSH") == 0);
    if (mcuFlushing) s_mcu_flush_seen = true;

    if (mcuFlushing && !is_flushing_active) {
        cancelMenuHold();
        is_flushing_active = true;
        s_flush_start_ms = now;
        if (host_modal) lv_obj_add_flag(host_modal, LV_OBJ_FLAG_HIDDEN);
        showScreen(SCR_FLUSH);
        setFlushVisual(true);
    } else if (!mcuFlushing && is_flushing_active &&
               (s_mcu_flush_seen || (uint32_t)(now - s_flush_start_ms) > 1200)) {
        is_flushing_active = false;
        s_mcu_flush_seen = false;
        setFlushVisual(false);
        setArcValueAndColor(0, kColAmber);
    }

    if (is_flushing_active) {
        uint32_t elapsed = now - s_flush_start_ms;
        uint32_t totalMs = (uint32_t)(kFlushDurationS * 1000.0f);
        if (elapsed >= totalMs && !mcuFlushing) {
            is_flushing_active = false;
            s_mcu_flush_seen = false;
            setFlushVisual(false);
            setArcValueAndColor(0, kColAmber);
        } else {
            uint32_t rxAge = (data.rx_millis > 0 && now > data.rx_millis)
                             ? std::min<uint32_t>(600U, now - data.rx_millis) : 0;
            float rem = (mcuFlushing && data.t_ms > 0)
                        ? ((data.t_ms > rxAge) ? ((data.t_ms - rxAge) / 1000.0f) : 0.0f)
                        : ((totalMs > elapsed) ? ((totalMs - elapsed) / 1000.0f) : 0.0f);
            char buf[16];
            snprintf(buf, sizeof(buf), "%04.1fs", rem);
            if (lbl_flush_timer && strcmp(buf, s_last_flush_timer) != 0) {
                strlcpy(s_last_flush_timer, buf, sizeof(s_last_flush_timer));
                lv_label_set_text(lbl_flush_timer, buf);
            }
            int flushArc = (int)((1.0f - (rem / kFlushDurationS)) * 1000.0f);
            if (!s_menu_hold_visual) {
                setArcValueAndColor(flushArc, kColSky);
            }
        }
    }

    // 5. Monotonic Shot Timer
    if (!effectiveBrewActive && s_hold_shot_time && data.shot_time > s_held_time) {
        s_held_time = data.shot_time;
    }
    float displayT = effectiveBrewActive ? data.shot_time : (s_hold_shot_time ? s_held_time : 0.0f);
    if (effectiveBrewActive && data.rx_millis > 0) {
        uint32_t deltaMs = now - data.rx_millis;
        if (deltaMs < 600) displayT += (float)deltaMs / 1000.0f;
    }
    if (effectiveBrewActive) {
        if (displayT > s_max_shot_time_observed) s_max_shot_time_observed = displayT;
        displayT = s_max_shot_time_observed;
    } else {
        s_max_shot_time_observed = 0.0f;
    }

    // 6. Weight, Pressure & Outer Progress Ring
    const bool hasFault = (strcmp(data.state, "FAULT") == 0);
    const float targetWt = (data.target_weight > 0.0f) ? data.target_weight : 36.0f;

    if (!is_flushing_active && !mcuFlushing) {
        const bool inStarting = (strcmp(data.state, "STARTING") == 0 || (data.brew_active && data.shot_time < 0.15f));
        const float rawWt = inStarting ? 0.0f : data.weight;

        float desiredWt = rawWt;
        if (s_hold_shot_weight) {
            if (rawWt > s_held_weight) s_held_weight = rawWt;
            desiredWt = s_held_weight;
        }

        if (data.brew_active && !inStarting) {
            if (rawWt > s_max_shot_weight) s_max_shot_weight = rawWt;
            float stableTarget = (rawWt < s_max_shot_weight - 2.0f) ? rawWt : s_max_shot_weight;
            s_smooth_wt += (stableTarget - s_smooth_wt) * 0.45f;
            s_smooth_p  += (data.pressure - s_smooth_p) * 0.40f;
        } else {
            s_smooth_wt = inStarting ? 0.0f : desiredWt;
            s_smooth_p  = data.pressure;
            if (!data.brew_active) s_max_shot_weight = 0.0f;
        }

        const bool atTarget = (s_smooth_wt >= targetWt && targetWt > 0.0f &&
                               (effectiveBrewActive || data.weight_settling || s_hold_shot_weight));

        if (effectiveBrewActive) {
            int m = (int)(displayT / 60.0f);
            float s = displayT - (m * 60.0f);
            char tBuf[16];
            snprintf(tBuf, sizeof(tBuf), "%02d:%04.1f", m, s);
            if (lbl_brew_time && strcmp(tBuf, s_last_time_text) != 0) {
                strlcpy(s_last_time_text, tBuf, sizeof(s_last_time_text));
                lv_label_set_text(lbl_brew_time, tBuf);
            }

            if (lbl_brew_wt && std::abs(s_smooth_wt - s_last_disp_wt) >= 0.04f) {
                s_last_disp_wt = s_smooth_wt;
                char wBuf[16];
                snprintf(wBuf, sizeof(wBuf), "%.1f", s_smooth_wt);
                lv_label_set_text(lbl_brew_wt, wBuf);
            }
            uint32_t wtCol = atTarget ? kColGold : 0xffffff;
            if (lbl_brew_wt && wtCol != s_last_wt_color) {
                s_last_wt_color = wtCol;
                lv_obj_set_style_text_color(lbl_brew_wt, lv_color_hex(wtCol), 0);
            }
            char tgtShort[12];
            formatTargetWeight(tgtShort, sizeof(tgtShort), targetWt);
            char tgtBuf[20];
            snprintf(tgtBuf, sizeof(tgtBuf), "/ %s", tgtShort);
            if (lbl_brew_tgt && strcmp(tgtBuf, s_last_tgt_text) != 0) {
                strlcpy(s_last_tgt_text, tgtBuf, sizeof(s_last_tgt_text));
                lv_label_set_text(lbl_brew_tgt, tgtBuf);
            }

            if (lbl_brew_pres && std::abs(s_smooth_p - s_last_disp_p) >= 0.04f) {
                s_last_disp_p = s_smooth_p;
                char pBuf[16];
                snprintf(pBuf, sizeof(pBuf), "%.1f bar", std::max(0.0f, s_smooth_p));
                lv_label_set_text(lbl_brew_pres, pBuf);
            }
        } else {
            char idleSub[40];
            if (s_hold_shot_weight || data.weight_settling) {
                snprintf(idleSub, sizeof(idleSub), "%.1fg  |  %.1fs", s_smooth_wt, displayT);
            } else {
                char tgtShort[12];
                formatTargetWeight(tgtShort, sizeof(tgtShort), targetWt);
                snprintf(idleSub, sizeof(idleSub), "TARGET %s", tgtShort);
            }
            if (lbl_brew_idle_sub && strcmp(idleSub, s_last_idle_sub) != 0) {
                strlcpy(s_last_idle_sub, idleSub, sizeof(s_last_idle_sub));
                lv_label_set_text(lbl_brew_idle_sub, idleSub);
            }
        }

        if (!s_menu_hold_visual) {
            if (hasFault) {
                setArcValueAndColor(1000, kColRose);
            } else if (effectiveBrewActive || data.weight_settling || s_hold_shot_weight) {
                float pct = std::min(1.0f, std::max(0.0f, s_smooth_wt / targetWt));
                setArcValueAndColor((int)(pct * 1000.0f + 0.5f), atTarget ? kColEmerald : kColAmber);
            } else {
                setArcValueAndColor(0, kColAmber);
            }
        }
    }

    // 7. Live weight on SCR_TARE and SCR_MENU tile
    if (s_tare_showing_flash && (int32_t)(s_tare_flash_until_ms - now) <= 0) {
        s_tare_showing_flash = false;
        if (lbl_tare_btn) lv_label_set_text(lbl_tare_btn, "TARE SCALE");
    }
    if (lbl_tare_wt) {
        char twBuf[24];
        uint32_t twCol = kColPurplePale;
        if (data.scale_conn) {
            snprintf(twBuf, sizeof(twBuf), "%.1f g", data.weight);
            twCol = 0xffffff;
        } else {
            strlcpy(twBuf, "SCALE OFF", sizeof(twBuf));
            twCol = kColPurplePale;
        }
        if (strcmp(twBuf, s_last_tare_wt) != 0 || twCol != s_last_tare_wt_color) {
            strlcpy(s_last_tare_wt, twBuf, sizeof(s_last_tare_wt));
            s_last_tare_wt_color = twCol;
            lv_label_set_text(lbl_tare_wt, twBuf);
            lv_obj_set_style_text_color(lbl_tare_wt, lv_color_hex(twCol), 0);
        }
    }
    // 8. Live sync inside SCR_MENU, SCR_SYSTEM and SCR_WIFI
    if (s_screen == SCR_MENU) {
        refreshMenuWheelMeta(data, false);
    } else if (s_screen == SCR_SYSTEM) {
        refreshSystemWheelMeta(data, false);
    } else if (s_screen == SCR_WIFI) {
        refreshWifiScreen(data, false);
    }
}
