#pragma once

// 配對 QR / X-HM:// 連結的 Setup ID，需與 homeSpan.setQRID() 相同
#define HOMEKIT_SETUP_ID "HTAC"

// 建立冷氣配件：冷暖氣機、濕度感測器、快速運轉、凍結洗淨。需在 homeSpan.begin() 之後呼叫。
void setupAcAccessory();
