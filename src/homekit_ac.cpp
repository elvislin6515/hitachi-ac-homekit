#include "homekit_ac.h"

#include <HomeSpan.h>

#include "hitachi_cloud.h"
#include "hitachi_cloud_config.h"

static void setIfChanged(SpanCharacteristic *c, int v) {
    if (c->getVal() != v) c->setVal(v);
}

static void setIfChanged(SpanCharacteristic *c, float v) {
    if (fabsf(c->getVal<float>() - v) > 0.01f) c->setVal(v);
}

// HomeKit TargetHeaterCoolerState：0 自動、1 暖氣、2 冷氣。除濕、送風在「家庭」顯示為自動。
static int modeToTarget(uint8_t mode) {
    return mode == HMODE_HEAT ? 1 : mode == HMODE_COOL ? 2 : 0;
}

static int targetToMode(int target) {
    return target == 1 ? HMODE_HEAT : target == 2 ? HMODE_COOL : HMODE_AUTO;
}

// HomeKit CurrentHeaterCoolerState：0 未啟用、1 待機、2 暖氣中、3 冷氣中
static int currentState(const AcStatus &s) {
    if (!s.power) return 0;
    switch (s.mode) {
        case HMODE_COOL: return s.indoorTemp > s.targetTemp ? 3 : 1;
        case HMODE_HEAT: return s.indoorTemp < s.targetTemp ? 2 : 1;
        case HMODE_AUTO:
            if (s.indoorTemp > s.targetTemp) return 3;
            if (s.indoorTemp < s.targetTemp) return 2;
            return 1;
        default: return 1;
    }
}

struct AcHeaterCooler : Service::HeaterCooler {
    SpanCharacteristic *active;
    SpanCharacteristic *currentTemp;
    SpanCharacteristic *current;
    SpanCharacteristic *target;
    SpanCharacteristic *coolingTemp;
    SpanCharacteristic *heatingTemp;
    SpanCharacteristic *fanSpeed;
    uint32_t seenVersion = 0;

    AcHeaterCooler() : Service::HeaterCooler() {
        active      = new Characteristic::Active(0);
        currentTemp = new Characteristic::CurrentTemperature(26);
        current     = new Characteristic::CurrentHeaterCoolerState(0);
        target      = new Characteristic::TargetHeaterCoolerState(2);
        coolingTemp = (new Characteristic::CoolingThresholdTemperature(26))->setRange(16, 32, 1);
        heatingTemp = (new Characteristic::HeatingThresholdTemperature(26))->setRange(16, 32, 1);
        fanSpeed    = (new Characteristic::RotationSpeed(0))->setRange(0, HITACHI_FAN_SPEED_MAX, 1);
    }

    boolean update() override {
        if (active->updated()) hitachiCloudSend("Switch", active->getNewVal());
        if (target->updated()) hitachiCloudSend("Mode", targetToMode(target->getNewVal()));
        if (coolingTemp->updated()) {
            hitachiCloudSend("TemperatureSetting", (int)lroundf(coolingTemp->getNewVal<float>()));
        } else if (heatingTemp->updated()) {
            hitachiCloudSend("TemperatureSetting", (int)lroundf(heatingTemp->getNewVal<float>()));
        }
        if (fanSpeed->updated()) hitachiCloudSend("FanSpeed", fanSpeed->getNewVal());
        return true;
    }

    void loop() override {
        uint32_t v = hitachiCloudVersion();
        if (v == seenVersion) return;
        seenVersion = v;
        AcStatus s;
        hitachiCloudGetStatus(s);
        if (!s.valid) return;

        int setTemp = constrain((int)s.targetTemp, 16, 32);
        setIfChanged(active, (int)s.power);
        setIfChanged(currentTemp, (float)s.indoorTemp);
        setIfChanged(target, modeToTarget(s.mode));
        setIfChanged(current, currentState(s));
        setIfChanged(coolingTemp, (float)setTemp);
        setIfChanged(heatingTemp, (float)setTemp);
        setIfChanged(fanSpeed, (int)constrain((int)s.fanSpeed, 0, HITACHI_FAN_SPEED_MAX));
    }
};

struct AcHumidity : Service::HumiditySensor {
    SpanCharacteristic *humidity;
    uint32_t seenVersion = 0;

    AcHumidity() : Service::HumiditySensor() {
        humidity = new Characteristic::CurrentRelativeHumidity(50);
    }

    void loop() override {
        uint32_t v = hitachiCloudVersion();
        if (v == seenVersion) return;
        seenVersion = v;
        AcStatus s;
        hitachiCloudGetStatus(s);
        if (s.valid) setIfChanged(humidity, (float)constrain((int)s.humidity, 0, 100));
    }
};

struct AcSwitch : Service::Switch {
    const char *field;
    uint8_t AcStatus::*member;
    SpanCharacteristic *on;
    uint32_t seenVersion = 0;

    AcSwitch(const char *name, const char *field, uint8_t AcStatus::*member)
        : Service::Switch(), field(field), member(member) {
        new Characteristic::Name(name);
        new Characteristic::ConfiguredName(name);
        on = new Characteristic::On(0);
    }

    boolean update() override {
        hitachiCloudSend(field, on->getNewVal() ? 1 : 0);
        return true;
    }

    void loop() override {
        uint32_t v = hitachiCloudVersion();
        if (v == seenVersion) return;
        seenVersion = v;
        AcStatus s;
        hitachiCloudGetStatus(s);
        if (s.valid) setIfChanged(on, s.*member ? 1 : 0);
    }
};

void setupAcAccessory() {
    (new AcHeaterCooler())->setPrimary();
    new AcHumidity();
    new AcSwitch("快速運轉", "QuickMode", &AcStatus::quickMode);
    new AcSwitch("凍結洗淨", "CleanSwitch", &AcStatus::cleanSwitch);
}
