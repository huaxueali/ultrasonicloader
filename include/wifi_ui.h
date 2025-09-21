#pragma once

// 可选：自定义 AP SSID / 密码（不传则用默认）
void setup_wifi_web(const char* ap_ssid = nullptr, const char* ap_pass = nullptr);

// 放在 loop() 里一直调
void loop_wifi_web();
