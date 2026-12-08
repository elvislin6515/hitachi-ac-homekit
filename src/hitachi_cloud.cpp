#include "hitachi_cloud.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <PubSubClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>

#include "amazon_root_ca.h"
#include "hitachi_cloud_config.h"
#include "sigv4.h"
#include "ws_transport.h"

static const uint32_t STATUS_POLL_MS     = 60UL * 1000;
static const uint32_t STALE_RX_MS        = 600UL * 1000;
static const uint32_t BACKOFF_MIN_MS     = 30UL * 1000;
static const uint32_t BACKOFF_MAX_MS     = 600UL * 1000;
static const uint32_t CMD_MAX_AGE_MS     = 30UL * 1000;
static const uint32_t EXPIRY_MARGIN_SEC  = 300;
static const time_t   VALID_EPOCH        = 1700000000;

struct CloudCmd {
    char field[24];
    int value;
    uint32_t queuedMs;
};

enum AuthResult { AUTH_OK, AUTH_REJECTED, AUTH_ERROR };

// ---- 跨核心共享（gMux 保護） ----
static portMUX_TYPE gMux = portMUX_INITIALIZER_UNLOCKED;
static AcStatus gStatus = {};
static volatile uint32_t gVersion = 0;
static volatile CloudState gState = CLOUD_NO_ACCOUNT;
static char gLastError[128] = "";
static volatile bool gAccountChanged = false;
static volatile bool gIsHost = false;
static QueueHandle_t gCmdQueue = nullptr;
static TaskHandle_t gTask = nullptr;
static Preferences gPrefs;

// ---- 只在雲端任務內使用 ----
static String sEmail, sPassword, sRefreshToken;
static String sIdToken, sAccessToken;
static time_t sTokenExp = 0;
static String sIdentity, sHostIdentity, sThing;
static String sAccessKey, sSecretKey, sSessionToken;
static time_t sCredExp = 0;
static uint32_t sTaskId = 0;
static uint32_t sLastRxMs = 0;

static WsTransport gWs;
static PubSubClient gMqtt(gWs);

static void setState(CloudState s) { gState = s; }

static void setError(const char *fmt, ...) {
    char buf[sizeof(gLastError)];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    portENTER_CRITICAL(&gMux);
    strlcpy(gLastError, buf, sizeof(gLastError));
    portEXIT_CRITICAL(&gMux);
    Serial.printf("[雲端] %s\n", buf);
}

static void loadAccount() {
    gPrefs.begin("hitachi", true);
    sEmail = gPrefs.getString("email", "");
    sPassword = gPrefs.getString("pass", "");
    sRefreshToken = gPrefs.getString("rtoken", "");
    gPrefs.end();
}

static void saveRefreshToken(const String &token) {
    gPrefs.begin("hitachi", false);
    if (token.length()) gPrefs.putString("rtoken", token);
    else gPrefs.remove("rtoken");
    gPrefs.end();
}

// ---------------------------------------------------------------------------
// HTTPS
// ---------------------------------------------------------------------------

static int httpsPost(const char *host, const char *path, const char *amzTarget,
                     const char *bearer, const String &body, String &resp) {
    WiFiClientSecure tls;
    tls.setCACert(AMAZON_ROOT_CA1);
    HTTPClient http;
    http.setTimeout(15000);
    http.setUserAgent("Dalvik/2.1.0");
    if (!http.begin(tls, String("https://") + host + path)) {
        resp = "begin failed";
        return -1;
    }
    if (amzTarget) {
        http.addHeader("X-Amz-Target", amzTarget);
        http.addHeader("Content-Type", "application/x-amz-json-1.1");
    } else {
        http.addHeader("Content-Type", "application/json");
    }
    if (bearer) http.addHeader("authorization", String("Bearer ") + bearer);
    int code = http.POST(body);
    resp = code > 0 ? http.getString() : HTTPClient::errorToString(code);
    http.end();
    return code;
}

static String awsErrorType(const String &resp) {
    JsonDocument doc;
    if (deserializeJson(doc, resp)) return resp.substring(0, 80);
    String t = doc["__type"] | "";
    String m = doc["message"] | "";
    return t + " " + m;
}

// ---------------------------------------------------------------------------
// Cognito / 日立 API
// ---------------------------------------------------------------------------

static AuthResult cognitoAuth(bool useRefresh) {
    JsonDocument req;
    req["AuthFlow"] = useRefresh ? "REFRESH_TOKEN_AUTH" : "USER_PASSWORD_AUTH";
    JsonObject p = req["AuthParameters"].to<JsonObject>();
    if (useRefresh) {
        p["REFRESH_TOKEN"] = sRefreshToken;
    } else {
        p["USERNAME"] = sEmail;
        p["PASSWORD"] = sPassword;
    }
    req["ClientId"] = HITACHI_COGNITO_CLIENT_ID;
    String body, resp;
    serializeJson(req, body);

    int code = httpsPost(HITACHI_COGNITO_IDP_HOST, "/",
                         "AWSCognitoIdentityProviderService.InitiateAuth", nullptr, body, resp);
    if (code != 200) {
        setError("%s登入失敗 HTTP %d %s", useRefresh ? "Token " : "密碼", code, awsErrorType(resp).c_str());
        return code == 400 ? AUTH_REJECTED : AUTH_ERROR;
    }

    JsonDocument doc;
    if (deserializeJson(doc, resp)) {
        setError("登入回應解析失敗");
        return AUTH_ERROR;
    }
    JsonObject r = doc["AuthenticationResult"];
    sIdToken = r["IdToken"].as<String>();
    sAccessToken = r["AccessToken"].as<String>();
    sTokenExp = time(nullptr) + (r["ExpiresIn"] | 3600);
    if (!useRefresh && r["RefreshToken"].is<const char *>()) {
        sRefreshToken = r["RefreshToken"].as<String>();
        saveRefreshToken(sRefreshToken);
    }
    return AUTH_OK;
}

static AuthResult ensureTokens() {
    if (sIdToken.length() && time(nullptr) + EXPIRY_MARGIN_SEC < sTokenExp) return AUTH_OK;

    if (sRefreshToken.length()) {
        AuthResult r = cognitoAuth(true);
        if (r != AUTH_REJECTED) return r;
        sRefreshToken = "";
        saveRefreshToken("");
    }
    if (!sEmail.length() || !sPassword.length()) {
        setError("沒有可用的密碼，請到網頁重新輸入日立帳號");
        return AUTH_REJECTED;
    }
    return cognitoAuth(false);
}

static bool fetchIdentity() {
    String body = String("{\"AccessToken\":\"") + sAccessToken + "\"}";
    String resp;
    int code = httpsPost(HITACHI_COGNITO_IDP_HOST, "/",
                         "AWSCognitoIdentityProviderService.GetUser", nullptr, body, resp);
    if (code != 200) {
        setError("GetUser HTTP %d %s", code, awsErrorType(resp).c_str());
        return false;
    }
    JsonDocument doc;
    if (deserializeJson(doc, resp)) return false;
    for (JsonObject a : doc["UserAttributes"].as<JsonArray>()) {
        const char *name = a["Name"] | "";
        if (!strcmp(name, "custom:cognito_identity_id")) sIdentity = a["Value"].as<String>();
        else if (!strcmp(name, "custom:host_identity_id")) sHostIdentity = a["Value"].as<String>();
    }
    if (!sIdentity.length() || !sHostIdentity.length()) {
        setError("帳號缺少 identity 資料");
        return false;
    }
    gIsHost = sIdentity == sHostIdentity;
    return true;
}

static bool fetchCredentials() {
    JsonDocument req;
    req["IdentityId"] = sIdentity;
    req["Logins"][HITACHI_COGNITO_IDP_HOST "/" HITACHI_USER_POOL_ID] = sIdToken;
    String body, resp;
    serializeJson(req, body);
    int code = httpsPost(HITACHI_COGNITO_ID_HOST, "/",
                         "AWSCognitoIdentityService.GetCredentialsForIdentity", nullptr, body, resp);
    if (code != 200) {
        setError("GetCredentials HTTP %d %s", code, awsErrorType(resp).c_str());
        return false;
    }
    JsonDocument doc;
    if (deserializeJson(doc, resp)) return false;
    JsonObject c = doc["Credentials"];
    sAccessKey = c["AccessKeyId"].as<String>();
    sSecretKey = c["SecretKey"].as<String>();
    sSessionToken = c["SessionToken"].as<String>();
    sCredExp = (time_t)(c["Expiration"] | 0.0);
    return sAccessKey.length() && sSessionToken.length();
}

static bool fetchDevice() {
    String resp;
    int code = httpsPost(HITACHI_IOT_API_HOST, "/GetAllDevice", nullptr, sIdToken.c_str(), "{}", resp);
    if (code != 200) {
        setError("GetAllDevice HTTP %d", code);
        return false;
    }
    JsonDocument doc;
    if (deserializeJson(doc, resp)) return false;
    for (JsonObject t : doc["results"]["Things"].as<JsonArray>()) {
        JsonVariant dt = t["DeviceType"];
        int type = dt.is<const char *>() ? atoi(dt.as<const char *>()) : dt.as<int>();
        if (type != 1) continue;
        sThing = t["ThingName"].as<String>();
        portENTER_CRITICAL(&gMux);
        strlcpy(gStatus.name, t["CustomDeviceName"] | "日立冷氣", sizeof(gStatus.name));
        portEXIT_CRITICAL(&gMux);
        Serial.printf("[雲端] 冷氣：%s (%s)\n", gStatus.name, sThing.c_str());
        return true;
    }
    setError("帳號下找不到冷氣");
    return false;
}

// ---------------------------------------------------------------------------
// MQTT
// ---------------------------------------------------------------------------

static void publishRequest(const char *action, const String &payload) {
    String topic = sHostIdentity + "/" + sThing + "/" + action + "/request";
    gMqtt.publish(topic.c_str(), payload.c_str());
}

static void publishQuery(const char *action) {
    publishRequest(action, String("{\"Timestamp\":") + (uint32_t)time(nullptr) + "}");
}

static void publishControl(const char *field, int value) {
    JsonDocument d;
    JsonObject c = d["Condition"].to<JsonObject>();
    c["ThingName"] = sThing;
    c["Index"] = 0;
    JsonObject g = c["Geofencing"].to<JsonObject>();
    g["Arrive"] = nullptr;
    g["Leave"] = nullptr;
    d["TaskID"] = sTaskId++;
    d["Timestamp"] = (uint32_t)time(nullptr);
    d[field] = value;
    String payload;
    serializeJson(d, payload);
    publishRequest("control", payload);
    Serial.printf("[雲端] 控制 %s=%d\n", field, value);
}

static void applyStatus(JsonDocument &doc) {
    portENTER_CRITICAL(&gMux);
    AcStatus &s = gStatus;
    s.power       = doc["Switch"] | s.power;
    s.mode        = doc["Mode"] | s.mode;
    s.fanSpeed    = doc["FanSpeed"] | s.fanSpeed;
    s.targetTemp  = doc["TemperatureSetting"] | s.targetTemp;
    s.indoorTemp  = doc["IndoorTemperature"] | s.indoorTemp;
    s.humidity    = doc["IndoorHumidity"] | s.humidity;
    s.pm25        = doc["PM25"] | s.pm25;
    s.quickMode   = doc["QuickMode"] | s.quickMode;
    s.cleanSwitch = doc["CleanSwitch"] | s.cleanSwitch;
    s.cleanNotify = doc["CleanNotification"] | s.cleanNotify;
    s.wifiRssi    = doc["WiFiRSSI"] | s.wifiRssi;
    s.updatedEpoch = (uint32_t)time(nullptr);
    s.valid = true;
    gVersion++;
    portEXIT_CRITICAL(&gMux);
}

static void applyRegistration(JsonDocument &doc) {
    uint32_t range = doc["TemperatureSetting"] | 0;
    portENTER_CRITICAL(&gMux);
    if (range) {
        uint8_t lo = (range >> 8) & 255, hi = range & 255;
        if (hi > lo) {
            gStatus.tempMin = lo;
            gStatus.tempMax = hi;
        }
    }
    strlcpy(gStatus.model, doc["Model"] | gStatus.model, sizeof(gStatus.model));
    strlcpy(gStatus.firmware, doc["FirmwareVersion"] | gStatus.firmware, sizeof(gStatus.firmware));
    gVersion++;
    portEXIT_CRITICAL(&gMux);
}

static void onMqttMessage(char *topic, uint8_t *payload, unsigned int len) {
    // <host>/<thing>/<action>/response
    char *parts[4] = {};
    int n = 0;
    for (char *p = strtok(topic, "/"); p && n < 4; p = strtok(nullptr, "/")) parts[n++] = p;
    if (n < 4 || strcmp(parts[3], "response") || sThing != parts[1]) return;

    sLastRxMs = millis();
    const char *action = parts[2];
    if (!strcmp(action, "control")) {
        publishQuery("status");
        return;
    }
    JsonDocument doc;
    if (deserializeJson(doc, payload, len)) return;
    if (!strcmp(action, "status")) applyStatus(doc);
    else if (!strcmp(action, "registration")) applyRegistration(doc);
}

static bool mqttConnect() {
    gWs.setPath(awsIotPresignPath(HITACHI_MQTT_HOST, HITACHI_AWS_REGION,
                                  sAccessKey, sSecretKey, sSessionToken, time(nullptr)));
    char clientId[96];
    snprintf(clientId, sizeof(clientId), "%s_%08lx%08lx", sIdentity.c_str(),
             (unsigned long)esp_random(), (unsigned long)esp_random());
    if (!gMqtt.connect(clientId)) {
        setError("MQTT 連線失敗 state=%d %s", gMqtt.state(), gWs.lastError().c_str());
        gWs.stop();
        return false;
    }
    String sub = sHostIdentity + "/+/+/response";
    if (!gMqtt.subscribe(sub.c_str(), 1)) {
        setError("MQTT 訂閱失敗");
        gMqtt.disconnect();
        return false;
    }
    sLastRxMs = millis();
    publishQuery("registration");
    publishQuery("status");
    return true;
}

static AuthResult establishSession() {
    AuthResult r = ensureTokens();
    if (r != AUTH_OK) return r;
    if (!sHostIdentity.length() && !fetchIdentity()) return AUTH_ERROR;
    if (time(nullptr) + EXPIRY_MARGIN_SEC >= sCredExp && !fetchCredentials()) return AUTH_ERROR;
    if (!sThing.length() && !fetchDevice()) return AUTH_ERROR;
    return mqttConnect() ? AUTH_OK : AUTH_ERROR;
}

static void resetSession() {
    if (gMqtt.connected()) gMqtt.disconnect();
    gWs.stop();
    sIdToken = sAccessToken = "";
    sTokenExp = sCredExp = 0;
    sIdentity = sHostIdentity = sThing = "";
}

// ---------------------------------------------------------------------------
// 背景任務（Core 0）
// ---------------------------------------------------------------------------

static void cloudTask(void *) {
    uint32_t backoffMs = BACKOFF_MIN_MS;
    uint32_t retryAtMs = 0;
    uint32_t lastPollMs = 0;
    CloudCmd cmd;

    loadAccount();
    setState(sEmail.length() ? CLOUD_WAIT_WIFI : CLOUD_NO_ACCOUNT);

    for (;;) {
        if (gAccountChanged) {
            gAccountChanged = false;
            resetSession();
            loadAccount();
            backoffMs = BACKOFF_MIN_MS;
            retryAtMs = millis();
            setState(sEmail.length() ? CLOUD_WAIT_WIFI : CLOUD_NO_ACCOUNT);
        }

        CloudState st = gState;
        if (st == CLOUD_NO_ACCOUNT || st == CLOUD_AUTH_FAILED) {
            while (xQueueReceive(gCmdQueue, &cmd, 0) == pdTRUE) {}
            delay(500);
            continue;
        }

        if (WiFi.status() != WL_CONNECTED) {
            if (gMqtt.connected()) gMqtt.disconnect();
            setState(CLOUD_WAIT_WIFI);
            delay(500);
            continue;
        }
        if (time(nullptr) < VALID_EPOCH) {
            setState(CLOUD_WAIT_TIME);
            delay(500);
            continue;
        }

        if (st != CLOUD_ONLINE) {
            if ((int32_t)(millis() - retryAtMs) < 0) {
                setState(CLOUD_BACKOFF);
                delay(200);
                continue;
            }
            setState(CLOUD_LOGIN);
            AuthResult r = establishSession();
            if (r == AUTH_OK) {
                Serial.printf("[雲端] 已連線 AWS IoT（%s帳號）\n", gIsHost ? "主" : "分享");
                setState(CLOUD_ONLINE);
                backoffMs = BACKOFF_MIN_MS;
                lastPollMs = millis();
            } else if (r == AUTH_REJECTED) {
                setState(CLOUD_AUTH_FAILED);
            } else {
                retryAtMs = millis() + backoffMs;
                backoffMs = min(backoffMs * 2, BACKOFF_MAX_MS);
                setState(CLOUD_BACKOFF);
            }
            continue;
        }

        gMqtt.loop();
        if (!gMqtt.connected()) {
            setError("MQTT 斷線 state=%d %s", gMqtt.state(), gWs.lastError().c_str());
            gWs.stop();
            retryAtMs = millis() + 5000;
            setState(CLOUD_BACKOFF);
            continue;
        }

        while (xQueueReceive(gCmdQueue, &cmd, 0) == pdTRUE) {
            if (millis() - cmd.queuedMs <= CMD_MAX_AGE_MS) publishControl(cmd.field, cmd.value);
        }

        uint32_t now = millis();
        if (now - lastPollMs >= STATUS_POLL_MS) {
            lastPollMs = now;
            publishQuery("status");
        }
        if (now - sLastRxMs > STALE_RX_MS) {
            setError("10 分鐘沒有收到冷氣回應，重新連線");
            gMqtt.disconnect();
            gWs.stop();
            retryAtMs = now;
            setState(CLOUD_BACKOFF);
        }
        delay(20);
    }
}

// ---------------------------------------------------------------------------
// 對外介面
// ---------------------------------------------------------------------------

void hitachiCloudBegin() {
    gStatus.tempMin = 16;
    gStatus.tempMax = 32;
    strlcpy(gStatus.name, "日立冷氣", sizeof(gStatus.name));
    gCmdQueue = xQueueCreate(8, sizeof(CloudCmd));
    gWs.setCACert(AMAZON_ROOT_CA1);
    gMqtt.setServer(HITACHI_MQTT_HOST, 443);
    gMqtt.setBufferSize(2048);
    gMqtt.setKeepAlive(60);
    gMqtt.setSocketTimeout(15);
    gMqtt.setCallback(onMqttMessage);
    configTime(0, 0, "pool.ntp.org", "time.google.com");
    xTaskCreatePinnedToCore(cloudTask, "hitachiCloud", 16 * 1024, nullptr, 1, &gTask, 0);
}

void hitachiCloudSetAccount(const char *email, const char *password) {
    gPrefs.begin("hitachi", false);
    gPrefs.putString("email", email);
    gPrefs.putString("pass", password);
    gPrefs.remove("rtoken");
    gPrefs.end();
    portENTER_CRITICAL(&gMux);
    gLastError[0] = '\0';
    portEXIT_CRITICAL(&gMux);
    gAccountChanged = true;
}

bool hitachiCloudHasAccount() { return gState != CLOUD_NO_ACCOUNT; }

String hitachiCloudEmail() {
    gPrefs.begin("hitachi", true);
    String e = gPrefs.getString("email", "");
    gPrefs.end();
    return e;
}

bool hitachiCloudSend(const char *field, int value) {
    if (!gCmdQueue) return false;
    CloudCmd cmd;
    strlcpy(cmd.field, field, sizeof(cmd.field));
    cmd.value = value;
    cmd.queuedMs = millis();
    return xQueueSend(gCmdQueue, &cmd, 0) == pdTRUE;
}

uint32_t hitachiCloudVersion() { return gVersion; }

void hitachiCloudGetStatus(AcStatus &out) {
    portENTER_CRITICAL(&gMux);
    out = gStatus;
    portEXIT_CRITICAL(&gMux);
}

CloudState hitachiCloudState() { return gState; }

const char *hitachiCloudStateText() {
    switch (gState) {
        case CLOUD_NO_ACCOUNT:  return "尚未設定日立帳號";
        case CLOUD_WAIT_WIFI:   return "等待 Wi-Fi";
        case CLOUD_WAIT_TIME:   return "等待網路校時";
        case CLOUD_LOGIN:       return "登入日立雲端中";
        case CLOUD_ONLINE:      return "已連線";
        case CLOUD_BACKOFF:     return "連線失敗，稍後重試";
        case CLOUD_AUTH_FAILED: return "帳號或密碼錯誤";
    }
    return "?";
}

String hitachiCloudLastError() {
    char buf[sizeof(gLastError)];
    portENTER_CRITICAL(&gMux);
    memcpy(buf, gLastError, sizeof(buf));
    portEXIT_CRITICAL(&gMux);
    return String(buf);
}

bool hitachiCloudIsHost() { return gIsHost; }

uint32_t hitachiCloudTaskStackFree() {
    return gTask ? uxTaskGetStackHighWaterMark(gTask) : 0;
}
