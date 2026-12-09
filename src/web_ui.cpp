#include "web_ui.h"

#include <ArduinoJson.h>
#include <ESPmDNS.h>
#include <HomeSpan.h>
#include <Update.h>
#include <WebServer.h>
#include <WiFi.h>
#include <esp_core_dump.h>
#include <esp_system.h>

#include "app_version.h"
#include "ble_hub_lamp.h"
#include "hitachi_cloud.h"
#include "homekit_ac.h"
#include "secrets.h"

static WebServer server(WEB_UI_PORT);
static bool started = false;

static const char *const CONTROL_FIELDS[] = {
    "Switch", "Mode", "TemperatureSetting", "FanSpeed", "QuickMode", "CleanSwitch",
};

static const char PAGE[] PROGMEM = R"HTML(<!doctype html>
<html lang="zh-Hant"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>日立冷氣橋接器</title>
<style>
body{font-family:-apple-system,sans-serif;background:#0f172a;color:#e2e8f0;max-width:520px;margin:auto;padding:16px}
h1{font-size:20px}h2{font-size:16px;margin-top:24px;color:#94a3b8}
table{width:100%;border-collapse:collapse}td{padding:6px 4px;border-bottom:1px solid #1e293b}
td:first-child{color:#94a3b8;width:40%}
input,select,button{font-size:15px;padding:8px;border-radius:8px;border:1px solid #334155;background:#1e293b;color:#e2e8f0}
input{width:100%;box-sizing:border-box;margin:4px 0}button{background:#2563eb;border:0;cursor:pointer}
.row{display:flex;gap:8px;flex-wrap:wrap;align-items:center}.err{color:#f87171}.ok{color:#4ade80}
a.btn{display:inline-block;background:#f59e0b;color:#111;font-weight:600;padding:12px 18px;border-radius:10px;text-decoration:none}
#qr{background:#fff;padding:10px;border-radius:10px;width:180px;margin-top:12px}#qr svg{display:block;width:100%;height:auto}
.code{font-size:22px;letter-spacing:2px;font-family:ui-monospace,monospace}
</style></head><body>
<h1>日立冷氣橋接器</h1>
<table id="t"></table>
<h2>控制</h2>
<div class="row">
<button onclick="ctl('Switch',S.ac.power?0:1)" id="pw">開/關</button>
<select id="mode" onchange="ctl('Mode',this.value)">
<option value="0">冷氣</option><option value="1">除濕</option><option value="2">送風</option>
<option value="3">自動</option><option value="4">暖氣</option></select>
<select id="temp" onchange="ctl('TemperatureSetting',this.value)"></select>
<select id="fan" onchange="ctl('FanSpeed',this.value)">
<option value="0">自動</option><option value="1">靜音</option><option value="2">低</option><option value="3">中</option>
<option value="4">高</option><option value="5">急速</option><option value="6">強風</option></select>
</div>
<h2>床頭燈（經 BLE 智慧中心）</h2>
<table id="lt"></table>
<div class="row"><button onclick="lamp('power',L.power?0:1)">開/關</button>
<button onclick="lamp('pair',1)" id="lpair">授權床頭燈</button></div>
<p id="lph" style="display:none">按下「授權床頭燈」後，請在 10 秒內按一下床頭燈頂部的小圓鍵。</p>
<div id="hk"></div>
<h2>日立帳號（雲端智慧控）</h2>
<form method="post" action="/api/account">
<input name="email" type="email" placeholder="Email" id="email" required>
<input name="password" type="password" placeholder="密碼" required>
<button>儲存並重新登入</button></form>
<h2>韌體更新</h2>
<form method="post" action="/update" enctype="multipart/form-data">
<input type="file" name="firmware" accept=".bin"><button>上傳</button></form>
<script>
let S={ac:{}};const MODES=['冷氣','除濕','送風','自動','暖氣'],FANS=['自動','靜音','低','中','高','急速','強風'];
const tsel=document.getElementById('temp');for(let i=16;i<=32;i++)tsel.add(new Option(i+' °C',i));
function row(k,v,c){return `<tr><td>${k}</td><td class="${c||''}">${v}</td></tr>`}
async function load(){
 S=await (await fetch('/api/status')).json();const a=S.ac;
 let h=row('雲端',S.state,S.online?'ok':'err');if(S.error)h+=row('最後錯誤',S.error,'err');
 if(a.valid){h+=row('冷氣',a.name+'（'+a.model+'）')+row('電源',a.power?'開':'關')+row('模式',MODES[a.mode]||a.mode)
  +row('設定 / 室內溫度',a.target_temp+' °C / '+a.indoor_temp+' °C')+row('濕度',a.humidity+' %')
  +row('風速',FANS[a.fan_speed]||a.fan_speed)+row('PM2.5',a.pm25)+row('凍結洗淨通知',a.clean_notify?'建議洗淨':'無');
  document.getElementById('mode').value=a.mode;tsel.value=a.target_temp;document.getElementById('fan').value=a.fan_speed;}
 h+=row('ESP32',`v${S.fw} · ${S.ip} · RSSI ${S.rssi} · heap ${S.heap_kb} KB`);
 document.getElementById('t').innerHTML=h;if(S.email&&!document.getElementById('email').value)document.getElementById('email').value=S.email;
 lampView(S.lamp);homekit(S.homekit);
}
let L={};
function lampView(l){
 L=l;const AUTH={'-1':'尚未確認','0':'未授權（要按燈頂鍵）','1':'已授權'};
 let h=row('BLE 智慧中心',l.hub_online?l.hub_ip+' 連線中':l.hub_ip+' 無回應',l.hub_online?'ok':'err');
 if(l.valid)h+=row('燈',(l.power?'開':'關')+' · 亮度 '+l.brightness+'%'+(l.mode==1?` · <span style="color:${l.color}">●</span> ${l.color}`:l.ct?` · ${l.ct} K`:''))
  +row('資料更新',l.age_s+' 秒前');
 h+=row('授權',AUTH[l.authorized],l.authorized==1?'ok':l.authorized==0?'err':'');
 if(l.pending||l.pairing)h+=row('狀態',l.pairing?'等待按燈頂鍵授權…':'指令傳送中…');
 if(l.message)h+=row('中心訊息',l.message);
 document.getElementById('lt').innerHTML=h;
 const need=l.authorized!=1;document.getElementById('lpair').style.display=need?'':'none';document.getElementById('lph').style.display=need?'':'none';
}
async function lamp(a,v){await fetch(`/api/lamp?action=${a}&value=${v}`,{method:'POST'});load()}
async function unpair(){if(!confirm('解除後要重新從「家庭」App 加入，確定？'))return;await fetch('/api/homekit/unpair',{method:'POST'});hkShown='';setTimeout(load,3000)}
let hkShown='';
function homekit(k){
 const el=document.getElementById('hk'),key=k.paired?'p'+k.controllers:k.uri;
 if(key===hkShown)return;hkShown=key;
 if(k.paired){el.innerHTML=`<h2>Apple「家庭」</h2><p class="ok">已加入「家庭」（${k.controllers} 台裝置已配對）</p>
 <p><button style="background:#475569" onclick="unpair()">解除 HomeKit 配對</button></p>`;return;}
 el.innerHTML=`<h2>加入 Apple「家庭」</h2>
 <p><a class="btn" href="${k.uri}">在「家庭」App 加入橋接器（冷氣＋床頭燈）</a></p>
 <p>iPhone 上直接點按鈕；用電腦開這頁時，拿 iPhone 相機掃下方 QR Code。</p>
 <div id="qr"></div><p>配對碼 <span class="code">${k.code}</span></p>`;
 const draw=()=>{const q=qrcode(0,'Q');q.addData(k.uri);q.make();document.getElementById('qr').innerHTML=q.createSvgTag({cellSize:6,margin:2,scalable:true})};
 if(window.qrcode)return draw();
 const s=document.createElement('script');s.src='https://cdn.jsdelivr.net/npm/qrcode-generator@1.4.4/qrcode.min.js';
 s.onload=draw;s.onerror=()=>{document.getElementById('qr').style.display='none'};document.head.appendChild(s);
}
async function ctl(f,v){await fetch(`/api/control?field=${f}&value=${v}`,{method:'POST'});setTimeout(load,2500)}
load();setInterval(()=>{if(!document.hidden)load()},5000);
</script></body></html>)HTML";

static const char *resetReasonText() {
    switch (esp_reset_reason()) {
        case ESP_RST_POWERON:  return "上電";
        case ESP_RST_SW:       return "軟體重啟";
        case ESP_RST_PANIC:    return "panic";
        case ESP_RST_INT_WDT:  return "INT_WDT";
        case ESP_RST_TASK_WDT: return "TASK_WDT";
        case ESP_RST_WDT:      return "RTC_WDT";
        case ESP_RST_BROWNOUT: return "電壓不足";
        default:               return "其他";
    }
}

// coredump 分區保存「上一次 panic」的現場，OTA 後仍可讀；backtrace 位址必須用當時那版的 firmware.elf 解碼
static void handleCoredump() {
    if (server.arg("erase") == "1") {
        bool ok = esp_core_dump_image_erase() == ESP_OK;
        server.send(200, "application/json", ok ? "{\"ok\":true}" : "{\"ok\":false}");
        return;
    }
    JsonDocument d;
    d["fw"] = FW_VERSION;
    d["reset_reason"] = resetReasonText();
    esp_err_t chk = esp_core_dump_image_check();
    d["present"] = chk == ESP_OK;
    if (chk == ESP_OK) {
        esp_core_dump_summary_t *sum = new (std::nothrow) esp_core_dump_summary_t;
        esp_err_t gr = sum ? esp_core_dump_get_summary(sum) : ESP_ERR_NO_MEM;
        if (gr == ESP_OK) {
            char hx[12];
            sum->app_elf_sha256[sizeof(sum->app_elf_sha256) - 1] = '\0';
            sum->exc_task[sizeof(sum->exc_task) - 1] = '\0';
            d["elf_sha256"] = reinterpret_cast<const char *>(sum->app_elf_sha256);
            d["task"] = sum->exc_task;
            snprintf(hx, sizeof(hx), "0x%08lx", (unsigned long)sum->exc_pc);
            d["pc"] = hx;
            d["exc_cause"] = sum->ex_info.exc_cause;
            snprintf(hx, sizeof(hx), "0x%08lx", (unsigned long)sum->ex_info.exc_vaddr);
            d["exc_vaddr"] = hx;
            d["bt_corrupted"] = sum->exc_bt_info.corrupted;
            JsonArray bt = d["backtrace"].to<JsonArray>();
            uint32_t depth = sum->exc_bt_info.depth > 16 ? 16 : sum->exc_bt_info.depth;
            for (uint32_t i = 0; i < depth; i++) {
                snprintf(hx, sizeof(hx), "0x%08lx", (unsigned long)sum->exc_bt_info.bt[i]);
                bt.add(hx);
            }
        } else {
            d["err"] = esp_err_to_name(gr);
        }
        delete sum;
    } else {
        d["err"] = esp_err_to_name(chk);
    }
    String out;
    serializeJson(d, out);
    server.send(200, "application/json; charset=utf-8", out);
}

static void handleStatus() {
    AcStatus s;
    hitachiCloudGetStatus(s);
    JsonDocument d;
    d["fw"] = FW_VERSION;
    d["state"] = hitachiCloudStateText();
    d["online"] = hitachiCloudState() == CLOUD_ONLINE;
    d["error"] = hitachiCloudLastError();
    d["email"] = hitachiCloudEmail();
    d["host_account"] = hitachiCloudIsHost();
    d["ip"] = WiFi.localIP().toString();
    d["rssi"] = WiFi.RSSI();
    d["heap_kb"] = ESP.getFreeHeap() / 1024;
    d["max_alloc_kb"] = ESP.getMaxAllocHeap() / 1024;
    d["cloud_stack_free"] = hitachiCloudTaskStackFree();
    d["uptime_s"] = millis() / 1000;
    d["reset_reason"] = resetReasonText();

    int controllers = std::distance(homeSpan.controllerListBegin(), homeSpan.controllerListEnd());
    JsonObject hk = d["homekit"].to<JsonObject>();
    hk["paired"] = controllers > 0;
    hk["controllers"] = controllers;
    if (controllers == 0) {
        // 配對碼只在尚未加入「家庭」時公開；HomeKit 也只接受未配對配件的新配對
        HapQR qr;
        hk["uri"] = qr.get(atoi(HOMEKIT_SETUP_CODE), HOMEKIT_SETUP_ID, (uint8_t)HOMEKIT_CATEGORY);
        hk["code"] = HOMEKIT_SETUP_CODE_TEXT;
    }
    JsonObject a = d["ac"].to<JsonObject>();
    a["valid"] = s.valid;
    a["name"] = s.name;
    a["model"] = s.model;
    a["firmware"] = s.firmware;
    a["power"] = s.power;
    a["mode"] = s.mode;
    a["target_temp"] = s.targetTemp;
    a["indoor_temp"] = s.indoorTemp;
    a["humidity"] = s.humidity;
    a["fan_speed"] = s.fanSpeed;
    a["pm25"] = s.pm25;
    a["quick_mode"] = s.quickMode;
    a["clean_switch"] = s.cleanSwitch;
    a["clean_notify"] = s.cleanNotify;
    a["temp_min"] = s.tempMin;
    a["temp_max"] = s.tempMax;
    a["ac_wifi_rssi"] = s.wifiRssi;
    a["updated_epoch"] = s.updatedEpoch;

    LampStatus l;
    lampGetStatus(l);
    JsonObject lj = d["lamp"].to<JsonObject>();
    lj["valid"] = l.valid;
    lj["hub_online"] = l.hubOnline;
    lj["hub_ip"] = l.hubIp;
    lj["mac"] = l.mac;
    lj["authorized"] = l.authorized;
    lj["power"] = l.power;
    lj["brightness"] = l.brightness;
    lj["mode"] = l.mode;
    char color[8];
    snprintf(color, sizeof(color), "#%02X%02X%02X", l.r, l.g, l.b);
    lj["color"] = color;
    lj["ct"] = l.ct;
    lj["pending"] = l.pending;
    lj["pairing"] = l.pairing;
    lj["message"] = l.lastMessage;
    lj["age_s"] = l.updatedMs ? (millis() - l.updatedMs) / 1000 : -1;
    lj["stack_free"] = lampTaskStackFree();
    String out;
    serializeJson(d, out);
    server.send(200, "application/json; charset=utf-8", out);
}

static void handleAccount() {
    String email = server.arg("email");
    String password = server.arg("password");
    email.trim();
    if (!email.length() || !password.length()) {
        server.send(400, "text/plain; charset=utf-8", "Email 與密碼都要填");
        return;
    }
    hitachiCloudSetAccount(email.c_str(), password.c_str());
    server.sendHeader("Location", "/");
    server.send(303);
}

static void handleControl() {
    String field = server.arg("field");
    if (!server.hasArg("value")) {
        server.send(400, "text/plain", "missing value");
        return;
    }
    for (const char *f : CONTROL_FIELDS) {
        if (field == f) {
            bool ok = hitachiCloudSend(f, server.arg("value").toInt());
            server.send(ok ? 200 : 503, "text/plain", ok ? "queued" : "queue full");
            return;
        }
    }
    server.send(400, "text/plain", "unknown field");
}

static void handleLamp() {
    String action = server.arg("action");
    int value = server.arg("value").toInt();
    if (action == "power") lampSetPower(value != 0);
    else if (action == "pair") lampRequestPair();
    else {
        server.send(400, "text/plain", "unknown action");
        return;
    }
    server.send(200, "text/plain", "queued");
}

static void handleUnpair() {
    server.send(200, "text/plain", "unpairing");
    homeSpan.processSerialCommand("U");
}

static void handleUpdateDone() {
    bool ok = !Update.hasError();
    server.send(ok ? 200 : 500, "text/plain; charset=utf-8", ok ? "更新完成，重新開機中" : Update.errorString());
    if (ok) {
        delay(500);
        ESP.restart();
    }
}

static void handleUpdateUpload() {
    HTTPUpload &up = server.upload();
    if (up.status == UPLOAD_FILE_START) {
        Serial.printf("[OTA] 開始 %s\n", up.filename.c_str());
        Update.begin(UPDATE_SIZE_UNKNOWN);
    } else if (up.status == UPLOAD_FILE_WRITE) {
        Update.write(up.buf, up.currentSize);
    } else if (up.status == UPLOAD_FILE_END) {
        if (Update.end(true)) Serial.printf("[OTA] 完成 %u bytes\n", up.totalSize);
        else Update.printError(Serial);
    } else if (up.status == UPLOAD_FILE_ABORTED) {
        Update.abort();
    }
}

void webUiBegin() {
    if (started) return;
    started = true;
    server.on("/", HTTP_GET, [] { server.send_P(200, "text/html; charset=utf-8", PAGE); });
    server.on("/api/status", HTTP_GET, handleStatus);
    server.on("/api/account", HTTP_POST, handleAccount);
    server.on("/api/control", HTTP_POST, handleControl);
    server.on("/api/lamp", HTTP_POST, handleLamp);
    server.on("/api/homekit/unpair", HTTP_POST, handleUnpair);
    server.on("/api/coredump", HTTP_GET, handleCoredump);
    server.on("/update", HTTP_POST, handleUpdateDone, handleUpdateUpload);
    server.begin();
    MDNS.addService("http", "tcp", WEB_UI_PORT);
    Serial.printf("[網頁] http://%s:%d\n", WiFi.localIP().toString().c_str(), WEB_UI_PORT);
}

void webUiLoop() {
    if (started) server.handleClient();
}
