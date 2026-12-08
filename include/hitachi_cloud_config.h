#pragma once

// Jci Hitachi（台灣日立「雲端智慧控」）AWS 後端座標，取自
// homebridge-jci-hitachi-platform (Apache-2.0)。換成 AirCloud Go 等其他產品線就不適用。
#define HITACHI_AWS_REGION        "ap-northeast-1"
#define HITACHI_COGNITO_IDP_HOST  "cognito-idp.ap-northeast-1.amazonaws.com"
#define HITACHI_COGNITO_ID_HOST   "cognito-identity.ap-northeast-1.amazonaws.com"
#define HITACHI_COGNITO_CLIENT_ID "7kfnjsb66ei1qt5s5gjv6j1lp6"
#define HITACHI_USER_POOL_ID      "ap-northeast-1_aTZeaievK"
#define HITACHI_IOT_API_HOST      "iot-api.jci-hitachi-smarthome.com"
#define HITACHI_MQTT_HOST         "a8kcu267h96in-ats.iot.ap-northeast-1.amazonaws.com"

// 冷氣 Mode 代碼
enum HitachiMode : uint8_t {
    HMODE_COOL = 0,
    HMODE_DRY  = 1,
    HMODE_FAN  = 2,
    HMODE_AUTO = 3,
    HMODE_HEAT = 4,
};

// FanSpeed 0..6：自動、靜音、低、中、高、急速、強風
#define HITACHI_FAN_SPEED_MAX 6
