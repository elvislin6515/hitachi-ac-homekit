#include <Arduino.h>
#include <HomeSpan.h>

#include "hitachi_cloud_config.h"
#include "secrets.h"

#define FW_VERSION "0.1.0"

// 冷氣配件：目前只更新本機狀態，雲端同步在 hitachi_cloud 模組完成後接上
struct HitachiHeaterCooler : Service::HeaterCooler {
    SpanCharacteristic *active;
    SpanCharacteristic *currentTemp;
    SpanCharacteristic *currentState;
    SpanCharacteristic *targetState;
    SpanCharacteristic *coolingTemp;
    SpanCharacteristic *heatingTemp;
    SpanCharacteristic *fanSpeed;

    HitachiHeaterCooler() : Service::HeaterCooler() {
        active       = new Characteristic::Active(0);
        currentTemp  = new Characteristic::CurrentTemperature(26);
        currentState = new Characteristic::CurrentHeaterCoolerState(0);
        targetState  = (new Characteristic::TargetHeaterCoolerState(2))->setValidValues(3, 0, 1, 2);
        coolingTemp  = (new Characteristic::CoolingThresholdTemperature(26))->setRange(16, 32, 1);
        heatingTemp  = (new Characteristic::HeatingThresholdTemperature(26))->setRange(16, 32, 1);
        fanSpeed     = (new Characteristic::RotationSpeed(0))->setRange(0, HITACHI_FAN_SPEED_MAX, 1);
    }

    boolean update() override {
        if (active->updated())      Serial.printf("[HomeKit] 開關 -> %d\n", active->getNewVal());
        if (targetState->updated()) Serial.printf("[HomeKit] 模式 -> %d\n", targetState->getNewVal());
        if (coolingTemp->updated()) Serial.printf("[HomeKit] 冷氣溫度 -> %.0f\n", coolingTemp->getNewVal<float>());
        if (heatingTemp->updated()) Serial.printf("[HomeKit] 暖氣溫度 -> %.0f\n", heatingTemp->getNewVal<float>());
        if (fanSpeed->updated())    Serial.printf("[HomeKit] 風速 -> %d\n", fanSpeed->getNewVal());
        return true;
    }
};

void setup() {
    Serial.begin(115200);
    delay(200);
    Serial.printf("\n=== 日立冷氣 HomeKit 橋接器 %s ===\n", FW_VERSION);

    homeSpan.setLogLevel(0);
    homeSpan.setSketchVersion(FW_VERSION);
    homeSpan.setApSSID("HitachiAC-Setup");
    homeSpan.setApPassword("hitachisetup");
    homeSpan.setPairingCode(HOMEKIT_SETUP_CODE);
    homeSpan.setQRID("HTAC");
    homeSpan.setHostNameSuffix("");
    homeSpan.enableAutoStartAP();
    homeSpan.begin(Category::AirConditioners, "日立冷氣", "hitachi-ac", "Hitachi AC Bridge");

    new SpanAccessory();
    new Service::AccessoryInformation();
    new Characteristic::Identify();
    new Characteristic::Name("日立冷氣");
    new Characteristic::Manufacturer("Jci Hitachi TW");
    new Characteristic::Model("ESP32 Hitachi AC Bridge");
    new Characteristic::FirmwareRevision(FW_VERSION);
    new HitachiHeaterCooler();

    Serial.printf("[HomeKit] 配對碼 %s\n", HOMEKIT_SETUP_CODE_TEXT);
}

void loop() {
    homeSpan.poll();
}
