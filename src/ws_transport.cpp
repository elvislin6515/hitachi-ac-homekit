#include "ws_transport.h"

#include <esp_random.h>
#include <mbedtls/base64.h>

static const uint8_t WS_OP_CONT   = 0x0;
static const uint8_t WS_OP_TEXT   = 0x1;
static const uint8_t WS_OP_BINARY = 0x2;
static const uint8_t WS_OP_CLOSE  = 0x8;
static const uint8_t WS_OP_PING   = 0x9;
static const uint8_t WS_OP_PONG   = 0xA;

int WsTransport::connect(const char *host, uint16_t port) {
    stop();
    tls_.setTimeout(15000);
    if (!tls_.connect(host, port)) {
        lastError_ = "TLS 連線失敗";
        return 0;
    }

    uint8_t key[16];
    esp_fill_random(key, sizeof(key));
    char keyB64[32];
    size_t olen = 0;
    mbedtls_base64_encode((uint8_t *)keyB64, sizeof(keyB64), &olen, key, sizeof(key));
    keyB64[olen] = '\0';

    String req;
    req.reserve(path_.length() + 256);
    req += "GET ";
    req += path_;
    req += " HTTP/1.1\r\nHost: ";
    req += host;
    req += "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
           "Sec-WebSocket-Version: 13\r\nSec-WebSocket-Protocol: mqtt\r\nSec-WebSocket-Key: ";
    req += keyB64;
    req += "\r\n\r\n";
    tls_.write((const uint8_t *)req.c_str(), req.length());

    String status = tls_.readStringUntil('\n');
    status.trim();
    if (status.indexOf(" 101") < 0) {
        lastError_ = "WebSocket 升級失敗: " + (status.length() ? status : String("無回應"));
        tls_.stop();
        return 0;
    }
    while (tls_.connected()) {
        String line = tls_.readStringUntil('\n');
        if (line.length() <= 1) break;
    }

    open_ = true;
    remain_ = 0;
    lastError_ = "";
    return 1;
}

bool WsTransport::readExact(uint8_t *buf, size_t len, uint32_t timeoutMs) {
    uint32_t start = millis();
    size_t got = 0;
    while (got < len) {
        int n = tls_.read(buf + got, len - got);
        if (n > 0) {
            got += n;
            continue;
        }
        if (!tls_.connected() || millis() - start > timeoutMs) return false;
        delay(1);
    }
    return true;
}

bool WsTransport::readFrameHeader() {
    uint8_t h[2];
    if (!readExact(h, 2, 5000)) {
        stop();
        return false;
    }
    uint8_t op = h[0] & 0x0F;
    uint64_t len = h[1] & 0x7F;
    if (len == 126) {
        uint8_t e[2];
        if (!readExact(e, 2, 5000)) { stop(); return false; }
        len = ((uint64_t)e[0] << 8) | e[1];
    } else if (len == 127) {
        uint8_t e[8];
        if (!readExact(e, 8, 5000)) { stop(); return false; }
        len = 0;
        for (int i = 0; i < 8; i++) len = (len << 8) | e[i];
    }
    if (h[1] & 0x80) {
        lastError_ = "伺服器送來遮罩訊框";
        stop();
        return false;
    }

    if (op == WS_OP_BINARY || op == WS_OP_CONT || op == WS_OP_TEXT) {
        remain_ = (size_t)len;
        return true;
    }

    uint8_t ctrl[125];
    if (len > sizeof(ctrl) || !readExact(ctrl, (size_t)len, 5000)) {
        stop();
        return false;
    }
    if (op == WS_OP_PING) {
        sendFrame(WS_OP_PONG, ctrl, (size_t)len);
    } else if (op == WS_OP_CLOSE) {
        lastError_ = "伺服器關閉 WebSocket";
        stop();
        return false;
    }
    return true;
}

int WsTransport::available() {
    if (!open_) return 0;
    while (remain_ == 0) {
        if (tls_.available() < 2) return 0;
        if (!readFrameHeader()) return 0;
    }
    int a = tls_.available();
    return a < (int)remain_ ? a : (int)remain_;
}

int WsTransport::read() {
    if (available() <= 0) return -1;
    int c = tls_.read();
    if (c >= 0) remain_--;
    return c;
}

int WsTransport::read(uint8_t *buf, size_t len) {
    int a = available();
    if (a <= 0) return -1;
    size_t n = len < (size_t)a ? len : (size_t)a;
    int got = tls_.read(buf, n);
    if (got > 0) remain_ -= got;
    return got;
}

bool WsTransport::sendFrame(uint8_t opcode, const uint8_t *payload, size_t len) {
    uint8_t hdr[14];
    size_t h = 0;
    hdr[h++] = 0x80 | opcode;
    if (len < 126) {
        hdr[h++] = 0x80 | (uint8_t)len;
    } else if (len < 65536) {
        hdr[h++] = 0x80 | 126;
        hdr[h++] = (uint8_t)(len >> 8);
        hdr[h++] = (uint8_t)len;
    } else {
        hdr[h++] = 0x80 | 127;
        for (int i = 7; i >= 0; i--) hdr[h++] = (uint8_t)((uint64_t)len >> (i * 8));
    }
    uint8_t mask[4];
    esp_fill_random(mask, sizeof(mask));
    memcpy(hdr + h, mask, 4);
    h += 4;
    if (tls_.write(hdr, h) != h) return false;

    uint8_t chunk[256];
    size_t sent = 0;
    while (sent < len) {
        size_t n = len - sent < sizeof(chunk) ? len - sent : sizeof(chunk);
        for (size_t i = 0; i < n; i++) chunk[i] = payload[sent + i] ^ mask[(sent + i) & 3];
        if (tls_.write(chunk, n) != n) return false;
        sent += n;
    }
    return true;
}

size_t WsTransport::write(const uint8_t *buf, size_t len) {
    if (!open_) return 0;
    if (!sendFrame(WS_OP_BINARY, buf, len)) {
        stop();
        return 0;
    }
    return len;
}

void WsTransport::stop() {
    open_ = false;
    remain_ = 0;
    tls_.stop();
}
