// Actual Core LVGL page construction and queued button navigation, dummy telemetry.
#include "lvgl.h"
#include "font_zh.h"
#include "app_printer.h"
#include "app_camera.h"
#include "app_identity.h"
#include "app_update.h"
#include "app_update_menu.h"
#include "app_config.h"
#include "app_mqtt.h"
#include "app_notify.h"
#include "app_reset_diag.h"
#include "app_reset_menu.h"
#include "app_settings.h"
#include "nvs.h"
#include "app_wifi.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#ifdef _MSC_VER
#include <crtdbg.h>
#include <stdlib.h>
#endif

static uint32_t clock_ms = 1000;
static int machine_count = 1;
static bambu_state_t states[8];
static unsigned refresh_requests;
static unsigned captured_frames;
static bool camera_active;
static unsigned camera_refresh_requests;
static bool restore_view;
static printer_view_config_t saved_view;
static uint8_t display_buffer[240 * 40 * 2];
static uint8_t screen[240 * 320 * 3];
static bool update_visible, update_notice;
static unsigned manual_requests;
static app_update_manual_result_t manual_result;
static bool time_ready;
static int battery_soc = 75;
static const char *reset_report;
static bool chinese_names;

static uint16_t saved_settings[2];
static bool settings_written, volume_written;
static uint8_t saved_key_volume;
static unsigned key_previews;
static unsigned settings_commits;

esp_err_t nvs_open(const char *name, nvs_open_mode_t mode, nvs_handle_t *handle)
{
    assert(!strcmp(name, "core_settings"));
    *handle = 1;
    return ESP_OK;
}

esp_err_t nvs_get_blob(nvs_handle_t handle, const char *key, void *out, size_t *size)
{
    if (!strcmp(key, "key_volume")) {
        if (!volume_written) return ESP_FAIL;
        assert(*size == sizeof(saved_key_volume));
        memcpy(out, &saved_key_volume, *size);
        return ESP_OK;
    }
    assert(!strcmp(key, "basic_v1"));
    if (!settings_written) return ESP_FAIL;
    assert(*size == sizeof(saved_settings));
    memcpy(out, saved_settings, *size);
    return ESP_OK;
}

esp_err_t nvs_set_blob(nvs_handle_t handle, const char *key, const void *value, size_t size)
{
    if (!strcmp(key, "key_volume")) {
        assert(size == sizeof(saved_key_volume));
        memcpy(&saved_key_volume, value, size);
        volume_written = true;
        return ESP_OK;
    }
    assert(!strcmp(key, "basic_v1") && size == sizeof(saved_settings));
    memcpy(saved_settings, value, size);
    settings_written = true;
    return ESP_OK;
}

esp_err_t nvs_commit(nvs_handle_t handle) { settings_commits++; return ESP_OK; }
void nvs_close(nvs_handle_t handle) {}
const char *esp_err_to_name(esp_err_t error) { (void)error; return "host fixture"; }

void app_reset_diag_format(char *out, size_t capacity)
{ snprintf(out, capacity, "%s", reset_report); }

void host_log(const char *tag, const char *format, ...) { (void)tag; (void)format; }
int64_t esp_timer_get_time(void) { return (int64_t)clock_ms * 1000; }
int app_mqtt_machine_count(void) { return machine_count; }
void app_mqtt_snapshot(int index, bambu_state_t *out)
{ assert(index >= 0 && index < machine_count); *out = states[index]; }
const char *app_mqtt_sn(int index)
{
    static const char *serials[] = {"CORE-HOST-1", "CORE-HOST-2", "CORE-HOST-3", "CORE-HOST-4",
                                    "CORE-HOST-5", "CORE-HOST-6", "CORE-HOST-7", "CORE-HOST-8"};
    assert(index >= 0 && index < machine_count); return serials[index];
}
const char *app_mqtt_name(int index)
{
    static const char *names[] = {"Fixture1", "Fixture2", "Fixture3", "Fixture4",
                                  "Fixture5", "Fixture6", "Fixture7", "Fixture8"};
    assert(index >= 0 && index < machine_count);
    if (chinese_names && index < 2) return index == 0 ? "艏艉試機" : "龍貓機";
    return names[index];
}
int app_mqtt_uptime_sec(void) { return 3600; }
void app_mqtt_request_now(int index)
{ assert(index >= 0 && index < machine_count); refresh_requests++; }
void app_notify_init(void) {}
void app_notify_key(void) { if (app_settings_key_sound() && app_settings_key_volume()) key_previews++; }
void app_notify_trigger(notify_kind_t kind)
{ assert(kind >= NOTIFY_FINISH && kind <= NOTIFY_PAUSE); }
bool app_wifi_connected(void) { return true; }
bool app_wifi_time_ready(void) { return time_ready; }
int app_wifi_rssi(void) { return -55; }
const char *app_wifi_current_ssid(void) { return "CoreHost"; }
void app_wifi_ip_str(char *out, int size) { snprintf(out, (size_t)size, "192.0.2.1"); }
int bsp_battery_soc(void) { return battery_soc; }
int bsp_battery_mv(void) { return 4000; }
bool bsp_battery_usb_connected(void) { return false; }
bool config_printer_view_load(printer_view_config_t *view)
{
    if (!restore_view) return false;
    *view = saved_view;
    return true;
}
bool config_printer_view_save(const printer_view_config_t *view)
{ saved_view = *view; return true; }
void app_camera_start(int machine, int x, int y, int width, int height)
{
    assert(machine >= 0 && machine < machine_count);
    assert(x == 0 && y == 92 && width == 240 && height == 135);
    camera_active = true;
}
void app_camera_stop(void) { camera_active = false; }
void app_camera_refresh(void) { assert(camera_active); camera_refresh_requests++; }
void app_camera_snapshot(camera_state_t *out)
{ *out = (camera_state_t){.status = CAMERA_UNCONFIGURED}; }

bool app_update_available(char version[APP_UPDATE_VERSION_LEN])
{
    if (update_visible) strcpy(version, "1.6.10");
    return update_visible;
}

bool app_update_claim_notice(char version[APP_UPDATE_VERSION_LEN])
{
    if (!update_notice || !app_update_available(version)) return false;
    update_notice = false;
    return true;
}

void app_update_request_manual(void)
{
    manual_requests++;
    manual_result = (app_update_manual_result_t){.state = APP_UPDATE_MANUAL_CHECKING};
}

app_update_manual_result_t app_update_manual_result(void) { return manual_result; }

static uint32_t ticks(void) { return clock_ms; }

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    const uint16_t *input = (const uint16_t *)pixels;
    for (int y = area->y1; y <= area->y2; y++) for (int x = area->x1; x <= area->x2; x++) {
        uint16_t value = *input++;
        assert(x >= 0 && x < 240 && y >= 0 && y < 320);
        uint8_t *out = &screen[(y * 240 + x) * 3];
        out[0] = (uint8_t)(((value >> 11) & 31) * 255 / 31);
        out[1] = (uint8_t)(((value >> 5) & 63) * 255 / 63);
        out[2] = (uint8_t)((value & 31) * 255 / 31);
    }
    lv_display_flush_ready(display);
}

static void check_no_controls(lv_obj_t *object)
{
    if (lv_obj_check_type(object, &lv_label_class)) {
        const char *text = lv_label_get_text(object);
        assert(!strstr(text, "bambumonitor"));
        assert(!strstr(text, "打印控制") && !strstr(text, "暂停打印") && !strstr(text, "继续打印"));
        assert(!strstr(text, "停止打印") && !strstr(text, "腔灯") && !strstr(text, "OK 执行"));
    }
    for (unsigned i = 0; i < lv_obj_get_child_count(object); i++) check_no_controls(lv_obj_get_child(object, i));
}

static void advance(unsigned duration)
{
    for (unsigned i = 0; i < duration; i += 20) { clock_ms += 20; lv_timer_handler(); }
    check_no_controls(lv_screen_active());
}

static void press(bsp_btn_t button, bsp_btn_ev_t event)
{ app_printer_key(button, event); advance(80); }

static void append_labels(lv_obj_t *object, char *out, size_t capacity)
{
    if (lv_obj_has_flag(object, LV_OBJ_FLAG_HIDDEN)) return;
    if (lv_obj_check_type(object, &lv_label_class)) {
        size_t used = strlen(out);
        const char *text = lv_label_get_text(object);
        assert(used + strlen(text) + 2 < capacity);
        strcat(out, text); strcat(out, "\n");
    }
    for (unsigned i = 0; i < lv_obj_get_child_count(object); i++) append_labels(lv_obj_get_child(object, i), out, capacity);
}

static void signature(char *out, size_t capacity)
{ out[0] = 0; append_labels(lv_screen_active(), out, capacity); }

static void capture(const char *name)
{
    lv_obj_invalidate(lv_screen_active());
    lv_refr_now(NULL);
    char path[96]; snprintf(path, sizeof(path), "%s.ppm", name);
    FILE *out = fopen(path, "wb"); assert(out);
    fprintf(out, "P6\n240 320\n255\n"); fwrite(screen, 1, sizeof(screen), out); fclose(out);
    captured_frames++;
}

static void set_fixture(int ams_count, bool reported)
{
    memset(states, 0, sizeof(states));
    for (int index = 0; index < machine_count; index++) {
        bambu_state_t *state = &states[index];
        state->cloud = BAMBU_CLOUD_ONLINE;
        if (reported) strcpy(state->gcode_state, "RUNNING");
        state->pct = 37 + index;
        state->remain_min = 21;
        state->nozzle_t = 210; state->nozzle_target = 220;
        state->bed_t = 60; state->bed_target = 60;
        state->layer = 10; state->total_layer = 100;
        strcpy(state->job, "Core host fixture");
        state->ams_count = ams_count;
        for (int a = 0; a < ams_count; a++) {
            state->ams[a].present = true;
            state->ams[a].humidity = 2;
            for (int t = 0; t < 4; t++) {
                strcpy(state->ams[a].tray[t].tray_type, "PLA");
                state->ams[a].tray[t].is_used = true;
                state->ams[a].tray[t].tray_pct = 75;
                state->ams[a].tray[t].tray_remain = 750;
            }
        }
    }
}

static void verify_cycle(int page_count, bool screenshots)
{
    char pages[9][4096], current[4096];
    assert(page_count <= (int)(sizeof(pages) / sizeof(pages[0])));
    for (int i = 0; i < page_count; i++) {
        signature(pages[i], sizeof(pages[i]));
        assert(camera_active == (i == 1));
        for (int previous = 0; previous < i; previous++) assert(strcmp(pages[i], pages[previous]));
        if (screenshots) {
            char name[48]; snprintf(name, sizeof(name), "core-page-%d", i); capture(name);
        }
        unsigned before = refresh_requests;
        unsigned camera_before = camera_refresh_requests;
        press(BSP_BTN_OK, BSP_BTN_CLICK);
        if (i == 0) {
            assert(refresh_requests == before);
            press(BSP_BTN_OK, BSP_BTN_CLICK); // Restore remaining/ETA mode.
        } else if (i == 1) {
            assert(refresh_requests == before && camera_refresh_requests == camera_before + 1);
        } else {
            assert(refresh_requests == before + 1);
        }
        press(BSP_BTN_DOWN, BSP_BTN_CLICK);
    }
    signature(current, sizeof(current)); assert(!strcmp(current, pages[0]));
    press(BSP_BTN_UP, BSP_BTN_CLICK);
    signature(current, sizeof(current)); assert(!strcmp(current, pages[page_count - 1]));
    assert(strstr(current, "PrintPet Core v" FW_VERSION));
    unsigned before = refresh_requests;
    press(BSP_BTN_OK, BSP_BTN_CLICK); assert(refresh_requests == before + 1);
    press(BSP_BTN_DOWN, BSP_BTN_CLICK);
}

static void exercise_external_pages(void)
{
    char current[4096];
    set_fixture(4, true);
    bambu_state_t *st = &states[0];
    st->external_reported = true;
    st->external_trays[0] = (bambu_tray_t){.tray_name = "Black PLA", .tray_pct = -1,
        .color_valid = true, .is_used = true, .active = true};
    st->external_trays[1] = (bambu_tray_t){.tray_type = "ASA", .tray_color = 0xddeeff,
        .tray_pct = 32, .color_valid = true, .is_used = true};
    app_printer_enter(); advance(100);
    verify_cycle(9, false);
    press(BSP_BTN_UP, BSP_BTN_CLICK); // Device
    press(BSP_BTN_UP, BSP_BTN_CLICK); // External spools after AMS4
    signature(current, sizeof(current));
    assert(saved_view.slot == PRINTER_VIEW_EXTERNAL_SLOT);
    assert(strstr(current, "外挂耗材") && strstr(current, "在用 Black PLA"));
    assert(strstr(current, "ASA") && strstr(current, "32%") && strstr(current, "--\n"));
    capture("core-external-with-ams");
    const uint8_t *black = &screen[(125 * 240 + 49) * 3];
    assert(black[0] == 0 && black[1] == 0 && black[2] == 0);
    app_printer_exit();

    // Keep a saved external page pending across an early report without material data.
    restore_view = true;
    set_fixture(1, true);
    app_printer_enter(); advance(100);
    assert(saved_view.slot == PRINTER_VIEW_EXTERNAL_SLOT);
    signature(current, sizeof(current));
    assert(!strstr(current, "外挂耗材"));
    st->external_reported = true;
    st->external_trays[0] = (bambu_tray_t){.tray_name = "PLA Glow", .tray_pct = -1, .is_used = true};
    st->ams_active = true;
    advance(1100);
    signature(current, sizeof(current));
    assert(strstr(current, "外挂耗材") && strstr(current, "PLA Glow") && strstr(current, "在用 AMS"));
    app_printer_exit();

    // An old installation may have saved its single external spool as slot 2.
    set_fixture(0, true); saved_view.slot = 2;
    st->ams_topology_known = true;
    st->external_reported = true;
    st->external_trays[0] = (bambu_tray_t){.tray_type = "TPU", .tray_pct = 0, .is_used = true};
    app_printer_enter(); advance(100);
    signature(current, sizeof(current));
    assert(saved_view.slot == PRINTER_VIEW_EXTERNAL_SLOT);
    assert(strstr(current, "外挂耗材") && strstr(current, "TPU") && strstr(current, "0%"));
    assert(!strstr(current, "在用 TPU"));
    capture("core-external-only");
    app_printer_exit();
    restore_view = false;
    puts("PASS: standalone and coexisting external pages; saved view, colour and unknown weight");
}

static void exercise_update_notice(void)
{
    char current[4096];
    machine_count = 1;
    set_fixture(0, false);
    app_printer_enter();
    advance(100);
    press(BSP_BTN_UP, BSP_BTN_CLICK);
    signature(current, sizeof(current));
    assert(strstr(current, "v" FW_VERSION) && !strstr(current, "1.6.10"));
    update_visible = update_notice = true;
    app_printer_set_suspended(false);
    advance(100);
    signature(current, sizeof(current));
    assert(strstr(current, "v" FW_VERSION) && strstr(current, "新版本 v1.6.10") &&
           strstr(current, "printpet.684159.xyz"));
    capture("core-device-update");
    uint32_t before = lv_obj_get_child_count(lv_layer_top());
    app_printer_show_update_notice();
    assert(lv_obj_get_child_count(lv_layer_top()) == before + 1);
    app_printer_show_update_notice();
    assert(lv_obj_get_child_count(lv_layer_top()) == before + 1);
    advance(6100);
    assert(lv_obj_get_child_count(lv_layer_top()) == before);
    app_printer_exit();
    update_visible = false;
}

static void exercise_manual_update_menu(void)
{
    char page[512];
    app_update_menu_enter();
    advance(100);
    signature(page, sizeof(page));
    assert(manual_requests == 1 && strstr(page, "检查更新") &&
           strstr(page, "当前版本 v" FW_VERSION) && strstr(page, "正在检查"));
    assert(!strstr(page, APP_UPDATE_SITE));

    manual_result = (app_update_manual_result_t){
        .state = APP_UPDATE_MANUAL_COMPLETE, .latest = app_update_parse_version("1.6.2")
    };
    advance(300);
    signature(page, sizeof(page));
    assert(strstr(page, "官网版本 v1.6.2") && strstr(page, "无需更新"));
    assert(!strstr(page, "已是最新版") && !strstr(page, APP_UPDATE_SITE));
    capture("core-manual-update");

    app_update_menu_key(BSP_BTN_DOWN, BSP_BTN_CLICK);
    assert(manual_requests == 1);
    app_update_menu_key(BSP_BTN_OK, BSP_BTN_CLICK);
    signature(page, sizeof(page));
    assert(manual_requests == 2 && strstr(page, "正在检查") && !strstr(page, "1.6.2"));

    manual_result = (app_update_manual_result_t){.state = APP_UPDATE_MANUAL_OFFLINE};
    advance(300);
    signature(page, sizeof(page));
    assert(strstr(page, "请先连接 WiFi"));
    app_update_menu_key(BSP_BTN_OK, BSP_BTN_CLICK);
    manual_result = (app_update_manual_result_t){.state = APP_UPDATE_MANUAL_FAILED};
    advance(300);
    signature(page, sizeof(page));
    assert(strstr(page, "检查失败"));

    app_update_menu_key(BSP_BTN_OK, BSP_BTN_CLICK);
    manual_result = (app_update_manual_result_t){
        .state = APP_UPDATE_MANUAL_COMPLETE, .latest = app_update_parse_version(FW_VERSION)
    };
    advance(300);
    signature(page, sizeof(page));
    assert(strstr(page, "官网版本 v" FW_VERSION) && strstr(page, "已是最新版"));

    app_update_menu_key(BSP_BTN_OK, BSP_BTN_CLICK);
    manual_result.latest = app_update_parse_version("1.6.10");
    manual_result.state = APP_UPDATE_MANUAL_COMPLETE;
    advance(300);
    signature(page, sizeof(page));
    assert(manual_requests == 5 && strstr(page, "官网版本 v1.6.10") &&
           strstr(page, "发现新版本") && strstr(page, APP_UPDATE_SITE));
    capture("core-manual-update-available");
    app_update_menu_exit();
    app_update_menu_key(BSP_BTN_OK, BSP_BTN_CLICK);
    assert(manual_requests == 5);
    puts("PASS: update page starts a check, shows official version and results, and supports OK retry");
}

static lv_obj_t *find_visible_label(lv_obj_t *object, const char *text)
{
    if (lv_obj_has_flag(object, LV_OBJ_FLAG_HIDDEN)) return NULL;
    if (lv_obj_check_type(object, &lv_label_class) && !strcmp(lv_label_get_text(object), text)) return object;
    for (unsigned i = 0; i < lv_obj_get_child_count(object); i++) {
        lv_obj_t *label = find_visible_label(lv_obj_get_child(object, i), text);
        if (label) return label;
    }
    return NULL;
}

static void exercise_reset_menu(void)
{
    static const char long_report[] =
        "Boot: Interrupt WDT (5)\nWake: Other (15)\nPrior: Shutdown error\n\n"
        "Saved event: Interrupt WDT\nWake: Other (15)\nPhase: Shutdown error\nUSB host: Yes\n"
        "Boot batt: 5000mV 100%\nPhase uptime: 4294967294s\nScreen-off at: 4294967294s";
    lv_obj_t *return_screen = lv_obj_create(NULL);
    lv_screen_load(return_screen);
    reset_report = "Reset data unavailable";
    app_reset_menu_enter();
    lv_obj_t *page = lv_screen_active();
    assert(page != return_screen && find_visible_label(page, reset_report));
    app_reset_menu_enter();
    assert(lv_screen_active() == page);
    app_reset_menu_exit();
    assert(!lv_obj_is_valid(page));
    lv_screen_load(return_screen);

    reset_report = long_report;
    app_reset_menu_enter();
    advance(100);
    page = lv_screen_active();
    assert(page != return_screen);
    assert(find_visible_label(page, "重启测试") && find_visible_label(page, FW_VERSION));
    assert(find_visible_label(page, "长按 OK 返回"));
    lv_obj_t *body = find_visible_label(page, long_report);
    assert(body);
    lv_area_t report_area, panel_area;
    lv_obj_get_coords(body, &report_area);
    lv_obj_t *panel = lv_obj_get_parent(body);
    lv_obj_get_coords(panel, &panel_area);
    int32_t border = lv_obj_get_style_border_width(panel, LV_PART_MAIN);
    assert(report_area.x1 >= panel_area.x1 + border && report_area.x2 <= panel_area.x2 - border);
    assert(report_area.y1 >= panel_area.y1 + border && report_area.y2 <= panel_area.y2 - border);
    const lv_font_t *font = lv_obj_get_style_text_font(body, LV_PART_MAIN);
    int32_t spacing = lv_obj_get_style_text_line_space(body, LV_PART_MAIN);
    assert(lv_obj_get_height(body) == 11 * font->line_height + 10 * spacing);
    capture("core-reset-menu");
    app_reset_menu_exit();
    assert(!lv_obj_is_valid(page));
    lv_screen_load(return_screen);
    assert(lv_screen_active() == return_screen);
    lv_obj_delete(return_screen);
    puts("PASS: reset test menu displays the build marker and full eleven-line report without wrapping");
}

static void check_overview(int selected)
{
    char page[4096];
    assert(app_printer_in_overview());
    signature(page, sizeof(page));
    int start = selected / 4 * 4;
    int rows = machine_count < 4 ? machine_count : 4;
    int shown = machine_count - start < rows ? machine_count - start : rows;
    for (int i = 0; i < machine_count; i++) {
        char row[64], name[24], progress[8];
        snprintf(name, sizeof(name), "Fixture%d #ST-%d\n", i + 1, i + 1);
        if (i < start || i >= start + shown) {
            assert(!strstr(page, name));
            continue;
        }
        if (states[i].pct > 0) snprintf(progress, sizeof(progress), "%d%%", states[i].pct);
        else strcpy(progress, "--");
        snprintf(row, sizeof(row), "%s%s\n", name, progress);
        assert(strstr(page, row));
    }
    char battery[8];
    snprintf(battery, sizeof(battery), "%d%%\n", battery_soc);
    assert(strstr(page, battery));
    assert((strstr(page, "--:--\n") == NULL) == time_ready);
    char title[32];
    if (machine_count > 4) snprintf(title, sizeof(title), "多机总览  %d/2\n", start / 4 + 1);
    else strcpy(title, "多机总览\n");
    assert(strstr(page, title) && !strstr(page, "云在线"));

    // Confirm that each card is drawn and the highlighted row follows selection.
    lv_obj_invalidate(lv_screen_active());
    lv_refr_now(NULL);
    int pitch = rows == 2 ? 122 : (rows == 3 ? 82 : 62);
    for (int i = 0; i < rows; i++) {
        int y = 80 + i * pitch;
        const uint8_t *row = &screen[y * 240 * 3];
        assert((memcmp(row + 2 * 3, row + 16 * 3, 3) != 0) == (i < shown));
        assert((row[8 * 3 + 1] > 100) == (start + i == selected));
    }
}

static void count_card_deletions(lv_event_t *event)
{
    unsigned *deletions = lv_event_get_user_data(event);
    (*deletions)++;
}

static void verify_page_crossing(int count)
{
    lv_obj_t *name = find_visible_label(lv_screen_active(), "Fixture1 #ST-1");
    assert(name);
    lv_obj_t *card = lv_obj_get_parent(name);
    unsigned deletions = 0;
    lv_obj_add_event_cb(card, count_card_deletions, LV_EVENT_DELETE, &deletions);
    if (count == 8) capture("core-overview-8-page-1");
    states[count - 1].pct = 93; // Arrives while this device's page is hidden.
    for (int repeat = 0; repeat < (count == 8 ? 100 : 1); repeat++) {
        press(BSP_BTN_UP, BSP_BTN_CLICK);
        if (repeat == 0) check_overview(count - 1);
        press(BSP_BTN_DOWN, BSP_BTN_CLICK);
    }
    check_overview(0);
    assert(deletions == 0); // A redraw must reuse four cards rather than replace the page.
    assert(lv_obj_remove_event_cb(card, count_card_deletions));
}

static void exercise_overview(int count)
{
    machine_count = count;
    set_fixture(1, true);
    states[0].pct = 100;
    strcpy(states[0].gcode_state, "FINISH");
    states[1].pct = 32;
    if (count >= 4) {
        states[3].pct = 0;
        states[3].gcode_state[0] = 0;
    }
    for (int i = 0; i < count; i++) {
        snprintf(states[i].job, sizeof(states[i].job), "Fixture%d job", i + 1);
    }

    app_printer_enter(); advance(100);
    check_overview(0);
    states[1].pct++;
    battery_soc = 64;
    time_ready = true;
    advance(1100);
    check_overview(0);
    if (count > 4) verify_page_crossing(count);

    press(BSP_BTN_UP, BSP_BTN_CLICK);
    check_overview(count - 1);
    for (int i = 0; i < count; i++) {
        press(BSP_BTN_DOWN, BSP_BTN_CLICK);
        check_overview(i);
        press(BSP_BTN_OK, BSP_BTN_CLICK);
        char detail[4096];
        signature(detail, sizeof(detail));
        assert(!app_printer_in_overview() && strstr(detail, states[i].job));
        assert(strstr(detail, "云在线") && !strstr(detail, "多机总览"));
        verify_cycle(5, false);
        press(BSP_BTN_OK, BSP_BTN_LONG);
        check_overview(i);
    }

    app_printer_exit();
    assert(saved_view.overview && !strcmp(saved_view.serial, app_mqtt_sn(count - 1)));
    restore_view = true;
    app_printer_enter(); advance(100);
    check_overview(count - 1);
    char name[48];
    snprintf(name, sizeof(name), count == 8 ? "core-overview-%d-page-2" : "core-overview-%d", count);
    capture(name);
    app_printer_exit();
    restore_view = false;
    time_ready = false;
    battery_soc = 75;
}

static int exercise_chinese_labels(void)
{
    static const char job[] = "X2D_艉部護欄.gcode";
    machine_count = 2;
    chinese_names = true;
    set_fixture(0, true);
    strcpy(states[0].job, job);
    app_printer_enter();
    advance(100);
    lv_obj_t *overview_name = find_visible_label(lv_screen_active(), "艏艉試機 #ST-1");
    assert(overview_name && find_visible_label(lv_screen_active(), "龍貓機 #ST-2"));
    const lv_font_t *name_font = lv_obj_get_style_text_font(overview_name, 0);
    capture("core-chinese-nicknames");

    press(BSP_BTN_OK, BSP_BTN_CLICK);
    lv_obj_t *job_label = find_visible_label(lv_screen_active(), job);
    assert(job_label);
    const lv_font_t *job_font = lv_obj_get_style_text_font(job_label, 0);
    capture("core-chinese-job");
    app_printer_exit();

    machine_count = 1;
    restore_view = true;
    saved_view = (printer_view_config_t){.version = 1, .slot = 8, .serial = "CORE-HOST-1"};
    app_printer_enter();
    advance(100);
    lv_obj_t *camera_job = find_visible_label(lv_screen_active(), job);
    lv_obj_t *camera_name = find_visible_label(lv_screen_active(), "艏艉試機");
    assert(camera_active && camera_job && lv_obj_get_style_text_font(camera_job, 0) == job_font);
    assert(camera_name && lv_obj_get_style_text_font(camera_name, 0) == name_font);
    capture("core-chinese-camera");
    app_printer_exit();

    assert(name_font == &font_zh14_names && job_font == &font_zh14_names);
    const uint32_t chars[] = {0x824F, 0x8249, 0x8A66, 0x6A5F, 0x9F8D, 0x8C93, 0x8B77, 0x6B04};
    unsigned failures = 0;
    for (unsigned i = 0; i < sizeof(chars) / sizeof(*chars); i++) {
        lv_font_glyph_dsc_t glyph;
        bool exists = lv_font_get_glyph_dsc(job_font, &glyph, chars[i], 0) && !glyph.is_placeholder;
        printf("Core nickname/job glyph U+%04X: %s\n", (unsigned)chars[i], exists ? "present" : "missing");
        failures += !exists;
    }
    return failures != 0;
}

static void exercise_settings(void)
{
    // Previous firmware knows only the original two-word settings.
    saved_settings[0] = 1;
    saved_settings[1] = 30;
    settings_written = true;
    app_settings_init();
    assert(app_settings_key_sound() && app_settings_screen_seconds() == 30);
    assert(app_settings_key_volume() == 60 && !volume_written);
    app_settings_enter();
    advance(80);
    assert(find_visible_label(lv_screen_active(), "按键音"));
    assert(find_visible_label(lv_screen_active(), "按键音量"));
    assert(find_visible_label(lv_screen_active(), "亮屏时间"));
    assert(find_visible_label(lv_screen_active(), "30 秒"));
    app_settings_key(BSP_BTN_OK, BSP_BTN_CLICK);
    assert(!app_settings_key_sound() && key_previews == 0);
    app_settings_key(BSP_BTN_OK, BSP_BTN_CLICK);
    assert(app_settings_key_sound() && key_previews == 1);
    app_settings_key(BSP_BTN_DOWN, BSP_BTN_CLICK);
    app_settings_key(BSP_BTN_OK, BSP_BTN_CLICK);
    assert(app_settings_key_volume() == 70 && key_previews == 2);
    app_settings_key(BSP_BTN_DOWN, BSP_BTN_CLICK);
    app_settings_key(BSP_BTN_OK, BSP_BTN_CLICK);
    assert(app_settings_screen_seconds() == 60 && settings_commits == 0);
    advance(400);
    assert(settings_commits == 1 && find_visible_label(lv_screen_active(), "60 秒") &&
           find_visible_label(lv_screen_active(), "70%"));
    capture("core-basic-settings");
    app_settings_exit();
    app_settings_init();
    assert(app_settings_key_sound() && app_settings_screen_seconds() == 60);
    assert(app_settings_key_volume() == 70 && saved_key_volume == 70);
    puts("PASS: legacy preferences, key tone and volume preview, timeout, and deferred NVS persistence");
}

static void exercise_ht_pages(void)
{
    machine_count = 1;
    restore_view = false;
    set_fixture(1, true);
    bambu_state_t *st = &states[0];
    st->ams_topology_known = true;
    st->ams_count = 3;
    st->ht[0].present = st->ht[1].present = true;
    st->ht[0].temp = 40;
    st->ht[1].temp = 42;
    st->ht[1].tray.tray_pct = -1;
    strcpy(st->ht[0].tray.tray_type, "PETG");
    st->ht[0].tray.is_used = true;
    app_printer_enter();
    advance(100);
    for (int i = 0; i < 4; i++) press(BSP_BTN_DOWN, BSP_BTN_CLICK);
    assert(find_visible_label(lv_screen_active(), "AMS HT A · 40°"));
    assert(find_visible_label(lv_screen_active(), "PETG"));
    capture("core-ams-ht-a");
    press(BSP_BTN_DOWN, BSP_BTN_CLICK);
    assert(find_visible_label(lv_screen_active(), "AMS HT B · 42°"));
    assert(find_visible_label(lv_screen_active(), "空槽"));
    assert(!find_visible_label(lv_screen_active(), "PETG"));
    capture("core-ams-ht-b-empty");
    app_printer_exit();
    assert(saved_view.slot == PRINTER_VIEW_HT_FIRST_SLOT + 1);
    restore_view = true;
    app_printer_enter();
    advance(100);
    assert(find_visible_label(lv_screen_active(), "AMS HT B · 42°"));
    app_printer_exit();

    restore_view = false;
    set_fixture(BAMBU_AMS_MAX, true);
    for (int i = 0; i < BAMBU_HT_MAX; i++) st->ht[i].present = true;
    st->ams_count = BAMBU_AMS_MAX + BAMBU_HT_MAX;
    app_printer_enter();
    advance(100);
    assert(find_visible_label(lv_screen_active(), "1/16"));
    press(BSP_BTN_UP, BSP_BTN_CLICK);
    assert(find_visible_label(lv_screen_active(), "16/16"));
    press(BSP_BTN_UP, BSP_BTN_CLICK);
    assert(find_visible_label(lv_screen_active(), "AMS HT H"));
    capture("core-ams-ht-h");
    app_printer_exit();
    puts("PASS: separate HT pages, empty connected HT, saved HT navigation and full 12-unit paging");
}

int main(void)
{
#ifdef _MSC_VER
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
#endif
    lv_init(); lv_tick_set_cb(ticks);
    lv_display_t *display = lv_display_create(240, 320);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_flush_cb(display, flush);
    lv_display_set_buffers(display, display_buffer, NULL, sizeof(display_buffer), LV_DISPLAY_RENDER_MODE_PARTIAL);
    machine_count = 1;
    set_fixture(0, false); app_printer_enter(); advance(100);
    verify_cycle(4, false); app_printer_exit();

    // A deployed camera slot survives restart. The retired control slot falls
    // back to progress on the same printer.
    restore_view = true;
    saved_view = (printer_view_config_t){.version = 1, .slot = 8, .serial = "CORE-HOST-1"};
    app_printer_enter(); advance(100); assert(camera_active);
    app_printer_exit(); assert(!camera_active);
    saved_view.slot = 7;
    app_printer_enter(); advance(100);
    verify_cycle(4, false); app_printer_exit();
    restore_view = false;
    for (int ams = 0; ams <= 4; ams++) {
        set_fixture(ams, true); app_printer_enter(); advance(100);
        int pages = 4 + (ams ? ams : 1);
        verify_cycle(pages, ams == 1);
        app_printer_exit();
        printf("PASS: %d AMS, %d monitoring pages, bidirectional wrap and OK refresh\n", ams, pages);
    }
    exercise_external_pages();
    exercise_update_notice();
    exercise_manual_update_menu();
    exercise_reset_menu();
    for (int count = 2; count <= 8; count++) exercise_overview(count);
    printf("PASS: 2-8 printers, four reusable cards per page, live telemetry, detail/return and saved overview; "
           "%u refreshes; %u rendered captures; no control objects\n",
           refresh_requests, captured_frames);
    int chinese = exercise_chinese_labels();
    if (chinese) return chinese;
    exercise_ht_pages();
    exercise_settings();
    return 0;
}
