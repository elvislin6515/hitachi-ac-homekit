#pragma once

// 複製成 src/secrets.h 後填入自己的值；secrets.h 不會進 git。
// HomeKit 配對碼必須是 8 位數字，不可用 12345678、11111111 這類太簡單的組合。
// 日立帳號密碼不寫在這裡，之後由網頁設定並存在 ESP32 的 NVS。
#define HOMEKIT_SETUP_CODE      "38194527"
#define HOMEKIT_SETUP_CODE_TEXT "381-94-527"
