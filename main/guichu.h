/* guichu.h - 鬼厨擂台应用入口声明 */
#ifndef GUICHU_H
#define GUICHU_H

#include "bsp_button.h"

/* 按键回调（仅入队，由鬼厨任务消费） */
void guichu_on_key(bsp_btn_t btn, bsp_btn_ev_t ev, void *user);

/* 启动鬼厨擂台应用（内部自建 LVGL UI 与任务） */
void guichu_app_start(void);

#endif
