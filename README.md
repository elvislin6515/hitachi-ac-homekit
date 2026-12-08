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
- [ ] ESP32 雲端連線：Cognito 登入與續期、SigV4 簽章、WSS MQTT
- [ ] 網頁設定日立帳號（存在 NVS）、狀態頁、HTTP OTA
- [ ] 濕度感測器、快速運轉、凍結洗淨

## HomeKit 對應

| HomeKit | 日立欄位 |
| --- | --- |
| 冷暖氣機 開關 | `Switch` |
| 目標狀態 自動 / 暖氣 / 冷氣 | `Mode` 3 / 4 / 0（除濕、送風在「家庭」顯示為自動） |
| 冷氣 / 暖氣溫度 | `TemperatureSetting` |
| 目前溫度 | `IndoorTemperature` |
| 風速 0–6 | `FanSpeed`（自動、靜音、低、中、高、急速、強風） |

## 協定驗證工具

```powershell
python -m pip install -r tools\requirements.txt
python tools\hitachi_cloud.py                      # 讀取狀態，第一次會問帳號密碼
python tools\hitachi_cloud.py --set Switch=1       # 實際操作冷氣
```

登入成功後只把 refresh token 存在 `%LOCALAPPDATA%\hitachi-ac\token.json`，不存密碼。

## 建置韌體

1. 複製 `src/secrets.example.h` 成 `src/secrets.h`，換一組自己的 8 位數 HomeKit 配對碼。
2. 在 `platformio.ini` 設定 `upload_port`（確認不是快煮壺那顆）。
3. `pio run -t upload`，第一次開機會開 `HitachiAC-Setup` 熱點（密碼 `hitachisetup`）設定 Wi-Fi。

## 授權與來源

雲端端點與協定整理自 [tasict/homebridge-jci-hitachi-platform](https://github.com/tasict/homebridge-jci-hitachi-platform)（Apache-2.0）。
