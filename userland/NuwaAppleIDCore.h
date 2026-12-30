/* SPDX-License-Identifier: MIT */
/* Pure-C, host-testable policy & config helpers for nuwa Apple ID / NAC / APNs compat. */
#ifndef NUWA_APPLEID_CORE_H
#define NUWA_APPLEID_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

struct NuwaNacConf {
    bool enabled;
    bool diag;
    char ip[32];
    uint16_t port;
    char nonce[132];
};

static inline void nuwa_core_strlcpy(char *dst, const char *src, size_t cap) {
    if (!dst || cap == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static inline char nuwa_core_tolower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
}

static inline bool nuwa_core_streq_ci(const char *a, const char *b) {
    if (!a || !b) return false;
    while (*a && *b) {
        if (nuwa_core_tolower(*a) != nuwa_core_tolower(*b)) return false;
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

static inline bool nuwa_core_ends_with_ci(const char *s, const char *suffix) {
    if (!s || !suffix) return false;
    size_t slen = strlen(s);
    size_t suflen = strlen(suffix);
    if (slen < suflen) return false;
    return nuwa_core_streq_ci(s + (slen - suflen), suffix);
}

static inline bool nuwa_core_contains_ci(const char *hay, const char *needle) {
    if (!hay || !needle || !needle[0]) return false;
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p; ++p) {
        size_t i = 0;
        while (i < nlen && p[i] && nuwa_core_tolower(p[i]) == nuwa_core_tolower(needle[i])) {
            ++i;
        }
        if (i == nlen) return true;
    }
    return false;
}

static inline void nuwa_core_trim_ascii(char *s) {
    if (!s) return;
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r' ||
                       s[len - 1] == ' ' || s[len - 1] == '\t')) {
        s[--len] = '\0';
    }
    char *p = s;
    while (*p == ' ' || *p == '\t') ++p;
    if (p != s) memmove(s, p, strlen(p) + 1);
}

static inline bool nuwa_nac_is_valid_nonce_char(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
}

static inline bool nuwa_nac_parse_ipv4_host_order(const char *ip, uint32_t *outHost) {
    if (!ip || !ip[0]) return false;
    unsigned oct[4] = {0, 0, 0, 0};
    int idx = 0;
    const char *p = ip;
    while (idx < 4) {
        if (*p < '0' || *p > '9') return false;
        unsigned val = 0;
        unsigned digits = 0;
        while (*p >= '0' && *p <= '9') {
            if (++digits > 3) return false;
            val = val * 10u + (unsigned)(*p - '0');
            ++p;
        }
        if (val > 255u) return false;
        oct[idx++] = val;
        if (idx < 4) {
            if (*p != '.') return false;
            ++p;
        }
    }
    if (*p != '\0') return false;
    if (outHost) {
        *outHost = (oct[0] << 24) | (oct[1] << 16) | (oct[2] << 8) | oct[3];
    }
    return true;
}

static inline bool nuwa_nac_is_allowed_ipv4(const char *ipStr) {
    uint32_t h = 0;
    if (!nuwa_nac_parse_ipv4_host_order(ipStr, &h)) return false;
    if ((h & 0xFF000000u) == 0x7F000000u) return true; /* 127.0.0.0/8 */
    if ((h & 0xFF000000u) == 0x0A000000u) return true; /* 10.0.0.0/8 */
    if ((h & 0xFFF00000u) == 0xAC100000u) return true; /* 172.16.0.0/12 */
    if ((h & 0xFFFF0000u) == 0xC0A80000u) return true; /* 192.168.0.0/16 */
    return false;
}

static inline bool nuwa_nac_mode_allowed(unsigned mode) {
    return (mode & 0022u) == 0u;
}

static inline bool nuwa_nac_parse_conf(const char *text, struct NuwaNacConf *out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (!text) return false;

    struct NuwaNacConf parsed;
    memset(&parsed, 0, sizeof(parsed));
    parsed.enabled = true;

    const char *p = text;
    char line[256];
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (len >= sizeof(line)) len = sizeof(line) - 1;
        memcpy(line, p, len);
        line[len] = '\0';
        p = nl ? (nl + 1) : (p + len);

        nuwa_core_trim_ascii(line);
        if (!line[0] || line[0] == '#') continue;
        if (strncmp(line, "endpoint=", 9) == 0) {
            char *ep = line + 9;
            nuwa_core_trim_ascii(ep);
            char *colon = strrchr(ep, ':');
            if (colon && colon > ep && colon[1] != '\0') {
                *colon = '\0';
                char *endp = NULL;
                unsigned long port = strtoul(colon + 1, &endp, 10);
                if (endp && *endp == '\0' && port >= 1ul && port <= 65535ul &&
                    nuwa_nac_is_allowed_ipv4(ep)) {
                    nuwa_core_strlcpy(parsed.ip, ep, sizeof(parsed.ip));
                    parsed.port = (uint16_t)port;
                }
            }
        } else if (strncmp(line, "nonce=", 6) == 0) {
            char *nc = line + 6;
            nuwa_core_trim_ascii(nc);
            size_t nlen = strlen(nc);
            bool ok = (nlen >= 8 && nlen <= 128);
            for (size_t i = 0; i < nlen && ok; ++i) {
                if (!nuwa_nac_is_valid_nonce_char(nc[i])) ok = false;
            }
            if (ok) nuwa_core_strlcpy(parsed.nonce, nc, sizeof(parsed.nonce));
        } else if (strncmp(line, "enabled=", 8) == 0) {
            parsed.enabled = (atoi(line + 8) != 0);
        } else if (strncmp(line, "diag=", 5) == 0) {
            parsed.diag = (atoi(line + 5) != 0);
        }
    }

    if (parsed.ip[0] == '\0' || parsed.port == 0 || parsed.nonce[0] == '\0') {
        parsed.enabled = false;
    }
    *out = parsed;
    return out->enabled;
}

static inline bool nuwa_host_is_icloud(const char *host) {
    if (!host || !host[0]) return false;
    return nuwa_core_streq_ci(host, "icloud.com") ||
           nuwa_core_ends_with_ci(host, ".icloud.com");
}

static inline bool nuwa_host_is_icloud_content(const char *host) {
    if (!host || !host[0]) return false;
    return nuwa_core_streq_ci(host, "icloud-content.com") ||
           nuwa_core_ends_with_ci(host, ".icloud-content.com");
}

static inline bool nuwa_host_is_gsa(const char *host, const char *url) {
    if (host && host[0]) {
        if (nuwa_core_streq_ci(host, "gsa.apple.com") ||
            nuwa_core_ends_with_ci(host, ".gsa.apple.com") ||
            nuwa_core_streq_ci(host, "gsas.apple.com") ||
            nuwa_core_ends_with_ci(host, ".gsas.apple.com") ||
            nuwa_core_streq_ci(host, "idmsa.apple.com") ||
            nuwa_core_ends_with_ci(host, ".idmsa.apple.com")) {
            return true;
        }
    }
    if (url && strstr(url, "/grandslam/GsService2") != NULL) {
        return true;
    }
    return false;
}

static inline bool nuwa_proc_is_icloud_align_client(const char *prog) {
    if (!prog || !prog[0]) return false;
    return strcmp(prog, "akd") == 0 ||
           strcmp(prog, "Preferences") == 0 ||
           strcmp(prog, "appleaccountd") == 0 ||
           strcmp(prog, "accountsd") == 0 ||
           strcmp(prog, "ind") == 0 ||
           strcmp(prog, "familycircled") == 0 ||
           strcmp(prog, "cloudd") == 0 ||
           strcmp(prog, "com.apple.sbd") == 0;
}

static inline bool nuwa_header_should_strip_on_gsa(const char *key) {
    if (!key || !key[0]) return false;
    static const char *const kBaaPrefix = "x-apple-baa";
    size_t plen = strlen(kBaaPrefix);
    bool isBaa = true;
    for (size_t i = 0; i < plen; ++i) {
        if (!key[i] || nuwa_core_tolower(key[i]) != kBaaPrefix[i]) {
            isBaa = false;
            break;
        }
    }
    if (isBaa) return true;
    return nuwa_core_streq_ci(key, "x-apple-i-device-type") ||
           nuwa_core_streq_ci(key, "x-mme-nas-e") ||
           nuwa_core_streq_ci(key, "x-apple-i-srl-no") ||
           nuwa_core_streq_ci(key, "x-apple-i-mlb") ||
           nuwa_core_streq_ci(key, "x-apple-i-rom");
}

static inline bool nuwa_proc_is_ui_app(const char *prog) {
    if (!prog || !prog[0]) return false;
    static const char *const kUiApps[] = {
        "Preferences", "AppStore", "MobileStore", "SpringBoard",
        "Weather", "WeatherWidget", "WeatherPoster",
        "Music", "Maps", "Podcasts", "Books",
        "AppleTV", "TV", "Stocks", "StocksWidget",
        "Tips", "Translate",
    };
    for (size_t i = 0; i < sizeof(kUiApps) / sizeof(kUiApps[0]); ++i) {
        if (strcmp(prog, kUiApps[i]) == 0) return true;
    }
    return false;
}

static inline bool nuwa_diag_path_for_proc(const char *prog, char *out, size_t cap) {
    if (!prog || !prog[0] || !out || cap == 0) return false;
    if (nuwa_proc_is_ui_app(prog) || strcmp(prog, "cloudd") == 0) {
        out[0] = '\0';
        return false;
    }
    const char *exact = NULL;
    if (strcmp(prog, "akd") == 0) {
        exact = "/private/var/mobile/Library/Caches/com.apple.akd/nuwa_appleid_diag.log";
    } else if (strcmp(prog, "accountsd") == 0) {
        exact = "/private/var/mobile/Library/Caches/com.apple.accountsd/nuwa_appleid_diag.log";
    } else if (strcmp(prog, "appleaccountd") == 0) {
        exact = "/private/var/mobile/Library/Caches/com.apple.appleaccountd/nuwa_appleid_diag.log";
    } else if (strcmp(prog, "ind") == 0) {
        exact = "/private/var/mobile/Library/Caches/com.apple.ind/nuwa_appleid_diag.log";
    } else if (strcmp(prog, "apsd") == 0) {
        exact = "/private/var/mobile/Library/ApplePushService/nuwa_appleid_diag.log";
    }
    if (exact) {
        if (strlen(exact) >= cap) return false;
        nuwa_core_strlcpy(out, exact, cap);
        return true;
    }
    int n = snprintf(out, cap, "/private/var/mobile/Library/Caches/nuwa_appleid_%s.log", prog);
    return (n > 0 && (size_t)n < cap);
}

static inline size_t nuwa_diag_sanitize_line(const char *in, char *out, size_t cap) {
    if (!out || cap == 0) return 0;
    if (!in) {
        out[0] = '\0';
        return 0;
    }
    static const char *const kSensitiveKeys[] = {
        "password=", "passwd=", "token=", "nonce=", "dsid=", "altdsid=",
        "x-apple-i-md=", "x-apple-i-md-m=", "mmeauthtoken=", "cloudkittoken=",
        "gstoken=",
    };
    size_t wi = 0;
    for (size_t ri = 0; in[ri] != '\0' && wi + 1 < cap; ) {
        bool redacted = false;
        for (size_t k = 0; k < sizeof(kSensitiveKeys) / sizeof(kSensitiveKeys[0]); ++k) {
            const char *key = kSensitiveKeys[k];
            size_t klen = strlen(key);
            size_t m = 0;
            while (m < klen && in[ri + m] &&
                   nuwa_core_tolower(in[ri + m]) == key[m]) {
                ++m;
            }
            if (m == klen) {
                static const char kMask[] = "<redacted>";
                for (size_t x = 0; x < klen && wi + 1 < cap; ++x) out[wi++] = in[ri + x];
                for (size_t x = 0; kMask[x] && wi + 1 < cap; ++x) out[wi++] = kMask[x];
                ri += klen;
                while (in[ri] && in[ri] != ' ' && in[ri] != '\t' &&
                       in[ri] != '&' && in[ri] != ';' && in[ri] != '\r' && in[ri] != '\n') {
                    ++ri;
                }
                redacted = true;
                break;
            }
        }
        if (redacted) continue;
        unsigned char c = (unsigned char)in[ri++];
        if (c == '@') {
            if (wi + 3 < cap) {
                out[wi++] = '[';
                out[wi++] = '@';
                out[wi++] = ']';
            }
            continue;
        }
        if (c < 0x20u || c == 0x7Fu) {
            out[wi++] = ' ';
        } else {
            out[wi++] = (char)c;
        }
    }
    out[wi] = '\0';
    return wi;
}

static inline bool nuwa_acd_should_allow_remove_override(const char *acctType,
                                                         const char *errDomain,
                                                         long errCode) {
    if (!acctType || !errDomain) return false;
    return strcmp(acctType, "com.apple.account.AppleAccount") == 0 &&
           strcmp(errDomain, "com.apple.accounts") == 0 &&
           errCode == 17L;
}

#ifdef __cplusplus
}
#endif

#endif /* NUWA_APPLEID_CORE_H */
