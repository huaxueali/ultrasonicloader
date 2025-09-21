#include <Arduino.h>
#include <math.h>
#include <string.h>
#include "driver/mcpwm.h"
#include "wifi_ui.h"

#include <esp_err.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_rgb.h>

#include "display_ui.h"   // 新增：我们的显示模块头

// ====== 半桥硬件 ======
const int PIN_HI = 35;
const int PIN_LO = 36;
const uint32_t DEAD_NS_RED = 300;
const uint32_t DEAD_NS_FED = 300;

// ====== 运行参数 ======
volatile float g_freq  = 42000.0f;
volatile float g_duty  = 50.0f;
volatile bool  g_enable = true;

volatile bool  burst_enable = false;
volatile float burst_hz     = 100.0f;
volatile float burst_duty   = 40.0f;

volatile bool     sweep_enable   = false;
volatile float    sweep_start    = 39500.0f;
volatile float    sweep_end      = 44500.0f;
volatile float    sweep_step     = 100.0f;
volatile uint32_t sweep_dwell_ms = 150;

// ====== LCD: 引脚映射（按正点原子丝印，RGB565：R3..R7,G2..G7,B3..B7）======
static const int LCD_data_gpio[16] = {
  45, 48, 47, 21, 14,      // R3..R7
  10,  9, 46,  3,  8, 18,  // G2..G7
  17, 16, 15,  7,  6       // B3..B7
};

#define LCD_PIN_DE     4
#define LCD_PIN_PCLK   5
#define LCD_PIN_HSYNC  -1
#define LCD_PIN_VSYNC  -1
#define LCD_PIN_BL     -1   // 避免与触摸 SCL=38 冲突（外部常亮或改别的 IO）

#define LCD_H_RES 800
#define LCD_V_RES 480

// ====== LCD 句柄 ======
static esp_lcd_rgb_panel_config_t lcd_cfg;
static esp_lcd_panel_handle_t     lcd_panel = nullptr;

// clamp
static inline float clampf(float v, float lo, float hi){ if(v<lo)v=lo; if(v>hi)v=hi; return v; }

// ====== 供 UI 调用的控制接口（不改你原逻辑）======
void carrier_on(bool on){
  if (on) mcpwm_start(MCPWM_UNIT_0, MCPWM_TIMER_0);
  else {
    mcpwm_set_signal_low(MCPWM_UNIT_0, MCPWM_TIMER_0, MCPWM_OPR_A);
    mcpwm_set_signal_low(MCPWM_UNIT_0, MCPWM_TIMER_0, MCPWM_OPR_B);
  }
  g_enable = on;
}
void set_freq(float hz){
  hz = clampf(hz, 35000.0f, 55000.0f);
  g_freq = hz;
  mcpwm_set_frequency(MCPWM_UNIT_0, MCPWM_TIMER_0, (uint32_t)hz);
}
void set_duty(float duty){
  duty = clampf(duty, 5.0f, 95.0f);
  g_duty = duty;
  mcpwm_set_duty(MCPWM_UNIT_0, MCPWM_TIMER_0, MCPWM_OPR_A, duty);
  mcpwm_set_duty_type(MCPWM_UNIT_0, MCPWM_TIMER_0, MCPWM_OPR_A, MCPWM_DUTY_MODE_0);
  mcpwm_set_duty(MCPWM_UNIT_0, MCPWM_TIMER_0, MCPWM_OPR_B, duty);
  mcpwm_set_duty_type(MCPWM_UNIT_0, MCPWM_TIMER_0, MCPWM_OPR_B, MCPWM_DUTY_MODE_0);
}

// ====== 你的原 PWM / burst / sweep ======
void setup_pwm(){ /* 你的原实现 */ }
void loop_burst_and_sweep(){ /* 你的原实现 */ }

// ====== LCD 配置 ======
static void lcd_make_config() {
  memset(&lcd_cfg, 0, sizeof(lcd_cfg));
  lcd_cfg.data_width = 16;
  lcd_cfg.psram_trans_align = 64;
  lcd_cfg.clk_src = LCD_CLK_SRC_PLL160M;

  lcd_cfg.pclk_gpio_num  = LCD_PIN_PCLK;
  lcd_cfg.vsync_gpio_num = LCD_PIN_VSYNC;
  lcd_cfg.hsync_gpio_num = LCD_PIN_HSYNC;
  lcd_cfg.de_gpio_num    = LCD_PIN_DE;

  memcpy(lcd_cfg.data_gpio_nums, LCD_data_gpio, sizeof(LCD_data_gpio));

  lcd_cfg.timings.pclk_hz = 16000000;        // 可 12/16/18/20 MHz 微调
  lcd_cfg.timings.h_res = LCD_H_RES;
  lcd_cfg.timings.v_res = LCD_V_RES;
  lcd_cfg.timings.hsync_pulse_width = 48;
  lcd_cfg.timings.hsync_back_porch  = 40;
  lcd_cfg.timings.hsync_front_porch = 40;
  lcd_cfg.timings.vsync_pulse_width = 3;
  lcd_cfg.timings.vsync_back_porch  = 32;
  lcd_cfg.timings.vsync_front_porch = 13;

  lcd_cfg.timings.flags.de_idle_high   = 0;  // 你已验证可正常显示
  lcd_cfg.timings.flags.pclk_active_neg = 1;

  lcd_cfg.flags.fb_in_psram = 1;
}

// ====== 标准回调 ======
void setup(){
  Serial.begin(115200);
  delay(200);
  Serial.println("\nHalf-Bridge (Web Control: carrier/burst/sweep)");

  setup_pwm();
  set_freq(g_freq);
  set_duty(g_duty);
  carrier_on(true);

  setup_wifi_web();
  Serial.println("Open http://192.168.4.1");

  if (LCD_PIN_BL >= 0) {
    pinMode(LCD_PIN_BL, OUTPUT);
    digitalWrite(LCD_PIN_BL, HIGH);
  }

  // RGB 面板
  lcd_make_config();
  ESP_ERROR_CHECK(esp_lcd_new_rgb_panel(&lcd_cfg, &lcd_panel));
  ESP_ERROR_CHECK(esp_lcd_panel_reset(lcd_panel));
  ESP_ERROR_CHECK(esp_lcd_panel_init(lcd_panel));

  // ===== 显示模块：初始化 & 绑定回调 =====
  display_ui_set_callbacks(set_freq, set_duty, carrier_on);
  display_ui_begin(lcd_panel, LCD_H_RES, LCD_V_RES);
  display_ui_set_pwm_pins(PIN_HI, PIN_LO);

  // 首次把参数灌到 UI
  display_ui_sync(g_freq, g_duty, g_enable);
}

void loop(){
  loop_wifi_web();
  loop_burst_and_sweep();

  // LVGL/UI 轮询
  display_ui_loop();

  // 周期性把网页/扫频引起的参数变化同步到 UI
  static uint32_t t_prev = 0;
  uint32_t now = millis();
  if (now - t_prev >= 150) {
    t_prev = now;
    display_ui_sync(g_freq, g_duty, g_enable);
  }
}
