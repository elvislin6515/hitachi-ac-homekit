# 日立「雲端智慧控」雲端協定筆記

台灣日立 Wi-Fi 冷氣（Dexatek 模組，RC-W0x 系列）只走雲端，沒有區網控制介面。
App 與冷氣都連到同一個 AWS IoT 後端，這份筆記整理 ESP32 要重做的部分。
協定細節取自 [homebridge-jci-hitachi-platform](https://github.com/tasict/homebridge-jci-hitachi-platform)（Apache-2.0），
並用 `tools/hitachi_cloud.py` 對實際帳號驗證。

## 登入與金鑰

全部在 AWS 東京區（`ap-northeast-1`），常數見 `include/hitachi_cloud_config.h`。

1. **Cognito 登入**：`POST https://cognito-idp.ap-northeast-1.amazonaws.com/`，
   `X-Amz-Target: AWSCognitoIdentityProviderService.InitiateAuth`，
   `Content-Type: application/x-amz-json-1.1`。
   - 密碼：`AuthFlow=USER_PASSWORD_AUTH`，`AuthParameters={USERNAME, PASSWORD}`
   - 續期：`AuthFlow=REFRESH_TOKEN_AUTH`，`AuthParameters={REFRESH_TOKEN}`
   - 回傳 `AuthenticationResult.{AccessToken, IdToken, RefreshToken, ExpiresIn}`
2. **使用者資料**：同一個端點，`X-Amz-Target: AWSCognitoIdentityProviderService.GetUser`，
   body `{AccessToken}`。從 `UserAttributes` 取：
   - `custom:cognito_identity_id`：自己的 identity
   - `custom:host_identity_id`：主帳號的 identity，MQTT topic 用這個。兩者相同代表是主帳號。
3. **臨時 AWS 金鑰**：`POST https://cognito-identity.ap-northeast-1.amazonaws.com/`，
   `X-Amz-Target: AWSCognitoIdentityService.GetCredentialsForIdentity`，
   body `{IdentityId, Logins: {"cognito-idp.ap-northeast-1.amazonaws.com/ap-northeast-1_aTZeaievK": IdToken}}`。
   回傳 `Credentials.{AccessKeyId, SecretKey, SessionToken, Expiration}`，約一小時到期。
4. **裝置清單**：`POST https://iot-api.jci-hitachi-smarthome.com/GetAllDevice`，
   `authorization: Bearer <IdToken>`，body `{}`。
   回傳 `results.Things[].{ThingName, CustomDeviceName, DeviceType}`，`DeviceType` 為字串，`"1"` 是冷氣。

## MQTT（WebSocket + SigV4）

- 端點：`wss://a8kcu267h96in-ats.iot.ap-northeast-1.amazonaws.com/mqtt?<SigV4 查詢字串>`
- SigV4 服務名稱 `iotdevicegateway`，只簽 `host` 標頭，payload 雜湊為空字串的 SHA-256。
  `X-Amz-Security-Token` 要在算完簽章**之後**才附加到查詢字串。
- WebSocket 升級請求的 `Host` 標頭必須與簽章裡的 host 完全相同、**不能帶 `:443`**，
  否則 AWS 不升級連線（paho-mqtt 1.6 預設就會帶埠號）。
- Client ID：`<自己的 identity>_<16 個十六進位亂數>`
- keepalive 120 秒，QoS 1

| 方向 | Topic | 內容 |
| --- | --- | --- |
| 訂閱 | `<host_identity>/+/+/response` | 所有回應 |
| 送出 | `<host_identity>/<ThingName>/registration/request` | `{"Timestamp": <秒>}` |
| 送出 | `<host_identity>/<ThingName>/status/request` | `{"Timestamp": <秒>}` |
| 送出 | `<host_identity>/<ThingName>/control/request` | 見下方 |

控制指令一次送一個欄位：

```json
{
  "Condition": {"ThingName": "<ThingName>", "Index": 0, "Geofencing": {"Arrive": null, "Leave": null}},
  "TaskID": 0,
  "Timestamp": 1765222000,
  "Switch": 1
}
```

收到 `control/response` 後再送一次 `status/request` 取得新狀態。外掛每 60 秒輪詢一次 status，
超過 600 秒沒收到任何回應就視為斷線重連。

## 狀態欄位

| 欄位 | 意義 |
| --- | --- |
| `Switch` | 0 關 / 1 開 |
| `Mode` | 0 冷氣、1 除濕、2 送風、3 自動、4 暖氣 |
| `TemperatureSetting` | 設定溫度（°C） |
| `IndoorTemperature` | 室內溫度 |
| `IndoorHumidity` | 室內濕度（%） |
| `PM25` | PM2.5 |
| `FanSpeed` | 0 自動、1 靜音、2 低、3 中、4 高、5 急速、6 強風 |
| `QuickMode` | 快速運轉（主帳號限定） |
| `CleanSwitch` / `CleanNotification` | 凍結洗淨開關 / 建議洗淨通知（主帳號限定） |

`registration/response` 的 `TemperatureSetting` 是打包的溫度範圍：
最低 `(v >> 8) & 255`、最高 `v & 255`；另有 `Model`、`FirmwareVersion`。
其他數字欄位看起來是能力遮罩或上限（例如 `Mode: 31` 代表五種模式都支援）。

## 實測紀錄（2026-12-09，RAS-28NT，韌體 6.0.098）

status 除了上表，還會回 `VerticalWindDirectionSwitch`、`HorizontalWindDirectionSetting`、`PowerSaving`、
`PowerLimit`、`MildewProof`、`Ion`、`CleanStatus`、`FilterElapsedHour`、`WiFiRSSI`、`Error` 等欄位。

```json
{"DeviceType": 1, "Switch": 1, "Mode": 0, "FanSpeed": 0, "TemperatureSetting": 27,
 "IndoorTemperature": 26, "IndoorHumidity": 51, "PM25": 2, "QuickMode": 0,
 "CleanSwitch": 0, "CleanNotification": 1, "WiFiRSSI": -31, "Error": 0}
```

registration 的 `TemperatureSetting: 4128`（`0x1020`）即 16–32 °C。
