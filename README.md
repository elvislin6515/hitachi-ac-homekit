# 日立冷氣 HomeKit 橋接器

用一顆獨立的 ESP32，把台灣日立「雲端智慧控」的 Wi-Fi 冷氣接進 Apple「家庭」，不需要 Homebridge。

日立的 Wi-Fi 模組只走雲端（AWS IoT），區網裡沒有可以直接控制的介面，所以 ESP32 會像 App 一樣登入日立雲端，
再用 HomeSpan 把冷氣變成 HomeKit 配件。協定細節見 [`docs/PROTOCOL.md`](docs/PROTOCOL.md)。

```text
「家庭」App ⇄ HomeKit（區網）⇄ ESP32 ⇄ AWS IoT（日立雲端）⇄ 冷氣 Wi-Fi 模組
```

## 為什麼要獨立一顆 ESP32

雲端連線要常駐一條 TLS WebSocket MQTT，約需 40 KB 以上連續記憶體。快煮壺橋接器開著藍牙與 HomeKit 後只剩約 20 KB，
硬塞會讓既有配件不穩，所以這裡用一顆不開藍牙的 ESP32 專門處理冷氣。

## 進度

- [x] 協定驗證工具 `tools/hitachi_cloud.py`（登入、SigV4 MQTT、讀取狀態、送指令），已對 RAS-28NT 實測讀取成功
- [x] 韌體骨架：HomeSpan 冷氣配件、Wi-Fi 設定熱點
- [x] ESP32 雲端連線：Cognito 登入與續期、SigV4 簽章、WSS MQTT（自寫 WebSocket 傳輸 + PubSubClient）
- [x] 網頁 `http://hitachi-ac.local`：設定日立帳號（存在 NVS）、狀態、控制、HTTP OTA
- [x] 濕度感測器、快速運轉、凍結洗淨開關
- [x] 實機驗證：ESP32 連上日立雲端、讀取狀態、送出控制（2026-12-09，RAS-28NT）
- [x] 與「家庭」配對（iPhone + 家居中樞）
- [ ] 長時間觀察（臨時金鑰一小時到期後的重連）
- [x] 0.3.0 改為 HomeKit 橋接器，新增米家藍牙床頭燈（經 ESP32 BLE 智慧中心）；從 0.2.x 升級要在「家庭」移除舊配件後重新配對
- [ ] 床頭燈授權給 BLE 智慧中心（按燈頂鍵）後實測控制

## 架構

| 模組 | 職責 |
| --- | --- |
| `hitachi_cloud` | Core 0 背景任務：登入續期、取得臨時金鑰、MQTT 收發、每 60 秒查狀態、斷線退避重連（30 秒起，最長 10 分鐘） |
| `ws_transport` | 給 PubSubClient 用的 TLS WebSocket Client；不用 esp-mqtt，因為它的握手緩衝只有 1 KB 且 Host 會帶 `:443` |
| `sigv4` | AWS SigV4 預簽章 MQTT 路徑 |
| `homekit_ac` | HomeSpan 服務，比對狀態版本號才刷新；HomeKit 設定排進佇列交給雲端任務（超過 30 秒未送出就丟棄） |
| `ble_hub_lamp` | Core 0 背景任務：每 30 秒向區網的 ESP32 BLE 智慧中心（`esp32-ble-scanner.local`）讀床頭燈狀態，HomeKit 指令合併 0.4 秒後轉成中心的 `/api/control`；本機不開藍牙 |
| `web_ui` | 80 埠網頁與 OTA（HomeKit 的 HAP 移到 51826 埠） |

帳密被日立拒絕時會停在「帳號或密碼錯誤」不再重試，避免帳號被鎖，到網頁重新輸入後才會再登入。

OTA 更新：`curl -F "firmware=@.pio/build/esp32dev/firmware.bin" http://<ESP32 IP>/update`（Windows 的 curl 不解析 `.local`，請用 IP）

## HomeKit 對應

| HomeKit | 日立欄位 |
| --- | --- |
| 冷暖氣機 開關 | `Switch` |
| 目標狀態 自動 / 暖氣 / 冷氣 | `Mode` 3 / 4 / 0（除濕、送風在「家庭」顯示為自動） |
| 冷氣 / 暖氣溫度 | `TemperatureSetting` |
| 目前溫度 | `IndoorTemperature` |
| 風速 0–6 | `FanSpeed`（自動、靜音、低、中、高、急速、強風） |
| 床頭燈 開關 / 亮度 / 色相＋飽和度 | BLE 智慧中心 `yeelight_power` / `yeelight_bright` / `yeelight_rgb` |

## 協定驗證工具

```powershell
python -m pip install -r tools\requirements.txt
python tools\hitachi_cloud.py                      # 讀取狀態，第一次會問帳號密碼
python tools\hitachi_cloud.py --set Switch=1       # 實際操作冷氣
```

登入成功後只把 refresh token 存在 `%LOCALAPPDATA%\hitachi-ac\token.json`，不存密碼。

## 建置韌體

1. 複製 `src/secrets.example.h` 成 `src/secrets.h`，換一組自己的 8 位數 HomeKit 配對碼。
2. 在 `platformio.ini` 設定 `upload_port`（確認不是快煮壺那顆，這顆 MAC 是 `8c:4b:14:16:59:d4`）。
3. `pio run -t upload`，第一次開機會開 `HitachiAC-Setup` 熱點（密碼 `hitachisetup`）設定 Wi-Fi。
4. 打開 `http://hitachi-ac.local` 輸入「雲端智慧控」帳號密碼。
5. 加入「家庭」：在網頁點「在「家庭」App 加入這台冷氣」，或用 iPhone 相機掃網頁上的 QR Code。配對後網頁與 API 就不再顯示配對碼。

## 授權與來源

雲端端點與協定整理自 [tasict/homebridge-jci-hitachi-platform](https://github.com/tasict/homebridge-jci-hitachi-platform)（Apache-2.0）。
