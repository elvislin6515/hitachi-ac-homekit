#pragma once

#include <Arduino.h>

// 米家藍牙床頭燈 (Yeelight BLE) 透過區網的 ESP32 BLE 智慧中心控制；本機不碰藍牙
#define BLE_HUB_MDNS_NAME   "esp32-ble-scanner"
#define BLE_HUB_FALLBACK_IP "192.168.0.131"

struct LampStatus {
    bool valid;          // 已從 BLE 智慧中心讀到燈況
    bool hubOnline;
    int8_t authorized;   // -1 未知、0 燈具拒絕（要按燈頂鍵授權）、1 已授權
    bool power;
    uint8_t brightness;  // 1–100
    uint8_t mode;        // 1 彩光、2 色溫、0 其他
    uint8_t r, g, b;
    uint16_t ct;
    bool pending;        // 還有指令沒送到燈
    bool pairing;
    char mac[18];
    char hubIp[16];
    char lastMessage[160];
    uint32_t updatedMs;
};

void lampBegin();
void lampSetPower(bool on);
void lampSetBrightness(int pct);
void lampSetColor(float hue, float sat);
// 請 BLE 智慧中心送出配對請求，燈具會等使用者在約 12 秒內按一下燈頂情景鍵
void lampRequestPair();

uint32_t lampVersion();
void lampGetStatus(LampStatus &out);
uint32_t lampTaskStackFree();

// 建立 HomeKit 燈泡服務。需在 homeSpan.begin() 之後、對應的 SpanAccessory 內呼叫。
void setupLampAccessory();
