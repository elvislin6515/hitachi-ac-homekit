"""日立「雲端智慧控」(Jci Hitachi AWS IoT) 協定驗證工具。

流程與 ESP32 韌體相同：Cognito 登入 → 取得 identity / 臨時 AWS 金鑰 →
SigV4 簽章 WebSocket MQTT → 訂閱 response、送出 registration / status 查詢。

  python tools/hitachi_cloud.py              # 讀取狀態（第一次會問帳號密碼）
  python tools/hitachi_cloud.py --set Switch=1   # 送控制指令（會實際操作冷氣）

登入後只把 refresh token 存在 %LOCALAPPDATA%\\hitachi-ac\\token.json，不存密碼。
"""

import argparse
import datetime
import getpass
import hashlib
import hmac
import json
import os
import secrets
import ssl
import sys
import time
import urllib.error
import urllib.parse
import urllib.request

import paho.mqtt.client as mqtt

REGION = "ap-northeast-1"
COGNITO_IDP = f"cognito-idp.{REGION}.amazonaws.com"
COGNITO_IDENTITY = f"cognito-identity.{REGION}.amazonaws.com"
CLIENT_ID = "7kfnjsb66ei1qt5s5gjv6j1lp6"
USER_POOL_ID = f"{REGION}_aTZeaievK"
IOT_API = "iot-api.jci-hitachi-smarthome.com"
MQTT_HOST = f"a8kcu267h96in-ats.iot.{REGION}.amazonaws.com"

TOKEN_FILE = os.path.join(os.environ.get("LOCALAPPDATA", os.path.expanduser("~")), "hitachi-ac", "token.json")


def post_json(host, path, headers, body):
    req = urllib.request.Request(f"https://{host}{path}", json.dumps(body).encode(), headers, method="POST")
    try:
        with urllib.request.urlopen(req, timeout=15) as r:
            return r.status, json.loads(r.read() or b"{}")
    except urllib.error.HTTPError as e:
        raw = e.read()
        try:
            return e.code, json.loads(raw)
        except ValueError:
            return e.code, {"raw": raw.decode(errors="replace")}


def amz(target, body, host=COGNITO_IDP):
    status, data = post_json(host, "/", {
        "X-Amz-Target": target,
        "Content-Type": "application/x-amz-json-1.1",
        "User-Agent": "Dalvik/2.1.0",
    }, body)
    if status != 200:
        raise RuntimeError(f"{target} HTTP {status}: {data.get('__type', '')} {data.get('message', data)}")
    return data


def load_cache():
    try:
        with open(TOKEN_FILE, encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        return {}


def save_cache(email, refresh_token):
    os.makedirs(os.path.dirname(TOKEN_FILE), exist_ok=True)
    with open(TOKEN_FILE, "w", encoding="utf-8") as f:
        json.dump({"email": email, "refresh_token": refresh_token}, f)


def login():
    cache = load_cache()
    if cache.get("refresh_token"):
        try:
            res = amz("AWSCognitoIdentityProviderService.InitiateAuth", {
                "AuthFlow": "REFRESH_TOKEN_AUTH",
                "AuthParameters": {"REFRESH_TOKEN": cache["refresh_token"]},
                "ClientId": CLIENT_ID,
            })["AuthenticationResult"]
            print("[登入] 使用快取的 refresh token")
            return res
        except RuntimeError as e:
            print(f"[登入] refresh token 失效，改用密碼登入：{e}")

    email = os.environ.get("HITACHI_EMAIL") or cache.get("email") or input("雲端智慧控帳號 (Email): ").strip()
    password = os.environ.get("HITACHI_PASSWORD") or getpass.getpass("密碼 (不會顯示): ")
    res = amz("AWSCognitoIdentityProviderService.InitiateAuth", {
        "AuthFlow": "USER_PASSWORD_AUTH",
        "AuthParameters": {"USERNAME": email, "PASSWORD": password},
        "ClientId": CLIENT_ID,
    })["AuthenticationResult"]
    save_cache(email, res["RefreshToken"])
    print(f"[登入] 密碼登入成功，refresh token 已存到 {TOKEN_FILE}")
    return res


def sign(key, msg):
    return hmac.new(key, msg.encode(), hashlib.sha256).digest()


def presign_mqtt_path(access_key, secret_key, session_token, now=None):
    now = now or datetime.datetime.now(datetime.timezone.utc)
    amz_date = now.strftime("%Y%m%dT%H%M%SZ")
    date_stamp = now.strftime("%Y%m%d")
    scope = f"{date_stamp}/{REGION}/iotdevicegateway/aws4_request"
    q = (
        "X-Amz-Algorithm=AWS4-HMAC-SHA256"
        f"&X-Amz-Credential={urllib.parse.quote(access_key + '/' + scope, safe='')}"
        f"&X-Amz-Date={amz_date}"
        "&X-Amz-SignedHeaders=host"
    )
    canonical = "\n".join([
        "GET", "/mqtt", q, f"host:{MQTT_HOST}\n", "host", hashlib.sha256(b"").hexdigest(),
    ])
    to_sign = "\n".join([
        "AWS4-HMAC-SHA256", amz_date, scope, hashlib.sha256(canonical.encode()).hexdigest(),
    ])
    k = sign(("AWS4" + secret_key).encode(), date_stamp)
    k = sign(k, REGION)
    k = sign(k, "iotdevicegateway")
    k = sign(k, "aws4_request")
    sig = hmac.new(k, to_sign.encode(), hashlib.sha256).hexdigest()
    q += f"&X-Amz-Signature={sig}"
    q += f"&X-Amz-Security-Token={urllib.parse.quote(session_token, safe='')}"
    return "/mqtt?" + q


def parse_set(items):
    out = {}
    for item in items or []:
        k, _, v = item.partition("=")
        out[k] = int(v)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--set", action="append", metavar="Key=Value", help="控制指令，例如 Switch=1、Mode=0、TemperatureSetting=26")
    ap.add_argument("--listen", type=int, default=12, help="等待回應秒數")
    args = ap.parse_args()
    control = parse_set(args.set)

    tokens = login()
    id_token = tokens["IdToken"]

    attrs = {a["Name"]: a["Value"] for a in amz(
        "AWSCognitoIdentityProviderService.GetUser", {"AccessToken": tokens["AccessToken"]})["UserAttributes"]}
    identity_id = attrs["custom:cognito_identity_id"]
    host_id = attrs.get("custom:host_identity_id", "")
    print(f"[身分] identity={identity_id}  host={host_id}  主帳號={'是' if identity_id == host_id else '否'}")

    creds = amz("AWSCognitoIdentityService.GetCredentialsForIdentity", {
        "IdentityId": identity_id,
        "Logins": {f"{COGNITO_IDP}/{USER_POOL_ID}": id_token},
    }, host=COGNITO_IDENTITY)["Credentials"]
    print(f"[金鑰] 臨時 AWS 金鑰到期：{datetime.datetime.fromtimestamp(creds['Expiration'])}")

    status, devs = post_json(IOT_API, "/GetAllDevice", {
        "authorization": f"Bearer {id_token}", "Content-Type": "application/json", "User-Agent": "Dalvik/2.1.0",
    }, {})
    things = devs["results"]["Things"]
    for t in things:
        print(f"[裝置] {t['CustomDeviceName']}  型別={t['DeviceType']}  {t['ThingName']}")

    connected = {"ok": False}

    def on_connect(c, _u, _f, rc):
        print(f"[MQTT] CONNACK rc={rc}")
        if rc != 0:
            return
        connected["ok"] = True
        c.subscribe(f"{host_id}/+/+/response", qos=1)

    def on_subscribe(c, _u, _mid, granted):
        print(f"[MQTT] SUBACK {granted}")
        ts = int(time.time())
        for t in things:
            base = f"{host_id}/{t['ThingName']}"
            if control:
                payload = {"Condition": {"ThingName": t["ThingName"], "Index": 0,
                                         "Geofencing": {"Arrive": None, "Leave": None}},
                           "TaskID": 0, "Timestamp": ts, **control}
                c.publish(f"{base}/control/request", json.dumps(payload), qos=1)
                print(f"[送出] control {control}")
            c.publish(f"{base}/registration/request", json.dumps({"Timestamp": ts}), qos=1)
            c.publish(f"{base}/status/request", json.dumps({"Timestamp": ts}), qos=1)

    def on_message(_c, _u, msg):
        parts = msg.topic.split("/")
        action = parts[2] if len(parts) > 2 else msg.topic
        try:
            body = json.loads(msg.payload)
        except ValueError:
            body = msg.payload[:200]
        print(f"[收到] {action}: {json.dumps(body, ensure_ascii=False)}")

    cid = f"{identity_id}_{secrets.token_hex(8)}"
    c = mqtt.Client(client_id=cid, transport="websockets", protocol=mqtt.MQTTv311)
    # paho 預設送 "Host: <host>:443"，與簽章裡的 host 不符會被 AWS 拒絕升級
    c.ws_set_options(path=presign_mqtt_path(creds["AccessKeyId"], creds["SecretKey"], creds["SessionToken"]),
                     headers={"Host": MQTT_HOST})
    c.tls_set(cert_reqs=ssl.CERT_REQUIRED)
    c.on_connect, c.on_subscribe, c.on_message = on_connect, on_subscribe, on_message
    c.on_disconnect = lambda _c, _u, rc: print(f"[MQTT] 斷線 rc={rc}")
    c.connect(MQTT_HOST, 443, keepalive=120)
    c.loop_start()
    time.sleep(args.listen)
    c.loop_stop()
    c.disconnect()
    if not connected["ok"]:
        sys.exit(1)


if __name__ == "__main__":
    main()
