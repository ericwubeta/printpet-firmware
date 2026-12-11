#pragma once
// main/font_zh.h —— LVGL 中文字体声明
// font_zh14:14px,保留旧字集，并以 LVGL fallback 补全 GB2312 汉字与 Big5 常用汉字。
// font_zh20:20px,界面大字标签(标题/状态/大数字)子集
// font_game:32px,酒神结算图大字(酒神/玩家号/干杯等)

#include "lvgl.h"

extern const lv_font_t font_zh14;
extern const lv_font_t font_zh20;
extern const lv_font_t font_game;