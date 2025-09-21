#include "display_ui.h"
#include <Arduino.h>  
#include <Wire.h>
#include <esp_heap_caps.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_rgb.h>

// ====== 内部状态 ======
static esp_lcd_panel_handle_t s_panel = nullptr;
static lv_display_t * s_disp = nullptr;
static int s_w = 0, s_h = 0;

static cb_set_freq_t     s_cb_freq = nullptr;
static cb_set_duty_t     s_cb_duty = nullptr;
static cb_carrier_on_t   s_cb_carrier = nullptr;

static bool s_ui_busy = false;
static bool s_touch_enabled = true;

// UI 控件
static lv_obj_t * label_freq  = nullptr;
static lv_obj_t * slider_freq = nullptr;
static lv_obj_t * label_duty  = nullptr;
static lv_obj_t * slider_duty = nullptr;
static lv_obj_t * btn_carrier = nullptr;
static lv_obj_t * label_pins  = nullptr;
static int s_pin_hi = -1, s_pin_lo = -1;

// ====== LVGL 刷新回调 ======
static void lv_flush_cb(lv_display_t * disp_drv, const lv_area_t * a, uint8_t * px_map) {
  // 把 LVGL 的像素送给 RGB 面板
  esp_lcd_panel_draw_bitmap(s_panel, a->x1, a->y1, a->x2 + 1, a->y2 + 1, px_map);
  lv_disp_flush_ready(disp_drv);
}

// ====== 触摸（FT5x06/GT911） ======
#define TOUCH_SCL   38
#define TOUCH_SDA   39
#define TOUCH_INT   40

#define FT5X06_ADDR 0x38
#define GT911_ADDR1 0x5D
#define GT911_ADDR2 0x14

enum TouchType { TOUCH_NONE, TOUCH_FT5X06, TOUCH_GT911 };
static TouchType s_touch_type = TOUCH_NONE;
static uint8_t   s_gt_addr    = 0;

static bool i2c_read8(uint8_t addr, uint8_t reg, uint8_t *buf, size_t len) {
  Wire.beginTransmission(addr);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return false;
  size_t n = Wire.requestFrom(addr, (uint8_t)len);
  if (n != len) return false;
  for (size_t i=0;i<len;i++) buf[i] = Wire.read();
  return true;
}
static bool i2c_read16(uint8_t addr, uint16_t reg, uint8_t *buf, size_t len) {
  Wire.beginTransmission(addr);
  Wire.write((uint8_t)(reg >> 8));
  Wire.write((uint8_t)(reg & 0xFF));
  if (Wire.endTransmission(false) != 0) return false;
  size_t n = Wire.requestFrom(addr, (uint8_t)len);
  if (n != len) return false;
  for (size_t i=0;i<len;i++) buf[i] = Wire.read();
  return true;
}
static bool i2c_write16_1(uint8_t addr, uint16_t reg, uint8_t val) {
  Wire.beginTransmission(addr);
  Wire.write((uint8_t)(reg >> 8));
  Wire.write((uint8_t)(reg & 0xFF));
  Wire.write(val);
  return Wire.endTransmission(true) == 0;
}

static bool touch_init_ft5x06() {
  uint8_t tmp;
  return i2c_read8(FT5X06_ADDR, 0x00, &tmp, 1);
}
static bool touch_read_ft5x06(lv_point_t &pt, bool &pressed) {
  uint8_t d[6];
  if (!i2c_read8(FT5X06_ADDR, 0x02, d, 1)) { pressed = false; return false; }
  uint8_t cnt = d[0] & 0x0F;
  if (cnt == 0) { pressed = false; return true; }
  if (!i2c_read8(FT5X06_ADDR, 0x03, d, 6))  { pressed = false; return false; }
  uint16_t x = ((d[0] & 0x0F) << 8) | d[1];
  uint16_t y = ((d[2] & 0x0F) << 8) | d[3];
  // 如需翻转/交换坐标，可在此处理 x,y
  pt.x = (lv_coord_t)x; pt.y = (lv_coord_t)y; pressed = true; return true;
}

static bool touch_init_gt911(uint8_t &addr_out) {
  uint8_t buf;
  if (i2c_read16(GT911_ADDR1, 0x8140, &buf, 1)) { addr_out = GT911_ADDR1; return true; }
  if (i2c_read16(GT911_ADDR2, 0x8140, &buf, 1)) { addr_out = GT911_ADDR2; return true; }
  return false;
}
static bool touch_read_gt911(lv_point_t &pt, bool &pressed) {
  if (!s_gt_addr) { pressed = false; return false; }
  uint8_t status;
  if (!i2c_read16(s_gt_addr, 0x814E, &status, 1)) { pressed = false; return false; }
  uint8_t cnt = status & 0x0F;
  if (cnt == 0) { i2c_write16_1(s_gt_addr, 0x814E, 0); pressed = false; return true; }
  uint8_t d[8];
  if (!i2c_read16(s_gt_addr, 0x8150, d, 8)) { pressed = false; return false; }
  uint16_t x = (uint16_t)d[1] << 8 | d[0];
  uint16_t y = (uint16_t)d[3] << 8 | d[2];
  pt.x = (lv_coord_t)x; pt.y = (lv_coord_t)y; pressed = true;
  i2c_write16_1(s_gt_addr, 0x814E, 0);
  return true;
}

static void indev_read_cb(lv_indev_t *, lv_indev_data_t * data) {
  if (!s_touch_enabled) { data->state = LV_INDEV_STATE_RELEASED; return; }
  lv_point_t p; bool pr=false; bool ok=false;
  if (s_touch_type == TOUCH_FT5X06) ok = touch_read_ft5x06(p, pr);
  else if (s_touch_type == TOUCH_GT911) ok = touch_read_gt911(p, pr);
  if (!ok) { data->state = LV_INDEV_STATE_RELEASED; return; }
  if (pr) { data->point = p; data->state = LV_INDEV_STATE_PRESSED; }
  else    { data->state = LV_INDEV_STATE_RELEASED; }
}

static void touch_setup() {
  Wire.begin(TOUCH_SDA, TOUCH_SCL, 400000);
  if (touch_init_ft5x06()) {
    s_touch_type = TOUCH_FT5X06;
    Serial.println("Touch: FT5x06 detected @0x38");
  } else {
    uint8_t addr;
    if (touch_init_gt911(addr)) {
      s_touch_type = TOUCH_GT911; s_gt_addr = addr;
      Serial.printf("Touch: GT911 detected @0x%02X\n", addr);
    } else {
      s_touch_type = TOUCH_NONE;
      Serial.println("Touch: NOT found (check CT_SCL=38, CT_SDA=39, power & pull-ups)");
    }
  }
  lv_indev_t * indev = lv_indev_create();
  lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
  lv_indev_set_read_cb(indev, indev_read_cb);
}

// ====== UI 事件 ======
static void cb_slider_freq(lv_event_t * e){
  if (s_ui_busy || !s_cb_freq) return;
  lv_obj_t * s = (lv_obj_t*) lv_event_get_target(e);
  int val = lv_slider_get_value(s);
  s_ui_busy = true;
  s_cb_freq((float)val);
  char buf[48]; snprintf(buf,sizeof(buf),"Freq: %d Hz", val);
  lv_label_set_text(label_freq, buf);
  s_ui_busy = false;
}
static void cb_slider_duty(lv_event_t * e){
  if (s_ui_busy || !s_cb_duty) return;
  lv_obj_t * s = (lv_obj_t*) lv_event_get_target(e);
  int val = lv_slider_get_value(s);
  s_ui_busy = true;
  s_cb_duty((float)val);
  char buf[48]; snprintf(buf,sizeof(buf),"Duty: %d %%", val);
  lv_label_set_text(label_duty, buf);
  s_ui_busy = false;
}
static void cb_btn_carrier(lv_event_t *){
  static bool on = true;
  on = !on;
  if (s_cb_carrier) s_cb_carrier(on);
  lv_label_set_text(lv_obj_get_child(btn_carrier, 0), on ? "Carrier ON" : "Carrier OFF");
}

static void build_ui(){
  // 频率
  label_freq = lv_label_create(lv_screen_active());
  lv_label_set_text(label_freq, "Freq: 42000 Hz");
  lv_obj_align(label_freq, LV_ALIGN_TOP_MID, 0, 20);

  slider_freq = lv_slider_create(lv_screen_active());
  lv_slider_set_range(slider_freq, 35000, 55000);
  lv_slider_set_value(slider_freq, 42000, LV_ANIM_OFF);
  lv_obj_set_size(slider_freq, 500, 20);
  lv_obj_align(slider_freq, LV_ALIGN_TOP_MID, 0, 50);
  lv_obj_add_event_cb(slider_freq, cb_slider_freq, LV_EVENT_VALUE_CHANGED, NULL);

  // 占空比
  label_duty = lv_label_create(lv_screen_active());
  lv_label_set_text(label_duty, "Duty: 50 %");
  lv_obj_align(label_duty, LV_ALIGN_TOP_MID, 0, 90);

  slider_duty = lv_slider_create(lv_screen_active());
  lv_slider_set_range(slider_duty, 5, 95);
  lv_slider_set_value(slider_duty, 50, LV_ANIM_OFF);
  lv_obj_set_size(slider_duty, 500, 20);
  lv_obj_align(slider_duty, LV_ALIGN_TOP_MID, 0, 120);
  lv_obj_add_event_cb(slider_duty, cb_slider_duty, LV_EVENT_VALUE_CHANGED, NULL);

  // Carrier
  btn_carrier = lv_btn_create(lv_screen_active());
  lv_obj_set_size(btn_carrier, 200, 50);
  lv_obj_align(btn_carrier, LV_ALIGN_TOP_MID, 0, 170);
  lv_obj_add_event_cb(btn_carrier, cb_btn_carrier, LV_EVENT_CLICKED, NULL);
  lv_obj_t * l = lv_label_create(btn_carrier);
  lv_label_set_text(l, "Carrier ON");
  lv_obj_center(l);

  // PWM 引脚行
  label_pins = lv_label_create(lv_screen_active());
  char pins[64];
  snprintf(pins, sizeof(pins), "PWM: IO%d = HIN,  IO%d = LIN", s_pin_hi, s_pin_lo);
  lv_label_set_text(label_pins, pins);
  lv_obj_align(label_pins, LV_ALIGN_TOP_MID, 0, 235);
}

// ====== 对外 API ======
void display_ui_set_callbacks(cb_set_freq_t f_cb, cb_set_duty_t d_cb, cb_carrier_on_t c_cb){
  s_cb_freq = f_cb; s_cb_duty = d_cb; s_cb_carrier = c_cb;
}
void display_ui_set_pwm_pins(int pin_hi, int pin_lo){
  s_pin_hi = pin_hi; s_pin_lo = pin_lo;
  if (label_pins) {
    char pins[64];
    snprintf(pins, sizeof(pins), "PWM: IO%d = HIN,  IO%d = LIN", s_pin_hi, s_pin_lo);
    lv_label_set_text(label_pins, pins);
  }
}
void display_ui_touch_enable(bool en){ s_touch_enabled = en; }

void display_ui_begin(esp_lcd_panel_handle_t panel, int h_res, int v_res){
  s_panel = panel; s_w = h_res; s_h = v_res;

  lv_init();
  lv_tick_set_cb([]()->uint32_t { return (uint32_t)millis(); });

  // 分配部分刷新缓冲（PSRAM）
  int rows = 40;
  lv_color_t *buf1 = nullptr, *buf2 = nullptr;
  auto try_alloc = [&](int r)->bool{
    size_t sz = (size_t)h_res * r * sizeof(lv_color_t);
    buf1 = (lv_color_t*)heap_caps_malloc(sz, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf1) return false;
    buf2 = (lv_color_t*)heap_caps_malloc(sz, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return true;
  };
  if (!try_alloc(40)) { if (!try_alloc(30)) { if (!try_alloc(20)) {
    size_t sz = (size_t)h_res * 20 * sizeof(lv_color_t);
    buf1 = (lv_color_t*)heap_caps_malloc(sz, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    buf2 = nullptr; rows = 20;
    if (!buf1) { Serial.println("LVGL buf alloc failed"); while(1){ delay(1000);} }
  } else rows=20; } else rows=30; } else rows=40;

  s_disp = lv_display_create(h_res, v_res);
  lv_display_set_color_format(s_disp, LV_COLOR_FORMAT_RGB565);
  lv_display_set_flush_cb(s_disp, lv_flush_cb);
  size_t bytes = (size_t)h_res * rows * sizeof(lv_color_t);
  lv_display_set_buffers(s_disp, buf1, buf2, bytes, LV_DISPLAY_RENDER_MODE_PARTIAL);

  // 触摸
  touch_setup();

  // UI
  build_ui();
}

void display_ui_sync(float freq, float duty, bool carrier_on){
  static float pf=-1, pd=-1; static bool p_en=false;
  bool ch = (fabsf(freq-pf) > 0.5f) || (fabsf(duty-pd) > 0.5f) || (carrier_on!=p_en);
  if (!ch) return;

  s_ui_busy = true;
  if (slider_freq) lv_slider_set_value(slider_freq, (int)freq, LV_ANIM_OFF);
  if (label_freq) { char b[48]; snprintf(b,sizeof(b),"Freq: %d Hz",(int)freq); lv_label_set_text(label_freq, b); }
  if (slider_duty) lv_slider_set_value(slider_duty, (int)duty, LV_ANIM_OFF);
  if (label_duty) { char b[48]; snprintf(b,sizeof(b),"Duty: %d %%",(int)duty); lv_label_set_text(label_duty, b); }
  if (btn_carrier) lv_label_set_text(lv_obj_get_child(btn_carrier, 0), carrier_on ? "Carrier ON" : "Carrier OFF");
  s_ui_busy = false;

  pf=freq; pd=duty; p_en=carrier_on;
}

void display_ui_loop(void){
  lv_timer_handler();
}
