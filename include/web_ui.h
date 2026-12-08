#pragma once

#define WEB_UI_PORT 80

// HomeKit 透過 mDNS 取得 HAP 埠號，所以把 HAP 移到 51826，讓網頁用 80 埠
#define HAP_PORT 51826

void webUiBegin();
void webUiLoop();
