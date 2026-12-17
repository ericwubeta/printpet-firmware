#include "printpet_text.h"
#include "app_reset_menu.h"
#include "app_identity.h"
#include "app_reset_diag.h"
#include "font_zh.h"
#include "ui_pixel.h"

static lv_obj_t *s_screen;

void app_reset_menu_enter(void)
{
    if (s_screen) return;

    char report[384];
    app_reset_diag_format(report, sizeof(report));
    s_screen = ui_pixel_screen_create(PP_TEXT("重启测试", "Restart"));
    lv_obj_t *panel = ui_pixel_panel_create(s_screen, 10, 48, 215, 219, UI_PAPER);
    lv_obj_t *version = ui_pixel_label(panel, FW_VERSION, &font_zh14, UI_INK);
    lv_obj_set_pos(version, 0, 0);
    lv_obj_t *body = ui_pixel_label(panel, report, &font_zh14, UI_INK);
    lv_obj_set_width(body, 192);
    lv_label_set_long_mode(body, LV_LABEL_LONG_WRAP);
    lv_obj_set_pos(body, 0, 23);

    lv_obj_t *hint = ui_pixel_label(s_screen, PP_TEXT("长按 OK 返回", "Hold OK to go back"), &font_zh14, UI_INK);
    lv_obj_align(hint, LV_ALIGN_TOP_MID, 0, 271);
    lv_screen_load(s_screen);
}

void app_reset_menu_exit(void)
{
    if (s_screen) lv_obj_delete(s_screen);
    s_screen = NULL;
}
