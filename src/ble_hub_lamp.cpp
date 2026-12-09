#include "ble_hub_lamp.h"

#include <ArduinoJson.h>
#include <ESPmDNS.h>
#include <HTTPClient.h>
#include <HomeSpan.h>
#include <WiFi.h>

static const uint32_t POLL_INTERVAL_MS = 30000;
static const uint32_t COALESCE_MS = 400;          // 「家庭」拖滑桿或選色會連續送出多個值
static const uint32_t HUB_TIMEOUT_MS = 35000;     // 中心要先連上燈，配對時還會等使用者按鍵

enum : uint8_t { WANT_POWER = 1, WANT_BRIGHT = 2, WANT_COLOR = 4 };

struct LampWant {
    bool power;
    uint8_t brightness;
    uint8_t r, g, b;
    uint8_t dirty;
    bool pair;
};

static portMUX_TYPE gMux = portMUX_INITIALIZER_UNLOCKED;
static LampStatus gStatus = {};
static LampWant gWant = {false, 50, 255, 152, 0, 0, false};
static volatile uint32_t gVersion = 0;
static TaskHandle_t gTask = nullptr;
static String gHubIp;

static void bumpVersion() { gVersion = gVersion + 1; }

static void hsvToRgb(float h, float s, uint8_t &r, uint8_t &g, uint8_t &b) {
    s = constrain(s, 0.0f, 100.0f) / 100.0f;
    h = fmodf(h, 360.0f) / 60.0f;
    int i = (int)h;
    float f = h - i, p = 1 - s, q = 1 - s * f, t = 1 - s * (1 - f);
    float rf, gf, bf;
    switch (i) {
        case 0: rf = 1; gf = t; bf = p; break;
        case 1: rf = q; gf = 1; bf = p; break;
        case 2: rf = p; gf = 1; bf = t; break;
        case 3: rf = p; gf = q; bf = 1; break;
        case 4: rf = t; gf = p; bf = 1; break;
        default: rf = 1; gf = p; bf = q; break;
    }
    r = lroundf(rf * 255);
    g = lroundf(gf * 255);
    b = lroundf(bf * 255);
}

static void rgbToHs(uint8_t r, uint8_t g, uint8_t b, float &h, float &s) {
    float rf = r / 255.0f, gf = g / 255.0f, bf = b / 255.0f;
    float mx = max(rf, max(gf, bf)), mn = min(rf, min(gf, bf)), d = mx - mn;
    s = mx > 0 ? d / mx * 100 : 0;
    if (d == 0) h = 0;
    else if (mx == rf) h = 60 * fmodf((gf - bf) / d + 6, 6);
    else if (mx == gf) h = 60 * ((bf - rf) / d + 2);
    else h = 60 * ((rf - gf) / d + 4);
}

static void setMessage(const String &msg) {
    portENTER_CRITICAL(&gMux);
    strlcpy(gStatus.lastMessage, msg.c_str(), sizeof(gStatus.lastMessage));
    portEXIT_CRITICAL(&gMux);
}

static void resolveHub() {
    IPAddress ip = MDNS.queryHost(BLE_HUB_MDNS_NAME, 2000);
    gHubIp = ip == IPAddress((uint32_t)0) ? String(BLE_HUB_FALLBACK_IP) : ip.toString();
    portENTER_CRITICAL(&gMux);
    strlcpy(gStatus.hubIp, gHubIp.c_str(), sizeof(gStatus.hubIp));
    portEXIT_CRITICAL(&gMux);
}

static void applyLamp(JsonArrayConst devices) {
    for (JsonObjectConst d : devices) {
        if (strcmp(d["control_type"] | "", "yeelight_lamp") != 0) continue;
        String power, color;
        int bright = -1, ct = 0;
        uint8_t mode = 0;
        for (JsonObjectConst m : d["metrics"].as<JsonArrayConst>()) {
            const char *key = m["key"] | "";
            const char *val = m["value"] | "";
            if (!strcmp(key, "lamp_power")) power = val;
            else if (!strcmp(key, "lamp_bright")) bright = atoi(val);
            else if (!strcmp(key, "lamp_color")) color = val;
            else if (!strcmp(key, "lamp_ct")) ct = atoi(val);
            else if (!strcmp(key, "lamp_mode")) mode = strstr(val, "RGB") ? 1 : strstr(val, "CT") ? 2 : 0;
        }
        portENTER_CRITICAL(&gMux);
        strlcpy(gStatus.mac, d["mac"] | "", sizeof(gStatus.mac));
        if (power.length() && bright >= 0) {
            gStatus.valid = true;
            gStatus.power = power.indexOf("ON") >= 0;
            gStatus.brightness = constrain(bright, 1, 100);
            gStatus.mode = mode;
            gStatus.ct = ct;
            if (color.length() == 7) {
                uint32_t rgb = strtoul(color.c_str() + 1, nullptr, 16);
                gStatus.r = rgb >> 16;
                gStatus.g = rgb >> 8;
                gStatus.b = rgb;
            }
            gStatus.updatedMs = millis();
        }
        portEXIT_CRITICAL(&gMux);
        return;
    }
}

// 呼叫 BLE 智慧中心，回應中的燈況順便更新；回傳 HTTP 是否成功，ok 為中心回報的結果
static bool hubGet(const String &path, bool &ok, String &message) {
    if (!gHubIp.length()) resolveHub();
    WiFiClient client;
    HTTPClient http;
    http.useHTTP10(true);  // 中心對 HTTP/1.1 回 chunked，HTTP/1.0 才能直接串流解析
    http.setConnectTimeout(3000);
    http.setTimeout(HUB_TIMEOUT_MS);
    if (!http.begin(client, "http://" + gHubIp + path)) return false;
    int code = http.GET();
    if (code != 200) {
        http.end();
        message = "BLE 智慧中心無回應 (" + String(code) + ")";
        gHubIp = "";
        portENTER_CRITICAL(&gMux);
        gStatus.hubOnline = false;
        portEXIT_CRITICAL(&gMux);
        return false;
    }

    JsonDocument filter;
    for (JsonObject dev : {filter["devices"][0].to<JsonObject>(), filter["state"]["devices"][0].to<JsonObject>()}) {
        dev["mac"] = true;
        dev["control_type"] = true;
        dev["metrics"][0]["key"] = true;
        dev["metrics"][0]["value"] = true;
    }
    filter["ok"] = true;
    filter["message"] = true;

    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, http.getStream(), DeserializationOption::Filter(filter));
    http.end();
    if (err) {
        message = String("解析中心回應失敗：") + err.c_str();
        return false;
    }
    ok = doc["ok"] | true;
    message = doc["message"] | "";
    JsonArrayConst devices = doc["devices"].is<JsonArrayConst>() ? doc["devices"].as<JsonArrayConst>()
                                                                   : doc["state"]["devices"].as<JsonArrayConst>();
    applyLamp(devices);
    portENTER_CRITICAL(&gMux);
    gStatus.hubOnline = true;
    portEXIT_CRITICAL(&gMux);
    return true;
}

static bool lampControl(const char *action, const String &p1 = "", const String &p2 = "") {
    char mac[18];
    portENTER_CRITICAL(&gMux);
    memcpy(mac, gStatus.mac, sizeof(mac));
    portEXIT_CRITICAL(&gMux);
    if (!mac[0]) {
        setMessage("BLE 智慧中心找不到床頭燈");
        return false;
    }
    String path = String("/api/control?mac=") + mac + "&action=" + action;
    if (p1.length()) path += "&p1=" + p1;
    if (p2.length()) path += "&p2=" + p2;

    for (int attempt = 0; attempt < 2; attempt++) {
        bool ok = false;
        String message;
        bool reached = hubGet(path, ok, message);
        // 燈具回 43 63 01 代表這個中心的 Token 還沒經過燈頂按鍵授權
        int8_t auth = ok ? 1 : message.indexOf("436301") >= 0 || message.indexOf("43 63 01") >= 0 ? 0 : -1;
        portENTER_CRITICAL(&gMux);
        if (auth >= 0) gStatus.authorized = auth;
        portEXIT_CRITICAL(&gMux);
        setMessage(message);
        if (ok) return true;
        if (!reached && attempt == 0) resolveHub();
        if (auth == 0) return false;
        vTaskDelay(pdMS_TO_TICKS(3000));
    }
    return false;
}

static void lampTask(void *) {
    uint32_t lastPoll = 0;
    for (;;) {
        if (WiFi.status() != WL_CONNECTED) {
            vTaskDelay(pdMS_TO_TICKS(2000));
            continue;
        }
        uint32_t sinceLast = millis() - lastPoll;
        uint32_t wait = !lastPoll || sinceLast >= POLL_INTERVAL_MS ? 0 : POLL_INTERVAL_MS - sinceLast;
        if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(wait))) vTaskDelay(pdMS_TO_TICKS(COALESCE_MS));

        portENTER_CRITICAL(&gMux);
        LampWant want = gWant;
        gWant.dirty = 0;
        gWant.pair = false;
        gStatus.pending = want.dirty != 0;
        gStatus.pairing = want.pair;
        portEXIT_CRITICAL(&gMux);

        if (want.pair || want.dirty) {
            if (!gStatus.mac[0]) {
                bool ok;
                String msg;
                hubGet("/api/devices", ok, msg);
            }
            if (want.pair) lampControl("yeelight_pair");
            if (want.dirty & WANT_POWER) lampControl("yeelight_power", want.power ? "1" : "0");
            if (want.power && (want.dirty & WANT_COLOR)) {
                char hex[7];
                snprintf(hex, sizeof(hex), "%02X%02X%02X", want.r, want.g, want.b);
                lampControl("yeelight_rgb", hex, String(want.brightness));
            } else if (want.power && (want.dirty & WANT_BRIGHT)) {
                lampControl("yeelight_bright", String(want.brightness));
            }
        } else {
            bool ok;
            String msg;
            if (!hubGet("/api/devices", ok, msg)) setMessage(msg);
        }
        lastPoll = millis();

        portENTER_CRITICAL(&gMux);
        gStatus.pending = gWant.dirty != 0;
        gStatus.pairing = gWant.pair;
        portEXIT_CRITICAL(&gMux);
        bumpVersion();
    }
}

static void requestChange(uint8_t flag) {
    portENTER_CRITICAL(&gMux);
    gWant.dirty |= flag;
    gStatus.pending = true;
    portEXIT_CRITICAL(&gMux);
    bumpVersion();
    if (gTask) xTaskNotifyGive(gTask);
}

void lampBegin() {
    gStatus.authorized = -1;
    strlcpy(gStatus.hubIp, BLE_HUB_FALLBACK_IP, sizeof(gStatus.hubIp));
    xTaskCreatePinnedToCore(lampTask, "bleHubLamp", 8 * 1024, nullptr, 1, &gTask, 0);
}

void lampSetPower(bool on) {
    portENTER_CRITICAL(&gMux);
    gWant.power = on;
    portEXIT_CRITICAL(&gMux);
    requestChange(WANT_POWER);
}

// 調亮度或顏色時燈若是關著，一併開燈
void lampSetBrightness(int pct) {
    portENTER_CRITICAL(&gMux);
    uint8_t flags = WANT_BRIGHT | (gStatus.power ? 0 : WANT_POWER);
    gWant.power = true;
    gWant.brightness = constrain(pct, 1, 100);
    portEXIT_CRITICAL(&gMux);
    requestChange(flags);
}

void lampSetColor(float hue, float sat) {
    uint8_t r, g, b;
    hsvToRgb(hue, sat, r, g, b);
    portENTER_CRITICAL(&gMux);
    uint8_t flags = WANT_COLOR | (gStatus.power ? 0 : WANT_POWER);
    if (!(gWant.dirty & WANT_BRIGHT) && gStatus.valid) gWant.brightness = gStatus.brightness;
    gWant.power = true;
    gWant.r = r;
    gWant.g = g;
    gWant.b = b;
    portEXIT_CRITICAL(&gMux);
    requestChange(flags);
}

void lampRequestPair() {
    portENTER_CRITICAL(&gMux);
    gWant.pair = true;
    gStatus.pairing = true;
    portEXIT_CRITICAL(&gMux);
    bumpVersion();
    if (gTask) xTaskNotifyGive(gTask);
}

uint32_t lampVersion() { return gVersion; }

void lampGetStatus(LampStatus &out) {
    portENTER_CRITICAL(&gMux);
    out = gStatus;
    portEXIT_CRITICAL(&gMux);
}

uint32_t lampTaskStackFree() {
    return gTask ? uxTaskGetStackHighWaterMark(gTask) : 0;
}

struct LampBulb : Service::LightBulb {
    SpanCharacteristic *on;
    SpanCharacteristic *brightness;
    SpanCharacteristic *hue;
    SpanCharacteristic *sat;
    uint32_t seenVersion = 0;

    LampBulb() : Service::LightBulb() {
        on         = new Characteristic::On(0);
        brightness = (new Characteristic::Brightness(50))->setRange(1, 100, 1);
        hue        = new Characteristic::Hue(36);
        sat        = new Characteristic::Saturation(100);
    }

    boolean update() override {
        if (brightness->updated()) lampSetBrightness(brightness->getNewVal());
        if (hue->updated() || sat->updated()) lampSetColor(hue->getNewVal<float>(), sat->getNewVal<float>());
        // 開關最後處理，「關燈」才不會被同一批的亮度或顏色改回開
        if (on->updated()) lampSetPower(on->getNewVal());
        return true;
    }

    void loop() override {
        uint32_t v = lampVersion();
        if (v == seenVersion) return;
        LampStatus s;
        lampGetStatus(s);
        // 指令還在路上時，中心回報的是舊燈況，先不要蓋掉「家庭」裡剛設定的值
        if (s.pending || !s.valid) return;
        seenVersion = v;
        if (on->getVal() != (int)s.power) on->setVal(s.power);
        if (brightness->getVal() != s.brightness) brightness->setVal(s.brightness);
        float h = 0, sa = 0;
        if (s.mode == 1) rgbToHs(s.r, s.g, s.b, h, sa);
        if (fabsf(hue->getVal<float>() - h) > 0.5f) hue->setVal(h);
        if (fabsf(sat->getVal<float>() - sa) > 0.5f) sat->setVal(sa);
    }
};

void setupLampAccessory() {
    new LampBulb();
}
