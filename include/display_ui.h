#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "lvgl.h"
#include "esp_lcd_panel_ops.h"

// UI -> main 的回调，让 UI 能改你的运行参数
typedef void (*cb_set_freq_t)(float);
typedef void (*cb_set_duty_t)(float);
typedef void (*cb_carrier_on_t)(bool);

// 初始化：把 esp_lcd 面板句柄交给 UI，h/v 为分辨率
void display_ui_begin(esp_lcd_panel_handle_t panel, int h_res, int v_res);

// 设置回调（必须在 begin 之前或之后尽早调用）
void display_ui_set_callbacks(cb_set_freq_t f_cb,
                              cb_set_duty_t d_cb,
                              cb_carrier_on_t c_cb);

// 在界面上显示 PWM 管脚（HIN/LIN）
void display_ui_set_pwm_pins(int pin_hi, int pin_lo);

// 从外部把实时参数同步到界面（网页/扫频变化时调用）
void display_ui_sync(float freq, float duty, bool carrier_on);

// 触摸可选开关（默认开启；如果你要暂时禁用触摸可关掉）
void display_ui_touch_enable(bool enable);

// 放在 loop() 里，每次循环都调用一下
void display_ui_loop(void);
