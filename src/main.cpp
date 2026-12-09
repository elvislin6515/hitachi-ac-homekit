#include <Arduino.h>
#include <HomeSpan.h>

#include "app_version.h"
#include "ble_hub_lamp.h"
#include "hitachi_cloud.h"
#include "homekit_ac.h"
#include "secrets.h"
#include "web_ui.h"

void setup() {
    Serial.begin(115200);
    delay(200);
    Serial.printf("\n=== 日立冷氣 HomeKit 橋接器 %s ===\n", FW_VERSION);

    hitachiCloudBegin();
    lampBegin();

    homeSpan.setLogLevel(0);
    homeSpan.setSketchVersion(FW_VERSION);
    homeSpan.setApSSID("HitachiAC-Setup");
    homeSpan.setApPassword("hitachisetup");
    homeSpan.setPairingCode(HOMEKIT_SETUP_CODE);
    homeSpan.setQRID(HOMEKIT_SETUP_ID);
    homeSpan.setHostNameSuffix("");
    homeSpan.setPortNum(HAP_PORT);
#ifdef WIFI_SSID
    homeSpan.setWifiCredentials(WIFI_SSID, WIFI_PASSWORD);
#endif
    homeSpan.enableAutoStartAP();
    homeSpan.setWifiCallback(webUiBegin);
    homeSpan.begin(HOMEKIT_CATEGORY, "家電橋接器", "hitachi-ac", "Hitachi AC Bridge");

    new SpanAccessory();
    new Service::AccessoryInformation();
    new Characteristic::Identify();
    new Characteristic::Name("家電橋接器");
    new Characteristic::Manufacturer("elvislin6515");
    new Characteristic::Model("ESP32 HomeKit Bridge");
    new Characteristic::FirmwareRevision(FW_VERSION);

    new SpanAccessory();
    new Service::AccessoryInformation();
    new Characteristic::Identify();
    new Characteristic::Name("日立冷氣");
    new Characteristic::Manufacturer("Jci Hitachi TW");
    new Characteristic::Model("Hitachi 雲端智慧控");
    setupAcAccessory();

    new SpanAccessory();
    new Service::AccessoryInformation();
    new Characteristic::Identify();
    new Characteristic::Name("床頭燈");
    new Characteristic::Manufacturer("Yeelight");
    new Characteristic::Model("米家藍牙床頭燈 (經 BLE 智慧中心)");
    setupLampAccessory();

    Serial.printf("[HomeKit] 配對碼 %s\n", HOMEKIT_SETUP_CODE_TEXT);
}

void loop() {
    homeSpan.poll();
    webUiLoop();
}
