#pragma once

// 配對 QR / X-HM:// 連結的 Setup ID，需與 homeSpan.setQRID() 相同
#define HOMEKIT_SETUP_ID "HTAC"

// 冷氣、床頭燈等多個配件，需以橋接器身分配對；QR / X-HM 連結的類別要跟 homeSpan.begin() 一致
#define HOMEKIT_CATEGORY Category::Bridges

// 建立冷氣配件：冷暖氣機、濕度感測器、快速運轉、凍結洗淨。需在 homeSpan.begin() 之後呼叫。
void setupAcAccessory();
