#pragma once

#define WEB_UI_PORT 8080

// HomeSpan 的 HAP 伺服器佔用 80 埠，網頁改開在 8080
void webUiBegin();
void webUiLoop();
