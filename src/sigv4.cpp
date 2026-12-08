#include "sigv4.h"

#include <mbedtls/md.h>

static const char EMPTY_SHA256[] = "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";

static void toHex(const uint8_t *d, size_t n, char *out) {
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        out[i * 2]     = hex[d[i] >> 4];
        out[i * 2 + 1] = hex[d[i] & 15];
    }
    out[n * 2] = '\0';
}

static void sha256Hex(const String &msg, char out[65]) {
    uint8_t digest[32];
    mbedtls_md(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
               (const uint8_t *)msg.c_str(), msg.length(), digest);
    toHex(digest, sizeof(digest), out);
}

static void hmacSha256(const uint8_t *key, size_t keyLen, const String &msg, uint8_t out[32]) {
    uint8_t tmp[32];
    mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), key, keyLen,
                    (const uint8_t *)msg.c_str(), msg.length(), tmp);
    memcpy(out, tmp, sizeof(tmp));
}

String awsUriEncode(const String &s) {
    static const char hex[] = "0123456789ABCDEF";
    String out;
    out.reserve(s.length() * 3);
    for (size_t i = 0; i < s.length(); i++) {
        uint8_t c = (uint8_t)s[i];
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out += (char)c;
        } else {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 15];
        }
    }
    return out;
}

String awsIotPresignPath(const char *host, const char *region,
                         const String &accessKey, const String &secretKey,
                         const String &sessionToken, time_t now) {
    struct tm t;
    gmtime_r(&now, &t);
    char amzDate[17], dateStamp[9];
    strftime(amzDate, sizeof(amzDate), "%Y%m%dT%H%M%SZ", &t);
    strftime(dateStamp, sizeof(dateStamp), "%Y%m%d", &t);

    String scope = String(dateStamp) + "/" + region + "/iotdevicegateway/aws4_request";
    String query = "X-Amz-Algorithm=AWS4-HMAC-SHA256&X-Amz-Credential=" +
                   awsUriEncode(accessKey + "/" + scope) +
                   "&X-Amz-Date=" + amzDate +
                   "&X-Amz-SignedHeaders=host";

    String canonical = "GET\n/mqtt\n" + query + "\nhost:" + host + "\n\nhost\n" + EMPTY_SHA256;
    char canonicalHash[65];
    sha256Hex(canonical, canonicalHash);
    String toSign = String("AWS4-HMAC-SHA256\n") + amzDate + "\n" + scope + "\n" + canonicalHash;

    String kSecret = "AWS4" + secretKey;
    uint8_t k[32];
    hmacSha256((const uint8_t *)kSecret.c_str(), kSecret.length(), dateStamp, k);
    hmacSha256(k, 32, region, k);
    hmacSha256(k, 32, "iotdevicegateway", k);
    hmacSha256(k, 32, "aws4_request", k);
    uint8_t sig[32];
    hmacSha256(k, 32, toSign, sig);
    char sigHex[65];
    toHex(sig, sizeof(sig), sigHex);

    query += "&X-Amz-Signature=";
    query += sigHex;
    query += "&X-Amz-Security-Token=";
    query += awsUriEncode(sessionToken);
    return "/mqtt?" + query;
}
