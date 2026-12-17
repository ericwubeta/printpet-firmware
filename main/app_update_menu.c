#include "printpet_text.h"
#include "app_update_menu.h"
#include "app_update.h"
#include "font_zh.h"
#include "ui_pixel.h"

static lv_obj_t *s_screen, *s_latest, *s_status, *s_site;
static lv_timer_t *s_timer;
static app_update_manual_result_t s_rendered;

static void refresh(lv_timer_t *timer)
{
    (void)timer;
    app_update_manual_result_t result = app_update_manual_result();
    if (s_rendered.state == result.state && s_rendered.latest == result.latest) return;
    s_rendered = result;

    const char *status = "";
    bool newer = false;
    lv_label_set_text(s_latest, PP_TEXT("官网版本 --", "Latest version --"));
    switch (result.state) {
        case APP_UPDATE_MANUAL_READY:
            break;
        case APP_UPDATE_MANUAL_CHECKING:
            status = PP_TEXT("正在检查…", "Checking…");
            break;
        case APP_UPDATE_MANUAL_OFFLINE:
            status = PP_TEXT("请先连接 WiFi", "Connect to Wi-Fi first");
            break;
        case APP_UPDATE_MANUAL_CLOCK:
            status = PP_TEXT("正在校时，请稍后再试", "Syncing clock. Try again.");
            break;
        case APP_UPDATE_MANUAL_FAILED:
            status = PP_TEXT("检查失败", "Check failed");
            break;
        case APP_UPDATE_MANUAL_COMPLETE: {
            char version[APP_UPDATE_VERSION_LEN];
            app_update_format_version(result.latest, version);
            lv_label_set_text_fmt(s_latest, PP_TEXT("官网版本 v%s", "Latest version v%s"), version);
            uint32_t installed = app_update_parse_version(FW_VERSION);
            newer = result.latest > installed;
            status = newer ? PP_TEXT("发现新版本", "Update available") :
                     result.latest == installed ? PP_TEXT("已是最新版", "Up to date") : PP_TEXT("无需更新", "Up to date");
            break;
        }
    }
    lv_label_set_text(s_status, status);
    lv_obj_set_style_text_color(s_status, lv_color_hex(newer ? 0x245723 : UI_INK), 0);
    if (newer) lv_obj_remove_flag(s_site, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(s_site, LV_OBJ_FLAG_HIDDEN);
}

void app_update_menu_enter(void)
{
    if (s_screen) return;
    s_rendered = (app_update_manual_result_t){0};
    s_screen = ui_pixel_screen_create(PP_TEXT("检查更新", "Check updates"));
    lv_obj_t *panel = ui_pixel_panel_create(s_screen, 17, 70, 202, 142, UI_PAPER);
    lv_obj_t *current = ui_pixel_label(panel, PP_TEXT("当前版本 v", "Installed v") FW_VERSION, &font_zh14, UI_INK);
    lv_obj_set_pos(current, 5, 5);
    s_latest = ui_pixel_label(panel, PP_TEXT("官网版本 --", "Latest version --"), &font_zh14, UI_INK);
    lv_obj_set_pos(s_latest, 5, 33);
    s_status = ui_pixel_label(panel, "", &font_zh14, UI_INK);
    lv_obj_set_width(s_status, 170);
    lv_obj_set_pos(s_status, 5, 64);
    s_site = ui_pixel_label(panel, APP_UPDATE_SITE, &font_zh14, UI_INK);
    lv_obj_set_pos(s_site, 5, 93);
    lv_obj_add_flag(s_site, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *hint = ui_pixel_label(s_screen, PP_TEXT("OK 重新检查  长按 OK 返回", "OK Check again · Hold OK Back"), &font_zh14, UI_INK);
    lv_obj_align(hint, LV_ALIGN_TOP_MID, 0, 241);
    lv_screen_load(s_screen);

    app_update_request_manual();
    refresh(NULL);
    s_timer = lv_timer_create(refresh, 250, NULL);
}

void app_update_menu_exit(void)
{
    if (s_timer) lv_timer_delete(s_timer);
    if (s_screen) lv_obj_delete(s_screen);
    s_timer = NULL;
    s_screen = NULL;
}

void app_update_menu_key(bsp_btn_t btn, bsp_btn_ev_t ev)
{
    if (s_screen && btn == BSP_BTN_OK && ev == BSP_BTN_CLICK) {
        app_update_request_manual();
        refresh(NULL);
    }
}
