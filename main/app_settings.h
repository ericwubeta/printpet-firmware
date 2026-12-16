#pragma once

#include "bsp_button.h"
#include <stdbool.h>

#define APP_SETTINGS_DEFAULT_SCREEN_SECONDS 30u
#define APP_SETTINGS_DEFAULT_KEY_VOLUME 60u

void app_settings_init(void);
bool app_settings_key_sound(void);
unsigned app_settings_key_volume(void);
unsigned app_settings_screen_seconds(void);
void app_settings_enter(void);
void app_settings_exit(void);
void app_settings_key(bsp_btn_t button, bsp_btn_ev_t event);
