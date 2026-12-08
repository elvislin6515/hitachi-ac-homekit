#pragma once

#include <Arduino.h>
#include <time.h>

// RFC 3986 百分比編碼（只保留 A-Z a-z 0-9 - _ . ~），與 AWS SigV4 要求一致
String awsUriEncode(const String &s);

// 產生 AWS IoT MQTT over WebSocket 的預簽章路徑 "/mqtt?X-Amz-..."。
// Session token 依 AWS IoT 規定在簽章之後才附加。
String awsIotPresignPath(const char *host, const char *region,
                         const String &accessKey, const String &secretKey,
                         const String &sessionToken, time_t now);
