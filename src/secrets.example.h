#pragma once

// 複製成 src/secrets.h 後填入自己的值；secrets.h 不會進 git。
// HomeKit 配對碼必須是 8 位數字，不可用 12345678、11111111 這類太簡單的組合。
// 日立帳號密碼不寫在這裡，由 http://hitachi-ac.local:8080 設定並存在 ESP32 的 NVS。

// 選填：直接寫入家中 Wi-Fi，省去第一次開 HitachiAC-Setup 熱點設定
// #define WIFI_SSID     "your-ssid"
// #define WIFI_PASSWORD "your-password"
#define HOMEKIT_SETUP_CODE      "38194527"
#define HOMEKIT_SETUP_CODE_TEXT "381-94-527"
