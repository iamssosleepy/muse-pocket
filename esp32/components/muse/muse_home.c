/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include "muse_home.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "sdkconfig.h"

#include "muse_battery.h"
#include "muse_ble.h"
#include "muse_board.h"
#include "muse_clock.h"
#include "muse_icons.h"
#include "muse_input.h"
#include "muse_link.h"
#include "muse_pixel.h"
#include "muse_settings.h"
#include "muse_state.h"
#include "muse_status_conn.h"
#include "muse_text.h"
#include "muse_touch.h"
#include "muse_type.h"
#include "muse_ui.h"
#include "muse_vol_show.h"
#include "muse_wifi.h"
#if CONFIG_MUSE_GADGET_BLE_LIVE_CALL
#include "muse_call.h"
#endif
#if CONFIG_MUSE_GADGET_BLE_AUDIO
#include "mg_ble.h"
#endif

/* Palette. */
#define COLOR_TEXT 0xf2efff
#define COLOR_DIM 0x8b84a8
#define COLOR_CARD 0x1a1530
#define COLOR_OK 0x6ff0bf
#define COLOR_CALL 0x2fbf71
#define COLOR_CALL_PRESSED 0x249a5a
#define COLOR_CALL_OFF 0x232328
#define COLOR_CALL_OFF_ICON 0x6b6b73
#define COLOR_SPEAKER 0x2e2552
#define COLOR_MUTED 0x8e2426
#define COLOR_BATTERY 0xc8c8c8
#define COLOR_BATTERY_LOW 0xe53935
#define COLOR_ACCENT 0xa77dff

#define CALL_HOLD_MS 600        /* a long press starts (or ends) a Live call */
#define TALK_HOLD_MS 250        /* the hold threshold, as muse_voice.c's */
#define CAPTION_SHOW_MS 3000    /* a caption holds the state line this long */
#define SLIDER_SHOW_MS 3000     /* the volume slider closes this long after the last touch */
#define LOW_BATTERY_WARN 15     /* the battery icon turns red */

static muse_home_geom_t s_g;
static int s_w, s_h;
static const char *TAG = "muse_home";

static lv_obj_t *s_root;        /* everything here, to hide under a reply's page */
static lv_obj_t *s_batt, *s_batt_fill, *s_batt_nub;
static lv_obj_t *s_bolt;   /* the charging bolt while external power is connected */
static lv_obj_t *s_time, *s_line, *s_name;
static lv_obj_t *s_hold;
static lv_obj_t *s_spk, *s_spk_icon;
#if CONFIG_MUSE_GADGET_BLE_LIVE_CALL
static lv_obj_t *s_call, *s_call_icon, *s_call_ring;
#endif
static lv_obj_t *s_slider_box, *s_slider, *s_slider_val;
static lv_obj_t *s_slider_card, *s_slider_by;   /* "Set by phone" under the level, for an outside change */
static uint32_t s_slider_touched;
static int s_line_y;
static int s_line_caps_top;   /* the state line's capitals' top */
static uint32_t s_line_color = UINT32_MAX;   /* its color as last set (a rebuild resets it) */
static lv_obj_t *s_state;     /* not set up: "Open Muse app" */
static bool s_token = true;   /* a device token is stored (the last tick's) */

static uint32_t s_caption_version;
static char s_caption[96];
static uint32_t s_caption_at;   /* lv_tick of the last fresh caption */
static bool s_caption_turn;     /* it came during a turn's thinking or reply: reply text */
static bool s_talks;
static bool s_locked;           /* the passcode's locked face */
static lv_obj_t *s_lock;        /* the lock glyph in the page dots' place */

static struct {
    bool down, talking, cancelled;
    lv_point_t at;
    uint32_t t0;
} s_press;

#if CONFIG_MUSE_GADGET_BLE_LIVE_CALL
static struct {
    bool down, fired;
    uint32_t t0;
    lv_point_t at;    /* where it went down (the call's log: touch(x,y,hold)) */
} s_call_press;
#endif

static int clampi(int v, int lo, int hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

/* Python's round(), half to even, as the reference's renderer rounds. */
static int pr(double v)
{
    return (int)nearbyint(v);
}

/*
 * Muse's ink in its 64 x 64 canvas: rows 8 to 60 of the idle frame
 * (from avatar/muse_pixel.c), which the layout centers between the date and the page dots.
 */
#define MUSE_INK_ROW0 8
#define MUSE_INK_ROW1 60

void muse_home_geom(int w, int h, bool round, int corner_px, muse_home_geom_t *g)
{
    (void)corner_px;
    int s = w < h ? w : h;
    double k = s / 466.0;
    memset(g, 0, sizeof(*g));
    g->short_side = s;
    g->top = 0;
    g->ring = clampi(pr(0.022 * s), 2, 1000);
    int rim_margin = g->ring + clampi(pr(0.01 * s), 2, 1000);   /* buttons clear of the mic ring */
    /* The top row: the battery 7.7 % of S wide, half as tall. */
    g->batt_w = pr(36 * k);
    g->batt_h = pr(g->batt_w / 2.0);
    g->batt_stroke = clampi(pr(2 * k), 1, 100);
    g->batt_r = clampi(pr(3 * k), 1, 100);
    g->batt_gap = clampi(pr(2 * k), 1, 100);
    g->nub_w = clampi(pr(4 * k), 2, 100);
    g->nub_h = clampi(pr(8 * k), 3, 100);
    g->nub_gap = clampi(pr(1 * k), 1, 100);
    g->batt_top = clampi(pr(22 * k), g->ring + 3, 1000);
    g->top_gap = clampi(pr(0.015 * s), 3, 100);
    /* The time 9.9 % of S, the date at 1.64 : 1 (the reference home's glyphs). */
    g->time_digits = pr(46 * k);
    g->date_caps = clampi(pr(g->time_digits / (46.0 / 28.0)), 9, 1000);
    g->time_top = g->batt_top + g->batt_h + pr(17 * k);
    g->date_top = g->time_top + g->time_digits + pr(24 * k);
    int date_bot = g->date_top + g->date_caps;
    /* Muse: the largest whole cell in 50-55 % of S, else in 45-55 %. */
    int cell = 0;
    for (int c = 1; c < 12; c++) {
        if (0.50 * s <= 64 * c && 64 * c <= 0.55 * s) cell = c;
    }
    for (int c = 1; !cell && c < 12; c++) {
        if (0.45 * s <= 64 * c && 64 * c <= 0.55 * s) cell = c;
    }
    if (!cell) cell = clampi((int)(0.55 * s / 64), 1, 11);
    if (64 * cell > MUSE_PIXEL_MAX_PX) cell = MUSE_PIXEL_MAX_PX / 64;   /* the largest the renderer draws */
    g->muse_px = 64 * cell;
    g->hold_d = pr(216.0 / 466.0 * s);
    g->button_d = clampi((int)ceil(92 * k), 44, 1000);
    g->call_ring_d = g->button_d + 2 * clampi((int)lroundf(4 * (float)k * 466 / 360), 3, 6) + 4;
    g->dot_d = clampi(pr(8 * k), 4, 100);
    g->dot_pitch = clampi(pr(20 * k), 10, 100);
    g->dot_cy = h - pr(31.5 * k);
    /* Speaker and Call beside Muse, on its center line, the hold disc 10 px
     * clear of both; Muse's ink centered between the date and the dots, then
     * raised where needed to keep the buttons inside the mic ring. */
    double d = g->button_d;
    double dx = g->hold_d / 2.0 + 10 + d / 2.0;
    if (dx < 164.5 / 466.0 * s) dx = 164.5 / 466.0 * s;
    double ink_top = MUSE_INK_ROW0 * cell - g->muse_px / 2.0, ink_bot = (MUSE_INK_ROW1 + 1) * cell - g->muse_px / 2.0;
    double dots_top = g->dot_cy - g->dot_d / 2.0;
    double ym = (date_bot + dots_top) / 2.0 - (ink_top + ink_bot) / 2.0;
    if (round) {
        double lim = s / 2.0 - rim_margin - d / 2.0;
        double ym_max = lim > dx ? s / 2.0 + sqrt(lim * lim - dx * dx) : -1;
        if (ym > ym_max) ym = ym_max;
    }
    ym = nearbyint(ym * 2) / 2.0;
    g->muse_y = (int)floor(ym - h / 2.0 + 0.5);
    /* Not set up: "Open Muse app" in the
     * small role centered on the time's digits; the name on the date line. */
    g->state_caps = pr(19.0 / 466.0 * s);
    g->state_top = (int)floor(g->time_top + g->time_digits / 2.0 - g->state_caps / 2.0 + 0.5);
    g->name_top = g->date_top;
    g->button_y = g->muse_y;
    g->button_x = pr(dx);
}

/* ---- the top row: Wi-Fi, Bluetooth, battery ----------------------- */

typedef enum { TOP_OFF, TOP_FLASH, TOP_ON } top_state_t;

static lv_obj_t *s_top_wifi, *s_top_bt;
static top_state_t s_wifi_state = TOP_OFF, s_bt_state = TOP_OFF;
/* A muted speaker (speaker_volume 0) shows in
 * the top row, before Wi-Fi and Bluetooth, for as long as it lasts. */
static lv_obj_t *s_top_mute;
static bool s_muted;
static lv_timer_t *s_flash_timer;
static bool s_flash_on = true;

/* The board's Muse build uses Wi-Fi (the BLE-only builds never show it). A
 * program with more than one board in it (the simulator) sets it per board. */
#if CONFIG_MUSE_GADGET_BLE_STANDALONE
static bool s_wifi_build;
#else
static bool s_wifi_build = true;
#endif

void muse_home_set_wifi_build(bool wifi)
{
    s_wifi_build = wifi;
}

bool muse_home_wifi_build(void)
{
    return s_wifi_build;
}

static void build_battery(lv_obj_t *p, int x, int y)
{
    const muse_home_geom_t *g = &s_g;
    s_batt = lv_obj_create(p);
    lv_obj_remove_style_all(s_batt);
    lv_obj_set_size(s_batt, g->batt_w, g->batt_h);
    lv_obj_set_style_border_width(s_batt, g->batt_stroke, 0);
    lv_obj_set_style_border_color(s_batt, lv_color_hex(COLOR_BATTERY), 0);
    lv_obj_set_style_radius(s_batt, g->batt_r, 0);
    lv_obj_set_style_pad_all(s_batt, g->batt_gap, 0);
    lv_obj_remove_flag(s_batt, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(s_batt, x, y);
    s_batt_fill = lv_obj_create(s_batt);
    lv_obj_remove_style_all(s_batt_fill);
    lv_obj_set_style_bg_opa(s_batt_fill, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_batt_fill, clampi(g->batt_r - g->batt_stroke - 1, 0, 100), 0);
    lv_obj_set_height(s_batt_fill, lv_pct(100));
    lv_obj_set_width(s_batt_fill, 0);
    lv_obj_remove_flag(s_batt_fill, LV_OBJ_FLAG_CLICKABLE);
    s_batt_nub = lv_obj_create(p);
    lv_obj_remove_style_all(s_batt_nub);
    lv_obj_set_size(s_batt_nub, g->nub_w, g->nub_h);
    lv_obj_set_style_bg_opa(s_batt_nub, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(s_batt_nub, lv_color_hex(COLOR_BATTERY), 0);
    lv_obj_remove_flag(s_batt_nub, LV_OBJ_FLAG_CLICKABLE);
}

static lv_obj_t *top_icon(lv_obj_t *p, muse_icon_t icon)
{
    const lv_image_dsc_t *d = muse_icon_ink(icon, s_g.batt_h);
    if (!d) {
        return NULL;
    }
    lv_obj_t *img = lv_image_create(p);
    lv_image_set_src(img, d);
    lv_obj_remove_flag(img, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_image_recolor(img, lv_color_hex(COLOR_BATTERY), 0);
    lv_obj_set_style_image_recolor_opa(img, LV_OPA_COVER, 0);
    lv_obj_add_flag(img, LV_OBJ_FLAG_HIDDEN);
    return img;
}

/* Centers the icons that are there as one group (an absent one re-centers
 * it; a flashing one keeps its slot, so the battery never moves). */
static void top_layout(void)
{
    const muse_home_geom_t *g = &s_g;
    lv_obj_t *icons[3] = { s_muted ? s_top_mute : NULL, s_wifi_state != TOP_OFF ? s_top_wifi : NULL,
                           s_bt_state != TOP_OFF ? s_top_bt : NULL };
    int total = g->batt_w + g->nub_gap + g->nub_w;
    for (int i = 0; i < 3; i++) {
        if (icons[i]) total += lv_image_get_src_width(icons[i]) + g->top_gap;
    }
    int x = (int)lround(s_w / 2.0 - total / 2.0);
    for (int i = 0; i < 3; i++) {
        if (!icons[i]) continue;
        int iw = lv_image_get_src_width(icons[i]), ih = lv_image_get_src_height(icons[i]);
        lv_obj_set_pos(icons[i], x, g->batt_top + (g->batt_h - ih) / 2);
        x += iw + g->top_gap;
    }
    lv_obj_set_pos(s_batt, x, g->batt_top);
    lv_obj_set_pos(s_batt_nub, x + g->batt_w + g->nub_gap, g->batt_top + (g->batt_h - g->nub_h) / 2);
    if (s_bolt) {
        /* Centered on the battery, 5 px (at 360) after its nub, outside
         * the centered group (it never moves the group); the gap shrinks (to
         * 2 px at least) where the bolt's ink would come within 2 px of the
         * mic ring's band (the Watcher: 2 px). */
        const lv_image_dsc_t *d = lv_image_get_src(s_bolt);
        int box = d->header.w;
        int y = g->batt_top + (g->batt_h - box) / 2;
        int gap = (int)lround(5.0 * g->short_side / 360.0);
        int x0 = x + g->batt_w + g->nub_gap + g->nub_w;
        /* The ink's clearance from the ring band: radial on a round panel,
         * horizontal (safe_half) on a rectangle with rounded corners. */
        for (; gap > 2; gap--) {
            double worst = 1e9;
            for (int r = 0; r < (int)d->header.h; r++) {
                for (int c = 0; c < (int)d->header.w; c++) {
                    if (d->data[r * d->header.stride + c] < 32) continue;
                    double px = x0 + gap + c + 0.5, py = y + r + 0.5, clear;
                    if (muse_board->round) {
                        double R = g->short_side / 2.0 - g->ring;
                        clear = R - hypot(px - s_w / 2.0, py - s_h / 2.0);
                    } else {
                        clear = s_w / 2.0 + muse_home_safe_half(py, g->ring) - px;
                    }
                    if (clear < worst) worst = clear;
                }
            }
            if (worst >= 2) break;
        }
        lv_obj_set_pos(s_bolt, x0 + gap, y);
    }
}

static void top_show(void)
{
    if (s_top_mute) {
        lv_obj_set_flag(s_top_mute, LV_OBJ_FLAG_HIDDEN, !s_muted);   /* steady, never flashing */
    }
    if (s_top_wifi) {
        lv_obj_set_flag(s_top_wifi, LV_OBJ_FLAG_HIDDEN,
                        s_wifi_state == TOP_OFF || (s_wifi_state == TOP_FLASH && !s_flash_on));
    }
    if (s_top_bt) {
        lv_obj_set_flag(s_top_bt, LV_OBJ_FLAG_HIDDEN, s_bt_state == TOP_OFF || (s_bt_state == TOP_FLASH && !s_flash_on));
    }
}

/* 1 Hz, 500 ms on / 500 ms off; only the icon's box redraws, and LVGL's
 * timers stop while the screen sleeps. */
static void on_flash(lv_timer_t *t)
{
    (void)t;
    s_flash_on = !s_flash_on;
    top_show();
}

#if CONFIG_MUSE_GADGET_BLE_AUDIO
/* The gadget link alone: solid once the app's session is ready (push-to-talk
 * on), flashing while it advertises or the app connects, off with BLE down.
 * Not the Phone-setup radio (ble_on), which a gadget link doesn't use. */
static top_state_t gadget_bt_top(bool started, mg_link_t link)
{
    if (!started) return TOP_OFF;
    return link == MG_LINK_READY ? TOP_ON : TOP_FLASH;
}
#endif

static void top_tick(void)
{
    top_state_t bt = TOP_OFF, wifi = TOP_OFF;
#if CONFIG_MUSE_GADGET_BLE_AUDIO
    bt = gadget_bt_top(muse_link_ble_started(), mg_ble_link());
#else
    muse_ble_status_t b;
    muse_ble_status(&b);
    bt = b.state == MUSE_BLE_OFF ? TOP_OFF : b.state == MUSE_BLE_CONNECTED ? TOP_ON : TOP_FLASH;
#endif
    if (s_top_wifi && s_token) {   /* no Wi-Fi icon before setup */
        muse_wifi_status_t w;
        muse_wifi_status(&w);
        wifi = w.state == MUSE_WIFI_CONNECTED                                     ? TOP_ON
               : w.state == MUSE_WIFI_OFF || w.state == MUSE_WIFI_NO_NETWORK ? TOP_OFF
                                                                             : TOP_FLASH;
    }
    bool muted = s_top_mute && muse_vol_muted(muse_settings_speaker_on(), muse_settings_volume());
    bool relayout = (bt == TOP_OFF) != (s_bt_state == TOP_OFF) || (wifi == TOP_OFF) != (s_wifi_state == TOP_OFF) ||
                    muted != s_muted;
    if (muted != s_muted) {
        ESP_LOGI(TAG, "top row: muted icon %s", muted ? "on" : "off");
    }
    s_bt_state = bt;
    s_wifi_state = wifi;
    s_muted = muted;
    if (relayout) {
        top_layout();
    }
    bool flashing = bt == TOP_FLASH || wifi == TOP_FLASH;
    if (flashing && !s_flash_timer) {
        s_flash_on = true;
        s_flash_timer = lv_timer_create(on_flash, 500, NULL);
    } else if (!flashing && s_flash_timer) {
        lv_timer_delete(s_flash_timer);
        s_flash_timer = NULL;
        s_flash_on = true;
    }
    top_show();
}

static void build_top_row(lv_obj_t *p)
{
    build_battery(p, 0, s_g.batt_top);
    if (muse_home_wifi_build()) {
        s_top_wifi = top_icon(p, MUSE_ICON_WIFI);
    }
    s_top_bt = top_icon(p, MUSE_ICON_BLUETOOTH);
    s_top_mute = muse_board->audio_init ? top_icon(p, MUSE_ICON_VOLUME_OFF) : NULL;   /* a muted speaker */
    s_muted = false;
    /* The charging bolt: an 18 px box at 360 px (5 % of S), #C8C8C8. */
    s_bolt = NULL;
    const lv_image_dsc_t *bolt = muse_icon(MUSE_ICON_CHARGING, (int)lround(18.0 * s_g.short_side / 360.0));
    if (bolt) {
        s_bolt = lv_image_create(p);
        lv_image_set_src(s_bolt, bolt);
        lv_obj_remove_flag(s_bolt, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_image_recolor(s_bolt, lv_color_hex(COLOR_BATTERY), 0);
        lv_obj_set_style_image_recolor_opa(s_bolt, LV_OPA_COVER, 0);
        lv_obj_add_flag(s_bolt, LV_OBJ_FLAG_HIDDEN);
    }
    top_layout();
}

static void tick_battery(void)
{
    static int shown_pct = -2, shown_state = -1;
    muse_power_t p = muse_state_power();
    bool none = p.battery_pct < 0;
    lv_obj_set_flag(s_batt, LV_OBJ_FLAG_HIDDEN, none);
    lv_obj_set_flag(s_batt_nub, LV_OBJ_FLAG_HIDDEN, none);
    if (s_bolt) {
        /* Keyed on external power (VBUS), charging or full. */
        lv_obj_set_flag(s_bolt, LV_OBJ_FLAG_HIDDEN, none || !p.usb);
    }
    if (none) {
        return;
    }
    /* Never green: #C8C8C8, red at <= 15 % on battery only. */
    bool low = !p.usb && (muse_battery_low_level() >= MUSE_BATTERY_LEVEL_WARN15 || p.battery_pct <= LOW_BATTERY_WARN);
    int state = low ? 2 : 0;
    if (p.battery_pct != shown_pct || state != shown_state) {
        int inner = lv_obj_get_content_width(s_batt);
        lv_obj_set_width(s_batt_fill, inner * clampi(p.battery_pct, 4, 100) / 100);
        uint32_t c = state == 2 ? COLOR_BATTERY_LOW : COLOR_BATTERY;
        lv_obj_set_style_bg_color(s_batt_fill, lv_color_hex(c), 0);
        shown_pct = p.battery_pct;
        shown_state = state;
    }
}

/* The battery policy's warnings (muse_battery.c), from the input
 * task: "Low battery" once at 10 %, and a word before the clean shutdown. */
void muse_ui_notify_low_battery(int pct, muse_battery_level_t level)
{
    (void)pct;
    if (level == MUSE_BATTERY_LEVEL_WARN10) {
        /* Once per discharge: an owner's caption, which research activity and
         * a pending hint never cost the user (muse_state.h). */
        (void)muse_state_set_caption_owned("Low battery");
    } else if (level == MUSE_BATTERY_LEVEL_CRITICAL) {
        (void)muse_state_set_caption_owned("Battery empty, turning off");
    }
}

/* ---- the screen's hold region ------------------------------ */

/* A press on the call's shown controls (End call, − or +) is theirs: the
 * home's Speaker, Call and hold region under them yield (their hit areas
 * never overlap). LVGL task. */
static bool call_controls_take(void)
{
#if CONFIG_MUSE_GADGET_BLE_LIVE_CALL
    lv_point_t p = { 0 };
    if (lv_indev_active()) {
        lv_indev_get_point(lv_indev_active(), &p);
        return muse_call_controls_at(p.x, p.y);
    }
#endif
    return false;
}

static bool screen_talks(void)
{
    return s_talks && (!muse_input_talk_choice() || muse_settings_talk_mode() != MUSE_TALK_BUTTON);
}

/*
 * A tap on the idle home, on Muse or anywhere but Speaker and
 * Call, plays the happy bounce (muse_state_make_happy: the avatar's hop and
 * hearts, once, 1.6 s). It sends nothing and opens no mic. During a turn,
 * a call or a setup prompt a tap does what that screen does (their own
 * screens take it; a turn on the home ignores it).
 */
static void happy_tap(void)
{
    if (muse_state_mode(NULL) != MUSE_MODE_IDLE) {
        return;
    }
    muse_state_make_happy();
    if (!s_talks && muse_link_token_stored()) {
        muse_state_set_caption("Open Muse app");   /* set up, the app not ready (not set up: the home says so) */
    }
}

static void on_home_tap(lv_event_t *e)
{
    (void)e;
    happy_tap();
}

static void hold_release(void)
{
    if (s_press.talking) {
        ESP_LOGI(TAG, "hold region: the lift ends the turn");
    }
    if (s_press.down && !s_press.cancelled) {
        muse_input_touch_talk(false);
    }
    if (s_press.talking) {
        muse_ui_set_swipe_enabled(true);
    }
    s_press.down = s_press.talking = s_press.cancelled = false;
}

static void on_hold(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t *indev = lv_indev_active();
    lv_point_t p = { 0 };
    if (indev) {
        lv_indev_get_point(indev, &p);
    }
    switch (code) {
    case LV_EVENT_SHORT_CLICKED:
        if (!screen_talks()) {
            happy_tap();   /* talking is on the button (Settings > Talk), or nowhere yet */
        }
        return;
    case LV_EVENT_PRESSED:
        if (!screen_talks()) {
            return;   /* no mic: the release is a tap or nothing */
        }
        if (!muse_input_talk_ok(muse_touch_real())) {
            ESP_LOGW(TAG, "hold region: a bench press: real press needed");   /* an injected one, on a release image */
            return;
        }
        if (call_controls_take()) {
            return;   /* the call's shown controls take it */
        }
        s_press.down = true;
        s_press.talking = s_press.cancelled = false;
        s_press.at = p;
        s_press.t0 = lv_tick_get();
        if (muse_touch_real()) {
            muse_input_press(MUSE_PRESS_PANEL);   /* a finger's press (a bench press counts for nothing) */
        }
        muse_input_touch_talk(true);   /* capture from the touch-down: the pre-roll */
        break;
    case LV_EVENT_PRESSING:
        if (!s_press.down || s_press.cancelled || s_press.talking) {
            return;
        }
        if (muse_ui_touch_swiped()) {
            /* A swipe before the threshold (past the slop, muse_swipe.h, or a
             * page scrolling with it): never a hold, nothing is sent
             * (the voice task sees a release under 250 ms). Once talking,
             * drift is fine and swipes are off until release. */
            s_press.cancelled = true;
            muse_input_touch_talk(false);
            ESP_LOGI(TAG, "hold region: a swipe before the hold, no talk");
        } else if (lv_tick_elaps(s_press.t0) >= TALK_HOLD_MS) {
            s_press.talking = true;   /* drift is fine from here, and the face stays put */
            muse_ui_set_swipe_enabled(false);
            ESP_LOGI(TAG, "hold region: talking (held %d ms; drift is fine, swipes off until the lift)", TALK_HOLD_MS);
        }
        break;
    case LV_EVENT_RELEASED:
    case LV_EVENT_PRESS_LOST:
        if (code == LV_EVENT_RELEASED && s_press.down && !s_press.cancelled && !s_press.talking) {
            muse_input_note_touch_tap();   /* before the release goes out: the voice task bounces */
        }
        hold_release();
        break;
    default:
        break;
    }
}

bool muse_home_talk_at(int x, int y)
{
    if (!s_root || !s_hold || !screen_talks() || lv_obj_has_flag(s_root, LV_OBJ_FLAG_HIDDEN) ||
        lv_obj_has_flag(s_hold, LV_OBJ_FLAG_HIDDEN) || !muse_ui_face_active()) {
        return false;   /* no hold region showing, or it doesn't talk (Settings > Talk: Button) */
    }
#if CONFIG_MUSE_GADGET_BLE_LIVE_CALL
    if (muse_call_controls_at(x, y)) {
        return false;   /* the call's shown controls take it */
    }
#endif
    lv_area_t a;
    lv_obj_get_coords(s_hold, &a);
    long r2 = (long)(a.x2 - a.x1 + 1), dx = 2L * x + 1 - (a.x1 + a.x2 + 1), dy = 2L * y + 1 - (a.y1 + a.y2 + 1);
    return dx * dx + dy * dy <= r2 * r2;   /* doubled, inside the disc */
}

bool muse_home_holding(void)
{
    return s_press.talking;
}

/* A press on the hold region that isn't a turn yet ends now, as a swipe would end it: LVGL sends the region nothing
 * more until the lift, and the voice task would take the press, held, for a turn. A turn already going ends at the
 * lift as before. */
void muse_home_touch_lost(void)
{
    if (s_press.down && !s_press.cancelled && !s_press.talking) {
        s_press.cancelled = true;
        muse_input_touch_talk(false);
        ESP_LOGI(TAG, "hold region: the touch was dropped before the hold, no talk");
    }
}

/* ---- Speaker: tap = volume slider, long press = mute --------------- */

static void show_speaker(void)
{
    bool on = muse_settings_speaker_on();
    lv_obj_set_style_bg_color(s_spk, lv_color_hex(on ? COLOR_SPEAKER : COLOR_MUTED), 0);
    muse_icon_set(s_spk_icon, on ? MUSE_ICON_VOLUME_UP : MUSE_ICON_VOLUME_OFF,
                  muse_icon_button_glyph(s_g.button_d), 0xffffff);
}

static void slider_close(void)
{
    if (s_slider_box) {
        lv_obj_add_flag(s_slider_box, LV_OBJ_FLAG_HIDDEN);
    }
}

static void on_slider(lv_event_t *e)
{
    int v = lv_slider_get_value(s_slider);
    char buf[16];
    snprintf(buf, sizeof(buf), "%d%%", v);
    lv_label_set_text(s_slider_val, buf);
    s_slider_touched = lv_tick_get();
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) {
        muse_settings_set_volume(v);
        if (v > 0 && !muse_settings_speaker_on()) muse_settings_set_speaker_on(true);
        if (v == 0 && muse_settings_speaker_on()) muse_settings_set_speaker_on(false);   /* 0 is muted */
    }
}

static void on_slider_backdrop(lv_event_t *e)
{
    if (lv_event_get_target(e) == s_slider_box) {
        slider_close();   /* a tap beside the card closes it */
    }
}

static void build_slider(void)
{
    s_slider_box = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_slider_box);
    lv_obj_set_size(s_slider_box, s_w, s_h);
    lv_obj_add_flag(s_slider_box, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(s_slider_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s_slider_box, on_slider_backdrop, LV_EVENT_CLICKED, NULL);
    float k = s_g.short_side / 466.0f;
    lv_obj_t *card = s_slider_card = lv_obj_create(s_slider_box);
    lv_obj_remove_style_all(card);
    lv_obj_set_size(card, (int)lroundf(300 * k), (int)lroundf(96 * k));
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(card, lv_color_hex(COLOR_CARD), 0);
    lv_obj_set_style_radius(card, (int)lroundf(24 * k), 0);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_align(card, LV_ALIGN_CENTER, 0, s_g.button_y);
    s_slider_val = lv_label_create(card);
    lv_obj_set_style_text_font(s_slider_val, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_slider_val, lv_color_hex(COLOR_TEXT), 0);
    lv_obj_align(s_slider_val, LV_ALIGN_TOP_MID, 0, (int)lroundf(10 * k));
    /* Who changed it, when that wasn't the gadget ("Set by phone"),
     * under the level; the card grows by its line while it shows. */
    s_slider_by = lv_label_create(card);
    lv_obj_set_style_text_font(s_slider_by, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_slider_by, lv_color_hex(COLOR_DIM), 0);
    lv_label_set_text(s_slider_by, "");
    lv_obj_align(s_slider_by, LV_ALIGN_TOP_MID, 0,
                 (int)lroundf(10 * k) + lv_font_get_line_height(&lv_font_montserrat_20) + 2);
    lv_obj_add_flag(s_slider_by, LV_OBJ_FLAG_HIDDEN);
    s_slider = lv_slider_create(card);
    lv_obj_set_width(s_slider, lv_pct(80));
    lv_obj_set_height(s_slider, 12);
    lv_obj_align(s_slider, LV_ALIGN_BOTTOM_MID, 0, -(int)lroundf(22 * k));
    lv_slider_set_range(s_slider, 0, 100);
    lv_obj_set_style_bg_color(s_slider, lv_color_hex(0x2a2345), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_slider, lv_color_hex(COLOR_ACCENT), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_slider, lv_color_hex(COLOR_TEXT), LV_PART_KNOB);
    lv_obj_set_ext_click_area(s_slider, 16);
    lv_obj_add_event_cb(s_slider, on_slider, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(s_slider, on_slider, LV_EVENT_RELEASED, NULL);
}

/* by: the source line for a change made from outside, NULL for the
 * user's own tap on Speaker. */
static void slider_open_by(const char *by)
{
    if (!s_slider_box) {
        build_slider();
    }
    int v = muse_settings_speaker_on() ? muse_settings_volume() : 0;
    lv_slider_set_value(s_slider, v, LV_ANIM_OFF);
    char buf[16];
    snprintf(buf, sizeof(buf), "%d%%", v);
    lv_label_set_text(s_slider_val, buf);
    float k = s_g.short_side / 466.0f;
    int base_h = (int)lroundf(96 * k);
    if (by) {
        lv_label_set_text(s_slider_by, by);
        lv_obj_remove_flag(s_slider_by, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_height(s_slider_card, base_h + lv_font_get_line_height(&lv_font_montserrat_14) + 4);
    } else {
        lv_obj_add_flag(s_slider_by, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_height(s_slider_card, base_h);
    }
    s_slider_touched = lv_tick_get();
    lv_obj_remove_flag(s_slider_box, LV_OBJ_FLAG_HIDDEN);
}

static void slider_open(void)
{
    ESP_LOGI(TAG, "volume slider open (the Speaker button)");
    slider_open_by(NULL);
}

bool muse_home_volume_by(const char *by)
{
    if (!s_root || !s_spk || s_locked) {
        /* No Speaker here (a board without one), or the passcode's locked
         * face (no Speaker, and any touch opens the keypad): the
         * caller says it on the caption line instead. */
        return false;
    }
    slider_open_by(by);
    show_speaker();
    ESP_LOGI(TAG, "volume overlay: %d%% (%s)", muse_settings_speaker_on() ? muse_settings_volume() : 0, by);
    return true;
}

int muse_home_top_h(void)
{
    return s_root ? s_g.batt_h : 0;
}

static void on_speaker(lv_event_t *e)
{
    if (call_controls_take()) {
        return;
    }
    switch (lv_event_get_code(e)) {
    case LV_EVENT_SHORT_CLICKED:
        slider_open();
        break;
    case LV_EVENT_LONG_PRESSED: {
        bool on = !muse_settings_speaker_on();
        muse_settings_set_speaker_on(on);   /* reported to the app as speaker_volume */
        show_speaker();
        break;
    }
    default:
        break;
    }
}

/* ---- Call: 600 ms long press with a filling ring ----------------- */

#if CONFIG_MUSE_GADGET_BLE_LIVE_CALL
static bool call_ready(void)
{
    return muse_call_active() || muse_call_available();
}

static void show_call(void)
{
    bool ready = call_ready();
    bool pressed = s_call_press.down && !s_call_press.fired;
    /* In a call it's End call: the red disc with call_end. */
    uint32_t bg = !ready ? COLOR_CALL_OFF : muse_call_active() ? 0xe0393b : pressed ? COLOR_CALL_PRESSED : COLOR_CALL;
    lv_obj_set_style_bg_color(s_call, lv_color_hex(bg), 0);
    muse_icon_set(s_call_icon, muse_call_active() ? MUSE_ICON_CALL_END : MUSE_ICON_CALL,
                  muse_icon_button_glyph(s_g.button_d), ready ? 0xffffff : COLOR_CALL_OFF_ICON);
}

static void on_call(lv_event_t *e)
{
    switch (lv_event_get_code(e)) {
    case LV_EVENT_PRESSED:
        if (call_controls_take()) {
            return;   /* never down: its hold and caption don't run */
        }
        s_call_press.down = true;
        s_call_press.fired = false;
        s_call_press.t0 = lv_tick_get();
        s_call_press.at = (lv_point_t){ 0, 0 };
        if (lv_indev_active()) {
            lv_indev_get_point(lv_indev_active(), &s_call_press.at);
        }
        if (call_ready()) {
            lv_arc_set_value(s_call_ring, 0);
            lv_obj_remove_flag(s_call_ring, LV_OBJ_FLAG_HIDDEN);
        }
        show_call();
        break;
    case LV_EVENT_PRESSING: {
        if (!s_call_press.down || s_call_press.fired || !call_ready()) {
            return;
        }
        if (muse_ui_touch_swiped()) {
            /* A swipe that began on the button is a swipe, however long it stays down.
             * Consumed: no call, and no "Hold to call" at the lift. */
            s_call_press.fired = true;
            lv_obj_add_flag(s_call_ring, LV_OBJ_FLAG_HIDDEN);
            ESP_LOGI(TAG, "Call button: a swipe, no call");
            show_call();
            return;
        }
        uint32_t t = lv_tick_elaps(s_call_press.t0);
        lv_arc_set_value(s_call_ring, (int)(t > CALL_HOLD_MS ? 1000 : t * 1000 / CALL_HOLD_MS));
        if (t >= CALL_HOLD_MS) {
            s_call_press.fired = true;
            lv_obj_add_flag(s_call_ring, LV_OBJ_FLAG_HIDDEN);
            if (muse_call_active()) {
                muse_call_end_touch("Call button", s_call_press.at.x, s_call_press.at.y, t);
            } else {
                muse_call_start_touch("touch: the home Call button", s_call_press.at.x, s_call_press.at.y, t);
            }
            show_call();
        }
        break;
    }
    case LV_EVENT_RELEASED:
    case LV_EVENT_PRESS_LOST:
        if (s_call_press.down && !s_call_press.fired) {
            muse_state_set_caption(call_ready() ? "Hold to call" : "Open Muse app");
        }
        s_call_press.down = false;
        lv_obj_add_flag(s_call_ring, LV_OBJ_FLAG_HIDDEN);
        show_call();
        break;
    default:
        break;
    }
}
#endif

/* ---- building ------------------------------------------------------------ */

static lv_obj_t *button_disc(lv_obj_t *p, int x, int y, int d, uint32_t color)
{
    lv_obj_t *b = lv_obj_create(p);
    lv_obj_remove_style_all(b);
    lv_obj_set_size(b, d, d);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(color), 0);
    lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(b, 8);
    lv_obj_align(b, LV_ALIGN_CENTER, x, y);
    return b;
}

static void set_label(lv_obj_t *l,const char *text);
#include "esp_http_client.h"
#include "freertos/idf_additions.h"
#include "esp_crt_bundle.h"
#include "cJSON.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include <stdatomic.h>
LV_FONT_DECLARE(muse_font_cjk_16)
static const char *const pkWeek[]={"Sun","Mon","Tue","Wed","Thu","Fri","Sat"};
static int weekday_of(int year,int month,int day){
 static const int offset[]={0,3,2,5,0,3,5,1,4,6,2,4};
 if(year<1||month<1||month>12||day<1||day>31)return -1;
 if(month<3)year--;
 return (year+year/4-year/100+year/400+offset[month-1]+day)%7;
}
typedef struct {int dd,mm,lo,hi,rain,code,wd;} forecast_day;
typedef struct {
 forecast_day days[7];
 int lat,lon,wx,items,notes,date,clockOffset;
 char district[40];
 int64_t place,updated,calendar,notetime[6],nowsec,stamped;
 char note[6][188],event[6][188];
 bool mobile,clocked;
 unsigned unread,serial,retention;
} pocket;
static pocket *pk;
static lv_obj_t *inboxBtn,*counter,*counterLabel;
static unsigned showing;
static bool seekUnread;
static int unread_count(unsigned mask){
 int n=0;while(mask){n+=mask&1;mask>>=1;}return n;
}
static void clear_notes(void){
 pk->notes=0;pk->unread=0;memset(pk->notetime,0,sizeof(pk->notetime));memset(pk->note,0,sizeof(pk->note));
}
static void expire_notes(int64_t now){
 unsigned limit=pk->retention?pk->retention:3600;
 while(pk->notes&&now-pk->notetime[pk->notes-1]>=limit){
    int i=--pk->notes;
    memset(pk->note[i],0,sizeof(pk->note[i]));
    pk->notetime[i]=0;
    pk->unread&=~(1u<<i);
 }
}
static SemaphoreHandle_t pklock;
static atomic_int request_page;
extern bool pocket_visible(void);
static lv_obj_t *pocket_face;
static lv_obj_t *panel,*badge,*badgeText,*title,*linep[7],*launcher[7],*gridKey,*exitKey,*ring;
static lv_font_t pkfont;
static int tab,idx;
static int briefDay;
static bool checkMorning;
extern void pocket_react(void);
extern unsigned pocket_reactions(void);
static atomic_bool dock;
static atomic_int remote_ack;
static lv_obj_t *keys[4],*keypic[4];
static atomic_int keyLight;
static uint32_t keyAt;
static bool dockDismissed;
extern bool pocket_key(unsigned key);
extern bool phone_path(void);
bool pocket_docked(void){return atomic_load(&dock);}
static int64_t nextFetch;
static atomic_bool fetching;
static int64_t pktime(void){return esp_timer_get_time()/1000000;}
static const uint8_t bit_clock[]={0,0,0,0,0,0,0,0,0,0,1,3,4,2,0,0,0,0,2,4,3,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,0,0,0,5,17,17,8,0,0,0,0,3,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,1,0,0,64,134,187,219,234,234,222,193,143,74,7,0,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,0,92,202,255,255,255,255,255,255,255,255,255,255,214,107,6,0,3,0,0,0,0,0,0,0,0,0,0,0,3,0,36,189,255,255,255,245,201,161,137,137,157,195,240,255,255,255,207,54,0,4,0,0,0,0,0,0,0,0,0,4,0,60,236,255,255,223,122,37,0,0,0,0,0,0,29,109,212,255,255,247,86,0,4,0,0,0,0,0,0,0,2,0,60,242,255,255,147,18,0,0,1,0,29,38,0,2,0,0,8,126,250,255,253,86,0,3,0,0,0,0,0,2,1,33,238,255,251,93,0,0,4,3,1,24,230,247,45,1,4,4,0,0,69,241,255,252,57,0,3,0,0,0,0,2,1,194,255,255,92,0,5,1,0,3,0,58,255,255,90,0,4,0,1,6,0,64,250,254,220,11,2,1,0,0,3,0,88,255,255,149,0,5,0,0,0,3,0,54,254,254,84,0,4,0,0,0,5,0,115,255,255,123,0,3,0,0,1,3,208,253,227,13,2,1,0,0,0,3,0,55,255,255,85,0,4,0,0,0,0,4,1,205,253,231,15,0,1,3,0,61,255,255,122,0,4,0,0,0,0,3,0,55,255,255,85,0,4,0,0,0,0,4,0,87,255,255,94,0,4,5,0,136,255,246,33,1,2,0,0,0,0,3,0,55,255,255,85,0,4,0,0,0,0,1,1,13,229,254,169,0,4,2,0,189,255,201,1,1,0,0,0,0,0,3,0,55,255,255,88,2,4,0,0,0,0,0,3,0,172,255,216,3,0,0,6,220,255,159,0,3,0,0,0,0,0,3,0,54,254,255,73,0,7,2,0,0,0,0,4,0,127,255,242,26,0,0,18,236,255,135,0,4,0,0,0,0,0,3,0,58,255,250,168,36,0,0,3,1,0,0,4,0,102,255,253,41,0,0,18,236,255,134,0,4,0,0,0,0,0,2,0,31,245,255,255,241,147,36,0,0,0,0,4,0,101,255,254,41,0,0,8,224,255,154,0,3,0,0,0,0,0,0,1,0,46,164,249,255,255,240,146,23,1,1,4,0,122,255,245,29,0,2,0,194,255,195,0,1,0,0,0,0,0,0,0,1,0,0,48,163,248,255,255,162,0,4,3,0,164,255,220,5,0,5,0,144,255,242,26,0,2,0,0,0,0,0,0,0,2,3,0,0,48,163,224,89,0,4,0,8,222,254,176,0,3,4,0,72,255,255,107,0,4,0,0,0,0,0,0,0,0,0,2,3,0,0,10,0,0,4,1,73,255,255,105,0,5,1,1,7,219,253,215,5,3,1,0,0,0,0,0,0,0,0,0,0,2,2,0,2,0,4,0,190,254,239,22,0,2,0,4,0,106,255,255,126,0,5,0,0,0,0,0,0,0,0,0,0,0,0,1,0,5,0,92,255,255,141,0,3,0,0,1,2,7,212,255,252,67,0,6,0,0,0,0,0,0,0,0,0,0,0,0,5,0,42,241,253,234,20,1,1,0,0,0,3,0,50,250,255,241,65,0,1,4,1,0,0,0,0,0,0,1,3,2,0,44,226,255,255,78,0,3,0,0,0,0,0,3,0,85,253,255,248,116,2,0,0,3,4,4,4,4,3,0,0,0,95,238,255,255,113,0,3,0,0,0,0,0,0,0,4,0,86,250,255,255,200,90,15,0,0,0,0,0,0,9,77,186,255,255,255,113,0,4,0,0,0,0,0,0,0,0,0,4,0,60,214,255,255,255,226,173,128,102,102,124,165,220,255,255,255,229,81,0,4,0,0,0,0,0,0,0,0,0,0,0,3,0,13,124,226,255,255,255,255,255,255,255,255,255,255,235,140,23,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,0,16,94,166,214,240,252,252,243,219,174,106,25,0,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,3,0,0,0,3,25,40,40,28,6,0,0,0,3,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,4,3,0,0,0,0,0,0,3,4,1,0,0,0,0,0,0,0,0,0,0};
static const lv_image_dsc_t img_clock={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=32,.h=32,.stride=32},.data_size=1024,.data=bit_clock};
static const uint8_t bit_cloud[]={0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,4,4,3,4,4,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,1,0,0,0,0,0,0,0,2,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,0,49,111,157,166,151,100,36,0,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,47,185,252,255,255,255,255,255,244,161,24,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,95,245,255,255,253,223,211,230,255,255,255,227,59,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,81,255,255,251,147,50,11,1,17,64,172,255,255,242,41,0,2,0,0,0,0,0,0,0,0,0,0,0,0,2,1,26,237,254,245,77,0,0,0,0,0,0,0,116,255,255,204,6,3,1,0,0,0,0,0,0,0,0,0,0,1,7,0,146,255,254,89,0,6,2,1,1,1,3,5,0,138,255,255,94,0,4,4,2,0,0,0,0,0,0,0,2,0,0,7,227,254,188,0,5,0,0,0,0,0,0,2,2,9,225,253,188,15,1,0,0,3,0,0,0,0,0,3,0,17,120,203,247,255,102,1,4,0,0,0,0,0,0,0,4,0,154,255,246,230,206,134,28,0,3,0,0,0,2,0,64,222,255,255,255,255,59,0,3,0,0,0,0,0,0,0,4,1,107,255,253,255,255,255,235,87,0,2,0,3,0,48,248,255,255,205,147,57,9,1,0,0,0,0,0,0,0,0,1,0,16,41,47,136,197,255,255,255,74,0,3,2,3,204,255,251,111,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,88,244,254,230,14,1,0,70,255,255,134,0,3,4,2,0,0,0,0,0,0,0,0,0,0,0,0,1,2,2,4,4,0,101,255,255,102,0,0,142,254,241,23,3,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,3,4,222,254,173,0,0,168,255,209,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,1,181,255,196,0,0,159,254,224,7,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,198,255,189,0,0,108,255,254,68,0,7,2,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,2,6,0,37,246,254,142,0,0,26,245,253,213,22,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,8,191,254,255,50,0,4,0,122,255,255,219,97,45,55,55,55,55,55,55,55,55,55,55,55,55,55,55,55,56,46,85,203,255,255,156,0,3,1,3,1,163,255,255,255,252,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,252,255,255,255,188,10,2,1,0,1,2,0,107,222,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,231,126,4,0,1,0,0,0,0,1,0,12,72,114,91,85,85,85,85,85,85,85,85,85,85,85,85,85,85,87,115,81,20,0,0,1,0,0,0,0,0,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,1,0,0,0,0,0,0,0,0,1,3,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,3,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0};
static const lv_image_dsc_t img_cloud={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=32,.h=32,.stride=32},.data_size=1024,.data=bit_cloud};
static const uint8_t bit_bell[]={0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,89,105,3,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,6,4,41,255,255,69,3,7,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,0,0,56,253,251,87,0,0,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,0,77,157,214,250,250,221,167,88,7,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,50,195,255,255,255,255,255,255,255,255,210,68,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,86,246,255,255,237,181,140,137,173,230,255,255,255,112,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,63,253,255,252,136,26,0,0,0,0,19,116,244,255,255,92,0,3,0,0,0,0,0,0,0,0,0,0,0,1,1,14,224,255,249,79,0,0,2,4,4,3,0,0,56,236,254,242,32,1,2,0,0,0,0,0,0,0,0,0,0,4,0,122,255,255,110,0,6,1,0,0,0,0,1,6,0,78,253,255,156,0,3,0,0,0,0,0,0,0,0,0,1,1,4,212,254,206,0,4,0,0,0,0,0,0,0,0,5,0,178,254,235,17,0,1,0,0,0,0,0,0,0,0,3,0,41,250,255,120,0,4,0,0,0,0,0,0,0,0,4,1,86,255,255,70,0,4,0,0,0,0,0,0,0,0,4,0,80,255,255,65,0,3,0,0,0,0,0,0,0,0,2,0,37,248,255,113,0,4,0,0,0,0,0,0,0,0,4,0,74,255,255,79,0,4,0,0,0,0,0,0,0,0,3,0,49,252,255,107,0,4,0,0,0,0,0,0,0,0,4,0,86,255,255,58,0,3,0,0,0,0,0,0,0,0,2,0,30,244,255,119,0,4,0,0,0,0,0,0,0,0,4,0,120,255,244,30,0,2,0,0,0,0,0,0,0,0,1,0,10,225,255,153,0,4,0,0,0,0,0,0,0,0,4,2,151,255,226,11,0,1,0,0,0,0,0,0,0,0,0,1,1,201,255,182,2,3,0,0,0,0,0,0,0,0,4,0,177,255,202,1,1,0,0,0,0,0,0,0,0,0,0,3,0,173,255,207,0,2,0,0,0,0,0,0,0,2,0,35,230,254,181,0,3,0,0,0,0,0,0,0,0,0,0,4,0,148,255,243,60,0,3,0,0,0,0,0,2,2,14,212,255,255,96,4,7,4,4,4,4,4,4,4,4,4,4,7,4,66,255,255,232,31,0,2,0,0,0,1,2,0,179,255,252,128,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,97,249,255,206,10,1,1,0,0,3,1,139,255,250,242,136,136,136,135,135,135,135,135,135,135,135,135,135,135,135,135,137,130,233,251,255,169,2,2,0,3,0,47,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,72,0,4,1,1,16,190,238,236,238,234,234,234,234,234,234,234,234,234,234,234,234,234,234,234,234,234,234,237,237,237,207,33,1,2,0,0,0,0,17,17,17,17,17,17,17,17,18,21,19,20,19,19,20,18,17,17,17,17,17,17,17,17,2,0,0,0,0,0,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,0,0,0,0,0,1,1,1,1,1,1,2,2,30,117,189,57,44,183,128,31,2,2,1,1,1,1,1,1,1,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,94,255,255,253,250,255,255,123,0,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,120,248,255,255,255,146,3,2,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,43,109,114,53,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,0,0,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,4,4,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0};
static const lv_image_dsc_t img_bell={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=32,.h=32,.stride=32},.data_size=1024,.data=bit_bell};
static const uint8_t bit_cal[]={0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,44,120,22,0,1,0,0,0,0,0,0,1,0,12,116,62,0,2,0,0,0,0,0,0,0,0,0,0,0,0,2,0,202,255,152,0,4,0,0,0,0,0,0,4,0,118,255,231,10,1,1,0,0,0,0,0,0,0,0,0,0,1,4,4,213,251,171,3,6,3,3,3,3,3,3,7,3,140,251,235,21,4,3,0,0,0,0,0,0,0,0,0,3,0,0,0,208,255,161,0,0,0,0,0,0,0,0,0,0,127,255,232,2,0,0,3,0,0,0,0,0,0,0,2,0,23,104,160,239,255,225,167,168,167,167,167,167,167,167,169,167,214,255,247,169,114,33,0,2,0,0,0,0,0,2,0,83,231,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,241,106,0,3,0,0,0,3,0,63,255,255,255,224,250,253,245,211,211,211,211,211,211,211,211,211,211,240,253,254,222,255,255,255,92,0,3,0,0,1,3,209,255,243,95,10,179,255,130,0,3,0,0,0,0,0,0,3,0,98,255,210,9,73,232,253,234,15,1,1,3,0,51,253,254,128,0,0,19,73,6,0,1,0,0,0,0,0,0,0,1,1,70,31,0,0,94,255,255,82,0,4,4,0,88,255,255,54,3,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,3,27,245,254,121,0,5,4,0,86,255,255,55,0,2,1,3,0,0,0,0,0,0,0,0,0,0,0,0,3,1,1,0,28,243,255,119,0,5,4,0,86,255,253,220,211,211,211,211,211,211,211,211,211,211,211,211,211,211,211,211,211,211,211,211,216,250,255,119,0,5,4,0,86,255,252,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,252,255,119,0,5,4,0,86,255,253,186,167,168,167,167,167,167,167,167,167,167,167,167,167,167,167,167,167,167,168,167,177,248,255,119,0,5,4,0,86,255,255,43,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,14,243,255,119,0,5,4,0,86,255,255,58,3,6,4,6,4,3,3,3,3,5,5,3,3,3,3,4,6,4,5,3,31,243,255,119,0,5,4,0,86,255,255,55,0,3,0,0,0,0,0,0,1,0,0,1,0,0,0,1,0,0,2,0,28,243,255,119,0,5,4,0,86,255,255,55,0,2,4,44,0,0,0,1,0,24,33,0,1,0,0,0,41,12,0,0,28,243,255,119,0,5,4,0,86,255,255,55,0,1,165,253,119,0,5,1,27,231,246,49,0,6,0,89,252,195,7,0,29,243,255,119,0,5,4,0,86,255,255,55,0,1,186,255,137,0,6,0,34,251,255,59,0,7,0,105,255,216,9,0,29,243,255,119,0,5,4,0,86,255,255,55,0,2,17,72,4,0,0,1,0,47,59,0,1,0,0,0,69,28,0,0,28,243,255,119,0,5,4,0,86,255,255,56,0,3,0,0,0,0,0,0,1,0,0,1,0,0,0,0,0,0,2,0,28,243,255,119,0,5,4,0,86,255,255,54,0,3,1,3,1,0,0,0,0,2,3,0,0,0,0,0,3,2,2,0,28,242,255,119,0,5,4,0,85,255,255,60,3,6,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,4,3,32,247,254,118,0,5,2,0,39,251,254,154,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,121,255,255,68,0,3,0,2,0,187,255,251,140,44,30,29,28,28,28,28,28,28,28,28,28,28,28,28,29,30,38,121,246,255,216,7,1,1,0,2,1,37,238,255,255,251,243,244,243,243,243,243,243,243,243,243,243,243,243,243,243,243,249,255,255,252,60,0,2,0,0,0,2,0,45,196,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,210,63,0,2,0,0,0,0,0,2,0,0,58,111,118,118,119,119,119,119,119,119,119,119,119,119,119,119,118,118,115,66,4,0,2,0,0,0,0,0,0,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,0,0,0,0,0,0,0,0,1,3,4,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,4,3,1,0,0,0,0,0};
static const lv_image_dsc_t img_cal={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=32,.h=32,.stride=32},.data_size=1024,.data=bit_cal};
static const uint8_t bit_back[]={0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,2,0,0,0,0,0,0,0,0,0,0,0,1,0,0,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,41,11,0,2,0,0,0,0,0,0,0,0,0,0,0,0,1,0,3,44,0,0,0,0,0,0,0,0,0,3,0,89,252,199,13,0,2,0,0,0,0,0,0,0,0,0,0,1,2,1,173,253,119,0,3,0,0,0,0,0,0,4,0,107,255,255,194,13,0,2,0,0,0,0,0,0,0,0,2,2,1,169,255,255,141,0,4,0,0,0,0,0,0,0,3,0,128,255,255,194,13,0,2,0,0,0,0,0,0,1,2,1,169,255,255,155,4,2,1,0,0,0,0,0,0,0,0,2,0,128,255,255,194,13,0,2,0,0,0,0,2,2,1,169,255,255,156,0,1,1,0,0,0,0,0,0,0,0,0,1,4,0,128,255,255,194,13,0,2,0,0,1,2,1,169,255,255,156,0,3,1,0,0,0,0,0,0,0,0,0,0,0,1,4,0,127,255,255,194,13,0,2,1,2,1,169,255,255,156,0,3,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,128,255,255,194,12,0,3,1,169,255,255,156,0,3,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,4,0,127,255,255,194,9,0,170,255,255,156,0,3,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,128,255,255,185,165,255,255,156,0,3,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,4,0,127,255,255,255,255,156,0,3,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,128,255,255,156,0,3,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,3,0,122,140,0,1,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,4,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0};
static const lv_image_dsc_t img_back={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=32,.h=32,.stride=32},.data_size=1024,.data=bit_back};
static const uint8_t bit_grid[]={0,0,0,0,0,2,4,4,4,4,4,3,1,0,0,0,0,0,0,1,3,4,4,4,4,4,3,0,0,0,0,0,0,0,0,0,2,0,0,0,0,0,0,0,0,2,0,0,0,0,2,0,0,0,0,0,0,0,0,1,1,0,0,0,0,0,0,0,0,40,83,85,85,85,85,68,8,0,2,0,0,1,0,1,61,85,85,85,85,85,49,0,0,1,0,0,0,1,2,4,156,249,255,255,255,255,255,255,217,60,0,2,2,0,39,203,255,255,255,255,255,255,253,177,14,1,1,0,0,2,0,156,255,255,255,255,255,255,255,255,255,242,39,1,1,20,224,255,255,255,255,255,255,255,255,255,187,3,2,0,2,0,40,255,252,191,65,57,55,56,54,115,246,255,153,0,0,119,255,251,137,56,56,55,57,60,171,253,255,69,0,3,4,0,87,255,255,57,0,0,0,0,0,0,192,254,198,0,0,169,254,218,0,0,0,0,0,0,26,246,254,120,0,5,4,0,86,255,255,55,3,6,3,3,6,3,181,255,197,0,0,168,255,209,2,3,3,3,5,3,28,242,255,119,0,5,4,0,86,255,255,56,0,3,0,0,3,0,183,255,197,0,0,168,255,211,0,0,0,0,2,0,29,243,255,119,0,5,4,0,85,255,255,57,0,3,0,0,3,1,184,255,196,0,0,167,255,211,2,0,0,0,2,0,30,243,255,118,0,5,4,0,88,254,255,48,1,6,2,2,6,0,179,255,199,0,0,170,255,209,0,2,2,2,5,2,21,243,254,121,0,5,4,0,69,255,254,115,0,0,0,0,0,22,223,253,185,0,0,154,254,239,42,0,0,0,0,0,84,252,255,102,0,5,1,1,10,224,255,248,192,183,183,184,183,225,254,255,94,0,0,63,255,255,234,184,183,183,183,188,244,255,245,27,0,2,0,2,0,58,240,255,255,255,255,255,255,255,255,155,2,2,3,0,126,255,255,255,255,255,255,255,255,252,84,0,2,0,0,0,2,0,41,148,194,196,197,197,196,180,96,0,1,1,0,2,0,80,173,196,197,197,196,196,159,56,0,2,0,0,0,0,0,2,0,0,0,0,0,0,0,0,0,1,0,0,0,0,2,0,0,0,0,0,0,0,0,0,2,0,0,0,0,0,0,2,0,0,0,0,0,0,0,0,0,2,0,0,0,0,2,0,0,0,0,0,0,0,0,0,2,0,0,0,0,0,1,0,20,116,165,167,168,167,166,149,65,0,2,0,0,2,0,51,141,167,167,168,167,167,127,32,0,2,0,0,0,2,0,38,221,255,255,255,255,255,255,255,255,127,0,2,3,0,99,253,255,255,255,255,255,255,255,237,60,0,2,0,1,1,5,208,255,254,218,211,211,211,211,242,255,255,78,0,0,49,255,255,248,211,211,211,211,215,253,255,233,18,1,1,3,0,62,255,253,136,6,3,0,1,0,44,231,253,178,0,0,146,255,244,66,0,1,0,2,2,108,252,255,94,0,4,4,0,89,254,255,47,0,3,0,0,3,0,181,255,199,0,0,170,254,210,0,0,0,0,2,0,20,243,254,122,0,5,4,0,85,255,255,57,1,3,0,1,3,2,183,255,196,0,0,167,255,211,2,0,0,0,2,1,30,243,255,118,0,5,4,0,86,255,255,55,0,3,0,0,3,0,183,255,197,0,0,168,255,211,0,0,0,0,2,0,28,243,255,119,0,5,4,0,86,255,255,56,2,5,2,2,5,3,182,255,196,0,0,167,255,210,2,2,2,2,4,2,29,243,255,118,0,5,4,0,88,254,255,51,0,0,0,0,0,0,186,254,199,0,0,170,254,214,0,0,0,0,0,0,22,245,254,121,0,5,3,0,49,255,252,170,38,31,29,30,28,84,241,255,165,0,0,131,255,249,108,29,30,29,31,32,146,253,255,80,0,4,0,2,0,179,255,255,248,243,243,243,243,255,255,254,54,0,1,31,240,255,255,244,243,243,243,246,255,255,208,8,1,1,0,1,1,15,184,255,255,255,255,255,255,255,238,85,0,2,2,0,60,227,255,255,255,255,255,255,255,204,29,0,2,0,0,0,1,0,0,68,116,118,119,118,118,99,27,0,2,0,0,2,0,17,92,118,118,119,118,118,78,5,0,1,0,0,0,0,0,1,0,0,0,0,0,0,0,0,0,2,0,0,0,0,2,0,0,0,0,0,0,0,0,0,1,0,0,0,0,0,0,0,1,3,4,5,5,5,4,4,2,0,0,0,0,0,0,1,4,5,5,5,5,5,4,1,0,0,0,0};
static const lv_image_dsc_t img_grid={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=32,.h=32,.stride=32},.data_size=1024,.data=bit_grid};
static const uint8_t bit_sun[]={0,0,0,0,0,0,0,0,0,0,0,0,1,1,13,167,147,4,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,78,255,255,48,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,3,0,0,0,0,0,4,0,87,253,253,57,0,3,0,0,0,0,0,3,4,0,0,0,0,0,0,0,0,0,0,0,0,2,0,0,0,0,4,0,84,255,255,54,0,3,0,0,0,0,2,0,0,0,0,0,0,0,0,0,0,1,4,98,59,0,3,0,0,0,4,0,87,251,252,57,0,3,0,0,0,3,0,59,98,4,1,0,0,0,0,0,4,0,101,255,245,60,0,4,0,0,4,0,76,255,255,47,0,3,0,0,4,0,60,245,255,101,0,4,0,0,0,0,3,1,61,242,255,241,60,0,2,0,3,5,9,136,117,2,4,3,0,2,0,60,241,255,242,61,1,3,0,0,0,0,0,2,0,61,241,255,239,69,1,5,0,0,0,0,2,0,0,0,5,2,69,239,255,241,61,0,2,0,0,0,0,0,0,0,4,0,61,241,255,188,0,0,52,146,203,234,236,208,157,64,0,0,189,255,241,61,0,4,0,0,0,0,0,0,0,0,0,4,0,66,172,57,3,140,251,255,255,255,255,255,255,255,162,14,54,173,66,0,4,0,0,0,0,0,0,0,0,0,0,0,2,0,0,0,181,255,255,252,188,141,138,181,245,255,255,204,7,0,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,5,0,141,255,255,201,55,0,0,0,0,41,181,255,255,174,3,5,0,0,0,0,0,0,0,0,2,3,3,3,2,3,0,48,255,254,204,13,0,3,4,4,3,0,1,179,255,255,77,0,4,2,3,3,3,2,0,0,0,0,0,0,0,4,0,149,255,249,49,0,6,0,0,0,0,4,0,24,238,254,182,0,3,0,0,0,0,0,0,0,48,55,54,55,46,0,0,208,255,188,0,3,0,0,0,0,0,0,4,0,156,255,231,14,0,41,55,54,55,48,0,147,255,255,255,255,254,118,1,235,255,139,1,4,0,0,0,0,0,0,4,1,106,255,253,25,83,251,255,255,255,255,147,169,255,255,255,255,255,136,1,237,255,136,1,4,0,0,0,0,0,0,4,1,103,255,254,24,98,255,255,255,255,255,169,8,77,85,84,85,75,4,0,213,255,179,0,3,0,0,0,0,0,0,4,0,146,255,235,17,0,69,85,84,85,77,8,0,0,0,0,0,0,2,0,160,254,244,35,0,4,0,0,0,0,3,2,13,229,254,192,0,2,0,0,0,0,0,0,1,3,4,4,4,3,4,0,61,255,255,184,1,0,4,4,4,4,0,0,155,255,255,93,0,4,3,4,4,4,3,1,0,0,0,0,0,0,0,5,2,164,255,255,176,31,0,0,0,0,19,152,255,255,195,7,4,1,0,0,0,0,0,0,0,0,0,0,0,0,2,0,0,4,206,255,255,238,157,108,104,149,228,255,255,226,21,0,0,2,0,0,0,0,0,0,0,0,0,0,0,4,0,66,173,55,17,170,255,255,255,255,255,255,255,255,191,30,52,173,66,0,4,0,0,0,0,0,0,0,0,0,4,0,61,241,255,189,0,0,80,177,227,252,254,231,187,95,3,0,189,255,241,61,0,4,0,0,0,0,0,0,0,2,0,61,241,255,239,69,2,4,0,0,13,24,24,16,0,0,3,2,69,239,255,241,61,0,2,0,0,0,0,0,3,1,61,242,255,241,60,0,2,0,3,3,0,82,97,0,3,4,0,2,0,60,241,255,242,61,1,3,0,0,0,0,4,0,101,255,245,60,0,4,0,0,2,0,42,255,255,70,0,3,0,0,4,0,60,245,255,101,0,4,0,0,0,0,0,1,4,98,59,0,3,0,0,0,3,0,58,253,252,88,0,4,0,0,0,3,0,59,98,4,1,0,0,0,0,0,0,0,0,0,0,2,0,0,0,0,3,0,54,255,255,84,0,4,0,0,0,0,2,0,0,0,0,0,0,0,0,0,0,0,0,4,3,0,0,0,0,0,3,0,57,253,253,87,0,4,0,0,0,0,0,3,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,48,255,255,78,0,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,4,147,167,13,1,1,0,0,0,0,0,0,0,0,0,0,0,0};
static const lv_image_dsc_t img_sun={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=32,.h=32,.stride=32},.data_size=1024,.data=bit_sun};
static const uint8_t bit_rain[]={0,0,0,0,0,0,0,0,0,0,2,1,0,0,0,0,0,0,0,3,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,0,49,109,155,163,149,98,36,0,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,48,186,253,255,255,255,255,255,245,161,24,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,95,245,255,255,253,223,211,230,255,255,255,227,59,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,81,255,255,251,147,50,11,1,17,64,172,255,255,242,41,0,2,0,0,0,0,0,0,0,0,0,0,0,0,2,1,26,237,254,245,77,0,0,0,0,0,0,0,116,255,255,204,6,3,1,0,0,0,0,0,0,0,0,0,0,1,7,0,146,255,254,89,0,6,2,1,1,1,3,5,0,138,255,255,94,0,4,4,2,0,0,0,0,0,0,0,2,0,0,7,227,254,188,0,5,0,0,0,0,0,0,2,2,9,225,253,188,15,1,0,0,3,0,0,0,0,0,3,0,17,120,203,247,255,102,1,4,0,0,0,0,0,0,0,4,0,154,255,246,230,206,134,28,0,3,0,0,0,2,0,64,222,255,255,255,255,59,0,3,0,0,0,0,0,0,0,4,1,107,255,253,255,255,255,235,87,0,2,0,3,0,48,248,255,255,205,147,57,9,1,0,0,0,0,0,0,0,0,1,0,16,41,47,136,197,255,255,255,74,0,3,2,3,204,255,251,111,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,88,244,254,230,14,1,0,70,255,255,134,0,3,4,2,0,0,0,0,0,0,0,0,0,0,0,0,1,2,2,4,4,0,101,255,255,102,0,0,142,254,241,23,3,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,3,4,222,254,173,0,0,168,255,209,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,1,181,255,196,0,0,159,254,224,7,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,198,255,189,0,0,108,255,254,68,0,7,2,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,2,6,0,37,246,254,142,0,0,26,245,253,213,22,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,8,191,254,255,50,0,4,0,122,255,255,219,97,45,55,55,55,55,55,55,55,55,55,55,55,55,55,55,55,56,46,85,203,255,255,156,0,3,1,3,1,163,255,255,255,252,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,252,255,255,255,188,10,2,1,0,1,2,0,107,222,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,231,126,4,0,1,0,0,0,0,1,0,12,72,114,90,75,86,85,85,85,85,85,84,75,86,85,85,85,85,88,113,72,20,0,0,1,0,0,0,0,0,0,3,0,0,0,0,27,0,0,0,0,0,0,0,27,0,0,0,0,0,0,0,28,0,3,1,0,0,0,0,0,0,0,0,1,7,1,168,255,122,4,7,4,7,0,168,255,122,4,7,4,7,0,168,255,120,0,3,0,0,0,0,0,0,0,0,3,0,86,255,255,142,0,3,3,0,86,255,255,142,0,3,3,0,86,255,255,142,0,4,0,0,0,0,0,0,0,2,1,22,232,254,215,11,2,3,1,22,232,254,215,11,2,3,1,22,232,254,215,11,2,1,0,0,0,0,0,0,0,3,0,169,255,253,61,0,3,3,0,169,255,253,61,0,3,3,0,169,255,253,61,0,3,0,0,0,0,0,0,0,3,0,93,255,255,141,0,4,3,0,93,255,255,141,0,4,3,0,93,255,255,141,0,4,0,0,0,0,0,0,0,0,4,0,105,255,215,9,3,1,4,0,105,255,215,9,3,1,4,0,105,255,215,9,3,1,0,0,0,0,0,0,0,0,0,0,0,70,29,0,1,0,0,0,0,70,29,0,1,0,0,0,0,70,29,0,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,0,0,0,0,0,0,1,0,0,0,0,0,0,0,1,0,0,0,0,0,0,0,0,0,0,0,0,0,3,2,0,0,0,0,0,0,3,2,0,0,0,0,0,0,3,2,0,0,0,0,0,0,0,0};
static const lv_image_dsc_t img_rain={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=32,.h=32,.stride=32},.data_size=1024,.data=bit_rain};
static const uint8_t bit_snow[]={0,0,0,0,0,0,0,0,0,0,2,1,0,0,0,0,0,0,0,3,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,0,49,109,155,163,149,98,36,0,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,48,186,253,255,255,255,255,255,245,161,24,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,95,245,255,255,253,223,211,230,255,255,255,227,59,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,81,255,255,251,147,50,11,1,17,64,172,255,255,242,41,0,2,0,0,0,0,0,0,0,0,0,0,0,0,2,1,26,237,254,245,77,0,0,0,0,0,0,0,116,255,255,204,6,3,1,0,0,0,0,0,0,0,0,0,0,1,7,0,146,255,254,89,0,6,2,1,1,1,3,5,0,138,255,255,94,0,4,4,2,0,0,0,0,0,0,0,2,0,0,7,227,254,188,0,5,0,0,0,0,0,0,2,2,9,225,253,188,15,1,0,0,3,0,0,0,0,0,3,0,17,120,203,247,255,102,1,4,0,0,0,0,0,0,0,4,0,154,255,246,230,206,134,28,0,3,0,0,0,2,0,64,222,255,255,255,255,59,0,3,0,0,0,0,0,0,0,4,1,107,255,253,255,255,255,235,87,0,2,0,3,0,48,248,255,255,205,147,57,9,1,0,0,0,0,0,0,0,0,1,0,16,41,47,136,197,255,255,255,74,0,3,2,3,204,255,251,111,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,88,244,254,230,14,1,0,70,255,255,134,0,3,4,2,0,0,0,0,0,0,0,0,0,0,0,0,1,2,2,4,4,0,101,255,255,102,0,0,142,254,241,23,3,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,3,4,222,254,173,0,0,168,255,209,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,1,181,255,196,0,0,159,254,224,7,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,198,255,189,0,0,108,255,254,68,0,7,2,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,2,6,0,37,246,254,142,0,0,26,245,253,213,22,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,8,191,254,255,50,0,4,0,122,255,255,219,97,45,55,55,55,55,55,55,55,55,55,55,55,55,55,55,55,56,46,85,203,255,255,156,0,3,1,3,1,163,255,255,255,252,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,252,255,255,255,188,10,2,1,0,1,2,0,107,222,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,231,126,4,0,1,0,0,0,0,1,0,12,72,114,91,85,85,85,85,85,85,85,85,85,85,85,85,85,85,87,115,81,20,0,0,1,0,0,0,0,0,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,1,0,0,0,0,0,0,0,0,1,5,0,0,5,4,4,4,4,5,0,0,5,4,4,4,4,5,0,0,5,1,0,0,0,0,0,0,0,0,0,0,0,0,35,43,0,1,0,0,0,0,35,43,0,1,0,0,0,0,35,43,0,1,0,0,0,0,0,0,0,0,0,3,0,94,248,255,122,0,3,3,0,94,248,255,122,0,3,3,0,94,248,255,122,0,3,0,0,0,0,0,0,0,0,1,0,220,253,252,245,13,0,2,0,220,253,252,245,13,0,2,0,220,253,252,245,13,0,1,0,0,0,0,0,0,0,3,0,169,255,255,200,5,2,3,0,169,255,255,200,5,2,3,0,169,255,255,200,5,2,0,0,0,0,0,0,0,0,1,1,17,142,154,30,0,2,1,1,17,142,154,30,0,2,1,1,17,142,154,30,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,4,4,2,0,0,0,0,1,4,4,2,0,0,0,0,1,4,4,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0};
static const lv_image_dsc_t img_snow={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=32,.h=32,.stride=32},.data_size=1024,.data=bit_snow};
static const uint8_t bit_storm[]={0,0,0,0,0,0,0,0,0,0,2,1,0,0,0,0,0,0,0,3,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,0,49,109,155,163,149,98,36,0,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,48,186,253,255,255,255,255,255,245,161,24,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,95,245,255,255,253,223,211,230,255,255,255,227,59,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,81,255,255,251,147,50,11,1,17,64,172,255,255,242,41,0,2,0,0,0,0,0,0,0,0,0,0,0,0,2,1,26,237,254,245,77,0,0,0,0,0,0,0,116,255,255,204,6,3,1,0,0,0,0,0,0,0,0,0,0,1,7,0,146,255,254,89,0,6,2,1,1,1,3,5,0,138,255,255,94,0,4,4,2,0,0,0,0,0,0,0,2,0,0,7,227,254,188,0,5,0,0,0,0,0,0,2,2,9,225,253,188,15,1,0,0,3,0,0,0,0,0,3,0,17,120,203,247,255,102,1,4,0,0,0,0,0,0,0,4,0,154,255,246,230,206,134,28,0,3,0,0,0,2,0,64,222,255,255,255,255,59,0,3,0,0,0,0,0,0,0,4,1,107,255,253,255,255,255,235,87,0,2,0,3,0,48,248,255,255,205,147,57,9,1,0,0,0,0,0,0,0,0,1,0,16,41,47,136,197,255,255,255,74,0,3,2,3,204,255,251,111,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,88,244,254,230,14,1,0,70,255,255,134,0,3,4,2,0,0,0,0,0,0,0,0,0,0,0,0,1,2,2,4,4,0,101,255,255,102,0,0,142,254,241,23,3,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,3,4,222,254,173,0,0,168,255,209,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,1,181,255,196,0,0,159,254,224,7,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,198,255,189,0,0,108,255,254,68,0,7,2,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,2,6,0,37,246,254,142,0,0,26,245,253,213,22,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,8,191,254,255,50,0,4,0,122,255,255,219,97,45,55,55,55,55,55,55,55,55,55,55,55,55,55,55,55,56,46,85,203,255,255,156,0,3,1,3,1,163,255,255,255,252,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,252,255,255,255,188,10,2,1,0,1,2,0,107,222,255,255,255,255,255,255,255,255,255,254,253,255,255,255,255,255,255,255,255,255,231,126,4,0,1,0,0,0,0,1,0,12,72,114,91,85,86,85,88,83,133,253,255,201,86,87,85,85,85,87,115,81,20,0,0,1,0,0,0,0,0,0,3,0,0,0,0,0,0,0,0,0,201,255,237,32,0,0,0,0,0,0,0,0,0,3,1,0,0,0,0,0,0,0,0,1,3,4,4,4,4,6,0,169,255,250,81,0,5,0,3,4,4,4,4,3,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,122,255,248,246,208,214,213,127,1,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,223,255,255,255,255,255,255,249,11,0,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,64,166,170,163,238,249,255,108,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,70,246,255,162,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,5,1,38,243,255,213,10,3,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,2,15,203,255,248,47,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,123,255,255,99,0,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,67,239,168,0,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0};
static const lv_image_dsc_t img_storm={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=32,.h=32,.stride=32},.data_size=1024,.data=bit_storm};
static const uint8_t bit_mist[]={0,0,0,0,0,0,0,0,0,0,2,1,0,0,0,0,0,0,0,3,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,0,49,109,155,163,149,98,36,0,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,48,186,253,255,255,255,255,255,245,161,24,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,95,245,255,255,253,223,211,230,255,255,255,227,59,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,81,255,255,251,147,50,11,1,17,64,172,255,255,242,41,0,2,0,0,0,0,0,0,0,0,0,0,0,0,2,1,26,237,254,245,77,0,0,0,0,0,0,0,116,255,255,204,6,3,1,0,0,0,0,0,0,0,0,0,0,1,7,0,146,255,254,89,0,6,2,1,1,1,3,5,0,138,255,255,94,0,4,4,2,0,0,0,0,0,0,0,2,0,0,7,227,254,188,0,5,0,0,0,0,0,0,2,2,9,225,253,188,15,1,0,0,3,0,0,0,0,0,3,0,17,120,203,247,255,102,1,4,0,0,0,0,0,0,0,4,0,154,255,246,230,206,134,28,0,3,0,0,0,2,0,64,222,255,255,255,255,59,0,3,0,0,0,0,0,0,0,4,1,107,255,253,255,255,255,235,87,0,2,0,3,0,48,248,255,255,205,147,57,9,1,0,0,0,0,0,0,0,0,1,0,16,41,47,136,197,255,255,255,74,0,3,2,3,204,255,251,111,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,88,244,254,230,14,1,0,70,255,255,134,0,3,4,2,0,0,0,0,0,0,0,0,0,0,0,0,1,2,2,4,4,0,101,255,255,102,0,0,142,254,241,23,3,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,3,4,222,254,173,0,0,168,255,209,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,1,181,255,196,0,0,159,254,224,7,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,198,255,189,0,0,108,255,254,68,0,7,2,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,2,6,0,37,246,254,142,0,0,26,245,253,213,22,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,8,191,254,255,50,0,4,0,122,255,255,219,97,45,55,55,55,55,55,55,55,55,55,55,55,55,55,55,55,56,46,85,203,255,255,156,0,3,1,3,1,163,255,255,255,252,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,252,255,255,255,188,10,2,1,0,1,2,0,107,222,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,231,126,4,0,1,0,0,0,0,1,0,12,73,115,91,86,86,86,86,86,86,86,86,86,86,86,86,86,86,88,115,82,20,0,0,1,0,0,0,0,0,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,1,0,0,0,0,0,0,0,0,0,0,4,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,4,0,0,0,0,0,0,0,0,0,0,2,0,48,194,209,210,211,211,211,211,211,211,211,211,211,211,211,211,211,211,210,208,200,68,0,2,0,0,0,0,0,0,4,0,131,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,169,0,4,0,0,0,0,0,0,1,1,24,148,167,167,169,168,167,167,167,167,167,167,167,167,167,167,168,169,167,166,156,39,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,4,5,4,51,197,212,213,214,214,214,214,214,214,213,212,204,72,4,6,4,2,0,0,0,0,0,0,0,0,0,0,0,0,4,0,131,255,255,255,255,255,255,255,255,255,255,255,255,170,0,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,1,24,145,164,164,165,165,165,165,165,165,164,163,153,38,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0};
static const lv_image_dsc_t img_mist={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=32,.h=32,.stride=32},.data_size=1024,.data=bit_mist};
static const uint8_t bit_bolt[]={0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,2,7,116,61,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,147,255,233,11,1,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,85,255,251,214,5,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,35,241,251,255,154,0,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,3,5,202,255,248,255,92,0,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,146,255,250,255,250,36,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,85,255,254,253,255,213,3,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,35,240,255,232,240,255,155,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,3,5,201,255,236,117,248,255,92,1,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,146,255,255,83,114,255,248,35,0,1,0,0,0,0,1,2,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,85,255,255,163,0,196,255,207,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,35,240,255,215,9,25,239,251,237,210,211,211,211,211,214,212,203,68,0,2,0,0,0,0,0,0,0,0,0,1,3,5,201,255,246,49,0,50,255,255,255,255,255,255,255,255,255,255,255,169,0,4,0,0,0,0,0,0,0,0,0,4,0,146,255,255,101,0,5,2,115,170,167,167,167,169,168,178,252,251,237,44,1,2,0,0,0,0,0,0,0,0,4,0,85,255,255,166,0,8,5,4,0,0,0,0,0,0,0,150,253,255,81,0,3,0,0,0,0,0,0,0,0,2,0,35,240,254,195,0,0,0,0,0,0,0,3,3,7,0,108,255,255,142,0,4,0,0,0,0,0,0,0,0,1,2,17,202,255,253,174,133,137,135,135,134,136,100,2,3,0,50,248,255,198,4,4,1,0,0,0,0,0,0,0,0,4,0,132,255,254,255,255,255,255,255,255,255,255,255,73,2,15,217,255,238,32,0,2,0,0,0,0,0,0,0,0,0,2,0,64,222,236,237,235,234,234,234,234,241,249,251,61,0,168,255,255,82,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,8,17,17,17,17,17,20,16,179,255,231,0,102,255,255,141,0,4,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,0,0,0,0,0,0,4,224,255,161,37,250,255,198,4,3,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,1,1,1,1,4,1,54,254,254,119,200,255,238,33,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,113,255,246,215,255,255,81,0,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,175,255,251,255,255,142,0,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,10,229,255,250,255,199,4,4,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,53,254,252,253,238,32,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,112,255,248,255,82,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,177,251,255,142,0,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,213,255,199,4,3,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,65,153,32,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0};
static const lv_image_dsc_t img_bolt={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=32,.h=32,.stride=32},.data_size=1024,.data=bit_bolt};
static const uint8_t bit_pin[]={0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,3,0,0,0,59,123,21,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,4,0,0,1,82,187,255,255,156,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,3,0,0,16,102,203,255,255,251,253,114,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,2,0,0,30,127,221,255,255,255,250,254,233,11,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,3,1,0,0,48,149,238,255,255,255,194,147,249,255,135,0,4,0,0,0,0,0,0,0,0,0,0,0,0,1,4,0,0,0,67,176,248,255,255,251,179,78,0,152,255,242,31,1,2,0,0,0,0,0,0,0,0,0,0,2,3,0,0,8,92,194,255,255,255,240,159,51,0,0,38,252,255,159,0,3,0,0,0,0,0,0,0,0,0,2,3,0,0,21,116,214,255,255,255,227,131,34,0,0,5,1,144,255,253,49,1,2,0,0,0,0,0,0,0,3,1,0,0,40,139,228,255,255,255,210,109,18,0,0,3,4,1,22,235,254,183,0,3,0,0,0,0,0,1,3,0,0,0,57,161,244,255,255,255,189,85,7,0,0,3,2,0,4,0,118,255,255,70,0,4,0,0,0,1,4,0,0,3,79,184,253,255,255,245,168,65,0,0,0,4,1,0,0,0,1,7,221,253,206,2,1,0,0,0,0,0,0,15,101,208,255,255,255,235,145,42,0,0,1,3,1,0,0,0,0,4,0,94,255,255,93,0,4,0,0,0,1,13,128,224,255,255,248,200,110,20,0,0,6,5,1,0,0,0,0,0,0,2,2,203,254,224,10,1,1,0,0,0,0,122,255,255,248,248,238,130,50,18,0,0,0,0,0,2,0,0,0,0,3,0,67,255,255,122,0,4,0,0,0,0,0,64,221,254,255,255,255,255,255,237,197,148,93,44,7,0,1,0,0,0,3,0,183,254,238,21,1,2,0,0,0,0,0,0,10,51,100,155,206,242,255,255,255,255,255,250,223,126,0,2,0,2,1,45,250,255,148,0,3,0,0,0,0,0,0,1,0,0,0,0,0,29,75,128,180,223,254,255,255,255,28,0,1,3,0,157,255,247,38,0,2,0,0,0,0,0,0,0,1,2,4,4,0,0,0,0,0,13,49,142,253,254,79,0,5,1,28,243,255,172,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,2,3,4,2,0,0,30,249,255,134,0,8,0,130,255,254,60,1,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,3,7,219,255,187,0,2,14,231,254,193,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,172,255,230,17,0,106,255,255,83,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,117,255,253,53,0,214,254,215,6,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,63,255,255,89,62,255,255,107,0,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,19,237,255,154,176,254,232,15,1,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,198,255,244,248,255,133,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,146,255,252,254,245,29,1,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,89,255,247,255,162,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,40,253,250,253,47,1,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,5,219,255,183,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,64,153,34,1,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0};
static const lv_image_dsc_t img_pin={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=32,.h=32,.stride=32},.data_size=1024,.data=bit_pin};
static const uint8_t bit_bt[]={0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,17,123,64,0,2,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,127,255,253,119,0,0,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,138,251,250,255,182,31,0,3,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,1,0,0,0,4,0,135,255,251,255,255,232,87,0,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,0,2,0,0,4,0,135,255,230,129,245,255,255,152,12,0,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,41,11,0,3,0,4,0,135,255,234,0,52,209,255,255,210,56,0,2,1,0,0,0,0,0,0,0,0,0,3,0,90,251,212,47,0,4,4,0,135,255,234,22,0,11,149,255,255,250,118,0,0,1,0,0,0,0,0,0,0,0,4,0,108,255,255,238,76,0,8,0,135,255,234,17,2,0,0,87,222,253,255,185,23,1,1,0,0,0,0,0,0,0,0,2,2,134,255,255,254,107,0,1,137,255,234,17,0,2,8,0,74,250,246,255,76,0,4,0,0,0,0,0,0,0,0,0,1,0,102,250,255,255,148,0,130,255,234,17,0,5,0,77,232,250,255,167,9,2,1,0,0,0,0,0,0,0,0,0,0,4,0,70,235,255,255,158,147,255,234,19,1,0,107,252,255,255,139,0,0,1,0,0,0,0,0,0,0,0,0,0,0,0,4,0,40,214,255,255,254,255,240,14,0,140,255,255,252,104,0,3,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,18,184,255,252,255,234,22,171,255,255,235,71,0,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,1,154,255,254,244,221,255,255,215,43,0,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,3,0,159,255,253,255,252,177,18,0,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,6,0,145,255,252,254,252,157,0,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,1,0,125,251,254,247,240,255,255,191,23,0,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,4,156,255,252,255,233,41,197,255,255,217,46,0,5,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,20,190,255,255,255,255,240,9,8,170,255,255,240,76,0,4,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,45,216,255,255,186,161,255,235,20,0,0,137,255,255,254,109,0,1,0,0,0,0,0,0,0,0,0,0,0,2,0,74,237,255,255,176,2,126,255,234,17,1,4,0,104,248,252,255,139,3,2,0,0,0,0,0,0,0,0,0,2,0,105,253,255,255,137,0,0,138,255,234,17,0,2,8,0,81,250,246,255,72,0,4,0,0,0,0,0,0,0,3,0,93,255,255,250,105,0,6,1,135,255,234,17,2,3,0,59,198,250,255,211,33,1,2,0,0,0,0,0,0,0,4,0,106,255,232,72,0,4,5,0,135,255,234,22,0,0,118,246,255,255,149,11,0,1,0,0,0,0,0,0,0,0,0,0,0,69,30,0,4,0,4,0,135,255,235,0,29,183,255,255,231,84,0,0,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,0,4,0,135,255,229,99,230,255,255,181,30,0,4,1,0,0,0,0,0,0,0,0,0,0,0,0,0,3,2,0,0,0,4,0,135,255,249,255,255,247,117,0,0,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,138,251,248,255,208,55,0,2,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,129,255,255,150,11,0,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,23,149,93,0,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0};
static const lv_image_dsc_t img_bt={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=32,.h=32,.stride=32},.data_size=1024,.data=bit_bt};
static const uint8_t bit_next[]={0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,88,107,0,3,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,42,255,255,129,0,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,1,17,199,255,255,127,0,4,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,13,195,255,255,128,0,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,13,194,255,255,127,0,4,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,13,194,255,255,128,0,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,13,194,255,255,127,0,4,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,13,194,255,255,128,0,4,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,13,194,255,255,128,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,12,195,255,255,127,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,13,183,253,255,122,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,3,0,165,252,255,141,0,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,2,1,170,255,255,155,4,2,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,2,1,169,255,255,156,0,1,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,2,1,169,255,255,156,0,3,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,2,1,169,255,255,156,0,3,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,2,1,169,255,255,156,0,3,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,2,1,169,255,255,156,0,3,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,1,169,255,255,156,0,3,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,2,10,173,255,255,156,0,3,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,45,255,255,156,0,3,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,3,119,140,0,1,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,4,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0};
static const lv_image_dsc_t img_next={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=32,.h=32,.stride=32},.data_size=1024,.data=bit_next};
static const uint8_t bit_sync[]={0,0,0,0,0,0,0,0,0,0,0,0,1,2,3,4,4,3,2,1,0,0,0,0,0,0,2,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,4,0,0,0,0,0,0,0,0,4,2,0,0,0,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,3,0,0,0,33,61,85,85,65,38,4,0,0,2,2,0,0,41,13,0,1,0,0,0,0,0,0,0,0,0,3,0,0,40,130,206,244,255,255,255,255,248,214,143,51,0,0,3,83,254,191,5,2,0,0,0,0,0,0,0,0,3,0,22,151,246,255,255,255,255,255,255,255,255,255,255,251,169,38,0,144,255,240,18,0,1,0,0,0,0,0,0,4,0,64,225,255,255,255,224,166,118,87,86,112,158,216,255,255,255,240,71,120,254,232,17,0,1,0,0,0,0,0,4,0,73,249,255,255,211,88,12,0,0,0,0,0,0,7,75,196,255,255,250,211,255,237,17,0,1,0,0,0,0,2,0,61,249,252,255,146,9,0,0,3,4,4,4,4,4,2,0,5,127,255,255,255,255,238,17,0,1,0,0,0,2,2,20,228,255,255,115,0,0,4,1,0,0,0,0,0,0,0,0,0,0,68,240,251,255,238,17,0,1,0,0,0,3,0,153,255,255,147,0,5,1,0,0,0,0,0,0,1,0,83,135,134,139,125,212,254,254,236,17,0,1,0,0,2,0,36,249,253,215,6,3,1,0,0,0,0,0,0,3,0,42,255,255,255,255,255,255,255,255,248,16,0,1,0,0,4,0,130,255,255,86,0,4,0,0,0,0,0,0,0,1,1,17,190,233,232,234,234,237,236,237,155,2,2,0,0,1,1,6,219,255,227,10,1,1,0,0,0,0,0,0,0,0,0,0,0,17,17,17,17,17,17,17,0,0,0,0,0,2,0,20,206,245,165,0,3,0,0,0,0,0,0,0,0,0,0,1,0,0,0,0,0,0,0,0,1,0,0,0,0,0,0,0,1,27,21,1,1,0,0,0,0,0,0,0,0,0,0,0,0,1,1,1,1,1,1,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,0,0,0,0,0,0,1,2,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,5,9,0,0,0,0,0,0,0,0,2,0,0,0,0,0,0,0,2,1,0,0,0,0,0,0,0,0,0,0,4,1,118,227,186,35,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,194,255,253,26,0,2,0,0,2,0,115,213,212,213,211,211,209,210,177,23,1,1,0,0,0,0,0,0,0,2,1,40,249,252,174,0,2,0,0,0,0,0,224,255,255,255,255,255,255,255,255,76,0,4,0,0,0,0,0,0,0,4,0,171,255,255,77,0,3,0,0,0,0,0,212,253,252,229,159,171,166,167,130,9,1,1,0,0,0,0,0,0,6,0,90,255,255,203,2,2,0,0,0,0,0,0,214,255,250,242,72,0,0,0,0,0,0,0,0,0,0,0,2,4,0,61,247,252,253,56,0,3,0,0,0,0,0,0,214,255,255,255,255,119,0,0,5,4,3,3,3,3,4,2,0,0,92,245,251,255,114,0,3,0,0,0,0,0,0,0,213,255,228,252,255,255,185,59,0,0,0,0,0,0,0,0,47,168,255,254,255,127,0,4,0,0,0,0,0,0,0,0,210,255,155,78,244,255,255,255,199,134,85,56,55,80,125,190,250,255,255,252,116,0,3,0,0,0,0,0,0,0,0,0,216,253,176,0,46,182,255,255,255,255,255,255,255,255,255,255,255,255,198,60,0,3,0,0,0,0,0,0,0,0,2,0,179,255,130,3,0,0,67,163,229,255,255,255,255,255,255,235,174,80,0,0,3,0,0,0,0,0,0,0,0,0,1,0,19,73,5,0,3,1,0,0,16,60,93,119,119,97,66,23,0,0,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,3,0,0,0,0,0,0,0,0,2,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,3,1,0,0,0,0,0,1,3,4,5,5,4,3,1,0,0,0,0,0,0,0,0,0,0,0,0};
static const lv_image_dsc_t img_sync={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=32,.h=32,.stride=32},.data_size=1024,.data=bit_sync};
static const uint8_t bit_partly[]={0,0,0,0,3,1,11,177,197,23,1,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,11,115,61,0,1,44,255,255,74,0,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,122,255,245,63,0,2,115,136,9,1,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,64,241,255,247,37,6,4,0,0,0,0,2,4,4,3,4,4,2,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,62,229,255,209,216,238,192,5,3,2,0,0,0,0,0,0,0,2,1,0,0,0,0,0,0,0,0,0,0,0,0,4,0,171,252,255,255,255,181,3,0,0,49,111,157,166,151,100,36,0,0,3,0,0,0,0,0,0,0,0,0,0,3,0,122,255,255,220,126,102,58,0,48,185,252,255,255,255,255,255,244,161,24,0,3,0,0,0,0,0,0,0,0,0,0,32,247,253,188,16,0,0,0,95,245,255,255,253,223,211,230,255,255,255,227,59,0,3,0,0,0,0,0,0,0,0,0,111,255,254,29,0,9,0,83,255,255,251,147,50,11,1,17,64,172,255,255,242,41,0,2,0,0,0,0,0,0,0,0,19,61,79,0,3,1,27,237,254,245,77,0,0,0,0,0,0,0,116,255,255,204,6,3,1,0,0,0,0,0,0,0,0,0,0,2,7,0,146,255,254,89,0,6,2,1,1,1,3,5,0,138,255,255,94,0,4,4,2,0,0,0,0,0,1,3,6,0,0,7,227,254,188,0,5,0,0,0,0,0,0,2,2,9,225,253,188,15,1,0,0,3,0,0,0,0,0,3,0,17,120,203,247,255,102,1,4,0,0,0,0,0,0,0,4,0,154,255,246,230,206,134,28,0,3,0,0,0,2,0,64,222,255,255,255,255,59,0,3,0,0,0,0,0,0,0,4,1,107,255,253,255,255,255,235,87,0,2,0,3,0,48,248,255,255,205,147,57,9,1,0,0,0,0,0,0,0,0,1,0,16,41,47,136,197,255,255,255,74,0,3,2,3,204,255,251,111,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,88,244,254,230,14,1,0,70,255,255,134,0,3,4,2,0,0,0,0,0,0,0,0,0,0,0,0,1,2,2,4,4,0,101,255,255,102,0,0,142,254,241,23,3,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,3,4,222,254,173,0,0,168,255,209,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,1,181,255,196,0,0,159,254,224,7,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,198,255,189,0,0,108,255,254,68,0,7,2,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,2,6,0,37,246,254,142,0,0,26,245,253,213,22,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,8,191,254,255,50,0,4,0,122,255,255,219,97,45,55,55,55,55,55,55,55,55,55,55,55,55,55,55,55,56,46,85,203,255,255,156,0,3,1,3,1,163,255,255,255,252,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,252,255,255,255,188,10,2,1,0,1,2,0,107,222,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,231,126,4,0,1,0,0,0,0,1,0,12,72,114,91,85,85,85,85,85,85,85,85,85,85,85,85,85,85,87,115,81,20,0,0,1,0,0,0,0,0,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,1,0,0,0,0,0,0,0,0,1,3,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,3,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0};
static const lv_image_dsc_t img_partly={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=32,.h=32,.stride=32},.data_size=1024,.data=bit_partly};
static const uint8_t bit_d0[]={0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,5,28,45,54,54,46,31,6,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,62,126,179,224,254,255,255,255,255,255,255,254,227,182,130,66,6,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,57,155,238,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,241,162,64,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,79,200,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,209,87,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,47,194,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,204,57,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,127,251,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,254,141,7,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,21,193,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,208,31,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,37,223,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,234,54,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,44,232,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,242,62,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,32,230,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,238,225,224,235,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,242,49,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,13,216,255,255,255,255,255,255,255,255,255,255,255,255,255,253,187,111,54,10,0,0,0,0,7,46,104,178,249,255,255,255,255,255,255,255,255,255,255,255,255,255,232,27,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,173,255,255,255,255,255,255,255,255,255,255,255,255,247,139,27,0,0,0,0,0,0,0,0,0,0,0,0,20,127,241,255,255,255,255,255,255,255,255,255,255,255,255,197,5,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,102,255,255,255,255,255,255,255,255,255,255,255,255,181,29,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,21,167,255,255,255,255,255,255,255,255,255,255,255,255,131,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,31,243,255,255,255,255,255,255,255,255,255,255,253,115,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,99,250,255,255,255,255,255,255,255,255,255,255,251,50,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,173,255,255,255,255,255,255,255,255,255,255,252,84,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,72,248,255,255,255,255,255,255,255,255,255,255,198,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,65,255,255,255,255,255,255,255,255,255,255,255,95,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,84,254,255,255,255,255,255,255,255,255,255,255,90,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,196,255,255,255,255,255,255,255,255,255,255,143,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,133,255,255,255,255,255,255,255,255,255,255,217,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,67,255,255,255,255,255,255,255,255,255,255,212,7,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,205,255,255,255,255,255,255,255,255,255,255,90,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,180,255,255,255,255,255,255,255,255,255,255,61,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,53,254,255,255,255,255,255,255,255,255,255,199,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,35,254,255,255,255,255,255,255,255,255,255,175,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,165,255,255,255,255,255,255,255,255,255,255,51,0,0,0,0,0,0,0,0,0,0,0,0,0,0,126,255,255,255,255,255,255,255,255,255,255,48,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,40,254,255,255,255,255,255,255,255,255,255,144,0,0,0,0,0,0,0,0,0,0,0,0,0,0,216,255,255,255,255,255,255,255,255,255,191,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,184,255,255,255,255,255,255,255,255,255,230,2,0,0,0,0,0,0,0,0,0,0,0,0,40,255,255,255,255,255,255,255,255,255,255,90,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,82,255,255,255,255,255,255,255,255,255,255,53,0,0,0,0,0,0,0,0,0,0,0,0,112,255,255,255,255,255,255,255,255,255,245,10,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,7,241,255,255,255,255,255,255,255,255,255,126,0,0,0,0,0,0,0,0,0,0,0,0,178,255,255,255,255,255,255,255,255,255,176,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,169,255,255,255,255,255,255,255,255,255,192,0,0,0,0,0,0,0,0,0,0,0,1,236,255,255,255,255,255,255,255,255,255,105,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,97,255,255,255,255,255,255,255,255,255,244,3,0,0,0,0,0,0,0,0,0,0,35,255,255,255,255,255,255,255,255,255,255,44,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,37,255,255,255,255,255,255,255,255,255,255,47,0,0,0,0,0,0,0,0,0,0,80,255,255,255,255,255,255,255,255,255,244,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,238,255,255,255,255,255,255,255,255,255,91,0,0,0,0,0,0,0,0,0,0,123,255,255,255,255,255,255,255,255,255,199,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,190,255,255,255,255,255,255,255,255,255,132,0,0,0,0,0,0,0,0,0,0,159,255,255,255,255,255,255,255,255,255,159,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,152,255,255,255,255,255,255,255,255,255,168,0,0,0,0,0,0,0,0,0,0,188,255,255,255,255,255,255,255,255,255,124,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,116,255,255,255,255,255,255,255,255,255,197,0,0,0,0,0,0,0,0,0,0,216,255,255,255,255,255,255,255,255,255,96,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,88,255,255,255,255,255,255,255,255,255,226,0,0,0,0,0,0,0,0,0,0,238,255,255,255,255,255,255,255,255,255,72,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,65,255,255,255,255,255,255,255,255,255,246,0,0,0,0,0,0,0,0,0,1,253,255,255,255,255,255,255,255,255,255,54,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,47,255,255,255,255,255,255,255,255,255,255,6,0,0,0,0,0,0,0,0,12,255,255,255,255,255,255,255,255,255,255,42,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,34,255,255,255,255,255,255,255,255,255,255,20,0,0,0,0,0,0,0,0,18,255,255,255,255,255,255,255,255,255,255,32,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,24,255,255,255,255,255,255,255,255,255,255,26,0,0,0,0,0,0,0,0,23,255,255,255,255,255,255,255,255,255,255,27,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,20,255,255,255,255,255,255,255,255,255,255,31,0,0,0,0,0,0,0,0,27,255,255,255,255,255,255,255,255,255,255,25,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,17,255,255,255,255,255,255,255,255,255,255,35,0,0,0,0,0,0,0,0,22,255,255,255,255,255,255,255,255,255,255,29,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,22,255,255,255,255,255,255,255,255,255,255,30,0,0,0,0,0,0,0,0,17,255,255,255,255,255,255,255,255,255,255,35,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,27,255,255,255,255,255,255,255,255,255,255,25,0,0,0,0,0,0,0,0,6,255,255,255,255,255,255,255,255,255,255,46,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,39,255,255,255,255,255,255,255,255,255,255,14,0,0,0,0,0,0,0,0,0,246,255,255,255,255,255,255,255,255,255,61,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,54,255,255,255,255,255,255,255,255,255,253,1,0,0,0,0,0,0,0,0,0,230,255,255,255,255,255,255,255,255,255,82,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,74,255,255,255,255,255,255,255,255,255,238,0,0,0,0,0,0,0,0,0,0,205,255,255,255,255,255,255,255,255,255,106,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,98,255,255,255,255,255,255,255,255,255,214,0,0,0,0,0,0,0,0,0,0,176,255,255,255,255,255,255,255,255,255,138,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,130,255,255,255,255,255,255,255,255,255,185,0,0,0,0,0,0,0,0,0,0,147,255,255,255,255,255,255,255,255,255,173,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,165,255,255,255,255,255,255,255,255,255,155,0,0,0,0,0,0,0,0,0,0,105,255,255,255,255,255,255,255,255,255,218,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,210,255,255,255,255,255,255,255,255,255,116,0,0,0,0,0,0,0,0,0,0,63,255,255,255,255,255,255,255,255,255,254,13,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,8,251,255,255,255,255,255,255,255,255,255,74,0,0,0,0,0,0,0,0,0,0,16,254,255,255,255,255,255,255,255,255,255,68,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,61,255,255,255,255,255,255,255,255,255,255,26,0,0,0,0,0,0,0,0,0,0,0,212,255,255,255,255,255,255,255,255,255,131,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,125,255,255,255,255,255,255,255,255,255,226,0,0,0,0,0,0,0,0,0,0,0,0,154,255,255,255,255,255,255,255,255,255,207,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,199,255,255,255,255,255,255,255,255,255,166,0,0,0,0,0,0,0,0,0,0,0,0,83,255,255,255,255,255,255,255,255,255,255,36,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,29,254,255,255,255,255,255,255,255,255,255,97,0,0,0,0,0,0,0,0,0,0,0,0,15,251,255,255,255,255,255,255,255,255,255,129,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,121,255,255,255,255,255,255,255,255,255,255,26,0,0,0,0,0,0,0,0,0,0,0,0,0,181,255,255,255,255,255,255,255,255,255,229,5,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,223,255,255,255,255,255,255,255,255,255,197,0,0,0,0,0,0,0,0,0,0,0,0,0,0,90,255,255,255,255,255,255,255,255,255,255,96,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,88,255,255,255,255,255,255,255,255,255,255,108,0,0,0,0,0,0,0,0,0,0,0,0,0,0,9,237,255,255,255,255,255,255,255,255,255,221,6,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,215,255,255,255,255,255,255,255,255,255,247,18,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,136,255,255,255,255,255,255,255,255,255,255,121,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,110,255,255,255,255,255,255,255,255,255,255,158,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,26,248,255,255,255,255,255,255,255,255,255,248,40,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,32,244,255,255,255,255,255,255,255,255,255,254,42,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,144,255,255,255,255,255,255,255,255,255,255,211,11,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,7,203,255,255,255,255,255,255,255,255,255,255,168,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,23,241,255,255,255,255,255,255,255,255,255,255,181,5,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,170,255,255,255,255,255,255,255,255,255,255,250,39,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,114,255,255,255,255,255,255,255,255,255,255,255,179,9,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,6,166,255,255,255,255,255,255,255,255,255,255,255,141,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,204,255,255,255,255,255,255,255,255,255,255,255,207,37,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,29,196,255,255,255,255,255,255,255,255,255,255,255,223,12,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,42,247,255,255,255,255,255,255,255,255,255,255,255,246,122,9,0,0,0,0,0,0,0,0,0,0,0,0,0,0,5,110,241,255,255,255,255,255,255,255,255,255,255,255,253,64,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,94,255,255,255,255,255,255,255,255,255,255,255,255,255,233,127,34,0,0,0,0,0,0,0,0,0,0,26,117,224,255,255,255,255,255,255,255,255,255,255,255,255,255,123,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,144,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,215,156,113,86,72,72,83,109,150,207,254,255,255,255,255,255,255,255,255,255,255,255,255,255,255,171,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,169,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,191,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,166,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,188,10,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,141,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,162,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,96,244,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,249,114,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,35,194,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,205,46,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,94,225,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,231,104,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,6,99,211,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,216,106,9,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,52,139,214,255,255,255,255,255,255,255,255,255,255,255,255,255,255,220,146,59,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,23,77,120,156,180,198,206,206,199,183,157,124,80,26,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0};
static const lv_image_dsc_t img_d0={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=68,.h=84,.stride=68},.data_size=5712,.data=bit_d0};
static const uint8_t bit_d1[]={0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,20,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,48,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,48,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,48,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,48,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,48,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,48,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,48,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,48,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,23,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,130,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0};
static const lv_image_dsc_t img_d1={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=68,.h=84,.stride=68},.data_size=5712,.data=bit_d1};
static const uint8_t bit_d2[]={0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,9,27,44,50,55,51,44,27,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,17,73,125,168,208,238,255,255,255,255,255,255,255,255,255,235,200,157,104,43,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,47,130,203,253,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,229,147,55,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,17,115,212,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,206,88,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,24,144,245,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,208,59,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,8,125,245,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,254,142,6,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,56,217,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,194,19,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,116,252,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,211,21,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,5,159,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,201,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,5,177,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,254,238,226,221,226,236,253,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,154,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,165,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,244,181,124,72,33,6,0,0,0,0,0,3,30,71,126,194,254,255,255,255,255,255,255,255,255,255,255,255,255,255,255,71,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,85,255,255,255,255,255,255,255,255,255,255,255,255,255,253,176,79,9,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,28,134,244,255,255,255,255,255,255,255,255,255,255,255,255,216,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,136,255,255,255,255,255,255,255,255,255,255,253,158,34,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,26,180,255,255,255,255,255,255,255,255,255,255,255,255,90,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,101,252,255,255,255,255,255,255,255,209,51,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,138,255,255,255,255,255,255,255,255,255,255,255,197,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,72,243,255,255,255,255,255,148,6,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,151,255,255,255,255,255,255,255,255,255,255,255,30,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,48,228,255,255,254,108,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,7,213,255,255,255,255,255,255,255,255,255,255,100,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,28,207,255,98,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,78,255,255,255,255,255,255,255,255,255,255,159,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,13,85,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,223,255,255,255,255,255,255,255,255,255,202,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,148,255,255,255,255,255,255,255,255,255,231,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,95,255,255,255,255,255,255,255,255,255,250,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,63,255,255,255,255,255,255,255,255,255,255,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,51,255,255,255,255,255,255,255,255,255,252,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,56,255,255,255,255,255,255,255,255,255,241,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,77,255,255,255,255,255,255,255,255,255,217,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,114,255,255,255,255,255,255,255,255,255,184,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,164,255,255,255,255,255,255,255,255,255,141,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,230,255,255,255,255,255,255,255,255,255,88,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,60,255,255,255,255,255,255,255,255,255,255,24,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,167,255,255,255,255,255,255,255,255,255,203,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,42,253,255,255,255,255,255,255,255,255,255,109,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,187,255,255,255,255,255,255,255,255,255,241,14,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,96,255,255,255,255,255,255,255,255,255,255,130,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,36,242,255,255,255,255,255,255,255,255,255,233,14,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,12,210,255,255,255,255,255,255,255,255,255,255,96,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,184,255,255,255,255,255,255,255,255,255,255,186,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,162,255,255,255,255,255,255,255,255,255,255,237,27,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,153,255,255,255,255,255,255,255,255,255,255,254,73,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,157,255,255,255,255,255,255,255,255,255,255,255,124,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,165,255,255,255,255,255,255,255,255,255,255,255,164,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,6,172,255,255,255,255,255,255,255,255,255,255,255,189,6,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,8,180,255,255,255,255,255,255,255,255,255,255,255,204,14,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,10,186,255,255,255,255,255,255,255,255,255,255,255,211,18,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,13,192,255,255,255,255,255,255,255,255,255,255,255,211,21,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,15,199,255,255,255,255,255,255,255,255,255,255,255,207,21,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,19,205,255,255,255,255,255,255,255,255,255,255,255,201,18,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,23,211,255,255,255,255,255,255,255,255,255,255,255,196,14,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,27,216,255,255,255,255,255,255,255,255,255,255,255,189,11,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,31,221,255,255,255,255,255,255,255,255,255,255,255,182,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,35,225,255,255,255,255,255,255,255,255,255,255,255,176,6,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,41,229,255,255,255,255,255,255,255,255,255,255,255,167,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,46,234,255,255,255,255,255,255,255,255,255,255,255,160,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,51,238,255,255,255,255,255,255,255,255,255,255,255,150,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,57,241,255,255,255,255,255,255,255,255,255,255,255,143,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,64,244,255,255,255,255,255,255,255,255,255,255,255,134,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,71,246,255,255,255,255,255,255,255,255,255,255,255,124,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,77,249,255,255,255,255,255,255,255,255,255,255,255,116,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,85,251,255,255,255,255,255,255,255,255,255,255,255,107,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,92,252,255,255,255,255,255,255,255,255,255,255,253,99,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,100,254,255,255,255,255,255,255,255,255,255,255,252,90,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,108,255,255,255,255,255,255,255,255,255,255,255,250,83,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,118,255,255,255,255,255,255,255,255,255,255,255,248,76,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,126,255,255,255,255,255,255,255,255,255,255,255,246,69,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,134,255,255,255,255,255,255,255,255,255,255,255,242,62,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,143,255,255,255,255,255,255,255,255,255,255,255,240,56,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,151,255,255,255,255,255,255,255,255,255,255,255,255,242,224,224,224,224,224,224,224,224,224,224,224,224,224,224,224,224,224,224,224,224,224,224,224,224,224,224,224,224,224,224,224,224,224,224,224,224,18,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,160,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,20,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,55,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,20,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,56,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,20,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,56,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,20,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,56,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,20,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,56,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,20,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,56,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,20,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,56,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,20,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0};
static const lv_image_dsc_t img_d2={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=68,.h=84,.stride=68},.data_size=5712,.data=bit_d2};
static const uint8_t bit_d3[]={0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,23,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,93,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,56,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,228,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,56,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,228,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,56,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,228,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,56,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,228,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,56,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,228,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,56,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,228,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,56,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,205,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,56,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,242,42,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,26,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,138,255,255,255,255,255,255,255,255,255,255,254,76,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,187,255,255,255,255,255,255,255,255,255,255,122,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,142,255,255,255,255,255,255,255,255,255,255,170,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,94,255,255,255,255,255,255,255,255,255,255,210,11,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,54,248,255,255,255,255,255,255,255,255,255,235,33,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,25,229,255,255,255,255,255,255,255,255,255,251,65,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,7,198,255,255,255,255,255,255,255,255,255,255,110,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,158,255,255,255,255,255,255,255,255,255,255,158,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,110,255,255,255,255,255,255,255,255,255,255,198,7,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,65,252,255,255,255,255,255,255,255,255,255,229,24,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,33,236,255,255,255,255,255,255,255,255,255,248,54,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,12,210,255,255,255,255,255,255,255,255,255,255,94,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,173,255,255,255,255,255,255,255,255,255,255,142,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,125,255,255,255,255,255,255,255,255,255,255,187,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,78,254,255,255,255,255,255,255,255,255,255,220,18,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,43,243,255,255,255,255,255,255,255,255,255,244,43,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,18,220,255,255,255,255,255,255,255,255,255,255,81,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,185,255,255,255,255,255,255,255,255,255,255,127,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,140,255,255,255,255,255,255,255,255,255,255,175,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,94,255,255,255,255,255,255,255,255,255,255,213,12,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,53,248,255,255,255,255,255,255,255,255,255,238,36,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,24,228,255,255,255,255,255,255,255,255,255,255,165,75,41,6,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,177,255,255,255,255,255,255,255,255,255,255,255,255,255,255,251,209,153,87,18,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,204,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,251,183,85,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,204,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,225,103,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,204,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,210,52,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,204,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,251,112,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,204,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,148,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,204,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,150,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,131,164,164,164,164,164,166,172,186,203,228,254,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,120,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,10,50,107,175,245,255,255,255,255,255,255,255,255,255,255,255,255,255,253,64,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,12,102,220,255,255,255,255,255,255,255,255,255,255,255,255,222,10,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,5,122,251,255,255,255,255,255,255,255,255,255,255,255,125,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,62,241,255,255,255,255,255,255,255,255,255,255,239,13,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,57,247,255,255,255,255,255,255,255,255,255,255,105,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,103,255,255,255,255,255,255,255,255,255,255,196,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,201,255,255,255,255,255,255,255,255,255,253,18,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,80,255,255,255,255,255,255,255,255,255,255,76,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,5,240,255,255,255,255,255,255,255,255,255,122,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,183,255,255,255,255,255,255,255,255,255,156,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,141,255,255,255,255,255,255,255,255,255,178,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,120,255,255,255,255,255,255,255,255,255,189,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,118,255,255,255,255,255,255,255,255,255,188,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,135,255,255,255,255,255,255,255,255,255,178,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,171,255,255,255,255,255,255,255,255,255,155,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,228,255,255,255,255,255,255,255,255,255,120,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,57,255,255,255,255,255,255,255,255,255,255,76,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,23,150,6,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,169,255,255,255,255,255,255,255,255,255,254,19,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,157,255,196,28,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,63,255,255,255,255,255,255,255,255,255,255,199,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,53,254,255,255,237,91,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,26,227,255,255,255,255,255,255,255,255,255,255,114,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,199,255,255,255,255,255,190,50,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,27,213,255,255,255,255,255,255,255,255,255,255,248,21,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,93,255,255,255,255,255,255,255,255,176,58,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,67,229,255,255,255,255,255,255,255,255,255,255,255,153,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,13,230,255,255,255,255,255,255,255,255,255,255,204,104,19,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,33,162,255,255,255,255,255,255,255,255,255,255,255,255,246,28,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,136,255,255,255,255,255,255,255,255,255,255,255,255,255,251,188,113,51,4,0,0,0,0,0,0,0,0,0,0,0,0,0,15,88,176,253,255,255,255,255,255,255,255,255,255,255,255,255,255,121,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,36,249,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,247,203,162,130,103,86,74,69,74,81,100,126,163,209,254,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,198,5,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,41,225,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,229,28,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,22,182,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,235,45,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,105,243,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,225,42,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,25,160,253,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,187,21,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,42,165,252,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,241,107,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,30,132,229,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,250,147,23,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,67,154,231,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,226,129,25,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,48,116,174,230,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,249,198,133,59,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,22,66,102,134,158,178,194,202,207,205,199,187,170,151,122,89,48,7,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0};
static const lv_image_dsc_t img_d3={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=68,.h=84,.stride=68},.data_size=5712,.data=bit_d3};
static const uint8_t bit_d4[]={0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,80,104,104,104,104,104,104,104,104,104,104,26,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,82,255,255,255,255,255,255,255,255,255,255,179,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,39,242,255,255,255,255,255,255,255,255,255,221,16,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,12,214,255,255,255,255,255,255,255,255,255,247,48,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,170,255,255,255,255,255,255,255,255,255,255,98,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,113,255,255,255,255,255,255,255,255,255,255,154,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,62,252,255,255,255,255,255,255,255,255,255,204,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,27,232,255,255,255,255,255,255,255,255,255,238,32,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,5,196,255,255,255,255,255,255,255,255,255,254,74,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,146,255,255,255,255,255,255,255,255,255,255,129,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,90,255,255,255,255,255,255,255,255,255,255,184,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,45,245,255,255,255,255,255,255,255,255,255,225,19,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,219,255,255,255,255,255,255,255,255,255,249,53,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,177,255,255,255,255,255,255,255,255,255,255,104,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,122,255,255,255,255,255,255,255,255,255,255,162,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,70,253,255,255,255,255,255,255,255,255,255,210,9,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,30,236,255,255,255,255,255,255,255,255,255,240,36,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,8,204,255,255,255,255,255,255,255,255,255,255,80,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,156,255,255,255,255,255,255,255,255,255,255,136,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,98,255,255,255,255,255,255,255,255,255,255,191,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,52,248,255,255,255,255,255,255,255,255,255,229,22,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,18,225,255,255,255,255,255,255,255,255,255,251,58,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,185,255,255,255,255,255,255,255,255,255,255,110,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,132,255,255,255,255,255,255,255,255,255,255,168,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,77,254,255,255,255,255,255,255,255,255,255,214,12,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,36,240,255,255,255,255,255,255,255,255,255,243,40,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,10,210,255,255,255,255,255,255,255,255,255,255,85,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,163,255,255,255,255,255,255,255,255,255,255,143,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,108,255,255,255,255,255,255,255,255,255,255,195,5,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,58,250,255,255,255,255,255,255,255,255,255,232,26,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,23,229,255,255,255,255,255,255,255,255,255,252,63,0,0,0,0,0,0,0,0,0,0,0,0,0,0,29,208,208,208,208,208,208,208,208,208,94,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,192,255,255,255,255,255,255,255,255,255,255,117,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,36,255,255,255,255,255,255,255,255,255,116,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,140,255,255,255,255,255,255,255,255,255,255,173,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,36,255,255,255,255,255,255,255,255,255,116,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,85,255,255,255,255,255,255,255,255,255,255,218,14,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,36,255,255,255,255,255,255,255,255,255,116,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,42,243,255,255,255,255,255,255,255,255,255,245,45,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,36,255,255,255,255,255,255,255,255,255,116,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,13,215,255,255,255,255,255,255,255,255,255,255,91,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,36,255,255,255,255,255,255,255,255,255,116,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,171,255,255,255,255,255,255,255,255,255,255,148,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,36,255,255,255,255,255,255,255,255,255,116,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,117,255,255,255,255,255,255,255,255,255,255,201,6,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,36,255,255,255,255,255,255,255,255,255,116,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,64,252,255,255,255,255,255,255,255,255,255,235,29,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,36,255,255,255,255,255,255,255,255,255,116,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,28,234,255,255,255,255,255,255,255,255,255,253,69,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,36,255,255,255,255,255,255,255,255,255,116,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,6,200,255,255,255,255,255,255,255,255,255,255,123,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,36,255,255,255,255,255,255,255,255,255,116,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,148,255,255,255,255,255,255,255,255,255,255,180,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,36,255,255,255,255,255,255,255,255,255,116,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,94,255,255,255,255,255,255,255,255,255,255,221,17,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,36,255,255,255,255,255,255,255,255,255,116,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,46,247,255,255,255,255,255,255,255,255,255,247,49,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,36,255,255,255,255,255,255,255,255,255,116,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,221,255,255,255,255,255,255,255,255,255,255,98,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,36,255,255,255,255,255,255,255,255,255,116,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,180,255,255,255,255,255,255,255,255,255,255,208,80,80,80,80,80,80,80,80,80,80,80,80,80,80,80,80,80,80,80,80,80,80,80,80,80,80,107,255,255,255,255,255,255,255,255,255,162,80,80,80,80,80,80,80,80,80,80,80,80,80,1,0,0,0,0,125,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,4,0,0,0,25,254,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,4,0,0,0,32,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,4,0,0,0,32,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,4,0,0,0,32,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,4,0,0,0,32,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,4,0,0,0,32,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,4,0,0,0,32,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,4,0,0,0,15,116,116,116,116,116,116,116,116,116,116,116,116,116,116,116,116,116,116,116,116,116,116,116,116,116,116,116,116,116,116,116,116,116,116,116,116,116,116,116,180,255,255,255,255,255,255,255,255,255,180,116,116,116,116,116,116,116,116,116,116,116,116,116,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,116,255,255,255,255,255,255,255,255,255,116,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,116,255,255,255,255,255,255,255,255,255,116,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,116,255,255,255,255,255,255,255,255,255,116,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,116,255,255,255,255,255,255,255,255,255,116,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,116,255,255,255,255,255,255,255,255,255,116,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,116,255,255,255,255,255,255,255,255,255,116,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,116,255,255,255,255,255,255,255,255,255,116,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,116,255,255,255,255,255,255,255,255,255,116,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,116,255,255,255,255,255,255,255,255,255,116,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,116,255,255,255,255,255,255,255,255,255,116,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,116,255,255,255,255,255,255,255,255,255,116,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,116,255,255,255,255,255,255,255,255,255,116,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,116,255,255,255,255,255,255,255,255,255,116,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,116,255,255,255,255,255,255,255,255,255,116,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,116,255,255,255,255,255,255,255,255,255,116,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,116,255,255,255,255,255,255,255,255,255,116,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,116,255,255,255,255,255,255,255,255,255,116,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0};
static const lv_image_dsc_t img_d4={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=68,.h=84,.stride=68},.data_size=5712,.data=bit_d4};
static const uint8_t bit_d5[]={0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,33,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,99,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,126,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,151,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,177,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,203,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,229,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,252,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,25,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,50,255,255,255,255,255,255,255,255,255,156,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,76,255,255,255,255,255,255,255,255,255,46,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,102,255,255,255,255,255,255,255,255,255,20,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,127,255,255,255,255,255,255,255,255,249,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,154,255,255,255,255,255,255,255,255,225,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,179,255,255,255,255,255,255,255,255,198,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,205,255,255,255,255,255,255,255,255,173,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,231,255,255,255,255,255,255,255,255,147,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,253,255,255,255,255,255,255,255,255,122,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,26,255,255,255,255,255,255,255,255,255,96,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,52,255,255,255,255,255,255,255,255,255,70,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,78,255,255,255,255,255,255,255,255,255,45,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,104,255,255,255,255,255,255,255,255,255,19,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,130,255,255,255,255,255,255,255,255,249,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,155,255,255,255,255,255,255,255,255,224,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,182,255,255,255,255,255,255,255,255,198,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,207,255,255,255,255,255,255,255,255,173,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,233,255,255,255,255,255,255,255,255,147,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,5,254,255,255,255,255,255,255,255,255,122,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,29,255,255,255,255,255,255,255,255,255,96,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,54,255,255,255,255,255,255,255,255,255,248,240,240,240,240,240,240,240,240,237,231,223,210,193,172,147,116,81,40,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,80,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,245,194,132,64,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,106,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,237,151,49,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,132,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,191,66,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,158,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,182,34,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,183,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,246,104,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,210,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,160,5,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,235,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,179,6,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,5,239,240,240,240,240,240,240,240,240,240,240,240,240,240,240,240,241,244,250,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,162,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,18,34,58,85,120,162,209,253,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,103,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,15,82,165,246,255,255,255,255,255,255,255,255,255,255,255,255,255,244,29,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,17,121,238,255,255,255,255,255,255,255,255,255,255,255,255,161,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,20,170,255,255,255,255,255,255,255,255,255,255,255,252,34,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,126,255,255,255,255,255,255,255,255,255,255,255,139,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,148,255,255,255,255,255,255,255,255,255,255,229,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,7,220,255,255,255,255,255,255,255,255,255,255,51,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,94,255,255,255,255,255,255,255,255,255,255,114,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,7,238,255,255,255,255,255,255,255,255,255,164,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,167,255,255,255,255,255,255,255,255,255,202,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,111,255,255,255,255,255,255,255,255,255,228,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,76,255,255,255,255,255,255,255,255,255,244,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,60,255,255,255,255,255,255,255,255,255,250,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,60,255,255,255,255,255,255,255,255,255,244,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,77,255,255,255,255,255,255,255,255,255,230,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,115,255,255,255,255,255,255,255,255,255,205,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,175,255,255,255,255,255,255,255,255,255,166,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,15,246,255,255,255,255,255,255,255,255,255,117,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,155,22,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,120,255,255,255,255,255,255,255,255,255,255,56,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,101,255,227,56,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,28,241,255,255,255,255,255,255,255,255,255,233,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,235,255,255,251,130,7,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,7,196,255,255,255,255,255,255,255,255,255,255,145,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,144,255,255,255,255,255,218,80,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,9,180,255,255,255,255,255,255,255,255,255,255,255,43,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,42,251,255,255,255,255,255,255,255,203,84,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,38,205,255,255,255,255,255,255,255,255,255,255,255,177,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,185,255,255,255,255,255,255,255,255,255,255,225,126,35,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,17,132,246,255,255,255,255,255,255,255,255,255,255,255,252,43,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,80,255,255,255,255,255,255,255,255,255,255,255,255,255,255,205,130,64,9,0,0,0,0,0,0,0,0,0,0,0,0,0,8,70,155,245,255,255,255,255,255,255,255,255,255,255,255,255,255,140,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,7,220,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,251,211,170,135,108,90,76,70,72,80,97,121,156,198,249,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,207,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,194,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,233,34,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,6,143,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,237,49,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,69,224,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,225,43,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,10,128,244,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,186,22,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,22,140,241,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,241,108,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,15,109,211,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,250,150,23,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,46,134,214,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,229,133,27,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,32,100,162,218,254,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,251,202,137,62,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,12,56,93,127,153,174,190,201,206,205,199,190,174,155,126,94,51,9,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0};
static const lv_image_dsc_t img_d5={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=68,.h=84,.stride=68},.data_size=5712,.data=bit_d5};
static const uint8_t bit_d6[]={0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,5,26,41,51,56,53,46,34,17,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,47,105,154,196,232,255,255,255,255,255,255,255,255,255,249,220,185,145,97,44,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,7,81,165,236,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,237,167,85,9,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,36,145,239,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,241,145,31,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,39,168,253,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,250,145,16,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,14,146,252,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,254,40,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,69,228,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,168,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,133,254,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,46,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,10,177,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,176,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,14,196,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,253,222,190,166,152,146,148,154,170,187,216,247,255,255,255,255,255,255,255,255,255,51,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,9,196,255,255,255,255,255,255,255,255,255,255,255,255,255,255,254,195,122,59,9,0,0,0,0,0,0,0,0,0,0,2,36,85,148,226,255,255,255,255,183,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,176,255,255,255,255,255,255,255,255,255,255,255,255,255,234,128,29,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,67,184,255,255,57,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,130,255,255,255,255,255,255,255,255,255,255,255,255,243,122,11,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,68,154,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,66,254,255,255,255,255,255,255,255,255,255,255,255,190,31,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,14,226,255,255,255,255,255,255,255,255,255,255,255,132,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,147,255,255,255,255,255,255,255,255,255,255,254,102,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,45,252,255,255,255,255,255,255,255,255,255,255,102,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,179,255,255,255,255,255,255,255,255,255,255,135,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,51,255,255,255,255,255,255,255,255,255,255,194,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,170,255,255,255,255,255,255,255,255,255,248,35,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,25,252,255,255,255,255,255,255,255,255,255,134,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,120,255,255,255,255,255,255,255,255,255,241,16,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,209,255,255,255,255,255,255,255,255,255,140,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,34,255,255,255,255,255,255,255,255,255,255,38,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,109,255,255,255,255,255,255,255,255,255,204,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,176,255,255,255,255,255,255,255,255,255,125,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,236,255,255,255,255,255,255,255,255,255,55,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,34,255,255,255,255,255,255,255,255,255,247,5,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,81,255,255,255,255,255,255,255,255,255,198,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,123,255,255,255,255,255,255,255,255,255,156,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,21,50,70,82,87,83,75,58,36,6,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,160,255,255,255,255,255,255,255,255,255,119,0,0,0,0,0,0,0,0,0,0,14,81,144,198,242,255,255,255,255,255,255,255,255,255,254,218,169,109,39,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,191,255,255,255,255,255,255,255,255,255,89,0,0,0,0,0,0,0,4,84,179,249,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,217,124,25,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,218,255,255,255,255,255,255,255,255,255,65,0,0,0,0,0,5,106,226,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,250,157,31,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,239,255,255,255,255,255,255,255,255,255,46,0,0,0,0,62,216,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,249,131,7,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,255,255,255,255,255,255,255,255,255,255,35,0,0,2,131,254,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,211,43,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,13,255,255,255,255,255,255,255,255,255,255,28,0,9,177,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,244,77,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,22,255,255,255,255,255,255,255,255,255,255,24,8,188,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,252,90,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,26,255,255,255,255,255,255,255,255,255,255,28,168,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,246,235,236,244,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,251,73,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,27,255,255,255,255,255,255,255,255,255,255,144,255,255,255,255,255,255,255,255,255,255,255,225,149,87,43,9,0,0,0,0,9,37,78,132,200,255,255,255,255,255,255,255,255,255,255,255,255,255,255,240,37,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,22,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,180,65,1,0,0,0,0,0,0,0,0,0,0,0,0,0,32,133,241,255,255,255,255,255,255,255,255,255,255,255,255,204,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,17,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,212,60,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,20,157,255,255,255,255,255,255,255,255,255,255,255,255,114,0,0,0,0,0,0,0,0,0,0,0,0,0,0,6,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,151,7,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,85,246,255,255,255,255,255,255,255,255,255,255,240,16,0,0,0,0,0,0,0,0,0,0,0,0,0,0,246,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,122,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,58,245,255,255,255,255,255,255,255,255,255,255,121,0,0,0,0,0,0,0,0,0,0,0,0,0,0,230,255,255,255,255,255,255,255,255,255,255,255,255,255,255,139,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,82,255,255,255,255,255,255,255,255,255,255,222,1,0,0,0,0,0,0,0,0,0,0,0,0,0,206,255,255,255,255,255,255,255,255,255,255,255,255,255,196,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,159,255,255,255,255,255,255,255,255,255,255,54,0,0,0,0,0,0,0,0,0,0,0,0,0,179,255,255,255,255,255,255,255,255,255,255,255,255,252,42,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,25,247,255,255,255,255,255,255,255,255,255,126,0,0,0,0,0,0,0,0,0,0,0,0,0,148,255,255,255,255,255,255,255,255,255,255,255,255,163,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,159,255,255,255,255,255,255,255,255,255,185,0,0,0,0,0,0,0,0,0,0,0,0,0,110,255,255,255,255,255,255,255,255,255,255,255,255,63,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,72,255,255,255,255,255,255,255,255,255,229,0,0,0,0,0,0,0,0,0,0,0,0,0,69,255,255,255,255,255,255,255,255,255,255,255,241,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,13,254,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,19,255,255,255,255,255,255,255,255,255,255,255,189,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,221,255,255,255,255,255,255,255,255,255,31,0,0,0,0,0,0,0,0,0,0,0,0,0,221,255,255,255,255,255,255,255,255,255,255,157,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,195,255,255,255,255,255,255,255,255,255,42,0,0,0,0,0,0,0,0,0,0,0,0,0,162,255,255,255,255,255,255,255,255,255,255,142,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,186,255,255,255,255,255,255,255,255,255,46,0,0,0,0,0,0,0,0,0,0,0,0,0,93,255,255,255,255,255,255,255,255,255,255,147,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,191,255,255,255,255,255,255,255,255,255,38,0,0,0,0,0,0,0,0,0,0,0,0,0,24,253,255,255,255,255,255,255,255,255,255,170,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,213,255,255,255,255,255,255,255,255,255,21,0,0,0,0,0,0,0,0,0,0,0,0,0,0,192,255,255,255,255,255,255,255,255,255,215,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,248,255,255,255,255,255,255,255,255,249,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,105,255,255,255,255,255,255,255,255,255,255,25,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,53,255,255,255,255,255,255,255,255,255,211,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,15,244,255,255,255,255,255,255,255,255,255,114,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,136,255,255,255,255,255,255,255,255,255,161,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,152,255,255,255,255,255,255,255,255,255,223,6,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,9,233,255,255,255,255,255,255,255,255,255,99,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,36,252,255,255,255,255,255,255,255,255,255,116,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,120,255,255,255,255,255,255,255,255,255,253,24,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,161,255,255,255,255,255,255,255,255,255,246,46,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,42,247,255,255,255,255,255,255,255,255,255,186,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,28,245,255,255,255,255,255,255,255,255,255,225,28,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,20,218,255,255,255,255,255,255,255,255,255,255,77,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,119,255,255,255,255,255,255,255,255,255,255,223,43,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,23,208,255,255,255,255,255,255,255,255,255,255,207,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,200,255,255,255,255,255,255,255,255,255,255,244,100,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,63,227,255,255,255,255,255,255,255,255,255,255,255,65,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,34,238,255,255,255,255,255,255,255,255,255,255,255,197,64,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,31,159,254,255,255,255,255,255,255,255,255,255,255,255,156,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,72,252,255,255,255,255,255,255,255,255,255,255,255,255,207,114,40,1,0,0,0,0,0,0,0,0,0,13,82,172,251,255,255,255,255,255,255,255,255,255,255,255,255,216,12,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,95,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,236,191,157,134,122,117,123,139,168,210,252,255,255,255,255,255,255,255,255,255,255,255,255,255,255,237,38,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,97,253,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,241,53,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,78,243,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,233,50,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,42,211,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,201,29,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,6,132,250,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,249,127,5,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,38,170,254,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,171,37,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,39,148,240,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,244,158,44,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,7,78,156,222,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,235,169,90,12,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,24,73,112,146,172,190,201,207,205,197,181,159,128,86,41,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0};
static const lv_image_dsc_t img_d6={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=68,.h=84,.stride=68},.data_size=5712,.data=bit_d6};
static const uint8_t bit_d7[]={0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,98,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,104,96,0,0,0,0,0,0,0,0,0,0,0,0,0,0,240,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,236,0,0,0,0,0,0,0,0,0,0,0,0,0,0,240,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,236,0,0,0,0,0,0,0,0,0,0,0,0,0,0,240,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,236,0,0,0,0,0,0,0,0,0,0,0,0,0,0,240,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,236,0,0,0,0,0,0,0,0,0,0,0,0,0,0,240,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,236,0,0,0,0,0,0,0,0,0,0,0,0,0,0,240,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,236,0,0,0,0,0,0,0,0,0,0,0,0,0,0,240,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,224,0,0,0,0,0,0,0,0,0,0,0,0,0,0,240,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,125,0,0,0,0,0,0,0,0,0,0,0,0,0,0,240,255,255,255,255,255,255,255,255,238,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,120,210,255,255,255,255,255,255,255,255,255,247,19,0,0,0,0,0,0,0,0,0,0,0,0,0,0,240,255,255,255,255,255,255,255,255,220,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,15,241,255,255,255,255,255,255,255,255,255,150,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,240,255,255,255,255,255,255,255,255,220,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,115,255,255,255,255,255,255,255,255,255,254,39,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,240,255,255,255,255,255,255,255,255,220,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,5,226,255,255,255,255,255,255,255,255,255,178,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,240,255,255,255,255,255,255,255,255,220,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,91,255,255,255,255,255,255,255,255,255,255,63,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,240,255,255,255,255,255,255,255,255,220,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,206,255,255,255,255,255,255,255,255,255,205,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,240,255,255,255,255,255,255,255,255,220,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,66,255,255,255,255,255,255,255,255,255,255,91,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,240,255,255,255,255,255,255,255,255,220,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,183,255,255,255,255,255,255,255,255,255,227,5,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,240,255,255,255,255,255,255,255,255,220,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,43,255,255,255,255,255,255,255,255,255,255,117,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,240,255,255,255,255,255,255,255,255,220,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,157,255,255,255,255,255,255,255,255,255,243,15,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,240,255,255,255,255,255,255,255,255,220,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,24,248,255,255,255,255,255,255,255,255,255,142,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,240,255,255,255,255,255,255,255,255,220,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,132,255,255,255,255,255,255,255,255,255,252,33,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,240,255,255,255,255,255,255,255,255,220,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,11,237,255,255,255,255,255,255,255,255,255,170,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,53,56,56,56,56,56,56,56,56,48,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,107,255,255,255,255,255,255,255,255,255,255,56,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,220,255,255,255,255,255,255,255,255,255,197,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,83,255,255,255,255,255,255,255,255,255,255,83,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,198,255,255,255,255,255,255,255,255,255,220,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,58,255,255,255,255,255,255,255,255,255,255,108,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,172,255,255,255,255,255,255,255,255,255,239,11,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,36,253,255,255,255,255,255,255,255,255,255,135,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,149,255,255,255,255,255,255,255,255,255,250,27,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,19,245,255,255,255,255,255,255,255,255,255,162,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,124,255,255,255,255,255,255,255,255,255,255,49,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,8,231,255,255,255,255,255,255,255,255,255,189,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,98,255,255,255,255,255,255,255,255,255,255,74,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,213,255,255,255,255,255,255,255,255,255,214,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,73,255,255,255,255,255,255,255,255,255,255,101,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,190,255,255,255,255,255,255,255,255,255,234,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,50,255,255,255,255,255,255,255,255,255,255,128,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,165,255,255,255,255,255,255,255,255,255,248,22,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,28,251,255,255,255,255,255,255,255,255,255,155,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,141,255,255,255,255,255,255,255,255,255,255,41,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,14,241,255,255,255,255,255,255,255,255,255,181,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,115,255,255,255,255,255,255,255,255,255,255,66,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,225,255,255,255,255,255,255,255,255,255,207,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,91,255,255,255,255,255,255,255,255,255,255,94,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,206,255,255,255,255,255,255,255,255,255,229,5,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,65,255,255,255,255,255,255,255,255,255,255,120,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,180,255,255,255,255,255,255,255,255,255,245,17,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,42,255,255,255,255,255,255,255,255,255,255,147,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,156,255,255,255,255,255,255,255,255,255,253,35,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,22,248,255,255,255,255,255,255,255,255,255,172,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,131,255,255,255,255,255,255,255,255,255,255,58,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,10,237,255,255,255,255,255,255,255,255,255,200,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,106,255,255,255,255,255,255,255,255,255,255,86,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,220,255,255,255,255,255,255,255,255,255,223,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,81,255,255,255,255,255,255,255,255,255,255,113,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,196,255,255,255,255,255,255,255,255,255,241,13,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,56,255,255,255,255,255,255,255,255,255,255,138,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,171,255,255,255,255,255,255,255,255,255,251,28,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,34,253,255,255,255,255,255,255,255,255,255,165,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,148,255,255,255,255,255,255,255,255,255,255,50,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,17,245,255,255,255,255,255,255,255,255,255,192,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,122,255,255,255,255,255,255,255,255,255,255,78,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,6,231,255,255,255,255,255,255,255,255,255,217,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,97,255,255,255,255,255,255,255,255,255,255,104,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,212,255,255,255,255,255,255,255,255,255,237,9,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,72,255,255,255,255,255,255,255,255,255,255,130,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,188,255,255,255,255,255,255,255,255,255,248,23,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,49,255,255,255,255,255,255,255,255,255,255,158,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,163,255,255,255,255,255,255,255,255,255,255,43,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,27,251,255,255,255,255,255,255,255,255,255,184,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,138,255,255,255,255,255,255,255,255,255,255,70,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0};
static const lv_image_dsc_t img_d7={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=68,.h=84,.stride=68},.data_size=5712,.data=bit_d7};
static const uint8_t bit_d8[]={0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,6,26,42,50,55,52,47,34,17,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,52,108,158,199,234,255,255,255,255,255,255,255,255,255,248,219,182,138,86,25,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,7,83,166,240,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,213,134,44,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,26,137,237,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,202,91,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,15,140,247,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,217,82,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,76,232,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,181,25,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,138,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,234,63,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,6,171,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,250,85,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,169,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,252,78,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,129,255,255,255,255,255,255,255,255,255,255,255,255,255,255,253,198,140,94,59,36,21,14,18,26,47,76,115,168,232,255,255,255,255,255,255,255,255,255,255,255,255,255,255,245,46,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,61,253,255,255,255,255,255,255,255,255,255,255,255,255,218,109,21,0,0,0,0,0,0,0,0,0,0,0,0,0,2,58,156,248,255,255,255,255,255,255,255,255,255,255,255,255,214,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,211,255,255,255,255,255,255,255,255,255,255,255,239,101,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,27,160,255,255,255,255,255,255,255,255,255,255,255,255,126,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,90,255,255,255,255,255,255,255,255,255,255,255,200,27,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,74,239,255,255,255,255,255,255,255,255,255,255,243,17,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,200,255,255,255,255,255,255,255,255,255,255,193,10,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,45,236,255,255,255,255,255,255,255,255,255,255,115,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,34,255,255,255,255,255,255,255,255,255,255,229,20,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,65,254,255,255,255,255,255,255,255,255,255,208,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,106,255,255,255,255,255,255,255,255,255,255,87,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,152,255,255,255,255,255,255,255,255,255,255,24,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,162,255,255,255,255,255,255,255,255,255,223,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,31,253,255,255,255,255,255,255,255,255,255,78,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,202,255,255,255,255,255,255,255,255,255,140,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,195,255,255,255,255,255,255,255,255,255,121,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,229,255,255,255,255,255,255,255,255,255,83,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,135,255,255,255,255,255,255,255,255,255,149,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,242,255,255,255,255,255,255,255,255,255,48,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,102,255,255,255,255,255,255,255,255,255,162,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,245,255,255,255,255,255,255,255,255,255,37,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,90,255,255,255,255,255,255,255,255,255,165,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,234,255,255,255,255,255,255,255,255,255,46,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,98,255,255,255,255,255,255,255,255,255,154,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,210,255,255,255,255,255,255,255,255,255,75,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,129,255,255,255,255,255,255,255,255,255,130,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,171,255,255,255,255,255,255,255,255,255,129,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,184,255,255,255,255,255,255,255,255,255,90,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,118,255,255,255,255,255,255,255,255,255,212,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,20,249,255,255,255,255,255,255,255,255,255,38,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,48,255,255,255,255,255,255,255,255,255,255,70,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,130,255,255,255,255,255,255,255,255,255,224,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,214,255,255,255,255,255,255,255,255,255,216,9,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,43,247,255,255,255,255,255,255,255,255,255,134,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,102,255,255,255,255,255,255,255,255,255,255,171,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,23,220,255,255,255,255,255,255,255,255,255,250,27,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,6,220,255,255,255,255,255,255,255,255,255,255,175,12,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,43,220,255,255,255,255,255,255,255,255,255,255,146,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,67,255,255,255,255,255,255,255,255,255,255,255,221,69,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,9,121,248,255,255,255,255,255,255,255,255,255,255,226,14,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,131,255,255,255,255,255,255,255,255,255,255,255,255,192,83,7,0,0,0,0,0,0,0,0,0,0,0,0,0,0,27,122,230,255,255,255,255,255,255,255,255,255,255,255,249,58,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,162,255,255,255,255,255,255,255,255,255,255,255,255,255,243,178,122,78,45,22,8,2,5,13,32,59,96,146,207,255,255,255,255,255,255,255,255,255,255,255,255,255,253,85,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,152,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,247,81,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,105,246,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,216,47,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,37,186,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,247,133,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,151,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,241,65,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,5,103,222,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,254,175,48,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,67,217,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,254,158,19,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,6,147,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,233,67,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,17,194,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,252,231,210,200,194,198,204,220,241,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,253,108,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,15,206,255,255,255,255,255,255,255,255,255,255,255,255,255,255,208,138,82,37,4,0,0,0,0,0,0,0,0,17,55,105,165,237,255,255,255,255,255,255,255,255,255,255,255,255,255,255,118,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,188,255,255,255,255,255,255,255,255,255,255,255,255,238,133,35,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,72,176,254,255,255,255,255,255,255,255,255,255,255,255,255,89,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,130,255,255,255,255,255,255,255,255,255,255,255,251,133,14,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,46,191,255,255,255,255,255,255,255,255,255,255,255,246,39,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,42,252,255,255,255,255,255,255,255,255,255,255,220,48,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,109,251,255,255,255,255,255,255,255,255,255,255,196,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,177,255,255,255,255,255,255,255,255,255,255,210,22,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,72,248,255,255,255,255,255,255,255,255,255,255,82,0,0,0,0,0,0,0,0,0,0,0,0,0,39,255,255,255,255,255,255,255,255,255,255,230,26,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,86,255,255,255,255,255,255,255,255,255,255,204,0,0,0,0,0,0,0,0,0,0,0,0,0,134,255,255,255,255,255,255,255,255,255,255,76,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,160,255,255,255,255,255,255,255,255,255,255,45,0,0,0,0,0,0,0,0,0,0,0,0,213,255,255,255,255,255,255,255,255,255,193,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,25,248,255,255,255,255,255,255,255,255,255,126,0,0,0,0,0,0,0,0,0,0,0,21,255,255,255,255,255,255,255,255,255,255,86,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,169,255,255,255,255,255,255,255,255,255,191,0,0,0,0,0,0,0,0,0,0,0,66,255,255,255,255,255,255,255,255,255,253,14,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,92,255,255,255,255,255,255,255,255,255,239,0,0,0,0,0,0,0,0,0,0,0,99,255,255,255,255,255,255,255,255,255,215,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,41,255,255,255,255,255,255,255,255,255,255,17,0,0,0,0,0,0,0,0,0,0,121,255,255,255,255,255,255,255,255,255,186,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,11,255,255,255,255,255,255,255,255,255,255,40,0,0,0,0,0,0,0,0,0,0,130,255,255,255,255,255,255,255,255,255,178,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,255,255,255,255,255,255,255,255,255,255,49,0,0,0,0,0,0,0,0,0,0,126,255,255,255,255,255,255,255,255,255,186,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,10,255,255,255,255,255,255,255,255,255,255,46,0,0,0,0,0,0,0,0,0,0,113,255,255,255,255,255,255,255,255,255,213,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,39,255,255,255,255,255,255,255,255,255,255,33,0,0,0,0,0,0,0,0,0,0,88,255,255,255,255,255,255,255,255,255,251,12,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,89,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,50,255,255,255,255,255,255,255,255,255,255,79,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,163,255,255,255,255,255,255,255,255,255,226,0,0,0,0,0,0,0,0,0,0,0,7,248,255,255,255,255,255,255,255,255,255,180,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,19,245,255,255,255,255,255,255,255,255,255,174,0,0,0,0,0,0,0,0,0,0,0,0,187,255,255,255,255,255,255,255,255,255,255,60,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,143,255,255,255,255,255,255,255,255,255,255,107,0,0,0,0,0,0,0,0,0,0,0,0,104,255,255,255,255,255,255,255,255,255,255,217,13,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,64,253,255,255,255,255,255,255,255,255,255,253,26,0,0,0,0,0,0,0,0,0,0,0,0,17,243,255,255,255,255,255,255,255,255,255,255,184,7,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,43,236,255,255,255,255,255,255,255,255,255,255,178,0,0,0,0,0,0,0,0,0,0,0,0,0,0,142,255,255,255,255,255,255,255,255,255,255,255,190,19,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,64,237,255,255,255,255,255,255,255,255,255,255,255,62,0,0,0,0,0,0,0,0,0,0,0,0,0,0,19,239,255,255,255,255,255,255,255,255,255,255,255,229,80,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,10,139,253,255,255,255,255,255,255,255,255,255,255,255,178,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,95,255,255,255,255,255,255,255,255,255,255,255,255,255,191,70,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,114,231,255,255,255,255,255,255,255,255,255,255,255,255,242,30,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,162,255,255,255,255,255,255,255,255,255,255,255,255,255,255,222,140,68,13,0,0,0,0,0,0,0,0,0,0,0,0,35,96,173,246,255,255,255,255,255,255,255,255,255,255,255,255,255,255,82,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,9,194,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,253,220,182,156,134,124,118,121,128,144,166,199,239,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,122,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,15,195,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,128,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,10,169,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,249,99,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,108,246,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,215,51,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,34,178,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,244,124,7,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,60,185,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,239,137,21,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,41,140,229,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,253,192,100,11,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,54,124,188,241,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,218,160,95,21,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,37,76,112,141,165,182,196,202,207,205,199,190,174,153,127,95,58,15,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0};
static const lv_image_dsc_t img_d8={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=68,.h=84,.stride=68},.data_size=5712,.data=bit_d8};
static const uint8_t bit_d9[]={0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,8,29,45,52,54,49,38,19,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,19,84,142,190,232,255,255,255,255,255,255,255,255,249,218,178,130,74,13,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,15,104,194,253,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,250,190,103,16,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,27,146,243,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,246,152,35,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,11,135,247,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,251,149,17,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,60,223,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,233,78,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,118,253,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,146,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,148,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,188,13,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,148,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,200,15,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,118,255,255,255,255,255,255,255,255,255,255,255,255,255,255,232,163,106,64,35,19,14,18,32,55,87,132,192,250,255,255,255,255,255,255,255,255,255,255,255,255,255,192,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,62,253,255,255,255,255,255,255,255,255,255,255,255,255,179,69,2,0,0,0,0,0,0,0,0,0,0,0,0,16,100,212,255,255,255,255,255,255,255,255,255,255,255,255,162,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,10,224,255,255,255,255,255,255,255,255,255,255,255,206,54,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,90,231,255,255,255,255,255,255,255,255,255,255,255,104,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,132,255,255,255,255,255,255,255,255,255,255,255,142,5,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,17,173,255,255,255,255,255,255,255,255,255,255,245,35,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,20,244,255,255,255,255,255,255,255,255,255,255,113,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,137,255,255,255,255,255,255,255,255,255,255,187,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,124,255,255,255,255,255,255,255,255,255,255,138,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,148,255,255,255,255,255,255,255,255,255,255,77,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,223,255,255,255,255,255,255,255,255,255,202,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,198,255,255,255,255,255,255,255,255,255,212,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,50,255,255,255,255,255,255,255,255,255,255,56,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,44,252,255,255,255,255,255,255,255,255,255,80,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,118,255,255,255,255,255,255,255,255,255,191,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,165,255,255,255,255,255,255,255,255,255,192,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,176,255,255,255,255,255,255,255,255,255,98,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,61,255,255,255,255,255,255,255,255,255,255,39,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,220,255,255,255,255,255,255,255,255,255,30,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,238,255,255,255,255,255,255,255,255,255,132,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,251,255,255,255,255,255,255,255,255,238,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,184,255,255,255,255,255,255,255,255,255,217,0,0,0,0,0,0,0,0,0,0,0,0,0,0,19,255,255,255,255,255,255,255,255,255,208,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,150,255,255,255,255,255,255,255,255,255,255,40,0,0,0,0,0,0,0,0,0,0,0,0,0,30,255,255,255,255,255,255,255,255,255,195,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,134,255,255,255,255,255,255,255,255,255,255,108,0,0,0,0,0,0,0,0,0,0,0,0,0,34,255,255,255,255,255,255,255,255,255,196,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,139,255,255,255,255,255,255,255,255,255,255,174,0,0,0,0,0,0,0,0,0,0,0,0,0,28,255,255,255,255,255,255,255,255,255,212,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,161,255,255,255,255,255,255,255,255,255,255,228,0,0,0,0,0,0,0,0,0,0,0,0,0,10,255,255,255,255,255,255,255,255,255,243,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,203,255,255,255,255,255,255,255,255,255,255,255,25,0,0,0,0,0,0,0,0,0,0,0,0,0,240,255,255,255,255,255,255,255,255,255,40,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,252,255,255,255,255,255,255,255,255,255,255,255,68,0,0,0,0,0,0,0,0,0,0,0,0,0,201,255,255,255,255,255,255,255,255,255,111,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,100,255,255,255,255,255,255,255,255,255,255,255,255,108,0,0,0,0,0,0,0,0,0,0,0,0,0,151,255,255,255,255,255,255,255,255,255,207,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,211,255,255,255,255,255,255,255,255,255,255,255,255,144,0,0,0,0,0,0,0,0,0,0,0,0,0,87,255,255,255,255,255,255,255,255,255,255,76,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,99,255,255,255,255,255,255,255,255,255,255,255,255,255,171,0,0,0,0,0,0,0,0,0,0,0,0,0,16,250,255,255,255,255,255,255,255,255,255,221,12,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,34,241,255,255,255,255,255,255,255,255,255,255,255,255,255,198,0,0,0,0,0,0,0,0,0,0,0,0,0,0,172,255,255,255,255,255,255,255,255,255,255,171,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,18,212,255,255,255,255,255,255,255,255,255,255,255,255,255,255,218,0,0,0,0,0,0,0,0,0,0,0,0,0,0,63,255,255,255,255,255,255,255,255,255,255,255,159,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,24,208,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,234,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,189,255,255,255,255,255,255,255,255,255,255,255,191,25,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,68,229,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,249,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,44,251,255,255,255,255,255,255,255,255,255,255,255,240,112,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,33,164,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,254,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,123,255,255,255,255,255,255,255,255,255,255,255,255,255,232,136,48,1,0,0,0,0,0,0,0,0,0,0,9,78,173,252,255,255,255,255,255,255,255,255,255,243,255,255,255,255,255,255,255,255,255,255,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,183,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,235,182,140,111,92,84,83,94,116,149,195,248,255,255,255,255,255,255,255,255,255,255,255,248,96,255,255,255,255,255,255,255,255,255,255,8,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,15,205,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,91,42,255,255,255,255,255,255,255,255,255,255,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,19,202,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,254,105,0,42,255,255,255,255,255,255,255,255,255,254,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,12,173,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,247,86,0,0,46,255,255,255,255,255,255,255,255,255,245,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,108,246,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,212,46,0,0,0,56,255,255,255,255,255,255,255,255,255,230,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,31,172,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,244,125,6,0,0,0,0,70,255,255,255,255,255,255,255,255,255,211,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,49,168,251,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,236,133,20,0,0,0,0,0,0,90,255,255,255,255,255,255,255,255,255,187,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,23,111,193,251,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,236,166,83,7,0,0,0,0,0,0,0,0,116,255,255,255,255,255,255,255,255,255,159,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,12,67,118,160,192,214,233,240,243,237,226,206,177,141,98,45,2,0,0,0,0,0,0,0,0,0,0,0,149,255,255,255,255,255,255,255,255,255,126,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,188,255,255,255,255,255,255,255,255,255,87,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,234,255,255,255,255,255,255,255,255,255,42,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,33,255,255,255,255,255,255,255,255,255,246,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,97,255,255,255,255,255,255,255,255,255,193,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,171,255,255,255,255,255,255,255,255,255,129,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,10,244,255,255,255,255,255,255,255,255,255,60,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,94,255,255,255,255,255,255,255,255,255,235,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,200,255,255,255,255,255,255,255,255,255,155,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,67,255,255,255,255,255,255,255,255,255,255,62,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,203,255,255,255,255,255,255,255,255,255,215,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,106,255,255,255,255,255,255,255,255,255,255,106,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,41,245,255,255,255,255,255,255,255,255,255,231,9,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,17,216,255,255,255,255,255,255,255,255,255,255,109,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,14,199,255,255,255,255,255,255,255,255,255,255,216,5,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,21,202,255,255,255,255,255,255,255,255,255,255,255,68,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,52,225,255,255,255,255,255,255,255,255,255,255,255,155,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,29,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,7,128,250,255,255,255,255,255,255,255,255,255,255,255,219,12,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,15,240,174,44,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,95,223,255,255,255,255,255,255,255,255,255,255,255,255,245,46,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,124,255,255,255,187,91,16,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,42,130,228,255,255,255,255,255,255,255,255,255,255,255,255,255,253,80,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,12,237,255,255,255,255,255,252,202,150,103,68,35,15,1,0,0,0,10,34,66,106,159,221,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,101,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,117,255,255,255,255,255,255,255,255,255,255,255,255,255,254,248,246,251,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,253,100,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,9,231,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,244,79,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,111,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,215,44,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,6,227,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,253,144,10,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,68,254,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,194,50,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,53,183,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,195,72,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,44,148,235,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,237,151,50,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,64,133,195,246,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,251,203,139,67,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,40,82,116,146,169,186,199,206,208,203,193,178,156,128,94,53,9,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0};
static const lv_image_dsc_t img_d9={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=68,.h=84,.stride=68},.data_size=5712,.data=bit_d9};
static const uint8_t bit_d10[]={0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,64,120,141,128,78,7,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,67,216,255,255,255,255,255,230,86,0,0,0,0,0,0,0,0,0,0,0,0,0,0,99,253,255,255,255,255,255,255,255,255,120,0,0,0,0,0,0,0,0,0,0,0,0,57,252,255,255,255,255,255,255,255,255,255,255,71,0,0,0,0,0,0,0,0,0,0,0,192,255,255,255,255,255,255,255,255,255,255,255,206,0,0,0,0,0,0,0,0,0,0,23,255,255,255,255,255,255,255,255,255,255,255,255,255,35,0,0,0,0,0,0,0,0,0,67,255,255,255,255,255,255,255,255,255,255,255,255,255,79,0,0,0,0,0,0,0,0,0,77,255,255,255,255,255,255,255,255,255,255,255,255,255,89,0,0,0,0,0,0,0,0,0,59,255,255,255,255,255,255,255,255,255,255,255,255,255,71,0,0,0,0,0,0,0,0,0,12,249,255,255,255,255,255,255,255,255,255,255,255,253,21,0,0,0,0,0,0,0,0,0,0,164,255,255,255,255,255,255,255,255,255,255,255,182,0,0,0,0,0,0,0,0,0,0,0,31,239,255,255,255,255,255,255,255,255,255,247,42,0,0,0,0,0,0,0,0,0,0,0,0,60,240,255,255,255,255,255,255,255,248,76,0,0,0,0,0,0,0,0,0,0,0,0,0,0,33,174,254,255,255,255,255,193,46,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,24,81,101,88,35,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,17,68,89,76,26,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,30,166,251,255,255,255,255,185,43,0,0,0,0,0,0,0,0,0,0,0,0,0,0,60,238,255,255,255,255,255,255,255,247,76,0,0,0,0,0,0,0,0,0,0,0,0,33,240,255,255,255,255,255,255,255,255,255,247,44,0,0,0,0,0,0,0,0,0,0,0,169,255,255,255,255,255,255,255,255,255,255,255,185,0,0,0,0,0,0,0,0,0,0,14,250,255,255,255,255,255,255,255,255,255,255,255,254,23,0,0,0,0,0,0,0,0,0,60,255,255,255,255,255,255,255,255,255,255,255,255,255,72,0,0,0,0,0,0,0,0,0,77,255,255,255,255,255,255,255,255,255,255,255,255,255,89,0,0,0,0,0,0,0,0,0,65,255,255,255,255,255,255,255,255,255,255,255,255,255,77,0,0,0,0,0,0,0,0,0,21,254,255,255,255,255,255,255,255,255,255,255,255,255,32,0,0,0,0,0,0,0,0,0,0,188,255,255,255,255,255,255,255,255,255,255,255,203,0,0,0,0,0,0,0,0,0,0,0,54,252,255,255,255,255,255,255,255,255,255,255,68,0,0,0,0,0,0,0,0,0,0,0,0,98,254,255,255,255,255,255,255,255,255,120,0,0,0,0,0,0,0};
static const lv_image_dsc_t img_d10={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=24,.h=84,.stride=24},.data_size=2016,.data=bit_d10};
static const uint8_t bit_d11[]={0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,11,60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,15,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,48,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,64,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,48,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,64,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,48,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,64,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,48,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,64,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,48,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,64,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,48,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,64,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,48,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,64,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,48,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,64,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,11,60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,15,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0};
static const lv_image_dsc_t img_d11={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=68,.h=84,.stride=68},.data_size=5712,.data=bit_d11};

static lv_obj_t *digit[5],*sym[7],*rightcol[7],*leftcol[7],*headsym;
static const uint8_t bit_prevsong[]={0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,4,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,2,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,51,101,8,0,1,0,0,0,0,0,0,0,0,0,3,0,0,1,0,0,0,0,0,0,0,0,0,0,0,1,1,9,224,255,112,0,4,0,0,0,0,0,0,0,2,1,0,51,142,3,0,0,0,0,0,0,0,0,0,0,0,1,0,18,236,251,139,0,4,0,0,0,0,0,0,4,0,0,113,249,214,0,1,0,0,0,0,0,0,0,0,0,0,1,0,17,233,255,134,0,4,0,0,0,0,2,2,0,44,190,255,255,196,0,1,0,0,0,0,0,0,0,0,0,0,1,0,17,234,255,135,0,4,0,0,0,4,0,0,115,245,255,248,254,200,0,1,0,0,0,0,0,0,0,0,0,0,1,0,17,234,255,135,0,4,0,2,1,0,44,190,255,255,252,252,255,200,0,1,0,0,0,0,0,0,0,0,0,0,1,0,17,234,255,135,0,4,4,0,0,115,244,255,251,254,255,252,255,200,0,1,0,0,0,0,0,0,0,0,0,0,1,0,17,234,255,135,2,5,0,44,190,255,255,252,255,255,255,252,255,200,0,1,0,0,0,0,0,0,0,0,0,0,1,0,17,234,255,137,0,0,115,245,255,251,254,255,255,255,255,252,255,200,0,1,0,0,0,0,0,0,0,0,0,0,1,0,17,234,255,129,43,200,255,255,252,255,255,255,255,255,255,252,255,200,0,1,0,0,0,0,0,0,0,0,0,0,1,0,17,234,255,127,56,229,255,253,253,255,255,255,255,255,255,252,255,200,0,1,0,0,0,0,0,0,0,0,0,0,1,0,17,234,255,137,0,13,146,255,255,251,255,255,255,255,255,252,255,200,0,1,0,0,0,0,0,0,0,0,0,0,1,0,17,234,255,135,2,2,0,70,215,255,253,253,255,255,255,252,255,200,0,1,0,0,0,0,0,0,0,0,0,0,1,0,17,234,255,135,0,5,3,0,14,146,255,255,251,255,255,252,255,200,0,1,0,0,0,0,0,0,0,0,0,0,1,0,17,234,255,135,0,4,0,3,0,0,70,216,255,253,253,252,255,200,0,1,0,0,0,0,0,0,0,0,0,0,1,0,17,234,255,135,0,4,0,0,1,4,0,13,146,255,255,248,255,200,0,1,0,0,0,0,0,0,0,0,0,0,1,0,17,233,255,134,0,4,0,0,0,0,3,0,0,70,215,255,254,197,0,1,0,0,0,0,0,0,0,0,0,0,1,0,18,234,251,137,0,4,0,0,0,0,0,1,3,0,14,144,255,209,0,1,0,0,0,0,0,0,0,0,0,0,1,1,11,234,255,123,0,4,0,0,0,0,0,0,0,3,0,0,78,165,3,1,0,0,0,0,0,0,0,0,0,0,0,2,0,76,135,18,0,1,0,0,0,0,0,0,0,0,1,3,0,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,4,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0};
static const lv_image_dsc_t img_prevsong={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=32,.h=32,.stride=32},.data_size=1024,.data=bit_prevsong};
static const uint8_t bit_toggle[]={0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,2,0,0,0,0,2,1,0,0,0,0,0,0,0,0,0,0,3,0,0,0,0,0,0,0,0,0,0,0,0,1,0,0,1,0,0,1,0,0,0,0,0,0,0,0,0,0,2,8,0,3,1,0,0,0,0,0,0,0,0,0,1,0,30,30,0,1,0,0,41,13,0,1,0,0,0,0,0,1,2,180,90,0,0,2,0,0,0,0,0,0,0,2,1,33,240,240,33,1,0,83,254,191,5,2,0,0,0,0,0,1,0,207,255,141,6,0,4,0,0,0,0,0,0,3,0,73,255,255,73,0,0,141,255,240,18,0,1,0,0,0,0,1,0,198,254,255,200,45,0,3,1,0,0,0,0,3,0,68,254,254,68,0,0,134,254,232,17,0,1,0,0,0,0,1,0,200,255,248,255,242,101,0,0,3,0,0,0,3,0,69,255,255,69,0,0,135,255,234,17,0,1,0,0,0,0,1,0,200,255,252,252,255,255,163,17,0,4,0,0,3,0,69,255,255,69,0,0,135,255,234,17,0,1,0,0,0,0,1,0,200,255,252,255,254,251,255,216,63,0,2,2,3,0,69,255,255,69,0,0,135,255,234,17,0,1,0,0,0,0,1,0,200,255,252,255,255,255,251,255,253,121,0,0,7,0,69,255,255,69,0,0,135,255,234,17,0,1,0,0,0,0,1,0,200,255,252,255,255,255,255,253,254,255,182,30,0,0,69,255,255,69,0,0,135,255,234,17,0,1,0,0,0,0,1,0,200,255,252,255,255,255,255,255,254,251,255,234,95,0,71,255,255,69,0,0,135,255,234,17,0,1,0,0,0,0,1,0,200,255,252,255,255,255,255,255,255,251,255,253,120,0,71,255,255,69,0,0,135,255,234,17,0,1,0,0,0,0,1,0,200,255,252,255,255,255,255,254,252,255,208,52,0,0,69,255,255,69,0,0,135,255,234,17,0,1,0,0,0,0,1,0,200,255,252,255,255,255,252,255,255,152,11,0,7,0,69,255,255,69,0,0,135,255,234,17,0,1,0,0,0,0,1,0,200,255,252,255,255,251,255,236,91,0,0,3,3,0,69,255,255,69,0,0,135,255,234,17,0,1,0,0,0,0,1,0,200,255,252,253,254,255,191,37,0,3,1,0,3,0,69,255,255,69,0,0,135,255,234,17,0,1,0,0,0,0,1,0,200,255,248,255,255,132,1,0,4,0,0,0,3,0,69,255,255,69,0,0,135,255,234,17,0,1,0,0,0,0,1,0,199,253,255,224,70,0,2,2,0,0,0,0,3,0,68,254,254,68,0,0,134,255,233,17,0,1,0,0,0,0,1,0,202,255,171,21,0,4,0,0,0,0,0,0,3,0,73,255,255,73,0,0,141,253,238,18,0,1,0,0,0,0,1,2,197,120,0,0,3,0,0,0,0,0,0,0,2,0,42,255,255,42,1,0,98,255,210,7,1,0,0,0,0,0,0,3,24,0,2,1,0,0,0,0,0,0,0,0,0,1,0,54,54,0,1,0,0,70,30,0,1,0,0,0,0,0,0,0,0,3,0,0,0,0,0,0,0,0,0,0,0,0,1,0,0,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,3,0,0,0,0,3,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0};
static const lv_image_dsc_t img_toggle={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=32,.h=32,.stride=32},.data_size=1024,.data=bit_toggle};
static const uint8_t bit_nextsong[]={0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,4,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,0,3,0,0,0,0,0,0,0,0,0,1,0,8,101,51,0,2,0,0,0,0,0,0,0,0,0,0,0,0,3,142,51,0,1,2,0,0,0,0,0,0,0,4,0,112,255,224,9,1,1,0,0,0,0,0,0,0,0,0,0,1,0,214,249,113,0,0,4,0,0,0,0,0,0,4,0,139,251,236,18,0,1,0,0,0,0,0,0,0,0,0,0,1,0,196,255,255,190,44,0,2,2,0,0,0,0,4,0,134,255,233,17,0,1,0,0,0,0,0,0,0,0,0,0,1,0,200,254,248,255,245,115,0,0,4,0,0,0,4,0,135,255,234,17,0,1,0,0,0,0,0,0,0,0,0,0,1,0,200,255,252,252,255,255,190,44,0,1,2,0,4,0,135,255,234,17,0,1,0,0,0,0,0,0,0,0,0,0,1,0,200,255,252,255,254,251,255,244,115,0,0,4,4,0,135,255,234,17,0,1,0,0,0,0,0,0,0,0,0,0,1,0,200,255,252,255,255,255,252,255,255,190,44,0,5,2,135,255,234,17,0,1,0,0,0,0,0,0,0,0,0,0,1,0,200,255,252,255,255,255,255,254,251,255,245,115,0,0,137,255,234,17,0,1,0,0,0,0,0,0,0,0,0,0,1,0,200,255,252,255,255,255,255,255,255,252,255,255,200,43,129,255,234,17,0,1,0,0,0,0,0,0,0,0,0,0,1,0,200,255,252,255,255,255,255,255,255,253,253,255,229,56,127,255,234,17,0,1,0,0,0,0,0,0,0,0,0,0,1,0,200,255,252,255,255,255,255,255,251,255,255,146,13,0,137,255,234,17,0,1,0,0,0,0,0,0,0,0,0,0,1,0,200,255,252,255,255,255,253,253,255,215,70,0,2,2,135,255,234,17,0,1,0,0,0,0,0,0,0,0,0,0,1,0,200,255,252,255,255,251,255,255,146,14,0,3,5,0,135,255,234,17,0,1,0,0,0,0,0,0,0,0,0,0,1,0,200,255,252,253,253,255,216,70,0,0,3,0,4,0,135,255,234,17,0,1,0,0,0,0,0,0,0,0,0,0,1,0,200,255,248,255,255,146,13,0,4,1,0,0,4,0,135,255,234,17,0,1,0,0,0,0,0,0,0,0,0,0,1,0,197,254,255,215,70,0,0,3,0,0,0,0,4,0,134,255,233,17,0,1,0,0,0,0,0,0,0,0,0,0,1,0,209,255,144,14,0,3,1,0,0,0,0,0,4,0,137,251,234,18,0,1,0,0,0,0,0,0,0,0,0,0,1,3,165,78,0,0,3,0,0,0,0,0,0,0,4,0,123,255,234,11,1,1,0,0,0,0,0,0,0,0,0,0,0,2,0,0,3,1,0,0,0,0,0,0,0,0,1,0,18,135,76,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,4,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0};
static const lv_image_dsc_t img_nextsong={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=32,.h=32,.stride=32},.data_size=1024,.data=bit_nextsong};
static const uint8_t bit_locate[]={0,0,0,0,0,0,0,0,0,0,1,3,4,4,4,4,4,4,4,4,4,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,0,0,0,0,0,0,0,0,0,0,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,7,69,85,85,86,86,86,86,85,85,75,15,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,43,210,255,255,255,255,255,255,255,255,255,255,224,64,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,1,1,10,216,255,255,255,255,255,255,255,255,255,255,255,255,238,25,1,2,0,0,0,0,0,0,0,0,0,0,0,0,4,0,70,255,253,146,55,57,55,55,55,55,57,55,122,251,255,103,0,4,0,0,0,0,0,0,0,0,0,0,0,0,4,0,88,254,255,44,0,0,0,0,0,0,0,0,16,243,254,121,0,4,0,0,0,0,0,0,0,0,0,0,0,0,4,0,84,255,255,57,3,6,3,3,3,3,5,3,31,243,255,117,0,4,0,0,0,0,0,0,0,0,0,0,1,0,4,0,85,255,255,55,0,3,0,0,0,0,2,0,28,243,255,118,0,4,0,1,0,0,0,0,0,0,0,1,0,3,4,0,85,255,255,55,0,3,0,0,0,0,2,0,28,243,255,118,0,4,3,0,1,0,0,0,0,0,0,0,5,0,2,0,85,255,255,55,0,3,0,0,0,0,2,0,28,243,255,118,0,4,0,8,0,0,0,0,0,2,0,31,213,103,8,0,85,255,255,55,0,3,0,0,0,0,2,0,28,243,255,118,0,4,91,217,56,0,3,0,0,3,0,143,255,236,17,0,86,255,255,55,0,3,0,0,0,0,2,0,28,243,255,119,0,5,210,255,175,0,2,0,1,0,9,222,253,113,0,0,85,255,255,55,0,3,0,0,0,0,2,0,28,243,255,118,0,0,80,254,243,27,0,2,3,0,49,254,250,37,0,0,85,255,255,55,0,3,0,0,0,0,2,0,28,243,255,118,0,1,14,233,255,80,0,4,4,0,82,255,227,11,1,0,85,255,255,55,0,3,0,0,0,0,2,0,28,243,255,118,0,5,1,200,254,115,0,5,4,0,84,255,224,9,1,0,85,255,255,55,0,3,0,0,0,0,2,0,28,243,255,118,0,6,1,197,255,117,0,5,3,0,55,255,248,31,0,0,85,255,255,55,0,3,0,0,0,0,2,0,28,243,255,118,0,2,10,228,255,86,0,4,1,0,13,229,254,97,0,0,85,255,255,55,0,3,0,0,0,0,2,0,28,243,255,118,0,0,66,254,247,34,0,2,0,3,0,157,255,228,14,0,86,255,255,55,0,3,0,0,0,0,2,0,28,243,255,118,0,4,200,255,188,0,2,0,0,2,0,43,235,134,11,0,85,255,255,55,0,3,0,0,0,0,2,0,28,243,255,118,0,5,119,239,71,0,3,0,0,0,0,0,23,0,2,0,85,255,255,55,0,3,0,0,0,0,2,0,28,243,255,118,0,4,0,27,0,0,0,0,0,0,0,1,0,3,4,0,85,255,255,55,0,5,1,0,0,1,4,0,28,243,255,118,0,4,3,0,0,0,0,0,0,0,0,0,1,0,4,0,85,255,255,55,0,0,0,0,0,0,0,0,28,243,255,118,0,4,0,2,0,0,0,0,0,0,0,0,0,0,4,0,84,255,255,59,2,51,195,211,210,202,72,2,33,243,255,117,0,4,0,0,0,0,0,0,0,0,0,0,0,0,4,0,87,254,255,49,0,127,255,255,255,255,164,0,22,243,254,120,0,4,0,0,0,0,0,0,0,0,0,0,0,0,4,0,76,255,254,123,28,55,176,195,194,184,69,28,97,250,255,110,0,4,0,0,0,0,0,0,0,0,0,0,0,0,1,1,16,231,255,255,243,238,227,228,228,227,236,243,255,255,249,35,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,64,232,255,255,255,255,255,255,255,255,255,255,243,89,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,24,101,118,118,119,119,119,119,118,118,107,36,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,0,0,0,0,0,0,0,0,0,0,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,4,4,5,5,5,5,5,5,5,4,2,0,0,0,0,0,0,0,0,0,0};
static const lv_image_dsc_t img_locate={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=32,.h=32,.stride=32},.data_size=1024,.data=bit_locate};
static const lv_image_dsc_t *faces[]={&img_clock,&img_cloud,&img_bell,&img_cal,&img_next,&img_back,&img_prevsong,&img_toggle,&img_nextsong,&img_locate};
static const lv_image_dsc_t *nums[]={&img_d0,&img_d1,&img_d2,&img_d3,&img_d4,&img_d5,&img_d6,&img_d7,&img_d8,&img_d9,&img_d10,&img_d11};
static const lv_image_dsc_t *sky(int c){
 return c==0?&img_sun:c<3?&img_partly:c==3?&img_cloud:c<50?&img_mist:c>=95?&img_storm:((c>=71&&c<=77)||c==85||c==86)?&img_snow:&img_rain;
}
static void ink(lv_obj_t *o,uint32_t color){
 lv_obj_set_style_image_recolor(o,lv_color_hex(color),0);
 lv_obj_set_style_image_recolor_opa(o,255,0);
}
static lv_obj_t *glyph(lv_obj_t *parent,const lv_image_dsc_t *src,uint32_t color){
 lv_obj_t *o=lv_image_create(parent);lv_image_set_src(o,src);
 lv_obj_remove_flag(o,LV_OBJ_FLAG_CLICKABLE);ink(o,color);lv_obj_center(o);return o;
}
static TaskHandle_t wxjob;
static void pk_weather(void *arg){
 for(;;){
 ulTaskNotifyTake(pdTRUE,portMAX_DELAY);
 int la,lo;
 xSemaphoreTake(pklock,portMAX_DELAY);la=pk->lat;lo=pk->lon;xSemaphoreGive(pklock);
 char url[300];
 snprintf(url,sizeof(url),"https://api.open-meteo.com/v1/forecast?latitude=%.2f&longitude=%.2f&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max&timezone=auto&forecast_days=7",la/100.,lo/100.);
 esp_http_client_config_t cfg={.url=url,.crt_bundle_attach=esp_crt_bundle_attach,.timeout_ms=7000,.buffer_size=2048,.disable_auto_redirect=true};
 esp_http_client_handle_t h=esp_http_client_init(&cfg);
 int status=-1,used=0;
 char *data=calloc(1,4096);forecast_day days[7];bool ok=false;
 if(data&&h&&esp_http_client_open(h,0)==ESP_OK){
    esp_http_client_fetch_headers(h);status=esp_http_client_get_status_code(h);
    while(status==200 && used<4095){
      int r=esp_http_client_read(h,data+used,4095-used);if(r<=0)break;used+=r;
      if(esp_http_client_is_complete_data_received(h))break;
    }
 }
 if(h)esp_http_client_cleanup(h);
 if(status==200 && used){
    cJSON *json=cJSON_Parse(data),*daily=cJSON_GetObjectItem(json,"daily");
    const char *names[]={"time","temperature_2m_min","temperature_2m_max","precipitation_probability_max","weather_code"};
    ok=daily!=NULL;
    for(int i=0;i<7 && ok;i++){
       cJSON *v[5];
       for(int j=0;j<5;j++){
         v[j]=cJSON_GetArrayItem(cJSON_GetObjectItem(daily,names[j]),i);
         if(!j?!cJSON_IsString(v[j]):!cJSON_IsNumber(v[j]))ok=false;
       }
       if(!ok)break;
       if(v[1]->valuedouble < -99||v[2]->valuedouble>99||v[1]->valuedouble>v[2]->valuedouble||v[3]->valueint<0||v[3]->valueint>100){ok=false;break;}
       const char *dt=v[0]->valuestring;if(strlen(dt)!=10){ok=false;break;}
       int wd=weekday_of(atoi(dt),atoi(dt+5),atoi(dt+8));if(wd<0){ok=false;break;}
       days[i]=(forecast_day){atoi(dt+8),atoi(dt+5),(int)round(v[1]->valuedouble),(int)round(v[2]->valuedouble),v[3]->valueint,v[4]->valueint,wd};
    }
    cJSON_Delete(json);if(!ok)status=-2;
 }
 free(data);xSemaphoreTake(pklock,portMAX_DELAY);
 if(la==pk->lat&&lo==pk->lon){
   pk->wx=status;
   if(ok){memcpy(pk->days,days,sizeof(days));pk->updated=pktime();}
   nextFetch=pktime()+(ok?3600:300);
 }
 xSemaphoreGive(pklock);fetching=false;
 }
}
static void set_place(int la,int lo,bool mobile){
 if(pk->lat!=la||pk->lon!=lo){
   pk->lat=la;pk->lon=lo;pk->updated=0;pk->wx=0;nextFetch=0;
 }
 pk->mobile=mobile;pk->place=pktime();
 pk->district[0]=0;
}
// Accept the old coordinate-only frame. Reject malformed names as a unit.
static void place_label(const char *name){
 size_t n=strlen(name);
 if(!n||n>=sizeof(pk->district))return;
 const unsigned char *p=(const unsigned char*)name;
 while(*p){
    unsigned c=*p++;
    if(c<128){
       if(c<32||c==127||c==','||c=='#')return;
       continue;
    }
    if(c<0xc2||c>0xef)return;
    if((c==0xe0&&*p<0xa0)||(c==0xed&&*p>=0xa0))return;
    int rest=c<0xe0?1:2;
    while(rest--)if((*p++&0xc0)!=0x80)return;
 }
 memcpy(pk->district,name,n+1);
}
// Only the SDK's authenticated, bonded BLE write path or the wired console reaches here.
void pocket_in(const char *v){
 if(!pk||!pklock||!v[0])return;
 xSemaphoreTake(pklock,portMAX_DELAY);
 int a=0,b=0;long long ts=0;
 if(*v=='K' && v[1]>='0' && v[1]<='9' && !v[2])remote_ack=v[1]-'0'+1;
 else if(*v=='L' &&sscanf(v+1,"%d,%d",&a,&b)==2&&a>=-9000&&a<=9000&&b>=-18000&&b<=18000){
    set_place(a,b,true);
    const char *comma=strchr(v+1,',');
    const char *label=comma?strchr(comma+1,','):NULL;
    if(label)place_label(label+1);
 }
 else if(*v=='D')set_place(2517,12144,false);
 else if(*v=='T'&&sscanf(v+1,"%lld,%d",&ts,&b)==2&&ts>1600000000LL&&ts<4102444800LL&&b>=-720&&b<=840){
    pk->clocked=true;pk->nowsec=ts;pk->clockOffset=b;pk->stamped=pktime();
 }else if(*v=='C'){
    memset(pk->event,0,sizeof(pk->event));pk->items=0;pk->date=atoi(v+1);pk->calendar=pktime();
 }else if(*v=='E'&&pk->items<6&&strlen(v+1)<188){
    strlcpy(pk->event[pk->items++],v+1,188);
 }else if(!strcmp(v,"R15")||!strcmp(v,"R30")||!strcmp(v,"R60")){
    pk->retention=60*atoi(v+1);expire_notes(pktime());
 }else if(!strcmp(v,"Xn")){
    clear_notes();
 }else if(*v=='N'&&strlen(v+1)<188&&v[1]){
    expire_notes(pktime());
    memmove(pk->notetime+1,pk->notetime,5*sizeof(int64_t));
    memmove(&pk->note[1],&pk->note[0],5*188);strlcpy(pk->note[0],v+1,188);
    if(pk->notes<6)pk->notes++;
    pk->serial++;pk->unread=((pk->unread<<1)|1u)&63u;pk->notetime[0]=pktime();
 }else if(*v=='X'){
    clear_notes();
    memset(pk->event,0,sizeof(pk->event));pk->items=0;pk->calendar=0;
    pk->clocked=false;set_place(2517,12144,false);
 }
 xSemaphoreGive(pklock);
}
extern bool pocket_eco(void);
extern int pocket_timeout(void);
extern int pocket_level(void);
void pocket_report(void){
 if(!pk||!pklock){printf("@desk init=0\n");return;}
 xSemaphoreTake(pklock,portMAX_DELAY);
 expire_notes(pktime());
 muse_ble_status_t bs;muse_ble_status(&bs);
 printf("@desk radio=%d secure=%d weather=%d days=%d mobile=%d events=%d notes=%d ble=%d page=%d firstwd=%d eco=%d level=%d idle=%d asleep=%d usb=%d unread=%d dock=%d key=%d taps=%u named=%d\n",bs.state,bs.secure,pk->wx,pk->updated?7:0,pk->mobile,pk->items,pk->notes,muse_settings_ble_on(),panel?tab+1:0,pk->updated?pk->days[0].wd:7,pocket_eco(),pocket_level(),pocket_timeout(),muse_state_asleep(),muse_state_power().usb,unread_count(pk->unread),(int)dock,(int)keyLight,pocket_reactions(),!pk->mobile||pk->district[0]!=0);
 xSemaphoreGive(pklock);fflush(stdout);
}
void force_weather(void){if(pk&&xSemaphoreTake(pklock,pdMS_TO_TICKS(100))){nextFetch=0;xSemaphoreGive(pklock);}}
void pocket_debug(int page){request_page=page;}
static lv_obj_t *pklab(lv_obj_t *parent,int w,int y,uint32_t color){
 lv_obj_t *l=lv_label_create(parent);lv_label_set_text(l,"");
 lv_obj_set_style_text_font(l,&pkfont,0);lv_obj_set_style_text_color(l,lv_color_hex(color),0);
 lv_obj_set_width(l,w);lv_obj_set_style_text_align(l,LV_TEXT_ALIGN_CENTER,0);
 lv_label_set_long_mode(l,LV_LABEL_LONG_MODE_DOTS);lv_obj_set_height(l,32);
 lv_obj_align(l,LV_ALIGN_TOP_MID,0,y);lv_obj_remove_flag(l,LV_OBJ_FLAG_CLICKABLE);return l;
}
static const uint8_t bit_market[]={0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,1,1,1,1,1,1,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,1,0,0,0,0,0,0,0,0,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,0,0,0,0,0,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,1,33,189,211,210,212,212,212,214,215,213,212,89,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,83,255,255,255,255,255,255,255,255,255,255,193,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,5,99,126,124,125,129,116,183,251,247,253,184,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,45,224,255,255,255,186,0,0,0,0,0,0,0,0,0,0,0,3,4,1,0,0,0,0,0,4,4,9,0,68,246,255,197,178,255,183,0,0,0,0,0,0,0,0,0,0,2,0,0,0,1,0,0,0,0,0,4,0,64,242,255,214,16,146,255,182,0,0,0,0,0,0,0,0,0,4,0,75,145,14,0,2,0,0,0,4,0,64,242,255,211,27,0,160,255,182,0,0,0,0,0,0,0,0,4,0,64,244,255,191,11,0,2,0,4,0,64,242,255,211,24,0,1,156,255,182,0,0,0,0,0,0,0,4,0,64,243,255,255,255,190,10,0,6,0,64,242,255,211,24,0,7,0,155,255,181,0,0,0,0,0,0,4,0,64,242,255,202,108,253,255,190,13,0,65,242,255,211,24,0,3,4,0,162,254,188,0,0,0,0,0,4,0,64,242,255,211,27,0,90,252,255,182,79,244,255,211,24,0,3,0,4,0,116,255,145,0,0,0,0,4,0,64,242,255,211,24,0,7,0,88,252,255,255,255,211,24,0,3,0,0,0,0,1,53,7,0,0,0,4,0,64,242,255,211,24,0,3,0,5,0,88,253,255,212,25,0,3,0,0,0,0,0,0,0,0,0,0,4,0,64,242,255,211,24,0,3,0,0,0,4,0,93,173,29,0,3,0,0,0,0,0,0,0,3,1,0,2,0,64,242,255,211,24,0,3,0,0,0,0,0,2,0,0,0,1,0,0,0,0,0,0,0,0,0,0,0,1,70,241,255,211,24,0,3,0,0,0,0,0,0,0,3,3,1,0,0,0,0,0,0,0,0,0,0,0,0,0,147,255,212,25,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,19,112,30,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,4,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0};
static const lv_image_dsc_t img_market={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=30,.h=30,.stride=30},.data_size=900,.data=bit_market};
static const uint8_t bit_memo[]={0,0,0,0,0,0,0,0,0,0,0,3,0,0,0,0,0,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,28,119,175,178,128,40,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,78,235,255,255,255,255,246,102,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,1,43,249,255,243,173,166,236,255,255,66,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,165,255,232,52,0,0,35,217,254,195,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,9,224,254,129,0,7,7,0,96,255,243,27,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,18,235,255,92,2,4,3,2,62,255,253,41,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,17,234,255,96,0,4,3,0,66,255,252,39,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,17,234,255,95,0,4,3,0,65,255,252,39,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,17,234,255,95,0,4,3,0,65,255,252,39,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,17,234,255,95,0,4,3,0,65,255,252,39,0,2,0,0,0,0,0,0,0,0,0,0,0,0,3,3,2,0,17,234,255,95,0,4,3,0,65,255,252,39,0,2,3,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,17,234,255,96,0,4,3,0,66,255,252,39,0,0,0,0,0,0,0,0,0,0,0,0,0,5,61,66,17,0,19,235,255,92,2,4,3,1,63,255,253,41,0,11,66,66,11,0,1,0,0,0,0,1,0,15,243,255,74,0,14,228,254,118,0,8,8,0,86,255,246,33,0,47,255,255,38,0,2,0,0,0,0,1,0,0,205,253,108,1,0,176,255,222,30,0,0,16,203,253,205,3,1,79,253,229,12,0,1,0,0,0,0,0,4,0,158,254,181,0,1,58,255,255,228,143,136,217,255,255,84,0,0,151,254,187,0,2,0,0,0,0,0,0,3,0,75,255,250,49,0,0,102,249,255,255,255,255,255,128,0,1,26,239,255,106,0,4,0,0,0,0,0,0,0,2,2,203,255,197,2,3,0,51,152,205,208,161,65,0,5,0,172,255,226,12,1,1,0,0,0,0,0,0,0,3,0,58,255,255,166,6,0,0,0,2,3,0,0,0,0,142,255,255,84,0,3,0,0,0,0,0,0,0,0,0,3,0,109,255,255,200,68,0,0,0,0,0,0,55,183,255,255,137,0,3,0,0,0,0,0,0,0,0,0,0,0,4,0,107,248,255,255,197,137,101,98,132,189,253,255,255,131,0,3,1,0,0,0,0,0,0,0,0,0,0,0,0,3,0,54,184,255,255,255,255,255,255,255,255,197,71,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,0,61,132,190,250,251,199,140,71,0,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,4,0,0,32,252,255,59,0,0,3,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,27,252,255,54,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,66,155,155,171,251,252,181,155,157,83,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,2,0,225,255,255,255,255,255,255,255,255,253,10,0,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,89,180,180,183,186,186,183,180,182,108,1,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0};
static const lv_image_dsc_t img_memo={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=30,.h=30,.stride=30},.data_size=900,.data=bit_memo};
static const uint8_t bit_playmemo[]={0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,33,3,0,4,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,137,197,41,0,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,125,255,243,120,5,0,4,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,127,253,252,255,201,57,0,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,127,255,250,251,255,254,137,11,0,3,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,127,255,251,255,253,254,255,215,73,0,0,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,127,255,251,255,255,255,251,255,255,157,22,0,2,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,127,255,251,255,255,255,255,253,253,255,229,91,0,0,4,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,127,255,251,255,255,255,255,255,255,251,255,255,176,34,0,1,2,0,0,0,0,0,0,0,0,0,0,0,4,0,127,255,251,255,255,255,255,255,255,255,254,252,255,240,108,0,0,4,0,0,0,0,0,0,0,0,0,0,4,0,127,255,251,255,255,255,255,255,255,255,255,255,252,255,255,191,47,0,0,0,0,0,0,0,0,0,0,0,4,0,127,255,251,255,255,255,255,255,255,255,255,255,255,254,252,255,248,141,14,2,1,0,0,0,0,0,0,0,4,0,127,255,251,255,255,255,255,255,255,255,255,255,255,255,251,255,255,170,18,2,1,0,0,0,0,0,0,0,4,0,127,255,251,255,255,255,255,255,255,255,255,255,253,254,255,215,72,0,0,0,0,0,0,0,0,0,0,0,4,0,127,255,251,255,255,255,255,255,255,255,254,251,255,254,137,11,0,3,1,0,0,0,0,0,0,0,0,0,4,0,127,255,251,255,255,255,255,255,255,252,255,255,201,57,0,0,3,0,0,0,0,0,0,0,0,0,0,0,4,0,127,255,251,255,255,255,255,254,252,255,246,120,5,0,4,1,0,0,0,0,0,0,0,0,0,0,0,0,4,0,127,255,251,255,255,255,252,255,255,184,43,0,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,127,255,251,255,253,252,255,235,101,0,0,4,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,127,255,251,251,255,255,166,29,0,2,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,127,253,249,255,223,84,0,0,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,124,255,255,150,20,0,3,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,139,220,65,0,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,49,17,0,4,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0};
static const lv_image_dsc_t img_playmemo={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=30,.h=30,.stride=30},.data_size=900,.data=bit_playmemo};
static const uint8_t bit_trashmemo[]={0,0,0,0,0,0,0,0,0,0,2,4,4,4,4,4,4,4,4,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,25,93,94,95,95,95,95,94,95,36,0,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,2,0,205,255,255,255,255,255,255,255,255,233,8,1,1,0,0,0,0,0,0,0,0,0,1,4,4,4,4,4,6,4,145,236,235,238,238,238,238,236,238,170,8,5,4,4,4,4,4,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,1,13,130,156,157,159,158,156,156,157,152,152,152,152,152,152,152,152,157,156,156,158,159,158,156,139,22,1,1,4,0,87,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,121,0,5,1,1,23,161,185,231,251,226,185,186,185,185,185,185,185,185,185,185,185,185,186,185,218,251,239,184,169,36,0,2,0,0,0,0,0,184,255,151,0,0,0,0,0,0,0,0,0,0,0,0,0,0,118,255,212,0,0,0,0,0,0,0,1,6,2,171,255,179,2,4,2,0,0,0,2,2,0,0,0,2,6,2,149,255,198,2,4,2,0,0,0,0,0,4,0,156,255,187,0,4,0,34,144,51,0,0,34,144,51,0,6,0,158,255,185,0,2,0,0,0,0,0,0,4,0,137,255,207,0,4,0,151,255,183,0,0,151,255,183,0,5,0,180,255,167,0,3,0,0,0,0,0,0,4,0,124,255,215,1,3,0,157,251,185,0,0,157,251,185,0,4,0,188,255,155,0,4,0,0,0,0,0,0,4,0,103,255,232,15,0,0,155,255,184,0,0,155,255,184,0,2,0,209,255,134,0,4,0,0,0,0,0,0,4,0,93,255,237,21,0,0,156,255,185,0,0,156,255,185,0,2,4,216,255,123,0,4,0,0,0,0,0,0,3,0,70,255,252,37,0,0,156,255,185,0,0,156,255,185,0,0,16,233,255,101,0,4,0,0,0,0,0,0,3,0,62,255,253,46,0,0,156,255,185,0,0,156,255,185,0,0,23,239,255,92,0,4,0,0,0,0,0,0,2,0,42,253,255,64,0,0,156,255,185,0,0,156,255,185,0,0,38,252,255,68,0,3,0,0,0,0,0,0,2,0,35,249,255,77,0,0,155,255,184,0,0,155,255,184,0,0,49,253,254,60,0,3,0,0,0,0,0,0,1,0,18,235,255,95,0,0,159,251,187,0,0,159,251,187,0,0,65,255,253,40,0,2,0,0,0,0,0,0,1,0,13,228,255,110,0,0,142,255,174,0,0,142,255,174,0,0,80,255,247,33,0,2,0,0,0,0,0,0,1,0,0,213,255,125,1,3,21,113,34,1,1,21,113,34,2,1,95,255,235,17,0,1,0,0,0,0,0,0,1,1,0,202,255,144,0,4,0,0,0,0,0,0,0,0,4,0,113,255,225,11,0,1,0,0,0,0,0,0,0,2,0,185,255,158,0,4,2,4,2,0,0,2,4,2,4,0,127,255,212,0,0,1,0,0,0,0,0,0,0,3,0,176,251,232,212,212,212,212,212,212,212,212,212,212,212,212,228,251,204,0,1,0,0,0,0,0,0,0,0,4,0,143,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,176,0,3,0,0,0,0,0,0,0,0,1,0,22,118,126,126,126,126,126,126,126,126,126,126,126,126,126,126,123,33,0,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,4,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,2,0,0,0,0,0,0};
static const lv_image_dsc_t img_trashmemo={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=30,.h=30,.stride=30},.data_size=900,.data=bit_trashmemo};
static const uint8_t bit_stopmemo[]={0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,1,1,1,1,1,1,1,1,1,1,1,1,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,3,0,0,0,0,0,0,0,0,0,0,0,2,0,0,15,17,17,17,17,17,17,17,17,17,17,17,17,16,0,0,2,0,0,0,0,0,0,0,0,0,2,0,56,186,233,237,238,238,238,238,238,238,238,238,238,238,237,235,196,75,0,2,0,0,0,0,0,0,0,3,1,54,245,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,78,0,3,0,0,0,0,0,0,2,0,192,255,249,254,254,254,254,254,254,254,254,254,254,254,254,254,254,250,255,220,6,1,1,0,0,0,0,1,0,14,238,254,254,255,255,255,255,255,255,255,255,255,255,255,255,255,255,254,254,254,37,0,2,0,0,0,0,1,0,18,238,255,254,255,255,255,255,255,255,255,255,255,255,255,255,255,255,254,255,255,40,0,2,0,0,0,0,1,0,17,238,255,254,255,255,255,255,255,255,255,255,255,255,255,255,255,255,254,255,255,39,0,2,0,0,0,0,1,0,17,238,255,254,255,255,255,255,255,255,255,255,255,255,255,255,255,255,254,255,255,39,0,2,0,0,0,0,1,0,17,238,255,254,255,255,255,255,255,255,255,255,255,255,255,255,255,255,254,255,255,39,0,2,0,0,0,0,1,0,17,238,255,254,255,255,255,255,255,255,255,255,255,255,255,255,255,255,254,255,255,39,0,2,0,0,0,0,1,0,17,238,255,254,255,255,255,255,255,255,255,255,255,255,255,255,255,255,254,255,255,39,0,2,0,0,0,0,1,0,17,238,255,254,255,255,255,255,255,255,255,255,255,255,255,255,255,255,254,255,255,39,0,2,0,0,0,0,1,0,17,238,255,254,255,255,255,255,255,255,255,255,255,255,255,255,255,255,254,255,255,39,0,2,0,0,0,0,1,0,17,238,255,254,255,255,255,255,255,255,255,255,255,255,255,255,255,255,254,255,255,39,0,2,0,0,0,0,1,0,17,238,255,254,255,255,255,255,255,255,255,255,255,255,255,255,255,255,254,255,255,39,0,2,0,0,0,0,1,0,17,238,255,254,255,255,255,255,255,255,255,255,255,255,255,255,255,255,254,255,255,39,0,2,0,0,0,0,1,0,17,237,255,254,255,255,255,255,255,255,255,255,255,255,255,255,255,255,254,255,255,39,0,2,0,0,0,0,1,0,16,239,254,254,255,255,255,255,255,255,255,255,255,255,255,255,255,255,254,255,255,39,0,2,0,0,0,0,0,2,1,203,255,250,255,254,254,254,254,254,254,254,254,254,254,254,254,255,251,253,229,10,1,1,0,0,0,0,0,3,0,72,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,98,0,3,0,0,0,0,0,0,0,2,0,80,212,250,254,254,255,255,255,255,255,255,255,255,254,254,252,221,102,0,2,0,0,0,0,0,0,0,0,0,2,0,2,36,39,39,39,39,39,39,39,39,39,39,39,39,38,7,0,2,0,0,0,0,0,0,0,0,0,0,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0};
static const lv_image_dsc_t img_stopmemo={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=30,.h=30,.stride=30},.data_size=900,.data=bit_stopmemo};
static const uint8_t bit_okmemo[]={0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,4,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,69,140,21,0,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,64,243,255,120,0,5,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,64,242,255,210,36,1,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,64,242,255,211,24,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,64,242,255,211,24,0,3,0,0,0,0,0,1,1,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,64,242,255,211,24,0,3,0,0,0,0,0,1,0,0,1,0,0,0,0,0,0,0,0,0,0,0,4,0,64,242,255,211,24,0,3,0,0,0,0,0,0,0,24,7,0,2,0,0,0,0,0,0,0,0,0,4,0,64,242,255,211,24,0,3,0,0,0,0,0,3,0,55,241,195,11,0,2,0,0,0,0,0,0,0,4,0,64,242,255,211,24,0,3,0,0,0,0,0,0,3,0,68,255,255,190,10,0,2,0,0,0,0,0,4,0,64,242,255,211,24,0,3,0,0,0,0,0,0,0,0,2,0,89,252,255,190,10,0,2,0,0,0,4,0,64,242,255,211,24,0,3,0,0,0,0,0,0,0,0,0,0,3,0,88,252,255,190,10,0,2,0,4,0,64,242,255,211,24,0,3,0,0,0,0,0,0,0,0,0,0,0,0,5,0,88,252,255,190,10,0,6,0,64,242,255,211,24,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,5,0,88,252,255,190,13,0,65,242,255,211,24,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,5,0,88,252,255,182,79,244,255,211,24,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,5,0,88,252,255,255,255,211,24,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,5,0,88,253,255,212,25,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,93,173,29,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,0,0,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,3,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0};
static const lv_image_dsc_t img_okmemo={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=30,.h=30,.stride=30},.data_size=900,.data=bit_okmemo};
static const uint8_t bit_recordmemo[]={0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,2,3,3,2,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,3,0,0,0,0,0,0,2,3,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0,0,0,12,42,65,65,46,16,0,0,0,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,0,74,167,228,254,255,255,255,234,177,85,5,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,4,0,45,191,255,255,255,255,253,253,255,255,255,255,207,62,0,3,0,0,0,0,0,0,0,0,0,0,0,4,0,86,245,255,252,252,254,254,255,255,255,254,252,252,255,253,110,0,4,0,0,0,0,0,0,0,0,0,3,0,85,255,255,252,255,255,255,255,255,255,255,255,255,255,252,253,255,112,0,3,0,0,0,0,0,0,0,2,0,41,248,254,253,255,255,255,255,255,255,255,255,255,255,255,255,254,251,255,65,0,3,0,0,0,0,0,0,2,2,197,255,252,255,255,255,255,255,255,255,255,255,255,255,255,255,255,252,254,221,12,1,1,0,0,0,0,3,0,71,255,252,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,251,255,102,0,4,0,0,0,0,3,0,169,254,251,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,252,254,199,0,2,0,0,0,1,0,11,232,255,254,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,254,255,250,30,0,2,0,0,2,0,43,255,255,254,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,253,255,71,0,3,0,0,3,0,66,255,253,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,251,255,96,0,4,0,0,3,0,67,255,253,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,251,255,97,0,4,0,0,2,0,47,255,254,254,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,252,255,75,0,3,0,0,1,0,15,237,255,254,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,254,255,252,36,0,2,0,0,0,3,0,180,254,252,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,253,254,208,1,1,0,0,0,0,4,0,83,255,252,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,251,255,115,0,4,0,0,0,0,1,1,7,213,255,252,255,255,255,255,255,255,255,255,255,255,255,255,255,255,253,253,234,20,1,1,0,0,0,0,0,3,0,57,255,252,254,255,255,255,255,255,255,255,255,255,255,255,255,254,250,255,84,0,3,0,0,0,0,0,0,0,3,0,110,255,252,253,255,255,255,255,255,255,255,255,255,255,253,251,255,138,0,3,0,0,0,0,0,0,0,0,0,4,0,112,255,255,251,253,254,255,255,255,255,254,253,251,255,255,137,0,3,1,0,0,0,0,0,0,0,0,0,0,4,0,69,215,255,255,255,253,251,251,252,255,255,255,228,88,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,12,104,196,247,255,255,255,255,251,204,116,21,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,0,0,32,68,95,95,73,38,0,0,0,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,4,1,0,0,0,0,0,0,0,4,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,3,4,4,3,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0};
static const lv_image_dsc_t img_recordmemo={.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_A8,.w=30,.h=30,.stride=30},.data_size=900,.data=bit_recordmemo};
// Public daily reference series. Keep trading dates separate across exchanges.
#include <errno.h>
#include <math.h>
typedef struct {
 int day,fxday;
 double index,points,pct,usd,jpy,cny;
 bool index_error,fx_error;
} pk_market;
static const char *market_field(cJSON *item,const char *name){
 cJSON *v=cJSON_GetObjectItemCaseSensitive(item,name);
 return cJSON_IsString(v)?v->valuestring:"";
}
static int market_date(const char *s){
 int n=strlen(s);
 if(n!=7&&n!=8)return 0;
 for(int i=0;i<n;i++)if(s[i]<'0'||s[i]>'9')return 0;
 int v=atoi(s)+(n==7?19110000:0),y=v/10000,m=v/100%100,d=v%100;
 static const int days[]={0,31,28,31,30,31,30,31,31,30,31,30,31};
 if(y<2000||y>=2100||m<1||m>12||d<1||d>days[m]+(m==2&&y%4==0))return 0;
 return v;
}
static double market_number(const char *s){
 if(!*s)return NAN;
 char *end=NULL;errno=0;
 double d=strtod(s,&end);
 return errno||*end||!isfinite(d)||fabs(d)>10000000?NAN:d;
}
static bool market_parse(pk_market *out,cJSON *rows,bool fx){
 bool ok=false;
 if(!cJSON_IsArray(rows))return false;
 cJSON *row;
 cJSON_ArrayForEach(row,rows){
    if(!cJSON_IsObject(row))continue;
    if(fx){
       int date=market_date(market_field(row,"Date"));
       if(!date||date<out->fxday)continue;
       double usd=market_number(market_field(row,"USD/NTD"));
       double cny=market_number(market_field(row,"RMB/NTD"));
       double yen=market_number(market_field(row,"USD/JPY"));
       if(!(usd>0&&usd<1000&&cny>0&&cny<1000&&yen>1&&yen<10000))continue;
       out->fxday=date;out->usd=usd;out->jpy=usd/yen;out->cny=cny;ok=true;
    }else{
       if(strcmp(market_field(row,"指數"),"發行量加權股價指數"))continue;
       int date=market_date(market_field(row,"日期"));
       double index=market_number(market_field(row,"收盤指數"));
       double points=market_number(market_field(row,"漲跌點數"));
       double pct=market_number(market_field(row,"漲跌百分比"));
       const char *sign=market_field(row,"漲跌");
       if(!date||date<out->day||!(index>0)||!isfinite(points)||!isfinite(pct))continue;
       if(strcmp(sign,"+")&&strcmp(sign,"-")&&(points!=0||pct!=0))continue;
       int direction=*sign=='-'?-1:1;
       out->day=date;out->index=index;out->points=direction*fabs(points);out->pct=direction*fabs(pct);ok=true;
    }
 }
 return ok;
}
// End of portable market parser.
static pk_market market;
static atomic_bool marketBusy;
static TaskHandle_t marketTask;
static int64_t marketDue;
// Public TWCA trust anchors from ESP-IDF 6.0.3 cacrt_all.pem, specific to the TWSE endpoint.
const char pocket_twse_ca[] =
"-----BEGIN CERTIFICATE-----\n"
"MIIFjTCCA3WgAwIBAgIQQAE0jMIAAAAAAAAAATzyxjANBgkqhkiG9w0BAQwFADBQMQswCQYDVQQG\n"
"EwJUVzESMBAGA1UEChMJVEFJV0FOLUNBMRAwDgYDVQQLEwdSb290IENBMRswGQYDVQQDExJUV0NB\n"
"IENZQkVSIFJvb3QgQ0EwHhcNMjIxMTIyMDY1NDI5WhcNNDcxMTIyMTU1OTU5WjBQMQswCQYDVQQG\n"
"EwJUVzESMBAGA1UEChMJVEFJV0FOLUNBMRAwDgYDVQQLEwdSb290IENBMRswGQYDVQQDExJUV0NB\n"
"IENZQkVSIFJvb3QgQ0EwggIiMA0GCSqGSIb3DQEBAQUAA4ICDwAwggIKAoICAQDG+Moe2Qkgfh1s\n"
"Ts6P40czRJzHyWmqOlt47nDSkvgEs1JSHWdyKKHfi12VCv7qze33Kc7wb3+szT3vsxxFavcokPFh\n"
"V8UMxKNQXd7UtcsZyoC5dc4pztKFIuwCY8xEMCDa6pFbVuYdHNWdZsc/34bKS1PE2Y2yHer43CdT\n"
"o0fhYcx9tbD47nORxc5zb87uEB8aBs/pJ2DFTxnk684iJkXXYJndzk834H/nY62wuFm40AZoNWDT\n"
"Nq5xQwTxaWV4fPMf88oon1oglWa0zbfuj3ikRRjpJi+NmykosaS3Om251Bw4ckVYsV7r8Cibt4LK\n"
"/c/WMw+f+5eesRycnupfXtuq3VTpMCEobY5583WSjCb+3MX2w7DfRFlDo7YDKPYIMKoNM+HvnKkH\n"
"IuNZW0CP2oi3aQiotyMuRAlZN1vH4xfyIutuOVLF3lSnmMlLIJXcRolftBL5hSmO68gnFSDAS9TM\n"
"fAxsNAwmmyYxpjyn9tnQS6Jk/zuZQXLB4HCX8SS7K8R0IrGsayIyJNN4KsDAoS/xUgXJP+92ZuJF\n"
"2A09rZXIx4kmyA+upwMu+8Ff+iDhcK2wZSA3M2Cw1a/XDBzCkHDXShi8fgGwsOsVHkQGzaRP6AzR\n"
"wyAQ4VRlnrZR0Bp2a0JaWHY06rc3Ga4udfmW5cFZ95RXKSWNOkyrTZpB0F8mAwIDAQABo2MwYTAO\n"
"BgNVHQ8BAf8EBAMCAQYwDwYDVR0TAQH/BAUwAwEB/zAfBgNVHSMEGDAWgBSdhWEUfMFib5do5E83\n"
"QOGt4A1WNzAdBgNVHQ4EFgQUnYVhFHzBYm+XaORPN0DhreANVjcwDQYJKoZIhvcNAQEMBQADggIB\n"
"AGSPesRiDrWIzLjHhg6hShbNcAu3p4ULs3a2D6f/CIsLJc+o1IN1KriWiLb73y0ttGlTITVX1olN\n"
"c79pj3CjYcya2x6a4CD4bLubIp1dhDGaLIrdaqHXKGnK/nZVekZn68xDiBaiA9a5F/gZbG0jAn/x\n"
"X9AKKSM70aoK7akXJlQKTcKlTfjF/biBzysseKNnTKkHmvPfXvt89YnNdJdhEGoHK4Fa0o635yDR\n"
"IG4kqIQnoVesqlVYL9zZyvpoBJ7tRCT5dEA7IzOrg1oYJkK2bVS1FmAwbLGg+LhBoF1JSdJlBTrq\n"
"/p1hvIbZv97Tujqxf36SNI7JAG7cmL3c7IAFrQI932XtCwP39xaEBDG6k5TY8hL4iuO/Qq+n1M0R\n"
"FxbIQh0UqEL20kCGoE8jypZFVmAGzbdVAaYBlGX+bgUJurSkquLvWL69J1bY73NxW0Qz8ppy6rBe\n"
"Pm6pUlvscG21h483XjyMnM7k8M4MZ0HMzvaAq07MTFb1wWFZk7Q+ptq4NxKfKjLji7gh7MMrZQzv\n"
"It6IKTtM1/r+t+FHvpw+PoP7UV31aPcuIYXcv/Fa4nzXxeSDwWrruoBa3lwtcHb4yOWHh8qgnaHl\n"
"IhInD0Q9HWzq1MKLL295q39QpsQZp6F6t5b5wR9iWqJDB0BeJsas7a5wFsWqynKKTbDPAYsDP27X\n"
"-----END CERTIFICATE-----\n"
"-----BEGIN CERTIFICATE-----\n"
"MIIFQTCCAymgAwIBAgICDL4wDQYJKoZIhvcNAQELBQAwUTELMAkGA1UEBhMCVFcxEjAQBgNVBAoT\n"
"CVRBSVdBTi1DQTEQMA4GA1UECxMHUm9vdCBDQTEcMBoGA1UEAxMTVFdDQSBHbG9iYWwgUm9vdCBD\n"
"QTAeFw0xMjA2MjcwNjI4MzNaFw0zMDEyMzExNTU5NTlaMFExCzAJBgNVBAYTAlRXMRIwEAYDVQQK\n"
"EwlUQUlXQU4tQ0ExEDAOBgNVBAsTB1Jvb3QgQ0ExHDAaBgNVBAMTE1RXQ0EgR2xvYmFsIFJvb3Qg\n"
"Q0EwggIiMA0GCSqGSIb3DQEBAQUAA4ICDwAwggIKAoICAQCwBdvI64zEbooh745NnHEKH1Jw7W2C\n"
"nJfF10xORUnLQEK1EjRsGcJ0pDFfhQKX7EMzClPSnIyOt7h52yvVavKOZsTuKwEHktSz0ALfUPZV\n"
"r2YOy+BHYC8rMjk1Ujoog/h7FsYYuGLWRyWRzvAZEk2tY/XTP3VfKfChMBwqoJimFb3u/Rk28OKR\n"
"Q4/6ytYQJ0lM793B8YVwm8rqqFpD/G2Gb3PpN0Wp8DbHzIh1HrtsBv+baz4X7GGqcXzGHaL3SekV\n"
"tTzWoWH1EfcFbx39Eb7QMAfCKbAJTibc46KokWofwpFFiFzlmLhxpRUZyXx1EcxwdE8tmx2RRP1W\n"
"KKD+u4ZqyPpcC1jcxkt2yKsi2XMPpfRaAok/T54igu6idFMqPVMnaR1sjjIsZAAmY2E2TqNGtz99\n"
"sy2sbZCilaLOz9qC5wc0GZbpuCGqKX6mOL6OKUohZnkfs8O1CWfe1tQHRvMq2uYiN2DLgbYPoA/p\n"
"yJV/v1WRBXrPPRXAb94JlAGD1zQbzECl8LibZ9WYkTunhHiVJqRaCPgrdLQABDzfuBSO6N+pjWxn\n"
"kjMdwLfS7JLIvgm/LCkFbwJrnu+8vyq8W8BQj0FwcYeyTbcEqYSjMq+u7msXi7Kx/mzhkIyIqJdI\n"
"zshNy/MGz19qCkKxHh53L46g5pIOBvwFItIm4TFRfTLcDwIDAQABoyMwITAOBgNVHQ8BAf8EBAMC\n"
"AQYwDwYDVR0TAQH/BAUwAwEB/zANBgkqhkiG9w0BAQsFAAOCAgEAXzSBdu+WHdXltdkCY4QWwa6g\n"
"cFGn90xHNcgL1yg9iXHZqjNB6hQbbCEAwGxCGX6faVsgQt+i0trEfJdLjbDorMjupWkEmQqSpqsn\n"
"LhpNgb+E1HAerUf+/UqdM+DyucRFCCEK2mlpc3INvjT+lIutwx4116KD7+U4x6WFH6vPNOw/KP4M\n"
"8VeGTslV9xzU2KV9Bnpv1d8Q34FOIWWxtuEXeZVFBs5fzNxGiWNoRI2T9GRwoD2dKAXDOXC4Ynsg\n"
"/eTb6QihuJ49CcdP+yz4k3ZB3lLg4VfSnQO8d57+nile98FRYB/e2guyLXW3Q0iT5/Z5xoRdgFlg\n"
"lPx4mI88k1HtQJAH32RjJMtOcQWh15QaiDLxInQirqWm2BJpTGCjAu4r7NRjkgtevi92a6O2JryP\n"
"A9gK8kxkRr05YuWW6zRjESjMlfGt7+/cgFhI6Uu46mWs6fyAtbXIRfmswZ/ZuepiiI7E8UuDEq3m\n"
"i4TWnsLrgxifarsbJGAzcMzs9zLzXNl5fe+epP7JI8Mk7hWSsT2RTyaGvWZzJBPqpK5jwa19hAM8\n"
"EHiGG3njxPPyBJUgriOCxLM6AGK/5jYk4Ve6xx6QddVfP5VhK8E7zeWzaGHQRiapIVJpLesux+t3\n"
"zqY6tQMzT3bR51xUAV3LePTJDL/PEo4XLSNolOer/qmyKwbQBM0=\n"
"-----END CERTIFICATE-----\n"
;
static bool market_fetch(pk_market *dst,bool fx){
 const char *url=fx?"https://openapi.taifex.com.tw/v1/DailyForeignExchangeRates":"https://openapi.twse.com.tw/v1/exchangeReport/MI_INDEX";
 int cap=fx?32768:98304,used=0,status=0;
 char *buffer=heap_caps_malloc(cap+1,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
 if(!buffer)return false;
 esp_http_client_config_t cfg={.url=url,.crt_bundle_attach=esp_crt_bundle_attach,.disable_auto_redirect=true,.buffer_size=2048,.timeout_ms=12000};
 if(!fx){cfg.crt_bundle_attach=NULL;cfg.cert_pem=pocket_twse_ca;}
 esp_http_client_handle_t h=esp_http_client_init(&cfg);
 bool complete=false,ok=false;
 if(h&&esp_http_client_open(h,0)==ESP_OK){
   esp_http_client_fetch_headers(h);status=esp_http_client_get_status_code(h);
   while(status==200&&used<cap){
     int n=esp_http_client_read(h,buffer+used,cap-used>2048?2048:cap-used);
     if(n>0)used+=n;
     if(esp_http_client_is_complete_data_received(h)){complete=true;break;}
     if(n<=0)break;
   }
 }
 if(h&&status==0){
    int err=0,flags=0;
    esp_http_client_get_and_clear_last_tls_error(h,&err,&flags);
    printf("@quote tls=%d flags=%d errno=%d\n",err,flags,esp_http_client_get_errno(h));
 }
 if(h)esp_http_client_cleanup(h);
 if(status==200&&complete&&used>0){
   buffer[used]=0;
   cJSON *rows=cJSON_ParseWithOpts(buffer,NULL,true);
   ok=market_parse(dst,rows,fx);
   cJSON_Delete(rows);
 }
 free(buffer);
 printf("@quote source=%d http=%d bytes=%d valid=%d\n",fx,status,used,ok);
 return ok;
}
static void market_worker(void *arg){
 for(;;){
   ulTaskNotifyTake(pdTRUE,portMAX_DELAY);
   xSemaphoreTake(pklock,portMAX_DELAY);pk_market next=market;xSemaphoreGive(pklock);
   next.fx_error=!market_fetch(&next,true);
   xSemaphoreTake(pklock,portMAX_DELAY);market=next;xSemaphoreGive(pklock);
   next.index_error=!market_fetch(&next,false);
   xSemaphoreTake(pklock,portMAX_DELAY);market=next;
   marketDue=pktime()+((next.fx_error||next.index_error)?300:3600);
   xSemaphoreGive(pklock);atomic_store(&marketBusy,false);
 }
}
static void market_load(void){
 if(marketBusy||pktime()<marketDue||fetching)return;
 if(!marketTask)xTaskCreateWithCaps(market_worker,"quotes",16384,NULL,2,&marketTask,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
 if(marketTask){marketBusy=true;xTaskNotifyGive(marketTask);}
 else{marketDue=pktime()+60;market.index_error=market.fx_error=true;}
}
void pocket_quote_report(void){
 if(!pk||!pklock)return;
 xSemaphoreTake(pklock,portMAX_DELAY);
 printf("@market busy=%d day=%d index=%.2f change=%.2f pct=%.2f fxday=%d usd=%.3f jpy=%.5f cny=%.5f errors=%d\n",
 (int)marketBusy,market.day,market.index,market.points,market.pct,market.fxday,market.usd,market.jpy,market.cny,market.index_error+market.fx_error);
 xSemaphoreGive(pklock);fflush(stdout);
}
extern int pocket_memo_status(int);
extern void pocket_memo_action(int,int);
static int memoSlot;
static uint32_t confirmUntil;
static lv_obj_t *quoteView,*memoView,*quoteText[11],*memoText[3],*memoKeys[3],*memoPics[3];
static const lv_image_dsc_t *extraImages[]={&img_market,&img_memo,&img_recordmemo,&img_next,&img_trashmemo};
static void extra_leave(void){
 if(tab==5)pocket_memo_action(0,0);
 confirmUntil=0;
}
static void extra_press(int k){
 if(k==10||k==11){
    extra_leave();dock=false;tab=k-6;idx=0;
    if(tab==5)pocket_memo_action(memoSlot,1);
    return;
 }
 if(tab!=5)return;
 int state=pocket_memo_status(3),n=pocket_memo_status(memoSlot);
 if(state){
    if(k==12)pocket_memo_action(0,0);
    return;
 }
 if(k==13){memoSlot=(memoSlot+1)%3;confirmUntil=0;return;}
 if(k==12){
    confirmUntil=0;
    if(n==-2)pocket_memo_action(memoSlot,1);
    else if(n>=0)pocket_memo_action(memoSlot,n?4:7);
 }else if(k==14&&n>0){
    if(confirmUntil&&(int32_t)(confirmUntil-lv_tick_get())>0){
       confirmUntil=0;pocket_memo_action(memoSlot,6);
    }else confirmUntil=lv_tick_get()+3500;
 }
}
static lv_obj_t *market_text(lv_obj_t *p,int x,int y,int width,const lv_font_t *font,uint32_t color){
 lv_obj_t *l=pklab(p,width,y,color);
 lv_obj_set_style_text_font(l,font,0);lv_obj_set_height(l,38);
 lv_obj_align(l,LV_ALIGN_TOP_MID,x,y);
 return l;
}
static void extra_create(void){
 quoteView=lv_obj_create(panel);memoView=lv_obj_create(panel);
 lv_obj_t *views[]={quoteView,memoView};
 for(int i=0;i<2;i++){
    lv_obj_t *o=views[i];lv_obj_remove_style_all(o);lv_obj_set_size(o,466,366);
    lv_obj_remove_flag(o,LV_OBJ_FLAG_CLICKABLE|LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(o,lv_color_hex(0x0c0916),0);lv_obj_set_style_bg_opa(o,255,0);
    lv_obj_add_flag(o,LV_OBJ_FLAG_HIDDEN);
 }
 quoteText[0]=market_text(quoteView,0,41,250,&lv_font_montserrat_20,0xc6b1ff);
 quoteText[1]=market_text(quoteView,0,78,330,&lv_font_montserrat_28,0xffffff);
 quoteText[2]=market_text(quoteView,0,121,355,&lv_font_montserrat_20,COLOR_OK);
 quoteText[3]=market_text(quoteView,0,167,330,&lv_font_montserrat_20,0xc6b1ff);
 const char *currencies[]={"USD","JPY","CNY"};
 for(int i=0;i<3;i++){
    int y=202+i*45;
    lv_obj_t *bar=lv_obj_create(quoteView);lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar,320,35);lv_obj_align(bar,LV_ALIGN_TOP_MID,0,y);
    lv_obj_set_style_radius(bar,17,0);lv_obj_set_style_bg_color(bar,lv_color_hex(0x211a37),0);
    lv_obj_set_style_bg_opa(bar,255,0);lv_obj_remove_flag(bar,LV_OBJ_FLAG_CLICKABLE|LV_OBJ_FLAG_SCROLLABLE);
    quoteText[4+i]=market_text(quoteView,-104,y+5,76,&lv_font_montserrat_20,0xd7c8ff);
    set_label(quoteText[4+i],currencies[i]);
    quoteText[7+i]=market_text(quoteView,45,y+5,182,&lv_font_montserrat_20,0xffffff);
    lv_obj_set_style_text_align(quoteText[7+i],LV_TEXT_ALIGN_RIGHT,0);
 }
 quoteText[10]=market_text(quoteView,0,340,260,&lv_font_montserrat_14,0xc6b1ff);
 memoText[0]=market_text(memoView,0,54,265,&lv_font_montserrat_20,0xc6b1ff);
 memoText[1]=market_text(memoView,0,125,288,&lv_font_montserrat_28,0xffffff);
 memoText[2]=market_text(memoView,0,182,316,&lv_font_montserrat_16,0xd5c8ff);
}
static void extra_render(void){
 lv_obj_set_flag(quoteView,LV_OBJ_FLAG_HIDDEN,tab!=4);
 lv_obj_set_flag(memoView,LV_OBJ_FLAG_HIDDEN,tab!=5);
 for(int i=0;i<3;i++)lv_obj_set_flag(memoKeys[i],LV_OBJ_FLAG_HIDDEN,tab!=5);
 char text[96];
 if(tab==4){
    market_load();
    snprintf(text,sizeof(text),"TAIEX   %02d/%02d%s",market.day/100%100,market.day%100,market.index_error?" !":"");
    set_label(quoteText[0],market.day?text:"TAIEX");
    snprintf(text,sizeof(text),"%.2f",market.index);set_label(quoteText[1],market.day?text:"--");
    snprintf(text,sizeof(text),"%+.2f    %+.2f%%",market.points,market.pct);
    set_label(quoteText[2],market.day?text:market.index_error?"!":"...");
    lv_obj_set_style_text_color(quoteText[2],lv_color_hex(market.points>0?0xff849c:market.points<0?COLOR_OK:0xd4c9ee),0);
    snprintf(text,sizeof(text),"TWD     %02d/%02d%s",market.fxday/100%100,market.fxday%100,market.fx_error?" !":"");
    set_label(quoteText[3],market.fxday?text:"TWD");
    double rates[]={market.usd,market.jpy,market.cny};
    for(int i=0;i<3;i++){
       snprintf(text,sizeof(text),i?"%.5f":"%.3f",rates[i]);
       set_label(quoteText[7+i],market.fxday?text:market.fx_error?"!":"--");
    }
    set_label(quoteText[10],marketBusy?"...":"TWSE   /   TAIFEX");
 }else if(tab==5){
    int op=pocket_memo_status(3),n=pocket_memo_status(memoSlot);
    bool confirm=confirmUntil&&(int32_t)(confirmUntil-lv_tick_get())>0;
    if(op==2||op==5||op==7)muse_state_poke();
    int seconds=(op==2||op==5?pocket_memo_status(4):n>0?n:0)/50;
    snprintf(text,sizeof(text),"%02d   /   03",memoSlot+1);set_label(memoText[0],text);
    snprintf(text,sizeof(text),"%02d:%02d",seconds/60,seconds%60);set_label(memoText[1],text);
    lv_obj_set_style_text_color(memoText[1],lv_color_hex(op==2?0xff849c:0xffffff),0);
    set_label(memoText[2],confirm?"DELETE ?":op==2?"REC":op==5?"PLAY":op?"...":pocket_memo_status(5)||n<0?"!":n?"LOCAL":"MAX  01:00");
    lv_image_set_src(memoPics[0],op?&img_stopmemo:n>0?&img_playmemo:&img_recordmemo);
    ink(memoPics[0],n>0?COLOR_OK:0xff778b);
    lv_image_set_src(memoPics[2],confirm?&img_okmemo:&img_trashmemo);ink(memoPics[2],confirm?0xff778b:0xdecaff);
    lv_obj_set_flag(memoKeys[1],LV_OBJ_FLAG_HIDDEN,op!=0);
    lv_obj_set_flag(memoKeys[2],LV_OBJ_FLAG_HIDDEN,op!=0||n<=0);
 }
}

static void pkclose(void){
 checkMorning=false;
 if(panel)extra_leave();
 dock=false;
 if(panel){lv_obj_delete(panel);panel=NULL;}
}
static void pkact(lv_event_t *e){
 int k=(int)(intptr_t)lv_event_get_user_data(e);
 muse_state_poke();
 if(k==15||k==16){
    extra_leave();dock=false;dockDismissed=true;idx=0;
    tab=k==15?7:6;
    return;
 }
 if(k>=10){extra_press(k);return;}
 if(k>=0&&k<4)extra_leave();
 if(k==5){dockDismissed=true;pkclose();return;}
 if(k>=6&&k<=9){
    keyAt=lv_tick_get();
    keyLight=pocket_key(k-5)?-1:9;
    return;
 }
 if(k<4&&k!=0)dock=false;
 if(k==4&&(tab==0||tab==6)){
    dock=false;dockDismissed=true;tab=tab==0?6:0;idx=0;
 }else if(k==4)idx++;
 else {tab=k;idx=0;seekUnread=k==2;showing=0;}
 muse_state_poke();
}
static lv_obj_t *pkbtn(int x,int y,int w,int k){
 lv_obj_t *o=lv_obj_create(panel);lv_obj_remove_style_all(o);
 lv_obj_set_size(o,w,48);lv_obj_align(o,LV_ALIGN_TOP_MID,x,y);
 lv_obj_remove_flag(o,LV_OBJ_FLAG_SCROLLABLE);lv_obj_add_flag(o,LV_OBJ_FLAG_CLICKABLE);
 lv_obj_set_style_bg_color(o,lv_color_hex(COLOR_CARD),0);lv_obj_set_style_bg_opa(o,255,0);lv_obj_set_style_radius(o,22,0);
 lv_obj_t *t=glyph(o,k==15?&img_grid:k==16?&img_sun:k>=10?extraImages[k-10]:faces[k],COLOR_TEXT);
 if(k>=6&&k<=9)keypic[k-6]=t;
 if(k>=12&&k<=14)memoPics[k-12]=t;
 lv_obj_add_event_cb(o,pkact,LV_EVENT_SHORT_CLICKED,(void*)(intptr_t)k);return o;
}
static lv_obj_t *datelab[7],*hotlab[7],*todaybg;
static void build_launcher(void){
 /* Clock and weather above, calendar, briefing and inbox in the middle. */
 static const struct {int x,y,key; uint32_t tint;} tools[]={
    {-57,47,0,0xdbcaff},{57,47,1,0xa4dbff},
    {-114,153,3,0xffa7bc},{0,153,16,0xffd681},{114,153,2,0xc5a5ff},
    {-57,259,10,0x79ebc1},{57,259,11,0xff8f9e}
 };
 for(int i=0;i<7;i++){
    lv_obj_t *o=launcher[i]=pkbtn(tools[i].x,tools[i].y,92,tools[i].key);
    lv_obj_set_height(o,92);lv_obj_set_style_radius(o,46,0);
    lv_obj_set_style_bg_color(o,lv_color_hex(i==3?0x413055:COLOR_CARD),0);
    lv_obj_t *image=lv_obj_get_child(o,0);
    ink(image,tools[i].tint);lv_image_set_scale(image,320);
    lv_obj_set_flag(o,LV_OBJ_FLAG_HIDDEN,true);
 }
 gridKey=pkbtn(-52,373,88,15);exitKey=pkbtn(52,373,88,5);
 lv_obj_set_height(gridKey,54);lv_obj_set_height(exitKey,54);
 lv_obj_set_style_radius(gridKey,27,0);lv_obj_set_style_radius(exitKey,27,0);
 ink(lv_obj_get_child(gridKey,0),0xd1b8ff);
}
static lv_obj_t *pkstrip(int width,int height,int radius,uint32_t color,int x,int y){
 lv_obj_t *o=lv_obj_create(panel);lv_obj_remove_style_all(o);
 lv_obj_remove_flag(o,LV_OBJ_FLAG_CLICKABLE|LV_OBJ_FLAG_SCROLLABLE);
 lv_obj_set_size(o,width,height);lv_obj_set_style_bg_color(o,lv_color_hex(color),0);
 lv_obj_set_style_radius(o,radius,0);lv_obj_set_style_bg_opa(o,255,0);
 lv_obj_align(o,LV_ALIGN_TOP_MID,x,y);lv_obj_add_flag(o,LV_OBJ_FLAG_HIDDEN);return o;
}
static void pkopen(int page){
 if(!pk||!pocket_visible()||muse_state_asleep()||muse_state_mode(NULL)!=MUSE_MODE_IDLE)return;
 tab=page;idx=0;seekUnread=page==2;showing=0;if(panel)return;
 panel=lv_obj_create(pocket_face);lv_obj_remove_style_all(panel);lv_obj_set_size(panel,466,466);
 lv_obj_center(panel);lv_obj_set_style_bg_opa(panel,255,0);lv_obj_set_style_bg_color(panel,lv_color_hex(0x0c0916),0);
 lv_obj_remove_flag(panel,LV_OBJ_FLAG_SCROLLABLE|LV_OBJ_FLAG_GESTURE_BUBBLE|LV_OBJ_FLAG_EVENT_BUBBLE);
 lv_obj_add_flag(panel,LV_OBJ_FLAG_CLICKABLE);
 lv_obj_add_event_cb(panel,pkact,LV_EVENT_SHORT_CLICKED,(void*)4);
 ring=lv_arc_create(panel);lv_obj_set_size(ring,432,432);lv_obj_center(ring);
 lv_arc_set_bg_angles(ring,0,360);lv_arc_set_rotation(ring,270);lv_arc_set_range(ring,0,100);
 lv_obj_remove_style(ring,NULL,LV_PART_KNOB);lv_obj_remove_flag(ring,LV_OBJ_FLAG_CLICKABLE);
 lv_obj_set_style_arc_width(ring,7,LV_PART_MAIN);lv_obj_set_style_arc_width(ring,7,LV_PART_INDICATOR);
 lv_obj_set_style_arc_color(ring,lv_color_hex(0x2e2552),LV_PART_MAIN);
 todaybg=pkstrip(346,38,19,0x231e39,0,85);
 title=pklab(panel,185,42,COLOR_OK);
 headsym=glyph(panel,&img_bolt,COLOR_OK);
 for(int i=0;i<7;i++){
    linep[i]=pklab(panel,330,90+i*41,COLOR_TEXT);
    int y=91+i*41;
    leftcol[i]=pklab(panel,54,y,COLOR_TEXT);
    datelab[i]=pklab(panel,60,y,0xb3a6d4);
    hotlab[i]=pklab(panel,46,y,COLOR_TEXT);
    rightcol[i]=pklab(panel,60,y,COLOR_OK);
    lv_obj_t *labels[]={leftcol[i],datelab[i],hotlab[i],rightcol[i]};
    int centers[]={-137,-70,76,133};
    for(int j=0;j<4;j++){
       lv_obj_set_style_text_font(labels[j],&lv_font_montserrat_20,0);
       lv_obj_align(labels[j],LV_ALIGN_TOP_MID,centers[j],y);
    }
    lv_obj_set_style_text_align(rightcol[i],LV_TEXT_ALIGN_RIGHT,0);
    sym[i]=glyph(panel,&img_cloud,COLOR_TEXT);
 }
 for(int i=0;i<5;i++)digit[i]=glyph(panel,nums[i],COLOR_TEXT);
 build_launcher();
 for(int i=0;i<4;i++)keys[i]=pkbtn(-117+78*i,288,68,6+i);
 extra_create();
 memoKeys[0]=pkbtn(0,246,98,12);memoKeys[1]=pkbtn(107,246,80,13);memoKeys[2]=pkbtn(-107,246,80,14);
 for(int i=0;i<3;i++)lv_obj_add_flag(memoKeys[i],LV_OBJ_FLAG_HIDDEN);
}
static void pkbutton(lv_event_t *e){
 muse_state_poke();
 bool inbox=lv_event_get_current_target(e)==inboxBtn;
 pkopen(inbox?2:7);
 checkMorning=panel&&!inbox;
}
#include "muse_chat.h"
extern bool pocket_observing(void);
extern void pocket_health(uint8_t flags,uint8_t chat,uint8_t battery,uint8_t unread,uint8_t weather,uint8_t items);
static void pk_health(void){
 static uint32_t last;
 if(!pk||!pklock||!pocket_observing()||lv_tick_elaps(last)<1000)return;
 last=lv_tick_get();
 muse_chat_status_t status={0};
 muse_chat_status(&status);
 muse_power_t power=muse_state_power();
 int pct=power.battery_pct;
 if(!xSemaphoreTake(pklock,0))return;
 uint8_t flags=(power.usb?1:0)|(pk->mobile?2:0)|(pk->updated?4:0)|
      (muse_state_asleep()?8:0)|(pocket_eco()?16:0);
 uint8_t unread=unread_count(pk->unread),items=pk->items;
 uint8_t weather=pk->wx==200?1:pk->wx?2:0;
 xSemaphoreGive(pklock);
 pocket_health(flags,status.state,(pct>=0&&pct<=100)?pct:255,unread,weather,items);
}
static bool brief_due(bool timed,int hour,int day,int shown){
 return timed&&hour>=6&&hour<11&&day!=shown;
}
static void pkupdate(lv_timer_t *t){
 pk_health();
 (void)t;
 if(!pk)return;
 muse_ble_status_t bluetooth;muse_ble_status(&bluetooth);
 if(bluetooth.passkey||!pocket_visible()||muse_state_asleep()||muse_state_mode(NULL)!=MUSE_MODE_IDLE||lv_obj_has_flag(pocket_face,LV_OBJ_FLAG_HIDDEN))pkclose();
 int cmd=atomic_exchange(&request_page,0);
 if(cmd==8){extra_leave();pkopen(6);dock=false;}
 else if(cmd==9&&!panel&&pocket_visible()&&!muse_state_asleep())pocket_react();
 else if(cmd==5)pkclose();else if(cmd>0&&cmd<=4){extra_leave();pkopen(cmd-1);}
 else if(cmd==6||cmd==7){pkopen(cmd-2);if(panel)extra_press(cmd+4);}
 bool hide=bluetooth.passkey||!pocket_visible()||muse_state_mode(NULL)!=MUSE_MODE_IDLE;
 lv_obj_set_flag(badge,LV_OBJ_FLAG_HIDDEN,hide);
 lv_obj_set_flag(inboxBtn,LV_OBJ_FLAG_HIDDEN,hide);
 int64_t now=pktime();
 bool plugged=muse_state_power().usb&&!pocket_eco();
 float idle=muse_state_idle_secs();
 if(!plugged||muse_state_asleep())dockDismissed=false;
 if(dock&&(!plugged||tab!=0||idle>=312)){
    if(!plugged||idle>=312)pkclose();
    dock=false;
 }
 if(!panel&&!hide&&!dockDismissed&&plugged&&idle>=12&&idle<312&&!muse_state_asleep()&&
    !lv_obj_has_flag(pocket_face,LV_OBJ_FLAG_HIDDEN)){
    pkopen(0);dock=panel!=NULL;
 }
 if(panel){
    int ack=atomic_exchange(&remote_ack,0);
    if(ack){keyLight=ack-1;keyAt=lv_tick_get();}
    if(lv_tick_elaps(keyAt)>(keyLight==4?6500:900))keyLight=0;
    bool linked=phone_path();
    for(int i=0;i<4;i++){
       lv_obj_set_flag(keys[i],LV_OBJ_FLAG_HIDDEN,tab!=0);
       if(tab==0){
           uint32_t color=keyLight==9?0xff896e:!linked?0x706788:keyLight==i+1?COLOR_OK:i==1?0x140d25:0xe1d6ff;
           lv_obj_set_style_bg_color(keys[i],lv_color_hex(i==1&&linked&&keyLight!=2&&keyLight!=9?COLOR_ACCENT:COLOR_CARD),0);
           ink(keypic[i],color);
       }
    }
 }
 if(!xSemaphoreTake(pklock,0))return;
 if(pk->mobile&&now-pk->place>10800)set_place(2517,12144,false);
 expire_notes(now);
 if(!fetching&&now>=nextFetch&&now>14&&!muse_state_asleep()&&muse_state_mode(NULL)==MUSE_MODE_IDLE){
    fetching=true;
    if(!wxjob)xTaskCreateWithCaps(pk_weather,"forecast",12288,NULL,2,&wxjob,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    if(wxjob)xTaskNotifyGive(wxjob);else{fetching=false;pk->wx=-4;nextFetch=now+120;}
 }
 if(panel&&tab==2&&pk->notes){
   if(seekUnread){
      idx=0;
      while(idx<pk->notes && !(pk->unread&(1u<<idx)))idx++;
      if(idx==pk->notes)idx=0;
      seekUnread=false;
   }else if(showing!=pk->serial){
      // Incoming cards shift the list. Keep the card being read on screen.
      unsigned shift=pk->serial-showing;
      idx=shift<(unsigned)pk->notes && (unsigned)idx+shift<(unsigned)pk->notes?idx+(int)shift:0;
   }
   showing=pk->serial;
 }else if(panel&&tab==2){seekUnread=true;}
 int unread=unread_count(pk->unread);
 lv_obj_set_flag(counter,LV_OBJ_FLAG_HIDDEN,unread==0);
 if(unread){char num[2]={(char)('0'+unread),0};set_label(counterLabel,num);}

 struct tm tm={0};bool timed=muse_clock_local(&tm);
 if(pk->clocked){time_t stamp=pk->nowsec+(now-pk->stamped)+pk->clockOffset*60;gmtime_r(&stamp,&tm);timed=true;}
 int day=(tm.tm_year+1900)*10000+(tm.tm_mon+1)*100+tm.tm_mday;
 if(pk->calendar&&((timed&&pk->date&&day!=pk->date)||now-pk->calendar>86400)){
    pk->items=0;pk->calendar=0;memset(pk->event,0,sizeof(pk->event));
 }
 if(!panel){xSemaphoreGive(pklock);return;}
 if(checkMorning){
    checkMorning=false;
    if(tab==7&&brief_due(timed,tm.tm_hour,day,briefDay)){
       tab=6;briefDay=day;
       for(int j=0;j<4;j++)lv_obj_set_flag(keys[j],LV_OBJ_FLAG_HIDDEN,true);
    }
 }
 bool menu=tab==7;
 for(int i=0;i<7;i++)lv_obj_set_flag(launcher[i],LV_OBJ_FLAG_HIDDEN,!menu);
 lv_obj_set_flag(gridKey,LV_OBJ_FLAG_HIDDEN,menu);
 lv_obj_align(exitKey,LV_ALIGN_TOP_MID,menu?0:52,373);
 lv_obj_set_flag(title,LV_OBJ_FLAG_HIDDEN,menu||tab==4||tab==5);
 lv_obj_set_flag(headsym,LV_OBJ_FLAG_HIDDEN,menu||tab==4||tab==5);
 lv_obj_set_flag(ring,LV_OBJ_FLAG_HIDDEN,tab!=0);
 char buf[220],hr[8]="--:--";
 int count=tab==2?pk->notes:pk->items;
 if(tab>=2&&count)idx%=count;else idx=0;
 if(tab!=1)lv_obj_set_width(title,185);
 lv_obj_align(title,LV_ALIGN_TOP_MID,20,44);
 lv_obj_align(headsym,LV_ALIGN_TOP_MID,-43,42);
 if(menu){
    /* Only the launcher and exit are visible. */
 }else if(tab==6){
    market_load();
    lv_image_set_src(headsym,&img_sun);ink(headsym,0xffcb77);
    lv_obj_align(headsym,LV_ALIGN_TOP_MID,-82,41);
    if(timed)snprintf(buf,sizeof(buf),"%s  %02d/%02d",pkWeek[tm.tm_wday],tm.tm_mon+1,tm.tm_mday);
    set_label(title,timed?buf:"-- / --");
 }else if(!tab){
    muse_power_t pw=muse_state_power();int pct=pw.battery_pct;
    lv_arc_set_value(ring,pct<0?0:pct);
    uint32_t tone=pct<20?0xff9559:COLOR_OK;
    lv_obj_set_style_arc_color(ring,lv_color_hex(tone),LV_PART_INDICATOR);
    lv_image_set_src(headsym,pw.usb||pw.charging?&img_bolt:&img_clock);
    ink(headsym,tone);
    snprintf(buf,sizeof(buf),"%d%%",pct);set_label(title,pct<0?"--":buf);
    if(timed)strftime(hr,sizeof(hr),"%H:%M",&tm);
 }else{
    if(tab!=1){lv_image_set_src(headsym,faces[tab]);ink(headsym,COLOR_ACCENT);}
    if(tab==1){
        const char *name=pk->mobile?pk->district:"淡水區";
        bool stale=pk->updated&&(now-pk->updated>7200||pk->wx!=200);
        snprintf(buf,sizeof(buf),"%s%s°C%s",name,*name?"  ":"",stale?" !":"");
        lv_point_t size;
        lv_text_get_size(&size,buf,&pkfont,0,0,LV_COORD_MAX,LV_TEXT_FLAG_NONE);
        if(size.x>182 && *name){
           // Keep the unit and status visible, even when the district is long.
           size_t n=strlen(name);
           while(n){
              do{n--;}while(n&&((unsigned char)name[n]&0xc0)==0x80);
              snprintf(buf,sizeof(buf),"%.*s...  °C%s",(int)n,name,stale?" !":"");
              lv_text_get_size(&size,buf,&pkfont,0,0,LV_COORD_MAX,LV_TEXT_FLAG_NONE);
              if(size.x<=182)break;
           }
        }
        lv_image_set_src(headsym,&img_pin);
        ink(headsym,pk->mobile?COLOR_OK:0xaaa1be);
        lv_obj_set_width(title,188);
        lv_obj_align(title,LV_ALIGN_TOP_MID,21,35);
        lv_obj_align(headsym,LV_ALIGN_TOP_MID,-(size.x+10)/2,34);
    }
    else if(tab==2&&count){
       lv_obj_align(headsym,LV_ALIGN_TOP_MID,-72,42);
       int minutes=(int)((now-pk->notetime[idx])/60);
       snprintf(buf,sizeof(buf),"%d / %d   %dm",idx+1,count,minutes);
    }else snprintf(buf,sizeof(buf),"%d / %d",count?idx+1:0,count);
    set_label(title,buf);
 }
 int xpos[]={-105,-43,0,43,105};
 for(int i=0;i<5;i++){
    lv_obj_set_flag(digit[i],LV_OBJ_FLAG_HIDDEN,tab!=0);
    if(!tab){lv_image_set_src(digit[i],nums[hr[i]==':'?10:hr[i]=='-'?11:hr[i]-'0']);lv_obj_align(digit[i],LV_ALIGN_TOP_MID,xpos[i]+(dock?(tm.tm_min%3-1)*3:0),116+(dock?(tm.tm_min%5-2):0));}
 }
 bool forecast=tab==1&&pk->updated;
 bool fresh=forecast&&pk->wx==200&&now-pk->updated<=7200;
 lv_obj_set_flag(todaybg,LV_OBJ_FLAG_HIDDEN,!fresh);
 for(int i=0;i<7;i++){
    lv_obj_t *l=linep[i],*a=leftcol[i],*b=rightcol[i],*g=sym[i];
    int y=90+i*41;
    bool row=forecast;
    lv_obj_set_flag(datelab[i],LV_OBJ_FLAG_HIDDEN,!row);lv_obj_set_flag(hotlab[i],LV_OBJ_FLAG_HIDDEN,!row);
    lv_obj_set_style_text_font(l,row?&lv_font_montserrat_20:&pkfont,0);
    lv_obj_set_flag(a,LV_OBJ_FLAG_HIDDEN,!row);lv_obj_set_flag(b,LV_OBJ_FLAG_HIDDEN,!row);
    lv_obj_set_flag(g,LV_OBJ_FLAG_HIDDEN,true);
    lv_obj_set_flag(l,LV_OBJ_FLAG_HIDDEN,true);
    buf[0]=0;
    int x=0,w=330,h=32;uint32_t tone=COLOR_TEXT;
    const lv_image_dsc_t *ic=NULL;int gx=0,gy=y-2;uint32_t gc=0xcdb7ff;
    if(row){
       if(i==6){
          lv_obj_t *fx[]={a,datelab[i],b};
          int widths[]={54,60,60},centers[]={-137,-70,133};
          for(int j=0;j<3;j++){
             lv_obj_set_size(fx[j],widths[j],32);
             lv_obj_align(fx[j],LV_ALIGN_TOP_MID,centers[j],91+i*41);
          }
          lv_obj_set_style_text_color(datelab[i],lv_color_hex(0xb3a6d4),0);
          lv_obj_set_style_text_align(b,LV_TEXT_ALIGN_RIGHT,0);
       }
       forecast_day d=pk->days[i];
       y=91+i*41;
       lv_obj_set_style_text_color(a,lv_color_hex(!i&&fresh?COLOR_OK:COLOR_TEXT),0);
       set_label(a,pkWeek[d.wd]);
       snprintf(buf,sizeof(buf),"%02d/%02d",d.mm,d.dd);set_label(datelab[i],buf);
       snprintf(buf,sizeof(buf),"%d%%",d.rain);set_label(b,buf);
       lv_obj_set_style_text_color(b,lv_color_hex(d.rain>=50?COLOR_OK:0xc1b6df),0);
       ic=sky(d.code);gx=-16;gy=y-4;gc=d.code<=2?0xffce76:0xbfb2ff;
       snprintf(buf,sizeof(buf),"%d",d.hi);set_label(hotlab[i],buf);
       tone=0xaac6ff;x=30;w=44;snprintf(buf,sizeof(buf),"%d",d.lo);
    }else if(!tab){
       if(i==0&&timed){ic=&img_sun;gx=-108;gy=78;gc=0xffcb77;snprintf(buf,sizeof(buf),"%s   %02d / %02d",pkWeek[tm.tm_wday],tm.tm_mon+1,tm.tm_mday);tone=0xcab7fa;y=81;}
       if(i==1&&pk->updated){
          forecast_day d=pk->days[0];ic=sky(d.code);gx=-107;gy=230;gc=d.code<=2?0xffce76:0xc3b4ff;
          x=22;y=232;snprintf(buf,sizeof(buf),"%d~%d°    %d%%",d.lo,d.hi,d.rain);
       }

    }else if(tab==6){
       if(i==0){
          y=96;gy=y-2;gx=-129;x=18;w=268;
          int d=0;
          while(d<7&&(!timed||!pk->updated||pk->days[d].mm!=tm.tm_mon+1||pk->days[d].dd!=tm.tm_mday))d++;
          if(d<7){
             forecast_day f=pk->days[d];ic=sky(f.code);gc=f.code<=2?0xffcd73:0xcbb9ff;
             snprintf(buf,sizeof(buf),"%d ~ %d°    %d%%%s",f.lo,f.hi,f.rain,now-pk->updated>7200?" !":"");
          }else{ic=&img_cloud;strcpy(buf,"--");}
       }else if(i==1){
          y=142;gy=140;gx=-96;x=-53;w=52;ic=&img_cal;
          snprintf(buf,sizeof(buf),"%d",pk->items);if(!pk->calendar)strcpy(buf,"--");
       }else if(i==2){
          y=142;gy=140;gx=45;x=90;w=52;ic=&img_bell;gc=COLOR_OK;
          snprintf(buf,sizeof(buf),"%d",unread);
       }else if(i==3||i==5){
          y=i==3?190:273;tone=0xbca8ed;
          lv_obj_set_style_text_font(l,&lv_font_montserrat_20,0);
          int date=i==3?market.day:market.fxday;
          bool err=i==3?market.index_error:market.fx_error;
          snprintf(buf,sizeof(buf),"%s    %02d/%02d%s",i==3?"TAIEX":"TWD",date/100%100,date%100,err?" !":"");
          if(!date)snprintf(buf,sizeof(buf),"%s   %s",i==3?"TAIEX":"TWD",err?"!":"...");
       }else if(i==4){
          y=221;
          if(market.day){
             tone=market.points>0?0xff849c:market.points<0?COLOR_OK:COLOR_TEXT;
             snprintf(buf,sizeof(buf),"%.2f    %+.2f%%",market.index,market.pct);
          }else strcpy(buf,"--");
       }else{
          lv_obj_t *fx[]={a,datelab[i],b};
          double rates[]={market.usd,market.jpy,market.cny};
          const char *codes[]={"USD","JPY","CNY"};
          const int precision[]={3,5,4};
          for(int j=0;j<3;j++){
             char cell[48];
             snprintf(cell,sizeof(cell),"%s\n%.*f",codes[j],precision[j],rates[j]);
             if(!market.fxday)snprintf(cell,sizeof(cell),"%s\n--",codes[j]);
             lv_obj_set_style_text_align(fx[j],LV_TEXT_ALIGN_CENTER,0);
             lv_obj_set_style_text_color(fx[j],lv_color_hex(COLOR_TEXT),0);
             lv_obj_set_size(fx[j],112,56);
             lv_obj_align(fx[j],LV_ALIGN_TOP_MID,(j-1)*116,303);
             set_label(fx[j],cell);lv_obj_set_flag(fx[j],LV_OBJ_FLAG_HIDDEN,false);
          }
       }
    }else if(tab>=4){continue;}else if(tab==1){if(i==3){ic=&img_sync;gc=fetching?COLOR_OK:0xff9559;}}
    else if(i==1){
       if(count){strlcpy(buf,tab==2?pk->note[idx]:pk->event[idx],sizeof(buf));y=115;h=186;w=350;}
       else{ic=faces[tab];gy=165;gc=0x9384bb;y=210;strcpy(buf,"0");}
    }else if(i==6){ic=count>1?&img_next:&img_bt;gc=count>1||bluetooth.secure?COLOR_OK:COLOR_DIM;gy=316;}
    if(ic){lv_image_set_src(g,ic);ink(g,gc);lv_obj_align(g,LV_ALIGN_TOP_MID,gx,gy);lv_obj_remove_flag(g,LV_OBJ_FLAG_HIDDEN);}
    if(buf[0]){
       lv_obj_set_size(l,w,h);lv_obj_align(l,LV_ALIGN_TOP_MID,x,y);
       lv_obj_set_style_text_color(l,lv_color_hex(tone),0);set_label(l,buf);lv_obj_remove_flag(l,LV_OBJ_FLAG_HIDDEN);
    }
 }
 extra_render();
 if(tab==2&&count&&!hide)pk->unread&=~(1u<<idx);
 xSemaphoreGive(pklock);
}
static void pkbuild(const muse_home_geom_t *g){
 pk=heap_caps_calloc(1,sizeof(pocket),MALLOC_CAP_8BIT|MALLOC_CAP_SPIRAM);
 pklock=xSemaphoreCreateMutex();if(!pk||!pklock){pk=NULL;return;}
 pk->lat=2517;pk->lon=12144;
 pkfont=lv_font_montserrat_24;pkfont.fallback=&muse_font_cjk_16;
 badge=button_disc(pocket_face,g->button_x,g->button_y,g->button_d,COLOR_SPEAKER);
 badgeText=glyph(badge,&img_grid,0xd5c2ff);
 lv_obj_add_event_cb(badge,pkbutton,LV_EVENT_SHORT_CLICKED,NULL);
 inboxBtn=button_disc(pocket_face,-g->button_x,g->button_y,g->button_d,COLOR_SPEAKER);
 glyph(inboxBtn,&img_bell,0xd5c2ff);
 lv_obj_add_event_cb(inboxBtn,pkbutton,LV_EVENT_SHORT_CLICKED,NULL);
 counter=button_disc(inboxBtn,23,-23,32,0xff796e);
 lv_obj_remove_flag(counter,LV_OBJ_FLAG_CLICKABLE);
 lv_obj_set_ext_click_area(counter,0);
 lv_obj_set_style_border_width(counter,2,0);
 lv_obj_set_style_border_color(counter,lv_color_hex(COLOR_SPEAKER),0);
 counterLabel=lv_label_create(counter);lv_label_set_text(counterLabel,"1");
 lv_obj_set_style_text_font(counterLabel,&lv_font_montserrat_20,0);
 lv_obj_set_style_text_color(counterLabel,lv_color_hex(0x210f21),0);
 lv_obj_remove_flag(counterLabel,LV_OBJ_FLAG_CLICKABLE);lv_obj_center(counterLabel);
 lv_obj_add_flag(counter,LV_OBJ_FLAG_HIDDEN);
 lv_timer_create(pkupdate,250,NULL);
}

void pocket_build(lv_obj_t *face){
    /* Both local speech and the cloud credentials use the font reader task.
     * Start it on boot even when the UI has only rendered Latin text. */
    extern int eric_font_ready(void);
    eric_font_ready();
    pocket_face=face;
    const muse_home_geom_t geom={.button_x=172,.button_y=28,.button_d=76};
    pkbuild(&geom);
}

static void bench_build(const muse_home_geom_t *g, int lock_top);

/* How wide a line centred across rows y1-y2 can be, up to w, 4 px beside any rim hint's 36 px box on those rows
 * (muse_ui.c draws them; a turned screen can bring one up to the time's band). */
static int rim_clear_w(int w, int y1, int y2)
{
    const muse_button_hint_t *const hints[] = { &muse_board->talk_hint, &muse_board->speaker_hint,
                                                &muse_board->power_hint };
    for (size_t i = 0; muse_board->rim_controls && i < 3; i++) {
        if (hints[i]->align != LV_ALIGN_CENTER) {
            continue;
        }
        int x1 = (s_w - 36) / 2 + hints[i]->x, top = (s_h - 36) / 2 + hints[i]->y;
        if (top > y2 || top + 35 < y1) {
            continue;
        }
        int half = x1 >= s_w / 2 ? x1 - 4 - s_w / 2 : s_w / 2 - 1 - 4 - (x1 + 35);
        w = 2 * half < w ? 2 * half : w;
    }
    return w > 0 ? w : 0;
}

void muse_home_build(lv_obj_t *face, const muse_home_geom_t *g)
{
    s_g = *g;
    s_w = muse_board->width;
    s_h = muse_board->height;
    float k = g->short_side / 466.0f;

    s_root = lv_obj_create(face);
    lv_obj_remove_style_all(s_root);
    lv_obj_set_size(s_root, lv_pct(100), lv_pct(100));
    lv_obj_remove_flag(s_root, LV_OBJ_FLAG_SCROLLABLE);
    /* A tap on the home outside Speaker, Call and the hold region: the happy
     * bounce. Swipes still reach the pager (gesture bubble). */
    lv_obj_add_flag(s_root, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_EVENT_BUBBLE | LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(s_root, on_home_tap, LV_EVENT_SHORT_CLICKED, NULL);

    build_top_row(s_root);

    /* The time and the date placed by their ink: the digits' top at time_top,
     * the capitals' at date_top, in the panel's type set. */
    const muse_type_t *type = muse_type(g->short_side);
    s_time = lv_label_create(s_root);
    lv_obj_set_style_text_font(s_time, type->time, 0);
    lv_obj_set_style_text_color(s_time, lv_color_hex(COLOR_TEXT), 0);
    lv_label_set_text(s_time, "");
    lv_obj_align(s_time, LV_ALIGN_TOP_MID, 0, g->time_top - muse_type_ink_top(type->time, '0'));

    int line_top = g->date_top - muse_type_ink_top(type->date, 'H');
    s_line = lv_label_create(s_root);
    s_line_color = UINT32_MAX;
    lv_obj_set_style_text_font(s_line, type->date, 0);
    lv_obj_set_style_text_color(s_line, lv_color_hex(COLOR_DIM), 0);
    lv_obj_set_style_text_align(s_line, LV_TEXT_ALIGN_CENTER, 0);
    /* Between the StopWatch's rim key icons (+-144 px at 466) where it has them. */
    lv_obj_set_width(s_line, (int)lroundf((muse_board->rim_controls ? 240 : 330) * k));
    lv_obj_set_height(s_line, lv_font_get_line_height(type->date));   /* one line, never wrapping into Muse */
    lv_label_set_long_mode(s_line, LV_LABEL_LONG_MODE_DOTS);
    s_line_caps_top = g->date_top;
    lv_label_set_text(s_line, "");
    lv_obj_align(s_line, LV_ALIGN_TOP_MID, 0, line_top);
    s_line_y = line_top + lv_font_get_line_height(type->date) / 2 - s_h / 2;

    /* Not set up: "Open Muse app" in the
     * small role, dim, in the time's band; the device's name as the phone
     * lists it on the date line, in the info font, white. On the StopWatch
     * the date line runs into the rim key hints: the name sits just below
     * them. */
    s_state = lv_label_create(s_root);
    lv_obj_set_style_text_font(s_state, type->small, 0);
    lv_obj_set_style_text_color(s_state, lv_color_hex(COLOR_DIM), 0);
    lv_label_set_text(s_state, "");
    int state_y = g->state_top - muse_type_ink_top(type->small, 'H');
    lv_obj_align(s_state, LV_ALIGN_TOP_MID, 0, state_y);
    int state_w = rim_clear_w(s_w, state_y, state_y + lv_font_get_line_height(type->small) - 1);
    int name_top = g->name_top;
    if (state_w < s_w) {   /* a turned StopWatch's rim hints on its line: it wraps between them */
        lv_obj_set_width(s_state, state_w);
        lv_obj_set_style_text_align(s_state, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_long_mode(s_state, LV_LABEL_LONG_MODE_WRAP);
        /* ...and the name starts 4 px below its last line, whichever it says (muse_home_tick) */
        static const char *const SAYS[] = { "Open Muse app", "SDK token needed" };
        for (size_t i = 0; i < sizeof(SAYS) / sizeof(SAYS[0]); i++) {
            lv_point_t sz;
            lv_text_get_size(&sz, SAYS[i], type->small, 0, 0, state_w, LV_TEXT_FLAG_NONE);
            name_top = state_y + sz.y + 4 > name_top ? state_y + sz.y + 4 : name_top;
        }
    }
    int hint_y = muse_board->talk_hint.y < muse_board->speaker_hint.y ? muse_board->talk_hint.y
                                                                      : muse_board->speaker_hint.y;
    if (muse_board->rim_controls && hint_y < 0) {   /* a turned screen can put both hints low */
        int below = s_h / 2 + hint_y + 18 + 4;   /* the 36 px hint box's bottom, 4 px clear */
        name_top = below > name_top ? below : name_top;
    }
    s_name = lv_label_create(s_root);
    lv_obj_set_style_text_font(s_name, type->date, 0);
    lv_obj_set_style_text_color(s_name, lv_color_hex(COLOR_TEXT), 0);
    lv_obj_set_style_text_align(s_name, LV_TEXT_ALIGN_CENTER, 0);
    {
        double a = muse_home_safe_half(name_top, g->ring);
        double b = muse_home_safe_half(name_top + g->date_caps, g->ring);
        lv_obj_set_width(s_name, (int)(2 * (a < b ? a : b)));
    }
    lv_obj_set_height(s_name, lv_font_get_line_height(type->date));
    lv_label_set_long_mode(s_name, LV_LABEL_LONG_MODE_DOTS);
    lv_label_set_text(s_name, "");
    lv_obj_align(s_name, LV_ALIGN_TOP_MID, 0, name_top - muse_type_ink_top(type->date, 'H'));

    /* The hold region: a disc over Muse, clear of both buttons. */
    s_hold = lv_obj_create(face);
    lv_obj_remove_style_all(s_hold);
    lv_obj_set_size(s_hold, g->hold_d, g->hold_d);
    lv_obj_set_style_radius(s_hold, LV_RADIUS_CIRCLE, 0);
    lv_obj_remove_flag(s_hold, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_hold, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_align(s_hold, LV_ALIGN_CENTER, 0, g->muse_y);
    static const lv_event_code_t HOLD_EVENTS[] = { LV_EVENT_PRESSED, LV_EVENT_PRESSING, LV_EVENT_RELEASED,
                                                   LV_EVENT_PRESS_LOST, LV_EVENT_SHORT_CLICKED };
    for (size_t i = 0; i < sizeof(HOLD_EVENTS) / sizeof(HOLD_EVENTS[0]); i++) {
        lv_obj_add_event_cb(s_hold, on_hold, HOLD_EVENTS[i], NULL);
    }

    if (muse_board->audio_init) {
        s_spk = button_disc(s_root, -g->button_x, g->button_y, g->button_d, COLOR_SPEAKER);
        s_spk_icon = muse_icon_create(s_spk, MUSE_ICON_VOLUME_UP, muse_icon_button_glyph(g->button_d), 0xffffff);
        lv_obj_add_event_cb(s_spk, on_speaker, LV_EVENT_SHORT_CLICKED, NULL);
        lv_obj_add_event_cb(s_spk, on_speaker, LV_EVENT_LONG_PRESSED, NULL);
        show_speaker();
    }
#if CONFIG_MUSE_GADGET_BLE_LIVE_CALL
    if (muse_call_supported()) {
        s_call = button_disc(s_root, g->button_x, g->button_y, g->button_d, COLOR_CALL);
        s_call_icon = muse_icon_create(s_call, MUSE_ICON_CALL, muse_icon_button_glyph(g->button_d), 0xffffff);
        int rw = (g->call_ring_d - g->button_d - 4) / 2;
        s_call_ring = lv_arc_create(s_root);
        lv_obj_set_size(s_call_ring, g->call_ring_d, g->call_ring_d);
        lv_obj_align(s_call_ring, LV_ALIGN_CENTER, g->button_x, g->button_y);
        lv_arc_set_rotation(s_call_ring, 270);
        lv_arc_set_bg_angles(s_call_ring, 0, 360);
        lv_arc_set_range(s_call_ring, 0, 1000);
        lv_arc_set_value(s_call_ring, 0);
        lv_obj_remove_style(s_call_ring, NULL, LV_PART_KNOB);
        lv_obj_remove_flag(s_call_ring, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_arc_opa(s_call_ring, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_arc_width(s_call_ring, rw, LV_PART_INDICATOR);
        lv_obj_set_style_arc_color(s_call_ring, lv_color_hex(0xffffff), LV_PART_INDICATOR);
        lv_obj_set_style_arc_rounded(s_call_ring, false, LV_PART_INDICATOR);
        lv_obj_add_flag(s_call_ring, LV_OBJ_FLAG_HIDDEN);
        static const lv_event_code_t CALL_EVENTS[] = { LV_EVENT_PRESSED, LV_EVENT_PRESSING, LV_EVENT_RELEASED,
                                                       LV_EVENT_PRESS_LOST };
        for (size_t i = 0; i < sizeof(CALL_EVENTS) / sizeof(CALL_EVENTS[0]); i++) {
            lv_obj_add_event_cb(s_call, on_call, CALL_EVENTS[i], NULL);
        }
        show_call();
    }
#endif
    /* No Live call on this board: no Call disc at all. */
    /* The passcode's locked face: a
     * lock glyph (Material lock, #8B84A8) 6.2 % of S where the page dots
     * were, its bottom on theirs. */
    int box = pr(0.062 * g->short_side);
    box = box < 14 ? 14 : box;
    s_lock = muse_icon_create(s_root, MUSE_ICON_LOCK, box, COLOR_DIM);
    lv_obj_align(s_lock, LV_ALIGN_CENTER, 0, (int)lround(g->dot_cy - box / 2.0 + g->dot_d / 2.0 - s_h / 2.0));
    lv_obj_add_flag(s_lock, LV_OBJ_FLAG_HIDDEN);
    bench_build(g, (int)lround(g->dot_cy + g->dot_d / 2.0 - box));
}

void muse_home_set_locked(bool locked)
{
    s_locked = locked;
    if (!s_root) {
        return;
    }
    if (locked) {
        hold_release();
        slider_close();
    }
    /* No Speaker or Call buttons (nothing on it starts a turn or a call), no
     * hold region; the lock glyph instead of the page dots (muse_ui.c). */
    lv_obj_t *const objs[] = {
        s_spk,
#if CONFIG_MUSE_GADGET_BLE_LIVE_CALL
        s_call,
#endif
        s_hold,
    };
    for (size_t i = 0; i < sizeof(objs) / sizeof(objs[0]); i++) {
        if (objs[i]) lv_obj_set_flag(objs[i], LV_OBJ_FLAG_HIDDEN, locked);
    }
#if CONFIG_MUSE_GADGET_BLE_LIVE_CALL
    if (s_call_ring && locked) lv_obj_add_flag(s_call_ring, LV_OBJ_FLAG_HIDDEN);
#endif
    lv_obj_set_flag(s_lock, LV_OBJ_FLAG_HIDDEN, !locked);
}

/* ---- the bench mark (bench.out=1) ----------------------------------------
 *
 * "Bench" in amber, the board's small type, in the page dots' place (the
 * dots hide while it shows), one line above the lock glyph on the locked
 * face: on LVGL's top layer, so it stands over every screen LVGL draws (the
 * home and its talk screen, the calling screen, the call's face, Settings);
 * over a call's video muse_call.c draws the same glyphs into each frame
 * (muse_home_bench_mark). Shown while the switch is on for the connected
 * central (mg_ble's bench_mark), so wherever the mic can send to an
 * unproven central it says so.
 */
#define COLOR_BENCH 0xffb43c
static lv_obj_t *s_bench;
static volatile bool s_bench_want;
static bool s_bench_shown, s_bench_raised;
static int s_bench_x, s_bench_y, s_bench_y_locked;   /* the label's top left on the screen */
static const lv_font_t *s_bench_font;

static void bench_build(const muse_home_geom_t *g, int lock_top)
{
    s_bench_font = muse_type(g->short_side)->small;
    lv_point_t sz;
    lv_text_get_size(&sz, MUSE_HOME_BENCH_TEXT, s_bench_font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    s_bench_x = (s_w - sz.x) / 2;
    s_bench_y = g->dot_cy - sz.y / 2;                         /* centered on the dots' row */
    s_bench_y_locked = lock_top - clampi(pr(0.01 * g->short_side), 2, 100) - sz.y;   /* above the lock glyph */
    if (!s_bench) {
        s_bench = lv_label_create(lv_layer_top());
        lv_obj_remove_flag(s_bench, LV_OBJ_FLAG_CLICKABLE);
    }
    lv_label_set_text(s_bench, MUSE_HOME_BENCH_TEXT);
    lv_obj_set_style_text_font(s_bench, s_bench_font, 0);
    lv_obj_set_style_text_color(s_bench, lv_color_hex(COLOR_BENCH), 0);
    lv_obj_set_size(s_bench, sz.x, sz.y);
    lv_obj_set_pos(s_bench, s_bench_x, s_bench_y);
    lv_obj_set_flag(s_bench, LV_OBJ_FLAG_HIDDEN, !s_bench_shown);
}

void muse_home_set_bench(bool on)
{
    s_bench_want = on;   /* muse_home_bench_tick shows it (LVGL task) */
}

void muse_home_bench_tick(void)
{
    if (!s_bench) {
        return;
    }
    bool on = s_bench_want, raised = s_lock && !lv_obj_has_flag(s_lock, LV_OBJ_FLAG_HIDDEN);
    if (on != s_bench_shown) {
        ESP_LOGI(TAG, "Bench mark %s (bench switch %s for the connected central)", on ? "on" : "off",
                 on ? "on" : "off");
        lv_obj_set_flag(s_bench, LV_OBJ_FLAG_HIDDEN, !on);
        s_bench_shown = on;
    }
    if (raised != s_bench_raised) {
        lv_obj_set_y(s_bench, raised ? s_bench_y_locked : s_bench_y);
        s_bench_raised = raised;
    }
}

bool muse_home_bench_shown(void)
{
    return s_bench_shown;
}

bool muse_home_bench_mark(int *x, int *y, const lv_font_t **font, uint32_t *rgb)
{
    if (!s_bench_font || !s_bench_want) {
        return false;
    }
    *x = s_bench_x;
    *y = s_bench_y;   /* over video (never the locked face) */
    *font = s_bench_font;
    *rgb = COLOR_BENCH;
    return true;
}

void muse_home_set_hidden(bool hidden)
{
    if (s_root) {
        lv_obj_set_flag(s_root, LV_OBJ_FLAG_HIDDEN, hidden);
    }
}

bool muse_home_clock_shown(void)
{
    return s_root && s_time && !lv_obj_has_flag(s_root, LV_OBJ_FLAG_HIDDEN) && lv_label_get_text(s_time)[0] != 0;
}

int muse_home_line_y(void)
{
    return s_line_y;
}

/* ---- every tick ------------------------------------------------------------ */

static void set_label(lv_obj_t *l, const char *text)
{
    if (strcmp(lv_label_get_text(l), text) != 0) {
        lv_label_set_text(l, text);
    }
}

/* The info font, or a step smaller where the text doesn't fit the line's
 * width (between the StopWatch's rim keys, or a round panel's chord: the
 * Balance rule's shrink order), keeping its capitals' top where they were. */
static void fit_label(lv_obj_t *l, const char *text, int caps_top)
{
    const muse_type_t *type = muse_type(s_g.short_side);
    const lv_font_t *fonts[] = { type->date, type->conn, type->row };
    int w = lv_obj_get_style_width(l, 0);
    const lv_font_t *f = fonts[2];
    for (size_t i = 0; i < 3; i++) {
        lv_point_t sz;
        lv_text_get_size(&sz, text, fonts[i], 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        if (sz.x <= w) {
            f = fonts[i];
            break;
        }
    }
    if (lv_obj_get_style_text_font(l, 0) != f) {
        lv_obj_set_style_text_font(l, f, 0);
        lv_obj_set_height(l, lv_font_get_line_height(f));
        lv_obj_align(l, LV_ALIGN_TOP_MID, 0, caps_top - muse_type_ink_top(f, 'H'));
    }
    set_label(l, text);
}


void muse_home_tick(const muse_home_state_t *st)
{
    if (!s_root) {
        return;
    }
    s_talks = st->talks;
    s_token = st->token;
    if (s_press.down && !s_talks) {
        hold_release();
    }
    tick_battery();
    top_tick();

    /* The time, once the phone has set the clock (hidden until then), and
     * never while the gadget isn't set up (the name stands in). */
    struct tm tm;
    char buf[48] = "";
    bool synced = muse_clock_local(&tm);
    if (synced && st->token) {
        if (muse_clock_24h()) {
            strftime(buf, sizeof(buf), "%H:%M", &tm);
        } else {
            int h = tm.tm_hour % 12;
            snprintf(buf, sizeof(buf), "%d:%02d", h ? h : 12, tm.tm_min);
        }
    }
    set_label(s_time, buf);

    /* The state line: a fresh caption, else the link's state, else the date.
     * The read stays unconditional, so a reply caption's turn flag is taken
     * when it is written (the locked home hides a turn's reply whenever it
     * shows); covered (Settings, the keypad, an app, an image over the face),
     * the display window and a pending hint's stay start at the first show,
     * and a repeated write of the same text re-arms the window. */
    uint32_t now = lv_tick_get();
    static bool s_caption_waiting;
    static uint32_t s_caption_writes_seen;
    uint32_t writes = muse_state_caption_writes();
    bool rewritten = writes != s_caption_writes_seen;
    s_caption_writes_seen = writes;
    if (muse_state_caption(s_caption, sizeof(s_caption), &s_caption_version)) {
        muse_mode_t m = muse_state_mode(NULL);
        s_caption_turn = m == MUSE_MODE_THINKING || m == MUSE_MODE_SPEAKING;
        muse_text_sentence_case(s_caption);   /* captions in sentence case */
        s_caption_waiting = true;
    } else if (rewritten && s_caption[0]) {
        s_caption_waiting = true;   /* written again, the same text: asked again */
    }
    if (st->on_show && s_caption_waiting) {
        s_caption_at = now;
        s_caption_waiting = false;
    }
    const char *line;
    uint32_t color = COLOR_DIM;
    char date[32] = "";
    /* No SDK token keeps the Muse identity and
     * says so here until one is stored (the app can't finish setup without it). */
    bool no_sdk_token = !muse_link_sdk_token();
    /* Locked, no reply text on the screen; low battery and the
     * rest of the captions still show. */
    if (s_caption[0] && lv_tick_diff(now, s_caption_at) < CAPTION_SHOW_MS && !(s_locked && s_caption_turn)) {
        line = s_caption;
        color = COLOR_TEXT;
        if (st->on_show) {
            muse_state_caption_shown();   /* the state line has it on show: a pending hint's stay runs */
        }
    } else if (!st->token) {
        line = "";   /* not set up: the name has the date line */
    } else if (st->link) {
        line = st->link;
    } else if (no_sdk_token) {
        line = "SDK token needed";
        color = COLOR_TEXT;
    } else {
        if (synced) {
            strftime(date, sizeof(date), "%a %b %e", &tm);
            /* "%e" pads single days with a space: "Oct  8" -> "Oct 8". */
            char *dbl = strstr(date, "  ");
            if (dbl) memmove(dbl, dbl + 1, strlen(dbl));
        }
        line = date;
    }
    fit_label(s_line, line, s_line_caps_top);
    /* A style set invalidates the label even with the same value: only on a
     * change, or the date line redraws on every tick (a release candidate's bug). */
    if (color != s_line_color) {
        s_line_color = color;
        lv_obj_set_style_text_color(s_line, lv_color_hex(color), 0);
    }
    /* The name without "MuseGadget-": M5SW-43A0E4, as Connect a device lists it. */
    const char *name = "";
    if (!st->token && st->name) {
        name = st->name;
        if (!strncmp(name, "MuseGadget-", 11)) name += 11;
    }
    set_label(s_name, name);
    set_label(s_state, st->token ? "" : no_sdk_token ? "SDK token needed" : "Open Muse app");   /* keyed on the stored token, not the clock */

    if (s_spk) {
        static int shown = -1;
        int on = muse_settings_speaker_on();
        if (on != shown) {
            shown = on;
            show_speaker();
        }
        /* Speaker stays where the home has it, set up or not:
         * it's the device's own volume. */
    }
    if (s_slider_box && !lv_obj_has_flag(s_slider_box, LV_OBJ_FLAG_HIDDEN) &&
        lv_tick_elaps(s_slider_touched) > SLIDER_SHOW_MS && !lv_obj_has_state(s_slider, LV_STATE_PRESSED)) {
        slider_close();
    }
#if CONFIG_MUSE_GADGET_BLE_LIVE_CALL
    if (s_call) {
        show_call();
    }
#endif
}

static bool status_bench_point(muse_touch_gesture_t *g);

/* Bench (the console's tap=home.*): "status" (the Status page's connection
 * row), "speaker" (a tap opens the slider),
 * "speaker.hold" (the long press that mutes and unmutes), "slider<N>" (the
 * open slider dragged to N). LVGL task. */
bool muse_home_bench_point(const char *what, muse_touch_gesture_t *g)
{
    if (!strcmp(what, "status")) {
        return status_bench_point(g);   /* the Status page's connection row */
    }
    if (!strcmp(what, "speaker")) {
        return muse_touch_tap_obj(s_spk, MUSE_TOUCH_TAP_MS, g);
    }
    if (!strcmp(what, "speaker.hold")) {
        return muse_touch_tap_obj(s_spk, MUSE_TOUCH_HOLD_MS, g);
    }
    if (!strncmp(what, "slider", 6) && what[6] >= '0' && what[6] <= '9') {
        if (!s_slider_box || lv_obj_has_flag(s_slider_box, LV_OBJ_FLAG_HIDDEN)) {
            return false;
        }
        return muse_touch_slide_obj(s_slider, atoi(what + 6), g);
    }
    return false;
}

/* ---- Status --------------------------------------------------------- */

static lv_obj_t *s_st_conn, *s_st_batt, *s_st_id, *s_st_vol, *s_st_fw;
/* The connection row (muse_status_conn.h): its font for fitting, the
 * tap's toggle, whether a tap has anything to show, the last refresh. */
static const lv_font_t *s_st_conn_font;
/* Its layouts (muse_status_wrap): one line at its row (y1, w1) in the
 * connection font, or two, the first a line higher where the page has room
 * (y2; widths w2a, w2b: a round panel's chord at each line), in that font or,
 * when two lines of it still can't hold the whole text, the rows' smaller
 * one (the shrink order fit_label uses). The text shown and its layout. */
typedef struct {
    const lv_font_t *font;
    int y2, w2a, w2b;
} st_two_t;
static int s_st_y1, s_st_w1, s_st_layout;
static st_two_t s_st_two[2];
static char s_st_shown[MUSE_STATUS_LINE_MAX];
static muse_status_tap_t s_st_tap;
static bool s_st_has_detail, s_st_detail_was;
static int64_t s_st_conn_ms;
static bool s_st_conn_due = true;
static uint32_t s_st_conn_color = 0xFFFFFFFFu;

/* Half the panel's visible width at row y, inset px in from its edge
 * horizontally. */
double muse_home_safe_half(double y, double inset)
{
    int w = muse_board->width, h = muse_board->height;
    if (muse_board->round) {
        double r = (w < h ? w : h) / 2.0, dy = fabs(y - h / 2.0);
        double c = dy < r ? sqrt(r * r - dy * dy) : 0;
        return c > inset ? c - inset : 0;
    }
    double r = muse_board->corner_px;
    if (r > 0 && (y < r || y > h - r)) {
        double yc = y < r ? r : h - r, dy = fabs(y - yc);
        if (dy >= r - inset) return 0;
        return w / 2.0 - r + sqrt((r - inset) * (r - inset) - dy * dy);
    }
    return w / 2.0 - inset;
}

static int64_t st_now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

/* The row's width in the label's font (muse_status_wrap). */
static int st_measure(const char *text, void *ctx)
{
    lv_point_t sz;
    lv_text_get_size(&sz, text, (const lv_font_t *)ctx, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return sz.x;
}

/* The row's text on one line, or wrapped onto two (never
 * "...", the whole name readable): the label moves up a line and
 * widens to the wider of the two lines' chords; each line centered. Only on
 * a change (the wrap measures each character). LVGL task. */
static void status_conn_show(const char *text)
{
    if (s_st_layout && !strcmp(text, s_st_shown)) {
        return;
    }
    strlcpy(s_st_shown, text, sizeof(s_st_shown));
    int layout = 0;   /* 0: one line; 1 + i: two lines in s_st_two[i] */
    if (st_measure(text, (void *)s_st_conn_font) <= s_st_w1) {
        set_label(s_st_conn, text);
    } else {
        char l1[MUSE_STATUS_LINE_MAX], l2[MUSE_STATUS_LINE_MAX], both[2 * MUSE_STATUS_LINE_MAX];
        for (int i = 0; i < 2; i++) {
            const st_two_t *t = &s_st_two[i];
            int r = muse_status_wrap(text, t->w2a, t->w2b, st_measure, (void *)t->font, l1, l2, sizeof(l1));
            layout = 1 + i;
            if (r != MUSE_STATUS_WRAP_CUT) {
                break;   /* whole in this font */
            }
        }
        snprintf(both, sizeof(both), l2[0] ? "%s\n%s" : "%s", l1, l2);
        set_label(s_st_conn, both);
    }
    if (layout + 1 != s_st_layout) {
        s_st_layout = layout + 1;
        const lv_font_t *font = layout ? s_st_two[layout - 1].font : s_st_conn_font;
        const st_two_t *t = layout ? &s_st_two[layout - 1] : NULL;
        lv_obj_set_style_text_font(s_st_conn, font, 0);
        lv_obj_set_width(s_st_conn, !t ? s_st_w1 : t->w2a > t->w2b ? t->w2a : t->w2b);
        lv_obj_align(s_st_conn, LV_ALIGN_TOP_MID, 0, (t ? t->y2 : s_st_y1) - muse_type_ink_top(font, 'H'));
    }
}

/* The connection row's text and color: who is connected, or after a
 * tap the app and its version (Wi-Fi: the address and signal). Refreshed
 * every 250 ms while Status shows, and at once after a tap. LVGL task. */
static void status_conn(void)
{
    int64_t now = st_now_ms();
    bool detail = muse_status_detail_shown(&s_st_tap, now);
    if (!s_st_conn_due && detail == s_st_detail_was && now - s_st_conn_ms < 250) {
        return;
    }
    s_st_conn_due = false;
    s_st_conn_ms = now;
    muse_conn_info_t ci = { .kind = MUSE_CONN_NONE };
    uint32_t color = COLOR_TEXT;
#if CONFIG_MUSE_GADGET_BLE_AUDIO
    mg_link_t link = mg_ble_link();
    mg_ble_peer_t peer;
    if (link == MG_LINK_READY) {
        mg_ble_peer(&peer);
        ci.kind = MUSE_CONN_APP;
        ci.gap_name = peer.gap_name;
        ci.app_name = peer.app_name;
        ci.app_version = peer.app_version;
        color = COLOR_CALL;   /* the reference's "Connected" green: the app is ready */
    }
#endif
    muse_wifi_status_t w;
    if (ci.kind == MUSE_CONN_NONE) {
        muse_wifi_status(&w);
        if (w.state == MUSE_WIFI_CONNECTED) {
            ci.kind = MUSE_CONN_WIFI;   /* a Wi-Fi gadget with no phone app: its network */
            ci.ssid = w.ssid;
            ci.ip = w.ip;
            ci.rssi = w.rssi;
        }
    }
    if (ci.kind == MUSE_CONN_NONE) {
#if CONFIG_MUSE_GADGET_BLE_AUDIO
        if (link == MG_LINK_SESSION || link == MG_LINK_CONNECTING) {
            ci.kind = MUSE_CONN_BT_ONLY;
        }
#else
        muse_ble_status_t b;
        muse_ble_status(&b);
        if (b.state == MUSE_BLE_CONNECTED) {
            ci.kind = MUSE_CONN_BT_ONLY;
        }
#endif
    }
    s_st_has_detail = ci.kind == MUSE_CONN_APP || ci.kind == MUSE_CONN_WIFI;
    if (!s_st_has_detail) {
        s_st_tap.detail = false;   /* nothing to show: the row as it is */
        detail = false;
    }
    s_st_detail_was = detail;
    char text[MUSE_STATUS_LINE_MAX];
    if (detail) {
        muse_status_detail_text(&ci, text, sizeof(text));
    } else {
        muse_status_conn_text(&ci, text, sizeof(text));
    }
    status_conn_show(text);
    /* A style set redraws the label even with the same value: only on a change. */
    if (color != s_st_conn_color) {
        s_st_conn_color = color;
        lv_obj_set_style_text_color(s_st_conn, lv_color_hex(color), 0);
    }
}

/* tap=home.status: the tap that shows the app's version. LVGL task. */
static bool status_bench_point(muse_touch_gesture_t *g)
{
    return s_st_conn && muse_touch_tap_obj(s_st_conn, MUSE_TOUCH_TAP_MS, g);
}

static void st_conn_clicked(lv_event_t *e)
{
    (void)e;
    muse_status_tap(&s_st_tap, st_now_ms(), s_st_has_detail);
    s_st_conn_due = true;
    status_conn();
}

/* Status: the title, the connection line, then
 * Battery / ID / Volume / FW in one column, the block centered between the
 * title and the page dots. */
static lv_obj_t *status_row(lv_obj_t *tile, const char *name, const lv_font_t *font, int x, int w, int y)
{
    lv_obj_t *n = lv_label_create(tile);
    lv_obj_set_style_text_font(n, font, 0);
    lv_obj_set_style_text_color(n, lv_color_hex(COLOR_DIM), 0);
    lv_label_set_text(n, name);
    lv_obj_set_pos(n, x, y);
    lv_obj_t *v = lv_label_create(tile);
    lv_obj_set_style_text_font(v, font, 0);
    lv_obj_set_style_text_color(v, lv_color_hex(COLOR_TEXT), 0);
    lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_width(v, w * 7 / 10);
    lv_label_set_long_mode(v, LV_LABEL_LONG_MODE_DOTS);
    lv_label_set_text(v, "");
    lv_obj_set_pos(v, x + w - w * 7 / 10, y);
    return v;
}

void muse_status_build(lv_obj_t *tile)
{
    int w = muse_board->width, h = muse_board->height;
    int S = w < h ? w : h;
    double s = S / 466.0;
    s = s < 0.5 ? 0.5 : s > 1.03 ? 1.03 : s;
    const muse_type_t *type = muse_type(S);
    muse_home_geom_t g;
    muse_home_geom(w, h, muse_board->round, muse_board->corner_px, &g);

    int title_top = clampi(pr(42 * s), 4, 1000), title_caps = clampi(pr(15 * s), 9, 1000);
    lv_obj_t *title = lv_label_create(tile);
    lv_obj_set_style_text_font(title, type->title, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(COLOR_ACCENT), 0);
    lv_label_set_text(title, "Status");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, title_top - muse_type_ink_top(type->title, 'H'));

    int conn_caps = clampi(pr(20 * s), 11, 1000), row_caps = clampi(pr(15 * s), 10, 1000);
    int pitch = clampi(pr(44 * s), row_caps * 2 + 6, 1000), gap_conn = clampi(pr(26 * s), row_caps, 1000);
    int title_bot = title_top + title_caps;
    int block = conn_caps + gap_conn + 3 * pitch + row_caps;
    int top = pr(title_bot + ((g.dot_cy - g.dot_d / 2.0) - title_bot - block) / 2.0);

    s_st_conn = lv_label_create(tile);
    lv_obj_set_style_text_font(s_st_conn, type->conn, 0);
    /* One line at its row; two (muse_status_wrap) start a line higher, into
     * the room above the block, as far as it goes keeping a gap under the
     * title (the second line takes the first's place, the rows stay). */
    int inset = pr(14 * s);
    s_st_y1 = top;
    s_st_w1 = (int)(2 * muse_home_safe_half(top + conn_caps / 2.0, inset));
    const lv_font_t *two_fonts[2] = { type->conn, type->row };
    for (int i = 0; i < 2; i++) {
        st_two_t *t = &s_st_two[i];
        int line_h = lv_font_get_line_height(two_fonts[i]);
        int caps = i ? row_caps : conn_caps;
        int room = top + conn_caps - caps - title_bot - clampi(pr(10 * s), 4, 1000);
        int up = room >= line_h ? line_h : room > 0 ? room : 0;
        t->font = two_fonts[i];
        t->y2 = top + conn_caps - caps - up;   /* line 2's capitals end where the one line's do */
        t->w2a = (int)(2 * muse_home_safe_half(t->y2 + caps / 2.0, inset));
        t->w2b = (int)(2 * muse_home_safe_half(t->y2 + line_h + caps / 2.0, inset));
    }
    s_st_layout = 0;
    s_st_shown[0] = 0;
    lv_obj_set_width(s_st_conn, s_st_w1);
    lv_obj_set_style_text_align(s_st_conn, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(s_st_conn, LV_LABEL_LONG_MODE_CLIP);
    lv_label_set_text(s_st_conn, "");
    lv_obj_align(s_st_conn, LV_ALIGN_TOP_MID, 0, top - muse_type_ink_top(type->conn, 'H'));
    /* A tap shows the app and its version (or Wi-Fi's address and signal)
     * for 5 s, or until the next tap. */
    s_st_conn_font = type->conn;
    lv_obj_add_flag(s_st_conn, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(s_st_conn, clampi(pr(12 * s), 6, 1000));
    lv_obj_add_event_cb(s_st_conn, st_conn_clicked, LV_EVENT_CLICKED, NULL);
    s_st_conn_due = true;
    s_st_conn_color = 0xFFFFFFFFu;

    int y = top + conn_caps + gap_conn;
    int col = pr(280 * s), m = clampi(pr(14 * s), 8, 1000);
    double colw = col;
    for (int i = 0; i < 4; i++) {
        double yy = y + i * pitch;
        double a = muse_home_safe_half(yy, m), b = muse_home_safe_half(yy + row_caps, m);
        double half = a < b ? a : b;
        if (2 * half < colw) colw = 2 * half;
    }
    int cw = (int)colw, x = (int)lround(w / 2.0 - colw / 2.0);
    int ink = muse_type_ink_top(type->row, 'H');
    s_st_batt = status_row(tile, "Battery", type->row, x, cw, y - ink);
    s_st_id = status_row(tile, "ID", type->row, x, cw, y + pitch - ink);
    s_st_vol = status_row(tile, "Volume", type->row, x, cw, y + 2 * pitch - ink);
    s_st_fw = status_row(tile, "FW", type->row, x, cw, y + 3 * pitch - ink);
    muse_status_tick();
}

void muse_status_tick(void)
{
    if (!s_st_conn) {
        return;
    }
    status_conn();

    char buf[40];
    muse_power_t p = muse_state_power();
    if (p.battery_pct < 0) {
        strlcpy(buf, p.usb ? "USB power" : "None", sizeof(buf));
    } else {
        snprintf(buf, sizeof(buf), "%d%%%s", p.battery_pct, p.charging ? ", charging" : "");
    }
    set_label(s_st_batt, buf);
    muse_ble_status_t bs;
    muse_ble_status(&bs);
    const char *tail = strrchr(bs.name, '-');
    set_label(s_st_id, tail && tail[1] ? tail + 1 : bs.name);
    if (!muse_board->audio_init) {
        set_label(s_st_vol, "No speaker");
    } else if (muse_settings_speaker_on()) {
        snprintf(buf, sizeof(buf), "%d%%", muse_settings_volume());
        set_label(s_st_vol, buf);
    } else {
        set_label(s_st_vol, "Muted");
    }
    set_label(s_st_fw, esp_app_get_description()->version);
}
