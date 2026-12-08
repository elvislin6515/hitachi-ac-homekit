#pragma once

#include <Arduino.h>

enum CloudState : uint8_t {
    CLOUD_NO_ACCOUNT,   // 尚未設定日立帳號
    CLOUD_WAIT_WIFI,
    CLOUD_WAIT_TIME,    // 等 NTP，SigV4 需要正確時間
    CLOUD_LOGIN,
    CLOUD_ONLINE,
    CLOUD_BACKOFF,      // 暫時失敗，等待重試
    CLOUD_AUTH_FAILED,  // 帳密被拒，改帳號前不再重試，避免帳號被鎖
};

struct AcStatus {
    bool valid;
    uint8_t power;
    uint8_t mode;
    uint8_t fanSpeed;
    uint8_t quickMode;
    uint8_t cleanSwitch;
    uint8_t cleanNotify;
    int8_t targetTemp;
    int8_t indoorTemp;
    uint8_t humidity;
    uint16_t pm25;
    int8_t wifiRssi;
    uint8_t tempMin;
    uint8_t tempMax;
    char name[48];
    char model[24];
    char firmware[16];
    uint32_t updatedEpoch;
};

void hitachiCloudBegin();
void hitachiCloudSetAccount(const char *email, const char *password);
bool hitachiCloudHasAccount();
String hitachiCloudEmail();

// HomeKit / 網頁送出控制指令，field 為日立欄位名（Switch、Mode、TemperatureSetting...）
bool hitachiCloudSend(const char *field, int value);

// 狀態每次更新都會遞增，HomeKit 端比對版本決定是否刷新
uint32_t hitachiCloudVersion();
void hitachiCloudGetStatus(AcStatus &out);

CloudState hitachiCloudState();
const char *hitachiCloudStateText();
String hitachiCloudLastError();
bool hitachiCloudIsHost();
uint32_t hitachiCloudTaskStackFree();
