// mosquito.h - 别让蚊子活到第100关 应用入口
#pragma once
#include "bsp_button.h"

void mosquito_app_start(void);
void mosquito_on_key(bsp_btn_t btn, bsp_btn_ev_t ev, void *user);
