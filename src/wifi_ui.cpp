#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include "wifi_ui.h"

// ---- 从 main.cpp 引用到的变量/函数（保持名字一致）-----------------
extern volatile float g_freq;         // 载波频率
extern volatile float g_duty;         // 占空
extern volatile bool  g_enable;       // 输出开关

extern volatile bool  burst_enable;
extern volatile float burst_hz;
extern volatile float burst_duty;

extern volatile bool     sweep_enable;
extern volatile float    sweep_start;
extern volatile float    sweep_end;
extern volatile float    sweep_step;
extern volatile uint32_t sweep_dwell_ms;

// 这些函数请在 main.cpp 里定义为“非 static”：
extern void set_freq(float hz);
extern void set_duty(float duty);
extern void carrier_on(bool on);

// ---- 本模块自用的小工具 --------------------------------------------
static inline float clampf_local(float v, float lo, float hi) {
  if (v < lo) v = lo;
  if (v > hi) v = hi;
  return v;
}

// ---- WebServer 实例 -------------------------------------------------
static WebServer server(80);

// ---- 页面 -----------------------------------------------------------
static String htmlPage() {
  String s;
  s  = "<!doctype html><html><head><meta name='viewport' content='width=device-width,initial-scale=1'>"
       "<style>body{font-family:sans-serif;max-width:680px;margin:24px auto;padding:0 12px}"
       "section{border:1px solid #ddd;border-radius:10px;padding:12px;margin:12px 0}"
       "input{width:100%;padding:8px;margin:6px 0;font-size:16px}"
       "button{padding:10px 16px;font-size:16px;margin-right:8px}"
       "h2{margin:6px 0 12px}</style></head><body>";
  s += "<h2>ESP32 Ultrasonic Driver</h2>";

  s += "<section><h3>Carrier</h3><form action='/set' method='get'>"
       "Freq (35k~55k Hz): <input type='number' step='1' min='1000' max='200000' name='f' value='" + String(g_freq,0) + "'>"
       "Duty (5~95 %): <input type='number' step='0.1' min='5' max='95' name='d' value='" + String(g_duty,1) + "'>"
       "<button type='submit'>Update</button></form>"
       "<p>Current: f=" + String(g_freq,1) + " Hz, d=" + String(g_duty,1) + "%</p>"
       "<p><a href='/on'><button type='button'>ON</button></a>"
       "<a href='/off'><button type='button'>OFF</button></a></p></section>";

  s += "<section><h3>Burst</h3><form action='/burst' method='get'>"
       "Enable: <input type='number' min='0' max='1' name='en' value='" + String((int)burst_enable) + "'><br>"
       "Burst Hz: <input type='number' step='1' min='1' max='1000' name='bhz' value='" + String(burst_hz,0) + "'>"
       "Burst Duty % (5~95): <input type='number' step='1' min='5' max='95' name='bd' value='" + String(burst_duty,0) + "'>"
       "<button type='submit'>Apply</button></form>"
       "<p>burst=" + String((int)burst_enable) + " (" + String(burst_hz,0) + " Hz, " + String(burst_duty,0) + "%)</p></section>";

  s += "<section><h3>Sweep</h3><form action='/sweep' method='get'>"
       "Enable: <input type='number' min='0' max='1' name='en' value='" + String((int)sweep_enable) + "'><br>"
       "Start Hz: <input type='number' step='1' name='sstart' value='" + String(sweep_start,0) + "'>"
       "End Hz: <input type='number' step='1' name='send' value='" + String(sweep_end,0) + "'>"
       "Step Hz: <input type='number' step='1' name='sstep' value='" + String(sweep_step,0) + "'>"
       "Dwell ms: <input type='number' step='10' name='sdwell' value='" + String(sweep_dwell_ms) + "'>"
       "<button type='submit'>Apply</button></form>"
       "<p>sweep=" + String((int)sweep_enable) + " [" + String(sweep_start,0) + "~" + String(sweep_end,0) + " Hz, step "
       + String(sweep_step,0) + " Hz, dwell " + String(sweep_dwell_ms) + " ms]</p></section>";

  s += "<small>Tip: Keep duty near 50% for max fundamental; tune freq near resonance.</small>";
  s += "</body></html>";
  return s;
}

// ---- 路由处理 -------------------------------------------------------
static void handleRoot(){ server.send(200, "text/html", htmlPage()); }

static void handleSet(){
  if (server.hasArg("f")) set_freq(server.arg("f").toFloat());
  if (server.hasArg("d")) set_duty(server.arg("d").toFloat());
  server.sendHeader("Location","/"); server.send(303);
}
static void handleOn(){  g_enable = true;  carrier_on(true);  server.sendHeader("Location","/"); server.send(303); }
static void handleOff(){ g_enable = false; carrier_on(false); server.sendHeader("Location","/"); server.send(303); }

static void handleBurst(){
  if (server.hasArg("en"))  burst_enable = server.arg("en").toInt()!=0;
  if (server.hasArg("bhz")) burst_hz     = max(1.0f, server.arg("bhz").toFloat());
  if (server.hasArg("bd"))  burst_duty   = clampf_local(server.arg("bd").toFloat(), 5.0f, 95.0f);
  server.sendHeader("Location","/"); server.send(303);
}
static void handleSweep(){
  if (server.hasArg("en"))     sweep_enable   = server.arg("en").toInt()!=0;
  if (server.hasArg("sstart")) sweep_start    = server.arg("sstart").toFloat();
  if (server.hasArg("send"))   sweep_end      = server.arg("send").toFloat();
  if (server.hasArg("sstep"))  sweep_step     = server.arg("sstep").toFloat();
  if (server.hasArg("sdwell")) sweep_dwell_ms = server.arg("sdwell").toInt();
  server.sendHeader("Location","/"); server.send(303);
}

// ---- 对外 API -------------------------------------------------------
void setup_wifi_web(const char* ap_ssid, const char* ap_pass) {
  const char* ssid = ap_ssid ? ap_ssid : "ESP32-Ultrasonic";
  const char* pass = ap_pass ? ap_pass : "zhansibo";

  WiFi.mode(WIFI_AP);
  WiFi.softAP(ssid, pass);
  IPAddress ip = WiFi.softAPIP();
  Serial.printf("AP SSID: %s  PASS: %s  IP: %s\n", ssid, pass, ip.toString().c_str());

  server.on("/",       handleRoot);
  server.on("/set",    handleSet);
  server.on("/on",     handleOn);
  server.on("/off",    handleOff);
  server.on("/burst",  handleBurst);
  server.on("/sweep",  handleSweep);
  server.begin();
}

void loop_wifi_web() {
  server.handleClient();
}
