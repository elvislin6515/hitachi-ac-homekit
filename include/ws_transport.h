#pragma once

#include <Arduino.h>
#include <Client.h>
#include <WiFiClientSecure.h>

// 讓 PubSubClient 跑在 TLS WebSocket 上的精簡 Client。
// 不用 esp-mqtt 的 WSS：它的握手緩衝只有 1 KB（預簽章網址約 1.5 KB），
// 而且 Host 會帶 ":443"，與 SigV4 簽的 host 不符。
class WsTransport : public Client {
public:
    void setCACert(const char *ca) { tls_.setCACert(ca); }
    void setPath(const String &path) { path_ = path; }
    const String &lastError() const { return lastError_; }

    int connect(IPAddress ip, uint16_t port) override { return 0; }
    int connect(const char *host, uint16_t port) override;
    size_t write(uint8_t b) override { return write(&b, 1); }
    size_t write(const uint8_t *buf, size_t len) override;
    int available() override;
    int read() override;
    int read(uint8_t *buf, size_t len) override;
    int peek() override { return -1; }
    void flush() override { tls_.flush(); }
    void stop() override;
    uint8_t connected() override { return open_ && tls_.connected(); }
    operator bool() override { return connected(); }

private:
    bool readExact(uint8_t *buf, size_t len, uint32_t timeoutMs);
    bool readFrameHeader();
    bool sendFrame(uint8_t opcode, const uint8_t *payload, size_t len);

    WiFiClientSecure tls_;
    String path_;
    String lastError_;
    size_t remain_ = 0;
    bool open_ = false;
};
