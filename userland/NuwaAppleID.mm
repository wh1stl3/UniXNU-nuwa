// SPDX-License-Identifier: MIT
// nuwa (SM8550, iOS 18.6.2 22G100) Apple ID / iCloud / App Store compatibility dylib.
// Base: Kerfand-UniXNU-fuxi/package/FuxiAppleID.mm (MIT, 2026-12-22), renamed and extended for nuwa. Additions:
// AKNativeAnisetteService + AKAnisetteProvisioningController + BAA exclusion hooks
// (ported from nx789j-hakios-ios26 inject_store26.m PART 4 / pubglite55 NuwaAppleID.mm)
// serving ADI tickets from on-device redwood_anisetted at 127.0.0.1:6969.
// Injected into mobileactivationd, akd, accountsd, appleaccountd, appstored, itunesstored,
// amsaccountsd, Preferences, and AppStore via kernel FUXI_P_LCOMPAT (DYLD_INSERT_LIBRARIES).
#import <Foundation/Foundation.h>
#import <Security/Security.h>
#include <arpa/inet.h>
#include <dlfcn.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include <mach-o/dyld.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <os/lock.h>
#include <os/log.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <errno.h>
#include <stdarg.h>
#include <fcntl.h>
#include <pthread.h>
#include "NuwaAppleIDCore.h"

extern "C" CFTypeRef MGCopyAnswer(CFStringRef key);

enum : unsigned {
    kRoleNone       = 0,
    kRoleActivation = 1u << 0,
    kRoleKeychain   = 1u << 1,
    kRoleBagShim    = 1u << 2,
    kRoleFairPlayUA = 1u << 3,
    kRoleAbsinthe   = 1u << 4,
    kRoleAnisette   = 1u << 5,
    kRoleMescal     = 1u << 6,
    kRoleApsd       = 1u << 7,
    kRoleTorch      = 1u << 8,
    kRoleCdpd       = 1u << 9,
    kRoleCloudd     = 1u << 10,
    kRoleSbd        = 1u << 11,
};

static unsigned gRoles = kRoleNone;
static os_unfair_lock gLock = OS_UNFAIR_LOCK_INIT;
static os_log_t gLog = NULL;

#define NUWA_DIAG_LOG_PATH  "/private/var/tmp/nuwa_appleid_diag.log"
#define NUWA_DIAG_MAX_BYTES 131072LL
#define NUWA_DIAG_MAX_LINES 8192u

static os_unfair_lock gDiagLock = OS_UNFAIR_LOCK_INIT;
static uint32_t gDiagLines = 0;

static void nuwa_diag_ensure_parent_dir(const char *path) {
    char dir[256];
    strlcpy(dir, path, sizeof(dir));
    char *slash = strrchr(dir, '/');
    if (slash && slash > dir) {
        *slash = '\0';
        (void)mkdir(dir, 0755);
    }
}

static void nuwa_diag_write_line(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void nuwa_diag_write_line(const char *fmt, ...) {
    if (__atomic_fetch_add(&gDiagLines, 1u, __ATOMIC_RELAXED) >= NUWA_DIAG_MAX_LINES) return;
    char raw[384];
    char buf[416];
    struct timespec ts = {0, 0};
    clock_gettime(CLOCK_REALTIME, &ts);
    int n = snprintf(raw, sizeof(raw), "%ld.%03ld [%s] ", (long)ts.tv_sec,
                     (long)(ts.tv_nsec / 1000000), getprogname() ?: "?");
    if (n < 0 || n >= (int)sizeof(raw) - 2) return;
    va_list ap;
    va_start(ap, fmt);
    int m = vsnprintf(raw + n, sizeof(raw) - (size_t)n - 2, fmt, ap);
    va_end(ap);
    if (m < 0) return;
    size_t len = nuwa_diag_sanitize_line(raw, buf, sizeof(buf) - 2);
    if (len < sizeof(buf) - 1) {
        buf[len++] = '\n';
        buf[len] = '\0';
    }
    const char *dp = getprogname();
    char diagPath[256];
    /* Skip synchronous diag file I/O in UI apps (e.g. Preferences/AppStore) to prevent hitches (#44/#43). */
    if (!nuwa_diag_path_for_proc(dp, diagPath, sizeof(diagPath))) {
        if (gLog) os_log(gLog, "%{public}s", buf);
        return;
    }
    os_unfair_lock_lock(&gDiagLock);
    int fd = open(diagPath,
                  O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, 0644);
    if (fd < 0 && (errno == ENOENT || errno == EACCES)) {
        nuwa_diag_ensure_parent_dir(diagPath);
        fd = open(diagPath,
                  O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, 0644);
        if (fd < 0 && (errno == ENOENT || errno == EACCES)) {
            char fb[256];
            if (snprintf(fb, sizeof(fb), "/private/var/mobile/Library/Caches/nuwa_appleid_%s.log", dp) > 0) {
                fd = open(fb,
                          O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, 0644);
            }
        }
    }
    if (fd >= 0) {
        struct stat st;
        if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode)) {
            if (geteuid() == 0 && st.st_uid == 0) {
                (void)fchown(fd, 501, 501);
            }
            if (st.st_size >= NUWA_DIAG_MAX_BYTES) {
                static const char kRotHdr[] = "--- log rotated ---\n";
                if (ftruncate(fd, 0) == 0) {
                    (void)lseek(fd, 0, SEEK_SET);
                    (void)write(fd, kRotHdr, sizeof(kRotHdr) - 1u);
                }
            }
            {
                ssize_t w = write(fd, buf, len);
                (void)w;
            }
        }
        close(fd);
    }
    os_unfair_lock_unlock(&gDiagLock);
}

#define nuwa_logf nuwa_diag_write_line

static bool nuwa_proc_is_auth_client(void) {
    return nuwa_proc_is_icloud_align_client(getprogname());
}

static bool nuwa_url_is_gsa_str(NSString *host, NSString *urlStr) {
    return nuwa_host_is_gsa(host ? host.UTF8String : NULL,
                            urlStr ? urlStr.UTF8String : NULL);
}

static bool nuwa_url_is_icloud_host_str(NSString *host) {
    return nuwa_host_is_icloud(host ? host.UTF8String : NULL);
}

static bool nuwa_url_is_aa_token_exchange(NSString *urlStr) {
    if (!urlStr || urlStr.length == 0) return false;
    return [urlStr containsString:@"/setup/signin/v2/login"] ||
           [urlStr containsString:@"/setup/iosbuddy/loginDelegates"] ||
           [urlStr containsString:@"/setup/iosbuddy/loginOrCreateDelegates"];
}

static void nuwa_format_host_path(NSURL *url, char *hostOut, size_t hostCap,
                                  char *pathOut, size_t pathCap) {
    if (hostOut && hostCap) {
        NSString *h = url.host ?: @"none";
        strlcpy(hostOut, h.UTF8String ?: "none", hostCap);
    }
    if (pathOut && pathCap) {
        NSString *p = url.path ?: @"/";
        if (p.length == 0) p = @"/";
        strlcpy(pathOut, p.UTF8String ?: "/", pathCap);
    }
}

static const char *kAbsintheRequestsJson =
    "[{\"criteria\":{\"path\":\"/buyProduct\",\"buyParams\":{\"addFunds\":\"true\"},"
    "\"host\":\"buy.itunes.apple.com\"},\"body\":true},"
    "{\"headers\":[\"X-Apple-I-Client-Time\"],"
    "\"criteria\":{\"regex\":\"^https://.*-?buy[.]itunes[.]apple[.]com.*/offers/device($|[?].*)\"},\"body\":true},"
    "{\"criteria\":{\"regex\":\"^(http|https)://.*-?buy[.]itunes[.]apple[.]com/commerce/adoption/eligibility.*\"},"
    "\"body\":true},"
    "{\"criteria\":{\"regex\":\"^(http|https)://.*-?buy[.]itunes[.]apple[.]com/WebObjects/MZFinance[.]woa/wa"
    "((/com[.]apple[.]jingle[.]app[.]finance[.]DirectAction)?)/adopt.*\"},\"body\":false,"
    "\"params\":[\"udid\",\"serial-no\"]},"
    "{\"criteria\":{\"regex\":\"^(http|https)://play[.]itunes[.]apple[.]com/WebObjects/MZPlay[.]woa/wa/"
    "eligibility/deviceAccountCheck.*\"},\"body\":true},"
    "{\"criteria\":{\"regex\":\"^(http|https)://musicstatus[.]itunes[.]apple[.]com/v1/eligibility/"
    "deviceAccountCheck.*\"},\"body\":true},"
    "{\"criteria\":{\"regex\":\"^(http|https)://mzstorekit(-sb)?[.]itunes[.]apple[.]com/inApps/v1/refund.*\"},"
    "\"body\":false,\"params\":[\"guid\"]},"
    "{\"criteria\":{\"path\":\"/v1/owl/signToken\",\"host\":\"news-client.apple.com\","
    "\"params\":[\"udid\",\"serial-no\"]},\"body\":true},"
    "{\"criteria\":{\"path\":\"/account/reengagement/token/evaluate\"},\"body\":true},"
    "{\"criteria\":{\"path\":\"/adAttribution/reengagement/token/evaluate\"},\"body\":true},"
    "{\"criteria\":{\"regex\":\"^(http|https)://amp-api[.]apps-marketplace[.]apple[.]com/report/2/xp_app_install\"},"
    "\"body\":true}]";

// ============================================================================
// 1. Activation (mobileactivationd)
// ============================================================================
static CFTypeRef nuwa_mg_copy_answer(CFStringRef key) {
    if ((gRoles & kRoleActivation) && key) {
        char name[64];
        if (CFStringGetCString(key, name, sizeof(name), kCFStringEncodingUTF8)) {
            int val = -1;
            if (!strcmp(name, "CertificateProductionStatus") || !strcmp(name, "EffectiveProductionStatusAp")) {
                val = 0;
            } else if (!strcmp(name, "CertificateSecurityMode") || !strcmp(name, "EffectiveSecurityModeSEP")) {
                val = 1;
            }
            if (val >= 0) {
                return CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &val);
            }
        }
    }
    if ((gRoles & kRoleTorch) && key) {
        char name[64];
        if (CFStringGetCString(key, name, sizeof(name), kCFStringEncodingUTF8)) {
            if (!strcmp(name, "FlashlightCapability") ||
                !strcmp(name, "RearFacingCameraFlashCapability") ||
                !strcmp(name, "camera-flash")) {
                return CFRetain(kCFBooleanTrue);
            }
        }
    }
    return MGCopyAnswer(key);
}

static BOOL nuwa_should_hactivate(id self, SEL _cmd) {
    (void)self;
    (void)_cmd;
    return YES;
}

// ============================================================================
// 2. Software Keychain Downgrade (akd, accountsd, appleaccountd, Preferences)
// ============================================================================
static CFDictionaryRef nuwa_downgrade_attrs(CFDictionaryRef attrs) {
    if (!attrs) return NULL;
    if (CFDictionaryGetValue(attrs, kSecAttrAccessControl) != NULL) {
        CFMutableDictionaryRef copy = CFDictionaryCreateMutableCopy(kCFAllocatorDefault, 0, attrs);
        if (!copy) return NULL;
        CFDictionaryRemoveValue(copy, kSecAttrAccessControl);
        CFDictionarySetValue(copy, kSecAttrAccessible, kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly);
        return copy;
    }
    CFTypeRef acc = CFDictionaryGetValue(attrs, kSecAttrAccessible);
    if (acc && CFGetTypeID(acc) == CFStringGetTypeID() &&
        CFEqual(acc, kSecAttrAccessibleWhenPasscodeSetThisDeviceOnly)) {
        CFMutableDictionaryRef copy = CFDictionaryCreateMutableCopy(kCFAllocatorDefault, 0, attrs);
        if (!copy) return NULL;
        CFDictionarySetValue(copy, kSecAttrAccessible, kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly);
        return copy;
    }
    return NULL;
}

static id nuwa_downgrade_dict(id dict) {
    if (![dict isKindOfClass:NSDictionary.class]) return dict;
    CFDictionaryRef fixed = nuwa_downgrade_attrs((__bridge CFDictionaryRef)dict);
    return fixed ? CFBridgingRelease(fixed) : dict;
}

static id nuwa_downgrade_acc(id acc) {
    if ([acc isKindOfClass:NSString.class] &&
        CFEqual((__bridge CFTypeRef)acc, kSecAttrAccessibleWhenPasscodeSetThisDeviceOnly)) {
        return (__bridge id)kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly;
    }
    return acc;
}

static OSStatus nuwa_sec_item_add(CFDictionaryRef attributes, CFTypeRef *result) {
    if (gRoles & kRoleKeychain) {
        CFDictionaryRef fixed = nuwa_downgrade_attrs(attributes);
        if (fixed) {
            OSStatus st = SecItemAdd(fixed, result);
            CFRelease(fixed);
            return st;
        }
    }
    return SecItemAdd(attributes, result);
}

static OSStatus nuwa_sec_item_update(CFDictionaryRef query, CFDictionaryRef attributesToUpdate) {
    if (gRoles & kRoleKeychain) {
        CFDictionaryRef fixed = nuwa_downgrade_attrs(attributesToUpdate);
        if (fixed) {
            OSStatus st = SecItemUpdate(query, fixed);
            CFRelease(fixed);
            return st;
        }
    }
    return SecItemUpdate(query, attributesToUpdate);
}

__attribute__((used)) static const struct {
    const void *replacement;
    const void *original;
} gInterpose[] __attribute__((section("__DATA,__interpose"))) = {
    {(const void *)nuwa_mg_copy_answer, (const void *)MGCopyAnswer},
    {(const void *)nuwa_sec_item_add, (const void *)SecItemAdd},
    {(const void *)nuwa_sec_item_update, (const void *)SecItemUpdate},
};

static IMP gOrigAcdAdd, gOrigAcdUpdate, gOrigAcdMgrAdd, gOrigAcdMgrSet;
static BOOL gHookedAcdAdd, gHookedAcdUpdate, gHookedAcdMgrAdd, gHookedAcdMgrSet;

static void nuwa_acd_add(id self, SEL _cmd, id svc, id user, id grp, id pwd, id opts, NSError **err) {
    auto orig = (void (*)(id, SEL, id, id, id, id, id, NSError **))gOrigAcdAdd;
    orig(self, _cmd, svc, user, grp, pwd, nuwa_downgrade_dict(opts), err);
}

static void nuwa_acd_update(id self, SEL _cmd, id svc, id user, id grp, id vals, id opts, NSError **err) {
    auto orig = (void (*)(id, SEL, id, id, id, id, id, NSError **))gOrigAcdUpdate;
    orig(self, _cmd, svc, user, grp, nuwa_downgrade_dict(vals), nuwa_downgrade_dict(opts), err);
}

static void nuwa_acd_mgr_add(id self, SEL _cmd, id item, id svc, id user, id grp, id acc, BOOL sync, BOOL touchID, NSError **err) {
    (void)touchID;
    auto orig = (void (*)(id, SEL, id, id, id, id, id, BOOL, BOOL, NSError **))gOrigAcdMgrAdd;
    orig(self, _cmd, item, svc, user, grp, nuwa_downgrade_acc(acc), sync, NO, err);
}

static void nuwa_acd_mgr_set(id self, SEL _cmd, id item, id svc, id user, id grp, id acc, BOOL sync, BOOL touchID, id opts, NSError **err) {
    (void)touchID;
    auto orig = (void (*)(id, SEL, id, id, id, id, id, BOOL, BOOL, id, NSError **))gOrigAcdMgrSet;
    orig(self, _cmd, item, svc, user, grp, nuwa_downgrade_acc(acc), sync, NO, nuwa_downgrade_dict(opts), err);
}

// ============================================================================
// 3. AMS Bag Shim (absinthe-requests) + AMSUserAgent FairPlay bypass
// ============================================================================
static IMP gOrigBagArray, gOrigBagValue, gFrozenBagImp;
static Class gBagValueClass, gFailingBagValueClass;
static BOOL gHookedBagArray, gHookedBagValue, gHookedFpUA;

static NSArray *nuwa_absinthe_requests(void) {
    static NSArray *cached;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        NSData *d = [NSData dataWithBytesNoCopy:(void *)kAbsintheRequestsJson length:strlen(kAbsintheRequestsJson) freeWhenDone:NO];
        id p = [NSJSONSerialization JSONObjectWithData:d options:0 error:nil];
        if ([p isKindOfClass:NSArray.class]) cached = p;
    });
    return cached;
}

static id nuwa_frozen_bag_value(id key, NSUInteger valueType) {
    if (valueType != 0 || !gBagValueClass || !gFrozenBagImp) return nil;
    NSArray *reqs = nuwa_absinthe_requests();
    if (!reqs) return nil;
    auto fn = (id (*)(id, SEL, id, id, NSUInteger))gFrozenBagImp;
    return fn(gBagValueClass, sel_registerName("frozenBagValueWithKey:value:valueType:"), key, reqs, valueType);
}

static BOOL nuwa_bag_missing(id r) {
    return !r || (gFailingBagValueClass && [r isKindOfClass:gFailingBagValueClass]);
}

static id nuwa_bag_array_for_key(id self, SEL _cmd, id key) {
    auto orig = (id (*)(id, SEL, id))gOrigBagArray;
    id r = orig(self, _cmd, key);
    if ([key isKindOfClass:NSString.class] && [key isEqualToString:@"absinthe-requests"] && nuwa_bag_missing(r)) {
        id frozen = nuwa_frozen_bag_value(key, 0);
        if (frozen) return frozen;
    }
    return r;
}

static id nuwa_bag_value_for_key(id self, SEL _cmd, id key, NSUInteger valueType) {
    auto orig = (id (*)(id, SEL, id, NSUInteger))gOrigBagValue;
    id r = orig(self, _cmd, key, valueType);
    if (valueType == 0 && [key isKindOfClass:NSString.class] && [key isEqualToString:@"absinthe-requests"] && nuwa_bag_missing(r)) {
        id frozen = nuwa_frozen_bag_value(key, valueType);
        if (frozen) return frozen;
    }
    return r;
}

static id nuwa_fp_device_type(id self, SEL _cmd) {
    (void)self;
    (void)_cmd;
    return nil;
}

// ============================================================================
// 4. Unicorn CoreADI Client + AppleAccount Absinthe-free endpoint + UA alignment
// ============================================================================
static IMP gOrigAaSerial, gOrigAaResponseInit, gOrigAaUrlRequest, gOrigAaSigner;
static BOOL gHookedAaSigner, gHookedAaSerial, gHookedAaResponse, gHookedAaUrlRequest;

static int64_t nuwa_mono_ms(void) {
    struct timespec ts = {0, 0};
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (int64_t)ts.tv_sec * 1000 + (int64_t)ts.tv_nsec / 1000000;
}

static NSString *nuwa_anisette_base_url(void) {
    NSString *urlStr = @"http://127.0.0.1:6969";
    char cfg[320] = {0};
    int cfd = open("/private/var/hakios_sapd/anisette_url.txt", O_RDONLY);
    if (cfd >= 0) {
        ssize_t cn = read(cfd, cfg, sizeof(cfg) - 1);
        close(cfd);
        if (cn > 0) {
            while (cn > 0 && (cfg[cn - 1] == '\n' || cfg[cn - 1] == '\r' || cfg[cn - 1] == ' ')) {
                cfg[cn - 1] = 0;
                cn--;
            }
            if (strncmp(cfg, "http://127.0.0.1:", 17) == 0) {
                urlStr = [NSString stringWithUTF8String:cfg];
            }
        }
    }
    while (urlStr.length > 1 && [urlStr hasSuffix:@"/"]) {
        urlStr = [urlStr substringToIndex:urlStr.length - 1];
    }
    if ([urlStr hasSuffix:@"/v1/headers"]) {
        urlStr = [urlStr substringToIndex:urlStr.length - 11];
    } else if ([urlStr hasSuffix:@"/anisette"]) {
        urlStr = [urlStr substringToIndex:urlStr.length - 9];
    }
    return urlStr;
}

/* Raw POSIX loopback GET (bypasses UI App ATS -1022) with fallback to NSURLSession for non-loopback URLs. */
static NSData *nuwa_http_get_sync(NSString *urlStr, int timeout_ms, long *statusOut) {
    if (statusOut) *statusOut = 0;
    NSURL *url = [NSURL URLWithString:urlStr];
    if (!url) return nil;
    if ([url.scheme isEqualToString:@"http"] &&
        ([url.host isEqualToString:@"127.0.0.1"] || [url.host isEqualToString:@"localhost"])) {
        int port = url.port ? url.port.intValue : 80;
        NSString *path = url.path.length ? url.path : @"/";
        if (url.query.length) path = [path stringByAppendingFormat:@"?%@", url.query];
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) return nil;
        int sec = timeout_ms < 1000 ? 1 : (timeout_ms + 999) / 1000;
        struct timeval tv = {sec, 0};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        struct sockaddr_in addr = {};
        addr.sin_family = AF_INET;
        addr.sin_port = htons((uint16_t)port);
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
            close(fd);
            return nil;
        }
        char hdr[512];
        int hl = snprintf(hdr, sizeof(hdr),
                          "GET %s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nUser-Agent: RedwoodAnisette/1.0\r\nAccept: application/json\r\nConnection: close\r\n\r\n",
                          path.UTF8String ?: "/", port);
        if (hl > 0) (void)send(fd, hdr, (size_t)hl, 0);
        NSMutableData *resp = [NSMutableData data];
        char buf[2048];
        ssize_t n;
        while ((n = recv(fd, buf, sizeof(buf), 0)) > 0) {
            [resp appendBytes:buf length:(NSUInteger)n];
        }
        close(fd);
        NSData *sep = [@"\r\n\r\n" dataUsingEncoding:NSUTF8StringEncoding];
        NSRange r = [resp rangeOfData:sep options:0 range:NSMakeRange(0, resp.length)];
        if (r.location == NSNotFound) return nil;
        NSString *head = [[NSString alloc] initWithBytes:resp.bytes length:r.location encoding:NSUTF8StringEncoding];
        long code = 0;
        if (head.length >= 12) {
            NSArray<NSString *> *parts = [[head componentsSeparatedByString:@"\r\n"].firstObject componentsSeparatedByString:@" "];
            if (parts.count >= 2) code = parts[1].integerValue;
        }
        if (statusOut) *statusOut = code;
        NSData *body = [resp subdataWithRange:NSMakeRange(NSMaxRange(r), resp.length - NSMaxRange(r))];
        if (head && [head.lowercaseString containsString:@"transfer-encoding: chunked"]) {
            NSMutableData *dec = [NSMutableData data];
            const uint8_t *p = (const uint8_t *)body.bytes;
            size_t left = body.length, off = 0;
            while (off < left) {
                const uint8_t *nl = (const uint8_t *)memchr(p + off, '\n', left - off);
                if (!nl) break;
                size_t ll = (size_t)(nl - (p + off));
                char sz[32] = {};
                memcpy(sz, p + off, MIN(ll, sizeof(sz) - 1));
                unsigned long clen = strtoul(sz, NULL, 16);
                off = (size_t)(nl - p) + 1;
                if (clen == 0 || clen > left - off) break;
                [dec appendBytes:p + off length:clen];
                off += clen;
                if (off + 2 <= left && p[off] == '\r' && p[off + 1] == '\n') off += 2;
            }
            body = dec;
        }
        return (code == 200 && body.length > 0) ? body : nil;
    }
    NSTimeInterval reqTimeout = timeout_ms < 600 ? 0.6 : (double)timeout_ms / 1000.0;
    NSURLSessionConfiguration *sconf = [NSURLSessionConfiguration ephemeralSessionConfiguration];
    sconf.timeoutIntervalForRequest = reqTimeout;
    sconf.timeoutIntervalForResource = reqTimeout + 1.0;
    sconf.requestCachePolicy = NSURLRequestReloadIgnoringLocalCacheData;
    sconf.URLCache = nil;
    sconf.waitsForConnectivity = NO;
    NSURLSession *sess = [NSURLSession sessionWithConfiguration:sconf];
    NSMutableURLRequest *req = [NSMutableURLRequest requestWithURL:url];
    req.HTTPMethod = @"GET";
    req.timeoutInterval = reqTimeout;
    [req setValue:@"RedwoodAnisette/1.0" forHTTPHeaderField:@"User-Agent"];
    [req setValue:@"application/json" forHTTPHeaderField:@"Accept"];
    __block NSData *respData = nil;
    __block long httpCode = 0;
    __block NSInteger errCode = 0;
    dispatch_semaphore_t sem = dispatch_semaphore_create(0);
    NSURLSessionDataTask *task = [sess dataTaskWithRequest:req
        completionHandler:^(NSData *data, NSURLResponse *resp, NSError *err) {
            if ([resp isKindOfClass:NSHTTPURLResponse.class]) {
                httpCode = [(NSHTTPURLResponse *)resp statusCode];
            }
            if (err) errCode = err.code;
            if (data.length > 0) respData = [data copy];
            dispatch_semaphore_signal(sem);
        }];
    if (!task) {
        [sess invalidateAndCancel];
        return nil;
    }
    [task resume];
    long waited = dispatch_semaphore_wait(sem,
        dispatch_time(DISPATCH_TIME_NOW, (int64_t)(timeout_ms + 400) * NSEC_PER_MSEC));
    [sess invalidateAndCancel];
    if (waited != 0) {
        nuwa_logf("ani get timeout url=%s", urlStr.UTF8String ?: "?");
        return nil;
    }
    if (statusOut) *statusOut = httpCode;
    if (httpCode != 200) {
        nuwa_logf("ani get fail st=%ld ec=%ld url=%s", httpCode, (long)errCode, urlStr.UTF8String ?: "?");
        return nil;
    }
    return respData;
}

static os_unfair_lock gAniBackoffLock = OS_UNFAIR_LOCK_INIT;
static int64_t gAniBackoffUntilMs = 0;
static int64_t gAniBackoffStepMs = 2000;

static os_unfair_lock gGsaCacheLock = OS_UNFAIR_LOCK_INIT;
static int64_t gGsaCacheTsMs = 0;
static NSString *gGsaCachedCi = nil;
static NSString *gGsaCachedDid = nil;
static NSString *gGsaCachedLu = nil;

static void nuwa_gsa_cache_invalidate(void) {
    os_unfair_lock_lock(&gGsaCacheLock);
    gGsaCacheTsMs = 0;
    gGsaCachedCi = nil;
    gGsaCachedDid = nil;
    gGsaCachedLu = nil;
    os_unfair_lock_unlock(&gGsaCacheLock);
}

static void nuwa_gsa_cache_store(NSDictionary *dict) {
    if (!dict) return;
    NSString *ci = dict[@"X-Redwood-GSA-Client-Info"];
    if (![ci isKindOfClass:NSString.class] || ci.length == 0) ci = dict[@"X-MMe-Client-Info"];
    NSString *did = dict[@"X-Redwood-GSA-Device-Id"];
    if (![did isKindOfClass:NSString.class] || did.length == 0) did = dict[@"X-Mme-Device-Id"];
    NSString *lu = dict[@"X-Apple-I-MD-LU"];
    if (![ci isKindOfClass:NSString.class] || ci.length == 0 ||
        ![did isKindOfClass:NSString.class] || did.length == 0) {
        return;
    }
    os_unfair_lock_lock(&gGsaCacheLock);
    gGsaCachedCi = [ci copy];
    gGsaCachedDid = [did copy];
    gGsaCachedLu = ([lu isKindOfClass:NSString.class] && lu.length > 0) ? [lu copy] : nil;
    gGsaCacheTsMs = nuwa_mono_ms();
    os_unfair_lock_unlock(&gGsaCacheLock);
}

static NSDictionary *nuwa_fetch_unicorn_anisette_once(int timeout_ms) {
    int64_t now = nuwa_mono_ms();
    os_unfair_lock_lock(&gAniBackoffLock);
    bool backedOff = (gAniBackoffUntilMs > 0 && now < gAniBackoffUntilMs);
    os_unfair_lock_unlock(&gAniBackoffLock);
    if (backedOff) return nil;

    NSString *urlStr = [nuwa_anisette_base_url() stringByAppendingString:@"/v1/headers"];
    long httpCode = 0;
    NSData *respData = nil;
    for (int attempt = 0; attempt < 2; ++attempt) {
        httpCode = 0;
        respData = nuwa_http_get_sync(urlStr, timeout_ms, &httpCode);
        if (httpCode != 0 || attempt >= 1) break;
        usleep(150000);
    }
    if (httpCode == 0 || httpCode == 503) {
        os_unfair_lock_lock(&gAniBackoffLock);
        gAniBackoffUntilMs = nuwa_mono_ms() + gAniBackoffStepMs;
        if (gAniBackoffStepMs < 16000) gAniBackoffStepMs *= 2;
        if (gAniBackoffStepMs > 16000) gAniBackoffStepMs = 16000;
        os_unfair_lock_unlock(&gAniBackoffLock);
        return nil;
    }
    os_unfair_lock_lock(&gAniBackoffLock);
    gAniBackoffUntilMs = 0;
    gAniBackoffStepMs = 2000;
    os_unfair_lock_unlock(&gAniBackoffLock);

    if (httpCode != 200 || respData.length == 0) {
        nuwa_diag_write_line("ani_fail st=%ld len=%lu", httpCode, (unsigned long)respData.length);
        return nil;
    }
    id obj = [NSJSONSerialization JSONObjectWithData:respData options:0 error:nil];
    if ([obj isKindOfClass:NSDictionary.class]) {
        NSDictionary *dict = (NSDictionary *)obj;
        id otp = dict[@"X-Apple-I-MD"];
        id mid = dict[@"X-Apple-I-MD-M"];
        BOOL hasAdi = [otp isKindOfClass:NSString.class] && [(NSString *)otp length] > 0 &&
                      [mid isKindOfClass:NSString.class] && [(NSString *)mid length] > 0;
        if (hasAdi || [dict[@"ok"] boolValue]) {
            nuwa_gsa_cache_store(dict);
            static uint32_t gAniOkLogs = 0;
            if (__atomic_fetch_add(&gAniOkLogs, 1u, __ATOMIC_RELAXED) < 8u) {
                NSString *ri = [dict[@"X-Apple-I-MD-RINFO"] isKindOfClass:NSString.class] ? dict[@"X-Apple-I-MD-RINFO"] : @"";
                NSString *ci = [dict[@"X-Redwood-GSA-Client-Info"] isKindOfClass:NSString.class] ? dict[@"X-Redwood-GSA-Client-Info"] : @"";
                NSString *did = [dict[@"X-Redwood-GSA-Device-Id"] isKindOfClass:NSString.class] ? dict[@"X-Redwood-GSA-Device-Id"] : @"";
                nuwa_diag_write_line("ani_ok rinfo=%s ci=%lu did=%lu",
                                     ri.UTF8String ?: "", (unsigned long)ci.length, (unsigned long)did.length);
            }
            return dict;
        }
    }
    nuwa_diag_write_line("ani headers parse fail len=%lu", (unsigned long)respData.length);
    return nil;
}

static __thread int t_nuwa_ani_fetch = 0;

/* Fresh ADI on every call: the OTP in the response is time-based, do not cache it. */
static NSDictionary *nuwa_fetch_unicorn_anisette(void) {
    if (t_nuwa_ani_fetch > 0) return nil;
    t_nuwa_ani_fetch++;
    NSDictionary *dict = nuwa_fetch_unicorn_anisette_once(18000);
    t_nuwa_ani_fetch--;
    return dict;
}

static BOOL nuwa_get_cached_gsa_identity(NSString *__autoreleasing *ciOut,
                                         NSString *__autoreleasing *didOut,
                                         NSString *__autoreleasing *luOut) {
    int64_t now = nuwa_mono_ms();
    os_unfair_lock_lock(&gGsaCacheLock);
    bool fresh = (gGsaCacheTsMs > 0 && now >= gGsaCacheTsMs && (now - gGsaCacheTsMs) < 60000 &&
                  gGsaCachedCi.length > 0 && gGsaCachedDid.length > 0);
    if (fresh) {
        if (ciOut) *ciOut = gGsaCachedCi;
        if (didOut) *didOut = gGsaCachedDid;
        if (luOut) *luOut = gGsaCachedLu;
    }
    os_unfair_lock_unlock(&gGsaCacheLock);
    if (fresh) return YES;

    NSDictionary *ani = nuwa_fetch_unicorn_anisette();
    if (!ani) return NO;
    os_unfair_lock_lock(&gGsaCacheLock);
    bool ok = (gGsaCachedCi.length > 0 && gGsaCachedDid.length > 0);
    if (ok) {
        if (ciOut) *ciOut = gGsaCachedCi;
        if (didOut) *didOut = gGsaCachedDid;
        if (luOut) *luOut = gGsaCachedLu;
    }
    os_unfair_lock_unlock(&gGsaCacheLock);
    return ok;
}

static os_unfair_lock gAniReprovLock = OS_UNFAIR_LOCK_INIT;
static int64_t gAniReprovLastMs = 0;
static int64_t gAniReprovCooldownMs = 5000;
static bool gAniReprovInFlight = false;
static uint32_t gAniReprovCount = 0;
static int64_t gAniReprovWindowStartMs = 0;

static BOOL nuwa_trigger_anisette_reprovision(const char *reason) {
    int64_t now = nuwa_mono_ms();
    BOOL doIt = NO;
    os_unfair_lock_lock(&gAniReprovLock);
    if (gAniReprovWindowStartMs == 0 || now - gAniReprovWindowStartMs >= 60000) {
        gAniReprovWindowStartMs = now;
        gAniReprovCount = 0;
        gAniReprovCooldownMs = 5000;
    }
    if (!gAniReprovInFlight &&
        gAniReprovCount < 3u &&
        (gAniReprovLastMs == 0 || now - gAniReprovLastMs >= gAniReprovCooldownMs)) {
        gAniReprovInFlight = true;
        gAniReprovLastMs = now;
        ++gAniReprovCount;
        doIt = YES;
    }
    os_unfair_lock_unlock(&gAniReprovLock);
    if (!doIt) {
        nuwa_diag_write_line("ani reprovision %s suppressed (cnt=%u cd=%lldms)",
                             reason ?: "?", gAniReprovCount, (long long)gAniReprovCooldownMs);
        return NO;
    }
    NSString *urlStr = [nuwa_anisette_base_url() stringByAppendingString:@"/reprovision"];
    long st = 0;
    NSData *d = nuwa_http_get_sync(urlStr, 18000, &st);
    BOOL ok = (st == 200 && d.length > 0);
    os_unfair_lock_lock(&gAniReprovLock);
    gAniReprovInFlight = false;
    if (ok) {
        gAniReprovCooldownMs = 5000;
    } else if (gAniReprovCooldownMs < 30000) {
        gAniReprovCooldownMs *= 3;
        if (gAniReprovCooldownMs > 30000) gAniReprovCooldownMs = 30000;
    }
    os_unfair_lock_unlock(&gAniReprovLock);
    nuwa_gsa_cache_invalidate();
    nuwa_diag_write_line("ani reprovision %s st=%ld ok=%d cnt=%u",
                         reason ?: "?", st, ok ? 1 : 0, gAniReprovCount);
    return ok;
}

static NSError *nuwa_ani_reprov_rate_limit_error(const char *tag) {
    return [NSError errorWithDomain:@"org.unixnu.nuwa.appleid"
                               code:433
                           userInfo:@{ NSLocalizedDescriptionKey:
                               [NSString stringWithFormat:@"anisette reprovision suppressed (%s)", tag ?: "?"] }];
}
static id nuwa_aa_align_req_obj(id reqObj, const char *tag);

static NSURLRequest *nuwa_aa_url_request(id self, SEL _cmd) {
    auto orig = (NSURLRequest *(*)(id, SEL))gOrigAaUrlRequest;
    NSURLRequest *req = orig(self, _cmd);
    if (!req || !req.URL) return req;
    if (nuwa_proc_is_auth_client() && nuwa_url_is_icloud_host_str(req.URL.host)) {
        return nuwa_aa_align_req_obj(req, "AAReqAlign");
    }
    return req;
}

static os_unfair_lock gNacConfLock = OS_UNFAIR_LOCK_INIT;
static int64_t gNacConfTsMs = 0;
static struct NuwaNacConf gNacConfCached = {};

static os_unfair_lock gNacBackoffLock = OS_UNFAIR_LOCK_INIT;
static int64_t gNacBackoffUntilMs = 0;
static int64_t gNacBackoffStepMs = 2000;

static bool nuwa_read_nac_conf(struct NuwaNacConf *out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    int64_t now = nuwa_mono_ms();
    os_unfair_lock_lock(&gNacConfLock);
    bool fresh = (gNacConfTsMs > 0 && now >= gNacConfTsMs && (now - gNacConfTsMs) < 5000);
    if (fresh) *out = gNacConfCached;
    os_unfair_lock_unlock(&gNacConfLock);
    if (fresh) return out->enabled;

    struct NuwaNacConf parsed = {};
    int fd = open("/private/var/hakios_sapd/nac_signer.conf",
                  O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd >= 0) {
        struct stat st = {};
        if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) &&
            nuwa_nac_mode_allowed((unsigned)st.st_mode) && st.st_size > 0 && st.st_size <= 512) {
            char raw[513] = {};
            ssize_t n = read(fd, raw, 512);
            if (n > 0) {
                raw[n] = '\0';
                (void)nuwa_nac_parse_conf(raw, &parsed);
            }
        }
        close(fd);
    }
    os_unfair_lock_lock(&gNacConfLock);
    gNacConfCached = parsed;
    gNacConfTsMs = now;
    os_unfair_lock_unlock(&gNacConfLock);
    *out = parsed;
    return out->enabled;
}

static bool nuwa_poll_fd(int fd, short events, int64_t deadlineMs) {
    for (;;) {
        int64_t rem = deadlineMs - nuwa_mono_ms();
        if (rem <= 0) return false;
        struct pollfd pfd = { fd, events, 0 };
        int rc = poll(&pfd, 1, (int)(rem > 10000 ? 10000 : rem));
        if (rc > 0) return true;
        if (rc == 0) return false;
        if (errno != EINTR) return false;
    }
}

static bool nuwa_send_all(int fd, const uint8_t *buf, size_t len, int64_t deadlineMs, int *errOut) {
    size_t sent = 0;
    while (sent < len) {
        if (!nuwa_poll_fd(fd, POLLOUT, deadlineMs)) {
            if (errOut) *errOut = ETIMEDOUT;
            return false;
        }
        ssize_t n = send(fd, buf + sent, len - sent, MSG_NOSIGNAL);
        if (n > 0) {
            sent += (size_t)n;
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) continue;
        if (errOut) *errOut = (n < 0) ? errno : EPIPE;
        return false;
    }
    return true;
}

static NSData *nuwa_relay_absinthe_sign(NSData *payload) {
    if (!payload || payload.length == 0 || payload.length > 1048576u) return nil;
    struct NuwaNacConf conf = {};
    if (!nuwa_read_nac_conf(&conf)) return nil;

    int64_t now = nuwa_mono_ms();
    os_unfair_lock_lock(&gNacBackoffLock);
    bool backedOff = (gNacBackoffUntilMs > 0 && now < gNacBackoffUntilMs);
    os_unfair_lock_unlock(&gNacBackoffLock);
    if (backedOff) return nil;

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        nuwa_diag_write_line("nac_relay http=0 in=%lu out=0 err=%d", (unsigned long)payload.length, errno);
        return nil;
    }
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) (void)fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    (void)fcntl(fd, F_SETFD, FD_CLOEXEC);

    struct sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(conf.port);
    if (inet_pton(AF_INET, conf.ip, &addr.sin_addr) != 1) {
        close(fd);
        return nil;
    }
    int connErr = 0;
    int64_t connDeadline = nuwa_mono_ms() + 8000;
    int crc = connect(fd, (struct sockaddr *)&addr, sizeof(addr));
    if (crc < 0 && errno != EINPROGRESS) {
        connErr = errno;
    } else if (crc < 0) {
        if (!nuwa_poll_fd(fd, POLLOUT, connDeadline)) {
            connErr = ETIMEDOUT;
        } else {
            socklen_t sl = sizeof(connErr);
            if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &connErr, &sl) != 0) connErr = errno;
        }
    }
    if (connErr != 0) {
        close(fd);
        os_unfair_lock_lock(&gNacBackoffLock);
        gNacBackoffUntilMs = nuwa_mono_ms() + gNacBackoffStepMs;
        if (gNacBackoffStepMs < 15000) gNacBackoffStepMs *= 2;
        if (gNacBackoffStepMs > 15000) gNacBackoffStepMs = 15000;
        os_unfair_lock_unlock(&gNacBackoffLock);
        nuwa_diag_write_line("nac_relay http=0 in=%lu out=0 err=%d", (unsigned long)payload.length, connErr);
        return nil;
    }

    char hdr[512];
    int hl = snprintf(hdr, sizeof(hdr),
                      "POST /nac HTTP/1.1\r\n"
                      "Host: %s:%u\r\n"
                      "X-Nac-Nonce: %s\r\n"
                      "Content-Type: application/octet-stream\r\n"
                      "Content-Length: %lu\r\n"
                      "Connection: close\r\n\r\n",
                      conf.ip, (unsigned)conf.port, conf.nonce,
                      (unsigned long)payload.length);
    int64_t ioDeadline = nuwa_mono_ms() + 50000;
    int ioErr = 0;
    bool sentOk = (hl > 0 && hl < (int)sizeof(hdr)) &&
                  nuwa_send_all(fd, (const uint8_t *)hdr, (size_t)hl, ioDeadline, &ioErr) &&
                  nuwa_send_all(fd, (const uint8_t *)payload.bytes, payload.length, ioDeadline, &ioErr);
    if (!sentOk) {
        close(fd);
        os_unfair_lock_lock(&gNacBackoffLock);
        gNacBackoffUntilMs = nuwa_mono_ms() + gNacBackoffStepMs;
        if (gNacBackoffStepMs < 15000) gNacBackoffStepMs *= 2;
        if (gNacBackoffStepMs > 15000) gNacBackoffStepMs = 15000;
        os_unfair_lock_unlock(&gNacBackoffLock);
        nuwa_diag_write_line("nac_relay http=0 in=%lu out=0 err=%d", (unsigned long)payload.length, ioErr);
        return nil;
    }

    NSMutableData *resp = [NSMutableData data];
    uint8_t buf[2048];
    const size_t maxResp = 65536u;
    long contentLen = -1;
    NSUInteger hdrEnd = NSNotFound;
    for (;;) {
        if (!nuwa_poll_fd(fd, POLLIN, ioDeadline)) {
            if (resp.length == 0) ioErr = ETIMEDOUT;
            break;
        }
        ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n > 0) {
            if (resp.length + (size_t)n > maxResp) {
                ioErr = EMSGSIZE;
                break;
            }
            [resp appendBytes:buf length:(NSUInteger)n];
            if (hdrEnd == NSNotFound) {
                NSData *sep = [@"\r\n\r\n" dataUsingEncoding:NSASCIIStringEncoding];
                NSRange r = [resp rangeOfData:sep options:0 range:NSMakeRange(0, resp.length)];
                if (r.location != NSNotFound) {
                    hdrEnd = NSMaxRange(r);
                    NSString *hdrStr = [[NSString alloc] initWithBytes:resp.bytes length:r.location encoding:NSASCIIStringEncoding];
                    if (hdrStr) {
                        for (NSString *hline in [hdrStr componentsSeparatedByString:@"\r\n"]) {
                            if ([hline.lowercaseString hasPrefix:@"content-length:"]) {
                                NSString *v = [[hline substringFromIndex:15] stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
                                contentLen = strtol(v.UTF8String ?: "", NULL, 10);
                                break;
                            }
                        }
                    }
                }
            }
            if (hdrEnd != NSNotFound && contentLen >= 0 && resp.length >= hdrEnd + (NSUInteger)contentLen) {
                break;
            }
            continue;
        }
        if (n == 0) break;
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) continue;
        ioErr = errno;
        break;
    }
    close(fd);

    long httpCode = 0;
    NSData *sig = nil;
    if (hdrEnd != NSNotFound) {
        NSString *statusLine = [[NSString alloc] initWithBytes:resp.bytes length:MIN((NSUInteger)32, hdrEnd) encoding:NSASCIIStringEncoding];
        if (statusLine) {
            const char *sp = strchr(statusLine.UTF8String ?: "", ' ');
            if (sp) httpCode = strtol(sp + 1, NULL, 10);
        }
        if (httpCode == 200) {
            NSUInteger avail = resp.length - hdrEnd;
            NSUInteger bodyLen = (contentLen >= 0 && (NSUInteger)contentLen <= avail) ? (NSUInteger)contentLen : avail;
            if (bodyLen >= 1 && bodyLen <= 32768) {
                sig = [resp subdataWithRange:NSMakeRange(hdrEnd, bodyLen)];
            }
        }
    }
    if (sig.length > 0) {
        os_unfair_lock_lock(&gNacBackoffLock);
        gNacBackoffUntilMs = 0;
        gNacBackoffStepMs = 2000;
        os_unfair_lock_unlock(&gNacBackoffLock);
    } else {
        os_unfair_lock_lock(&gNacBackoffLock);
        gNacBackoffUntilMs = nuwa_mono_ms() + gNacBackoffStepMs;
        if (gNacBackoffStepMs < 15000) gNacBackoffStepMs *= 2;
        if (gNacBackoffStepMs > 15000) gNacBackoffStepMs = 15000;
        os_unfair_lock_unlock(&gNacBackoffLock);
    }
    nuwa_diag_write_line("nac_relay http=%ld in=%lu out=%lu err=%d",
                         httpCode, (unsigned long)payload.length, (unsigned long)sig.length, ioErr);
    return sig;
}

static void nuwa_aa_signer_sig_for_data(id self, SEL _cmd, NSData *data, void (^completion)(NSData *sig, NSError *err)) {
    struct NuwaNacConf conf = {};
    if (!nuwa_read_nac_conf(&conf)) {
        if (gOrigAaSigner) {
            ((void (*)(id, SEL, NSData *, void (^)(NSData *, NSError *)))gOrigAaSigner)(self, _cmd, data, completion);
        } else if (completion) {
            completion(nil, nil);
        }
        return;
    }
    NSData *copy = [data copy];
    void (^cb)(NSData *, NSError *) = completion ? [completion copy] : nil;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSData *sig = nuwa_relay_absinthe_sign(copy);
        if (sig.length > 0) {
            nuwa_diag_write_line("AAAbsintheSigner relay ok in=%lu out=%lu",
                                 (unsigned long)copy.length, (unsigned long)sig.length);
            if (cb) cb(sig, nil);
            return;
        }
        nuwa_diag_write_line("AAAbsintheSigner relay fallback in=%lu", (unsigned long)copy.length);
        if (gOrigAaSigner) {
            ((void (*)(id, SEL, NSData *, void (^)(NSData *, NSError *)))gOrigAaSigner)(self, _cmd, copy, cb);
        } else if (cb) {
            cb(nil, nil);
        }
    });
}

static id nuwa_aa_serial_number(id self, SEL _cmd) {
    auto orig = (id (*)(id, SEL))gOrigAaSerial;
    id s = orig(self, _cmd);
    if ([s isKindOfClass:NSString.class] && [(NSString *)s length] > 0) return s;
    return @"C02FX24A4460";
}

static void nuwa_diag_extract_numeric(NSDictionary *dict, long *ecOut, long *stOut, long *ftOut, long *mcOut) {
    if (![dict isKindOfClass:NSDictionary.class]) return;
    id ec = dict[@"ec"];
    id st = dict[@"status"];
    id ft = dict[@"failureType"];
    id mc = dict[@"messageCode"];
    if ([ec respondsToSelector:@selector(integerValue)]) *ecOut = (long)[ec integerValue];
    if ([st respondsToSelector:@selector(integerValue)]) *stOut = (long)[st integerValue];
    if ([ft respondsToSelector:@selector(integerValue)]) *ftOut = (long)[ft integerValue];
    if ([mc respondsToSelector:@selector(integerValue)]) *mcOut = (long)[mc integerValue];
}

static id nuwa_aa_response_init(id self, SEL _cmd, NSHTTPURLResponse *httpResp, NSData *data, BOOL isPlist) {
    auto orig = (id (*)(id, SEL, NSHTTPURLResponse *, NSData *, BOOL))gOrigAaResponseInit;
    id r = orig(self, _cmd, httpResp, data, isPlist);
    if (httpResp) {
        char host[64] = {}, path[96] = {};
        nuwa_format_host_path(httpResp.URL, host, sizeof(host), path, sizeof(path));
        long code = (long)httpResp.statusCode;
        NSString *reason = httpResp.allHeaderFields[@"x-apple-reason-code"]
            ?: httpResp.allHeaderFields[@"X-Apple-Reason-Code"] ?: @"";
        long ec = -9999, st = -9999, ft = -9999, mc = -9999;
        if (data.length > 0 && data.length < 32768) {
            id parsed = nil;
            if (isPlist) {
                parsed = [NSPropertyListSerialization propertyListWithData:data options:0 format:nil error:nil];
            } else {
                parsed = [NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
                if (!parsed) {
                    parsed = [NSPropertyListSerialization propertyListWithData:data options:0 format:nil error:nil];
                }
            }
            if ([parsed isKindOfClass:NSDictionary.class]) {
                nuwa_diag_extract_numeric((NSDictionary *)parsed, &ec, &st, &ft, &mc);
                if (st == -9999) {
                    id inner = ((NSDictionary *)parsed)[@"Status"];
                    if ([inner isKindOfClass:NSDictionary.class]) {
                        nuwa_diag_extract_numeric((NSDictionary *)inner, &ec, &st, &ft, &mc);
                    }
                }
            }
        }
        nuwa_diag_write_line("AAResp http=%ld host=%s path=%s rsn=%s ec=%ld st=%ld ft=%ld mc=%ld len=%lu",
                             code, host, path, reason.UTF8String ?: "", ec, st, ft, mc, (unsigned long)data.length);
    }
    return r;
}

static IMP gOrigAaResponseInitMedia, gOrigAaLoginAcctParse;
static BOOL gHookedAaResponseMedia, gHookedAaLoginAcctParse;

static id nuwa_aa_response_init_media(id self, SEL _cmd, NSHTTPURLResponse *httpResp, NSData *data, NSString *mediaType) {
    auto orig = (id (*)(id, SEL, NSHTTPURLResponse *, NSData *, NSString *))gOrigAaResponseInitMedia;
    id r = orig(self, _cmd, httpResp, data, mediaType);
    if (httpResp) {
        char host[64] = {}, path[96] = {};
        nuwa_format_host_path(httpResp.URL, host, sizeof(host), path, sizeof(path));
        long code = (long)httpResp.statusCode;
        NSString *reason = httpResp.allHeaderFields[@"x-apple-reason-code"]
            ?: httpResp.allHeaderFields[@"X-Apple-Reason-Code"] ?: @"";
        long ec = -9999, st = -9999, ft = -9999, mc = -9999;
        if (data.length > 0 && data.length < 32768) {
            id parsed = [NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
            if (!parsed) parsed = [NSPropertyListSerialization propertyListWithData:data options:0 format:nil error:nil];
            if ([parsed isKindOfClass:NSDictionary.class]) {
                nuwa_diag_extract_numeric((NSDictionary *)parsed, &ec, &st, &ft, &mc);
            }
        }
        nuwa_diag_write_line("AARespM http=%ld host=%s path=%s rsn=%s ec=%ld st=%ld ft=%ld mc=%ld len=%lu",
                             code, host, path, reason.UTF8String ?: "", ec, st, ft, mc, (unsigned long)data.length);
    }
    return r;
}

static void nuwa_aa_login_acct_parse(id self, SEL _cmd, NSInteger httpStatus, id responseBody) {
    if (gOrigAaLoginAcctParse) {
        ((void (*)(id, SEL, NSInteger, id))gOrigAaLoginAcctParse)(self, _cmd, httpStatus, responseBody);
    }
    long ec = -9999, st = -9999, ft = -9999, mc = -9999;
    long mmSt = -9999;
    if ([responseBody isKindOfClass:NSDictionary.class]) {
        NSDictionary *rb = (NSDictionary *)responseBody;
        nuwa_diag_extract_numeric(rb, &ec, &st, &ft, &mc);
        id dels = rb[@"delegates"];
        if ([dels isKindOfClass:NSDictionary.class]) {
            id mm = ((NSDictionary *)dels)[@"com.apple.mobileme"];
            if ([mm isKindOfClass:NSDictionary.class] && [((NSDictionary *)mm)[@"status"] respondsToSelector:@selector(integerValue)]) {
                mmSt = (long)[((NSDictionary *)mm)[@"status"] integerValue];
            }
        }
    }
    struct NuwaNacConf conf = {};
    (void)nuwa_read_nac_conf(&conf);
    nuwa_diag_write_line("AALoginAcctResp http=%ld ec=%ld st=%ld ft=%ld mc=%ld mm_st=%ld nac=%d",
                         (long)httpStatus, ec, st, ft, mc, mmSt, conf.enabled ? 1 : 0);
}

// ============================================================================
// System-wide AuthKit Anisette (AKAnisetteProvisioningController + AKAppleIDSession)
// ============================================================================
static IMP gOrigAkAniErr, gOrigAkAniComp, gOrigAkAniReqErr, gOrigAkAniReqComp;
static IMP gOrigAkFetchErr, gOrigAkFetchComp, gOrigAkPrivFetchErr, gOrigAkPrivFetchComp;
static IMP gOrigNsDataTask, gOrigNsDataTaskComp, gOrigAaDevProvAdd;
static BOOL gHookedAkAniErr, gHookedAkAniComp, gHookedAkAniReqErr, gHookedAkAniReqComp;
static BOOL gHookedAkFetchErr, gHookedAkFetchComp, gHookedAkPrivFetchErr, gHookedAkPrivFetchComp;
static BOOL gHookedNsDataTask, gHookedNsDataTaskComp, gHookedAaDevProvAdd;

static NSURLRequest *nuwa_apply_wire_headers(NSURLRequest *req) {
    if (!req || !req.URL) return req;
    NSString *urlStr = req.URL.absoluteString ?: @"";
    BOOL isTarget = [urlStr containsString:@"/setup/signin/v2/login"] ||
                    [urlStr containsString:@"/setup/prefpane/"] ||
                    [urlStr containsString:@"/setup/iosbuddy/"] ||
                    [urlStr containsString:@"/setup/authenticate"] ||
                    [urlStr containsString:@"absinthe"];
    if (!isTarget) return req;
    NSDictionary *hdrs = req.allHTTPHeaderFields ?: @{};
    NSArray *ks = [hdrs.allKeys sortedArrayUsingSelector:@selector(compare:)];
    NSString *sig = hdrs[@"X-Apple-ActionSignature"];
    os_log(gLog, "NuwaAppleID: WireReq(native-abs) method=%{public}@ bodyLen=%lu sigLen=%lu url=%{public}@ hdrs=%{public}@",
           req.HTTPMethod ?: @"GET", (unsigned long)req.HTTPBody.length, (unsigned long)sig.length,
           urlStr, [ks componentsJoinedByString:@","]);
    return req;
}

static void nuwa_strip_baa_keys(NSMutableDictionary *dict);
static void nuwa_strip_headers_from_mreq(NSMutableURLRequest *mreq);
static void nuwa_set_ci_dict_value(NSMutableDictionary *dict, NSString *canonicalKey, id value);
static id nuwa_get_ci_dict_value(NSDictionary *dict, NSString *key);
static void nuwa_patch_gsa_header_dict(NSMutableDictionary *m, NSDictionary *ani, BOOL isGsa, BOOL isIcloudSetup);
static void nuwa_apply_cached_identity_to_mreq(NSMutableURLRequest *mreq, NSDictionary *ani, const char *tag);
static BOOL nuwa_align_gsa_plist_body(NSMutableURLRequest *mreq, NSDictionary *ani, int *outHasCpd);

static __thread int t_nuwa_ns_task = 0;

static NSURLRequest *nuwa_align_ns_task_req(NSURLRequest *req) {
    if (!req || !req.URL) return req;
    NSURL *u = req.URL;
    NSString *host = u.host ?: @"";
    if ([host isEqualToString:@"127.0.0.1"] || [host isEqualToString:@"localhost"]) return req;
    if ([host isEqualToString:@"auth.itunes.apple.com"] && [u.path isEqualToString:@"/auth/v1/native"]) {
        NSURLComponents *comps = [NSURLComponents componentsWithURL:u resolvingAgainstBaseURL:NO];
        if (comps) {
            comps.path = @"/auth/v1/native/fast";
            NSMutableURLRequest *mreq = [req mutableCopy];
            mreq.URL = comps.URL;
            req = mreq;
        }
    }
    req = nuwa_apply_wire_headers(req);
    BOOL isGsa = nuwa_url_is_gsa_str(host, u.absoluteString);
    BOOL isIcloud = nuwa_url_is_icloud_host_str(host);
    if (nuwa_proc_is_auth_client() && (isGsa || isIcloud)) {
        NSMutableURLRequest *mreq = [req mutableCopy];
        NSMutableDictionary *m = mreq.allHTTPHeaderFields ? [mreq.allHTTPHeaderFields mutableCopy] : [NSMutableDictionary dictionary];
        int hadBaa = 0, hadHw = 0;
        for (id k in [m.allKeys copy]) {
            if (![k isKindOfClass:NSString.class]) continue;
            NSString *lk = [(NSString *)k lowercaseString];
            if ([lk hasPrefix:@"x-apple-baa"] || [lk isEqualToString:@"x-apple-i-device-type"] || [lk isEqualToString:@"x-mme-nas-e"]) {
                hadBaa = 1;
            } else if ([lk isEqualToString:@"x-apple-i-srl-no"] || [lk isEqualToString:@"x-apple-i-mlb"] || [lk isEqualToString:@"x-apple-i-rom"]) {
                hadHw = 1;
            }
        }
        nuwa_strip_baa_keys(m);
        int hasMd = (nuwa_get_ci_dict_value(m, @"X-Apple-I-MD") != nil &&
                     nuwa_get_ci_dict_value(m, @"X-Apple-I-MD-M") != nil) ? 1 : 0;
        BOOL needAni = (isGsa && (hasMd != 0 || mreq.HTTPBody.length > 0)) || (!isGsa && !hasMd);
        NSDictionary *ani = needAni ? nuwa_fetch_unicorn_anisette() : nil;
        if (ani) {
            nuwa_patch_gsa_header_dict(m, ani, isGsa, isIcloud);
        }
        nuwa_strip_headers_from_mreq(mreq);
        mreq.allHTTPHeaderFields = m;
        int hasCpd = 0;
        if (isGsa && mreq.HTTPBody.length > 0 && mreq.HTTPBody.length < 131072) {
            (void)nuwa_align_gsa_plist_body(mreq, ani, &hasCpd);
        }
        nuwa_apply_cached_identity_to_mreq(mreq, ani, "NSTaskAlign");
        nuwa_strip_headers_from_mreq(mreq);
        char dh[64] = {}, dp[96] = {};
        nuwa_format_host_path(mreq.URL, dh, sizeof(dh), dp, sizeof(dp));
        nuwa_diag_write_line("NSTaskWire host=%s path=%s md=%d baa=%d hw=%d cpd=%d blen=%lu",
                             dh, dp, hasMd, hadBaa, hadHw, hasCpd, (unsigned long)mreq.HTTPBody.length);
        req = mreq;
    }
    return req;
}

static NSURLSessionDataTask *nuwa_ns_data_task(id self, SEL _cmd, NSURLRequest *req) {
    NSURLRequest *patched = req;
    if (t_nuwa_ns_task == 0) {
        ++t_nuwa_ns_task;
        patched = nuwa_align_ns_task_req(req);
        NSURLSessionDataTask *task = ((NSURLSessionDataTask *(*)(id, SEL, NSURLRequest *))gOrigNsDataTask)(self, _cmd, patched);
        --t_nuwa_ns_task;
        return task;
    }
    return ((NSURLSessionDataTask *(*)(id, SEL, NSURLRequest *))gOrigNsDataTask)(self, _cmd, patched);
}

static NSURLSessionDataTask *nuwa_ns_data_task_comp(id self, SEL _cmd, NSURLRequest *req,
                                                    void (^completion)(NSData *, NSURLResponse *, NSError *)) {
    NSURLRequest *patched = req;
    if (t_nuwa_ns_task == 0) {
        ++t_nuwa_ns_task;
        patched = nuwa_align_ns_task_req(req);
        NSURLSessionDataTask *task = ((NSURLSessionDataTask *(*)(id, SEL, NSURLRequest *, void (^)(NSData *, NSURLResponse *, NSError *)))gOrigNsDataTaskComp)(self, _cmd, patched, completion);
        --t_nuwa_ns_task;
        return task;
    }
    return ((NSURLSessionDataTask *(*)(id, SEL, NSURLRequest *, void (^)(NSData *, NSURLResponse *, NSError *)))gOrigNsDataTaskComp)(self, _cmd, patched, completion);
}

static NSDictionary *nuwa_aa_dev_prov_info(id self, SEL _cmd) {
    Class cls = object_getClass(self);
    Ivar dsid_ivar = cls ? class_getInstanceVariable(cls, "_dsid") : NULL;
    if (dsid_ivar && ivar_getOffset(dsid_ivar) > 0 && object_getIvar(self, dsid_ivar) == nil) {
        return nil;
    }
    NSDictionary *ani = nuwa_fetch_unicorn_anisette();
    NSString *mid = [ani[@"X-Apple-I-MD-M"] isKindOfClass:NSString.class] ? ani[@"X-Apple-I-MD-M"] : nil;
    NSString *otp = [ani[@"X-Apple-I-MD"] isKindOfClass:NSString.class] ? ani[@"X-Apple-I-MD"] : nil;
    if (mid.length > 0 && otp.length > 0) {
        nuwa_diag_write_line("AADevProvInfo relay ok mid=%lu otp=%lu",
                             (unsigned long)mid.length, (unsigned long)otp.length);
        return @{ @"mid_data": mid, @"otp_data": otp };
    }
    return gOrigAaDevProvAdd ? ((NSDictionary *(*)(id, SEL))gOrigAaDevProvAdd)(self, _cmd) : nil;
}

static id nuwa_make_ak_anisette_data(NSDictionary **outDict) {
    NSDictionary *ani = nuwa_fetch_unicorn_anisette();
    if (outDict) *outDict = ani;
    if (!ani) return nil;
    Class cls = objc_getClass("AKAnisetteData");
    if (!cls) return nil;
    id obj = ((id (*)(id, SEL))objc_msgSend)((id)cls, sel_registerName("alloc"));
    obj = ((id (*)(id, SEL))objc_msgSend)(obj, sel_registerName("init"));
    if (!obj) return nil;
    NSString *mid = ani[@"X-Apple-I-MD-M"];
    NSString *otp = ani[@"X-Apple-I-MD"];
    NSString *rinfoStr = ani[@"X-Apple-I-MD-RINFO"] ?: @"17106176";
    unsigned long long rinfo = strtoull(rinfoStr.UTF8String, NULL, 10);
    if (mid) ((void (*)(id, SEL, id))objc_msgSend)(obj, sel_registerName("setMachineID:"), mid);
    if (otp) ((void (*)(id, SEL, id))objc_msgSend)(obj, sel_registerName("setOneTimePassword:"), otp);
    ((void (*)(id, SEL, unsigned long long))objc_msgSend)(obj, sel_registerName("setRoutingInfo:"), rinfo);
    return obj;
}

static id nuwa_ak_ani_err(id self, SEL _cmd, NSError **err) {
    nuwa_logf("anihook ani_err enter");
    id d = nuwa_make_ak_anisette_data(NULL);
    if (d) {
        if (err) *err = nil;
        os_log(gLog, "NuwaAppleID: AKAnisette(sync) -> Unicorn OK");
        return d;
    }
    return ((id (*)(id, SEL, NSError **))gOrigAkAniErr)(self, _cmd, err);
}

static void nuwa_ak_ani_comp(id self, SEL _cmd, void (^completion)(id, NSError *)) {
    nuwa_logf("anihook ani_comp enter");
    id d = nuwa_make_ak_anisette_data(NULL);
    if (d) {
        os_log(gLog, "NuwaAppleID: AKAnisette(async) -> Unicorn OK");
        if (completion) completion(d, nil);
        return;
    }
    ((void (*)(id, SEL, void (^)(id, NSError *)))gOrigAkAniComp)(self, _cmd, completion);
}

static id nuwa_ak_ani_req_err(id self, SEL _cmd, NSURLRequest *req, NSError **err) {
    nuwa_logf("anihook ani_req_err enter");
    id d = nuwa_make_ak_anisette_data(NULL);
    if (d) {
        if (err) *err = nil;
        os_log(gLog, "NuwaAppleID: AKAnisette(req-sync) url=%{public}@ -> Unicorn OK", req.URL.absoluteString ?: @"");
        return d;
    }
    return ((id (*)(id, SEL, NSURLRequest *, NSError **))gOrigAkAniReqErr)(self, _cmd, req, err);
}

static void nuwa_ak_ani_req_comp(id self, SEL _cmd, NSURLRequest *req, void (^completion)(id, NSError *)) {
    nuwa_logf("anihook ani_req_comp enter");
    id d = nuwa_make_ak_anisette_data(NULL);
    if (d) {
        os_log(gLog, "NuwaAppleID: AKAnisette(req-async) url=%{public}@ -> Unicorn OK", req.URL.absoluteString ?: @"");
        if (completion) completion(d, nil);
        return;
    }
    ((void (*)(id, SEL, NSURLRequest *, void (^)(id, NSError *)))gOrigAkAniReqComp)(self, _cmd, req, completion);
}

static id nuwa_ak_fetch_err(id self, SEL _cmd, BOOL prov, NSError **err) {
    nuwa_logf("anihook fetch_err enter");
    id d = nuwa_make_ak_anisette_data(NULL);
    if (d) {
        if (err) *err = nil;
        os_log(gLog, "NuwaAppleID: AKAnisette(fetch-sync) -> Unicorn OK");
        return d;
    }
    return ((id (*)(id, SEL, BOOL, NSError **))gOrigAkFetchErr)(self, _cmd, prov, err);
}

static void nuwa_ak_fetch_comp(id self, SEL _cmd, BOOL prov, void (^completion)(id, NSError *)) {
    nuwa_logf("anihook fetch_comp enter");
    id d = nuwa_make_ak_anisette_data(NULL);
    if (d) {
        os_log(gLog, "NuwaAppleID: AKAnisette(fetch-async) -> Unicorn OK");
        if (completion) completion(d, nil);
        return;
    }
    ((void (*)(id, SEL, BOOL, void (^)(id, NSError *)))gOrigAkFetchComp)(self, _cmd, prov, completion);
}

static id nuwa_ak_priv_fetch_err(id self, SEL _cmd, BOOL prov, NSError **err) {
    nuwa_logf("anihook priv_fetch_err enter");
    id d = nuwa_make_ak_anisette_data(NULL);
    if (d) {
        if (err) *err = nil;
        os_log(gLog, "NuwaAppleID: AKAnisette(_fetch-sync) -> Unicorn OK");
        return d;
    }
    return ((id (*)(id, SEL, BOOL, NSError **))gOrigAkPrivFetchErr)(self, _cmd, prov, err);
}

static void nuwa_ak_priv_fetch_comp(id self, SEL _cmd, BOOL prov, void (^completion)(id, NSError *)) {
    nuwa_logf("anihook priv_fetch_comp enter");
    id d = nuwa_make_ak_anisette_data(NULL);
    if (d) {
        os_log(gLog, "NuwaAppleID: AKAnisette(_fetch-async) -> Unicorn OK");
        if (completion) completion(d, nil);
        return;
    }
    ((void (*)(id, SEL, BOOL, void (^)(id, NSError *)))gOrigAkPrivFetchComp)(self, _cmd, prov, completion);
}

static IMP gOrigAkApcProvComp, gOrigAkApcSyncComp, gOrigAkApcEraseComp;
static BOOL gHookedAkApcProvComp, gHookedAkApcSyncComp, gHookedAkApcEraseComp;

static void nuwa_ak_apc_prov_comp(id self, SEL _cmd, void (^completion)(BOOL, NSError *)) {
    nuwa_logf("anihook apc_prov enter");
    if (completion && nuwa_fetch_unicorn_anisette() != nil) {
        void (^cb)(BOOL, NSError *) = [completion copy];
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{ cb(YES, nil); });
        return;
    }
    if (gOrigAkApcProvComp) ((void (*)(id, SEL, void (^)(BOOL, NSError *)))gOrigAkApcProvComp)(self, _cmd, completion);
}

static void nuwa_ak_apc_sync_comp(id self, SEL _cmd, id simData, void (^completion)(BOOL, NSError *)) {
    nuwa_logf("anihook apc_sync enter");
    if (completion && nuwa_fetch_unicorn_anisette() != nil) {
        void (^cb)(BOOL, NSError *) = [completion copy];
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{ cb(YES, nil); });
        return;
    }
    if (gOrigAkApcSyncComp) ((void (*)(id, SEL, id, void (^)(BOOL, NSError *)))gOrigAkApcSyncComp)(self, _cmd, simData, completion);
}

static void nuwa_ak_apc_erase_comp(id self, SEL _cmd, void (^completion)(BOOL, NSError *)) {
    (void)self; (void)_cmd;
    nuwa_logf("anihook apc_erase enter");
    if (completion) {
        void (^cb)(BOOL, NSError *) = [completion copy];
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            if (nuwa_trigger_anisette_reprovision("apc_erase")) { cb(YES, nil); return; }
            cb(NO, nuwa_ani_reprov_rate_limit_error("apc_erase"));
        });
        return;
    }
}

// ---- GSA / iCloud identity alignment helpers (ported from pubglite55 NuwaAppleID.mm / nx789j inject_store26.m) ----
static NSString *const kNuwaMdLuFallback = @"53B61E30966EFBBD6F15539294FF5FA753B61E30966EFBBD6F15539294FF5FA7";
static NSString *const kNuwaGsaClientInfoFallback = @"<MacBookPro13,3> <Mac OS X;26.6;25F84> <com.apple.AuthKit/1 (com.apple.akd/1.0)>";

static NSString *nuwa_ani_gsa_client_info(NSDictionary *ani) {
    if (!ani) return nil;
    NSString *ci = ani[@"X-Redwood-GSA-Client-Info"];
    if ([ci isKindOfClass:NSString.class] && ci.length > 0) return ci;
    ci = ani[@"X-MMe-Client-Info"];
    if ([ci isKindOfClass:NSString.class] && ci.length > 0) return ci;
    return nil;
}

static NSString *nuwa_ani_gsa_device_id(NSDictionary *ani) {
    NSString *did = ani[@"X-Redwood-GSA-Device-Id"];
    if ([did isKindOfClass:NSString.class] && did.length > 0) return did;
    did = ani[@"X-Mme-Device-Id"];
    if ([did isKindOfClass:NSString.class] && did.length > 0) return did;
    return nil;
}

static void nuwa_strip_baa_keys(NSMutableDictionary *dict) {
    if (!dict) return;
    for (id k in [dict.allKeys copy]) {
        if (![k isKindOfClass:NSString.class]) continue;
        if (nuwa_header_should_strip_on_gsa([(NSString *)k UTF8String])) {
            [dict removeObjectForKey:k];
        }
    }
}

static void nuwa_strip_headers_from_mreq(NSMutableURLRequest *mreq) {
    if (!mreq) return;
    NSDictionary *all = mreq.allHTTPHeaderFields;
    for (id k in [all.allKeys copy]) {
        if (![k isKindOfClass:NSString.class]) continue;
        if (nuwa_header_should_strip_on_gsa([(NSString *)k UTF8String])) {
            [mreq setValue:nil forHTTPHeaderField:(NSString *)k];
        }
    }
}

static NSString *nuwa_sorted_header_keys_csv(NSDictionary *hdrs) {
    if (![hdrs isKindOfClass:NSDictionary.class] || hdrs.count == 0) return @"";
    NSMutableArray<NSString *> *keys = [NSMutableArray arrayWithCapacity:hdrs.count];
    for (id k in hdrs.allKeys) {
        if ([k isKindOfClass:NSString.class]) [keys addObject:(NSString *)k];
    }
    [keys sortUsingSelector:@selector(caseInsensitiveCompare:)];
    return [keys componentsJoinedByString:@","];
}

static BOOL nuwa_align_gsa_plist_body(NSMutableURLRequest *mreq, NSDictionary *ani, int *outHasCpd) {
    if (outHasCpd) *outHasCpd = 0;
    NSData *body = mreq.HTTPBody;
    if (!body || body.length == 0 || body.length >= 131072) return NO;
    id pl = [NSPropertyListSerialization propertyListWithData:body
                                                     options:NSPropertyListMutableContainers
                                                      format:NULL
                                                       error:nil];
    if (![pl isKindOfClass:NSMutableDictionary.class]) return NO;
    NSMutableDictionary *root = (NSMutableDictionary *)pl;
    NSMutableDictionary *reqDict = [root[@"Request"] isKindOfClass:NSMutableDictionary.class]
        ? (NSMutableDictionary *)root[@"Request"] : nil;
    NSMutableDictionary *cpd = (reqDict && [reqDict[@"cpd"] isKindOfClass:NSMutableDictionary.class])
        ? (NSMutableDictionary *)reqDict[@"cpd"] : nil;
    if (!cpd) return NO;
    if (outHasCpd) *outHasCpd = 1;
    if (!ani) ani = nuwa_fetch_unicorn_anisette();
    NSString *ci = ani ? nuwa_ani_gsa_client_info(ani) : nil;
    NSString *did = ani ? nuwa_ani_gsa_device_id(ani) : nil;
    NSString *lu = (ani && [ani[@"X-Apple-I-MD-LU"] isKindOfClass:NSString.class]) ? ani[@"X-Apple-I-MD-LU"] : nil;
    if (ci.length == 0 || did.length == 0) {
        (void)nuwa_get_cached_gsa_identity(&ci, &did, &lu);
    }
    nuwa_strip_baa_keys(cpd);
    if (ani) {
        if (ani[@"X-Apple-I-MD"]) nuwa_set_ci_dict_value(cpd, @"X-Apple-I-MD", ani[@"X-Apple-I-MD"]);
        if (ani[@"X-Apple-I-MD-M"]) nuwa_set_ci_dict_value(cpd, @"X-Apple-I-MD-M", ani[@"X-Apple-I-MD-M"]);
        NSString *rinfo = ani[@"X-Apple-I-MD-RINFO"];
        if ([rinfo isKindOfClass:NSString.class] && rinfo.length > 0) {
            id prev = nuwa_get_ci_dict_value(cpd, @"X-Apple-I-MD-RINFO");
            id rv = [prev isKindOfClass:NSNumber.class]
                ? @((unsigned long long)strtoull(rinfo.UTF8String, NULL, 10)) : (id)rinfo;
            nuwa_set_ci_dict_value(cpd, @"X-Apple-I-MD-RINFO", rv);
        }
        static NSString *const kTimeKeys[] = { @"X-Apple-I-Client-Time", @"X-Apple-I-TimeZone", @"X-Apple-Locale" };
        for (size_t i = 0; i < sizeof(kTimeKeys) / sizeof(kTimeKeys[0]); ++i) {
            id v = ani[kTimeKeys[i]];
            if ([v isKindOfClass:NSString.class] && [(NSString *)v length] > 0) {
                nuwa_set_ci_dict_value(cpd, kTimeKeys[i], v);
            }
        }
    }
    if (did.length > 0) {
        nuwa_set_ci_dict_value(cpd, @"X-Mme-Device-Id", did);
        if (nuwa_get_ci_dict_value(cpd, @"X-Apple-I-Provisioning-Device-Id") != nil) {
            nuwa_set_ci_dict_value(cpd, @"X-Apple-I-Provisioning-Device-Id", did);
        }
    }
    if (ci.length > 0 && nuwa_get_ci_dict_value(cpd, @"X-MMe-Client-Info") != nil) {
        nuwa_set_ci_dict_value(cpd, @"X-MMe-Client-Info", ci);
    }
    if (lu.length > 0) {
        nuwa_set_ci_dict_value(cpd, @"X-Apple-I-MD-LU", lu);
    }
    NSError *serErr = nil;
    NSData *outBody = [NSPropertyListSerialization dataWithPropertyList:root
                                                                 format:NSPropertyListXMLFormat_v1_0
                                                                options:0
                                                                  error:&serErr];
    if (outBody.length > 0 && !serErr) {
        mreq.HTTPBody = outBody;
        return YES;
    }
    return NO;
}

static void nuwa_set_ci_dict_value(NSMutableDictionary *dict, NSString *canonicalKey, id value) {
    if (!dict || !canonicalKey || !value) return;
    NSString *target = canonicalKey.lowercaseString;
    for (id k in [dict.allKeys copy]) {
        if ([k isKindOfClass:NSString.class] && [[(NSString *)k lowercaseString] isEqualToString:target] &&
            ![(NSString *)k isEqualToString:canonicalKey]) {
            [dict removeObjectForKey:k];
        }
    }
    dict[canonicalKey] = value;
}

static id nuwa_get_ci_dict_value(NSDictionary *dict, NSString *key) {
    if (!dict || !key) return nil;
    id exact = dict[key];
    if (exact) return exact;
    NSString *target = key.lowercaseString;
    for (id k in dict.allKeys) {
        if ([k isKindOfClass:NSString.class] && [[(NSString *)k lowercaseString] isEqualToString:target]) {
            return dict[k];
        }
    }
    return nil;
}

static void nuwa_patch_gsa_header_dict(NSMutableDictionary *m, NSDictionary *ani, BOOL isGsa, BOOL isIcloudSetup) {
    if (!m || !ani) return;
    nuwa_strip_baa_keys(m);
    NSString *mdLu = [ani[@"X-Apple-I-MD-LU"] isKindOfClass:NSString.class] ? ani[@"X-Apple-I-MD-LU"] : nil;
    NSString *clientInfo = nuwa_ani_gsa_client_info(ani);
    NSString *devId = nuwa_ani_gsa_device_id(ani);
    NSString *srlNo = [ani[@"X-Apple-I-SRL-NO"] isKindOfClass:NSString.class]
        ? (NSString *)ani[@"X-Apple-I-SRL-NO"] : nil;
    static NSString *const kCopyAni[] = {
        @"X-Apple-I-MD", @"X-Apple-I-MD-M", @"X-Apple-I-MD-RINFO",
        @"X-Apple-I-Client-Time", @"X-Apple-I-TimeZone", @"X-Apple-Locale",
    };
    for (size_t i = 0; i < sizeof(kCopyAni) / sizeof(kCopyAni[0]); ++i) {
        id v = ani[kCopyAni[i]];
        if ([v isKindOfClass:NSString.class] && [(NSString *)v length] > 0) {
            nuwa_set_ci_dict_value(m, kCopyAni[i], v);
        }
    }
    if (mdLu.length > 0) {
        nuwa_set_ci_dict_value(m, @"X-Apple-I-MD-LU", mdLu);
    }
    if (isGsa || isIcloudSetup) {
        if (isIcloudSetup && !isGsa && srlNo.length > 0) nuwa_set_ci_dict_value(m, @"X-Apple-I-SRL-NO", srlNo);
        if (clientInfo.length > 0) nuwa_set_ci_dict_value(m, @"X-MMe-Client-Info", clientInfo);
        if (devId.length > 0) {
            nuwa_set_ci_dict_value(m, @"X-Mme-Device-Id", devId);
            nuwa_set_ci_dict_value(m, @"X-Apple-I-Provisioning-Device-Id", devId);
            if (isIcloudSetup) {
                nuwa_set_ci_dict_value(m, @"Device-UDID", devId);
                nuwa_set_ci_dict_value(m, @"X-Apple-Device-Id", devId);
                if (nuwa_get_ci_dict_value(m, @"X-Client-UDID") != nil) {
                    nuwa_set_ci_dict_value(m, @"X-Client-UDID", devId);
                }
            }
        }
        if (isIcloudSetup && ani[@"X-Apple-I-MD"] && ani[@"X-Apple-I-MD-M"]) {
            nuwa_set_ci_dict_value(m, @"X-Apple-MD", ani[@"X-Apple-I-MD"]);
            nuwa_set_ci_dict_value(m, @"X-Apple-MD-M", ani[@"X-Apple-I-MD-M"]);
        }
    }
}

static void nuwa_patch_anisette_hdr_dict(NSMutableDictionary *m, NSDictionary *ani, NSURL *url) {
    NSString *host = url.host ?: @"";
    NSString *urlStr = url.absoluteString ?: @"";
    BOOL isGsa = [host hasSuffix:@"gsa.apple.com"] || [host hasSuffix:@"gsas.apple.com"] ||
                 [host hasSuffix:@"idmsa.apple.com"] || [urlStr containsString:@"/grandslam/GsService2"];
    BOOL isSetup = [urlStr containsString:@"/setup/signin/v2/login"] ||
                   [urlStr containsString:@"/setup/prefpane/"] ||
                   [urlStr containsString:@"/setup/iosbuddy/"] ||
                   [urlStr containsString:@"/setup/authenticate"];
    BOOL isIcloud = [host isEqualToString:@"icloud.com"] || [host hasSuffix:@".icloud.com"];
    nuwa_patch_gsa_header_dict(m, ani, isGsa || isIcloud, isSetup || isIcloud);
}

[[maybe_unused]] static NSURLRequest *nuwa_patch_anisette_urlreq(NSURLRequest *req, NSDictionary *ani) {
    if (!req) return req;
    NSMutableURLRequest *mreq = [req mutableCopy];
    NSMutableDictionary *m = mreq.allHTTPHeaderFields ? [mreq.allHTTPHeaderFields mutableCopy] : [NSMutableDictionary dictionary];
    nuwa_patch_anisette_hdr_dict(m, ani, mreq.URL);
    nuwa_strip_headers_from_mreq(mreq);
    mreq.allHTTPHeaderFields = m;
    return mreq;
}

static void nuwa_apply_cached_identity_to_mreq(NSMutableURLRequest *mreq, NSDictionary *ani, const char *tag) {
    if (!mreq || !mreq.URL || !nuwa_proc_is_auth_client()) return;
    NSString *host = mreq.URL.host ?: @"";
    NSString *urlStr = mreq.URL.absoluteString ?: @"";
    BOOL isGsa = nuwa_url_is_gsa_str(host, urlStr);
    BOOL isIcloud = nuwa_url_is_icloud_host_str(host);
    if (!isGsa && !isIcloud) return;
    NSString *ci = nil, *did = nil, *lu = nil;
    if (ani) {
        ci = nuwa_ani_gsa_client_info(ani);
        did = nuwa_ani_gsa_device_id(ani);
        lu = [ani[@"X-Apple-I-MD-LU"] isKindOfClass:NSString.class] ? ani[@"X-Apple-I-MD-LU"] : nil;
    }
    if (ci.length == 0 || did.length == 0) {
        (void)nuwa_get_cached_gsa_identity(&ci, &did, &lu);
    }
    if (ci.length == 0 || did.length == 0) return;
    [mreq setValue:ci forHTTPHeaderField:@"X-MMe-Client-Info"];
    [mreq setValue:did forHTTPHeaderField:@"X-Mme-Device-Id"];
    [mreq setValue:did forHTTPHeaderField:@"X-Apple-I-Provisioning-Device-Id"];
    if (isIcloud) {
        [mreq setValue:did forHTTPHeaderField:@"Device-UDID"];
        [mreq setValue:did forHTTPHeaderField:@"X-Apple-Device-Id"];
        if ([mreq valueForHTTPHeaderField:@"X-Client-UDID"] != nil) {
            [mreq setValue:did forHTTPHeaderField:@"X-Client-UDID"];
        }
    }
    if (lu.length > 0) [mreq setValue:lu forHTTPHeaderField:@"X-Apple-I-MD-LU"];
    if (ani) {
        static NSString *const kCopyAni[] = {
            @"X-Apple-I-MD", @"X-Apple-I-MD-M", @"X-Apple-I-MD-RINFO",
            @"X-Apple-I-Client-Time", @"X-Apple-I-TimeZone", @"X-Apple-Locale",
        };
        for (size_t i = 0; i < sizeof(kCopyAni) / sizeof(kCopyAni[0]); ++i) {
            id v = ani[kCopyAni[i]];
            if ([v isKindOfClass:NSString.class] && [(NSString *)v length] > 0) {
                [mreq setValue:(NSString *)v forHTTPHeaderField:kCopyAni[i]];
            }
        }
        if (isIcloud && ani[@"X-Apple-I-MD"] && ani[@"X-Apple-I-MD-M"]) {
            [mreq setValue:ani[@"X-Apple-I-MD"] forHTTPHeaderField:@"X-Apple-MD"];
            [mreq setValue:ani[@"X-Apple-I-MD-M"] forHTTPHeaderField:@"X-Apple-MD-M"];
        }
    }
    char h[64] = {}, p[96] = {};
    nuwa_format_host_path(mreq.URL, h, sizeof(h), p, sizeof(p));
    nuwa_diag_write_line("%s host=%s path=%s aligned=1", tag ?: "align", h, p);
}

static IMP gOrigAkUrlSessHdrs, gOrigAkUrlSessReqOrHdrs, gOrigAkSessAppleIdHdrs;
static BOOL gHookedAkUrlSessHdrs, gHookedAkUrlSessReqOrHdrs, gHookedAkSessAppleIdHdrs;

static void nuwa_log_http_resp_diag(const char *tag, NSURL *url, NSURLResponse *resp, BOOL ok) {
    char h[64] = {}, p[96] = {};
    nuwa_format_host_path(url, h, sizeof(h), p, sizeof(p));
    long code = 0;
    NSString *mdAction = @"";
    NSString *reason = @"";
    if ([resp isKindOfClass:NSHTTPURLResponse.class]) {
        NSHTTPURLResponse *hr = (NSHTTPURLResponse *)resp;
        code = (long)hr.statusCode;
        mdAction = hr.allHeaderFields[@"X-Apple-I-MD-Action"]
                ?: hr.allHeaderFields[@"x-apple-i-md-action"] ?: @"";
        reason = hr.allHeaderFields[@"x-apple-reason-code"]
              ?: hr.allHeaderFields[@"X-Apple-Reason-Code"] ?: @"";
    }
    nuwa_diag_write_line("%s ok=%d http=%ld host=%s path=%s act=%s rsn=%s",
                         tag, ok ? 1 : 0, code, h, p,
                         mdAction.UTF8String ?: "", reason.UTF8String ?: "");
    if (code == 433 && [resp isKindOfClass:NSHTTPURLResponse.class]) {
        NSHTTPURLResponse *hr = (NSHTTPURLResponse *)resp;
        NSString *dateStr = hr.allHeaderFields[@"Date"] ?: hr.allHeaderFields[@"date"] ?: @"";
        NSString *rkeys = nuwa_sorted_header_keys_csv(hr.allHeaderFields);
        nuwa_diag_write_line("resp433 date=%s keys=%s",
                             dateStr.UTF8String ?: "", rkeys.UTF8String ?: "");
    }
}

static NSDictionary *nuwa_ak_sess_appleid_hdrs_sync(id self, SEL _cmd, id req) {
    NSDictionary *hdrs = gOrigAkSessAppleIdHdrs
        ? ((NSDictionary *(*)(id, SEL, id))gOrigAkSessAppleIdHdrs)(self, _cmd, req) : nil;
    if (!nuwa_proc_is_auth_client() || ![req isKindOfClass:NSURLRequest.class]) return hdrs;
    NSURL *url = [(NSURLRequest *)req URL];
    if (!url || (!nuwa_url_is_gsa_str(url.host, url.absoluteString) && !nuwa_url_is_icloud_host_str(url.host))) {
        return hdrs;
    }
    bool hasMd = [hdrs isKindOfClass:NSDictionary.class] &&
                 nuwa_get_ci_dict_value(hdrs, @"X-Apple-I-MD") != nil &&
                 nuwa_get_ci_dict_value(hdrs, @"X-Apple-I-MD-M") != nil;
    NSDictionary *ani = hasMd ? nil : nuwa_fetch_unicorn_anisette();
    NSString *ci = nil, *did = nil, *lu = nil;
    if (ani) {
        ci = nuwa_ani_gsa_client_info(ani);
        did = nuwa_ani_gsa_device_id(ani);
        lu = ani[@"X-Apple-I-MD-LU"];
    }
    if (ci.length == 0 || did.length == 0) {
        (void)nuwa_get_cached_gsa_identity(&ci, &did, &lu);
    }
    if (ci.length == 0 || did.length == 0) return hdrs;
    NSMutableDictionary *m = [hdrs isKindOfClass:NSDictionary.class]
        ? [hdrs mutableCopy] : [NSMutableDictionary dictionaryWithCapacity:10];
    if (ani) nuwa_patch_gsa_header_dict(m, ani, YES, nuwa_url_is_icloud_host_str(url.host));
    nuwa_set_ci_dict_value(m, @"X-MMe-Client-Info", ci);
    nuwa_set_ci_dict_value(m, @"X-Mme-Device-Id", did);
    nuwa_set_ci_dict_value(m, @"X-Apple-I-Provisioning-Device-Id", did);
    if (lu.length > 0) nuwa_set_ci_dict_value(m, @"X-Apple-I-MD-LU", lu);
    return [m copy];
}

static void nuwa_ak_urlsess_hdrs(id self, SEL _cmd, NSURLSession *sess, NSURLSessionTask *task,
                                 NSURLResponse *resp, void (^completion)(BOOL, NSDictionary *)) {
    NSURL *url = task.currentRequest.URL ?: task.originalRequest.URL;
    if (!nuwa_proc_is_auth_client() ||
        (!nuwa_url_is_gsa_str(url.host, url.absoluteString) && !nuwa_url_is_icloud_host_str(url.host))) {
        ((void (*)(id, SEL, NSURLSession *, NSURLSessionTask *, NSURLResponse *, void (^)(BOOL, NSDictionary *)))gOrigAkUrlSessHdrs)(
            self, _cmd, sess, task, resp, completion);
        return;
    }
    void (^wrapped)(BOOL, NSDictionary *) = ^(BOOL ok, NSDictionary *hdrs) {
        nuwa_log_http_resp_diag("akurlsess", url, resp, ok);
        NSMutableDictionary *m = hdrs ? [hdrs mutableCopy] : [NSMutableDictionary dictionary];
        bool hasMd = nuwa_get_ci_dict_value(m, @"X-Apple-I-MD") != nil &&
                     nuwa_get_ci_dict_value(m, @"X-Apple-I-MD-M") != nil;
        NSDictionary *ani = hasMd ? nil : nuwa_fetch_unicorn_anisette();
        if (ani) {
            nuwa_patch_anisette_hdr_dict(m, ani, url);
        } else {
            NSString *ci = nil, *did = nil, *lu = nil;
            if (nuwa_get_cached_gsa_identity(&ci, &did, &lu)) {
                nuwa_set_ci_dict_value(m, @"X-MMe-Client-Info", ci);
                nuwa_set_ci_dict_value(m, @"X-Mme-Device-Id", did);
                nuwa_set_ci_dict_value(m, @"X-Apple-I-Provisioning-Device-Id", did);
                if (lu.length > 0) nuwa_set_ci_dict_value(m, @"X-Apple-I-MD-LU", lu);
            }
        }
        if (completion) completion(ok, m);
    };
    ((void (*)(id, SEL, NSURLSession *, NSURLSessionTask *, NSURLResponse *, void (^)(BOOL, NSDictionary *)))gOrigAkUrlSessHdrs)(
        self, _cmd, sess, task, resp, wrapped);
}

static void nuwa_ak_urlsess_req_or_hdrs(id self, SEL _cmd, NSURLSession *sess, NSURLSessionTask *task,
                                        NSURLResponse *resp, void (^completion)(BOOL, id, id)) {
    NSURL *url = task.currentRequest.URL ?: task.originalRequest.URL;
    if (!nuwa_proc_is_auth_client() ||
        (!nuwa_url_is_gsa_str(url.host, url.absoluteString) && !nuwa_url_is_icloud_host_str(url.host))) {
        ((void (*)(id, SEL, NSURLSession *, NSURLSessionTask *, NSURLResponse *, void (^)(BOOL, id, id)))gOrigAkUrlSessReqOrHdrs)(
            self, _cmd, sess, task, resp, completion);
        return;
    }
    void (^wrapped)(BOOL, id, id) = ^(BOOL ok, id arg1, id arg2) {
        nuwa_log_http_resp_diag("akurlsess_reqor", url, resp, ok);
        id out1 = arg1;
        id out2 = arg2;
        if (ok) {
            NSDictionary *checkDict = [arg1 isKindOfClass:NSDictionary.class] ? (NSDictionary *)arg1
                : ([arg2 isKindOfClass:NSDictionary.class] ? (NSDictionary *)arg2
                : ([arg1 isKindOfClass:NSURLRequest.class] ? [(NSURLRequest *)arg1 allHTTPHeaderFields]
                : ([arg2 isKindOfClass:NSURLRequest.class] ? [(NSURLRequest *)arg2 allHTTPHeaderFields] : nil)));
            bool hasMd = checkDict && nuwa_get_ci_dict_value(checkDict, @"X-Apple-I-MD") != nil &&
                         nuwa_get_ci_dict_value(checkDict, @"X-Apple-I-MD-M") != nil;
            NSDictionary *ani = hasMd ? nil : nuwa_fetch_unicorn_anisette();
            BOOL isIcloud = nuwa_url_is_icloud_host_str(url.host);
            NSString *ci = nil, *did = nil, *lu = nil;
            if (ani) {
                ci = nuwa_ani_gsa_client_info(ani);
                did = nuwa_ani_gsa_device_id(ani);
                lu = ani[@"X-Apple-I-MD-LU"];
            }
            if (ci.length == 0 || did.length == 0) {
                (void)nuwa_get_cached_gsa_identity(&ci, &did, &lu);
            }
            auto alignDict = ^(NSMutableDictionary *m) {
                nuwa_strip_baa_keys(m);
                if (ani) {
                    nuwa_patch_anisette_hdr_dict(m, ani, url);
                } else {
                    nuwa_set_ci_dict_value(m, @"X-Apple-I-TimeZone", @"UTC");
                    nuwa_set_ci_dict_value(m, @"X-Apple-Locale", @"en_US");
                }
                if (ci.length > 0) nuwa_set_ci_dict_value(m, @"X-MMe-Client-Info", ci);
                if (did.length > 0) {
                    nuwa_set_ci_dict_value(m, @"X-Mme-Device-Id", did);
                    nuwa_set_ci_dict_value(m, @"X-Apple-I-Provisioning-Device-Id", did);
                    if (isIcloud) {
                        nuwa_set_ci_dict_value(m, @"Device-UDID", did);
                        nuwa_set_ci_dict_value(m, @"X-Apple-Device-Id", did);
                    }
                }
                if (lu.length > 0) nuwa_set_ci_dict_value(m, @"X-Apple-I-MD-LU", lu);
            };
            nuwa_diag_write_line("reqor_wire md=%d a1=%d a2=%d orig_hw=%d",
                                 hasMd ? 1 : 0,
                                 [arg1 isKindOfClass:NSDictionary.class] ? 1 : ([arg1 isKindOfClass:NSURLRequest.class] ? 2 : 0),
                                 [arg2 isKindOfClass:NSDictionary.class] ? 1 : ([arg2 isKindOfClass:NSURLRequest.class] ? 2 : 0),
                                 (nuwa_get_ci_dict_value(task.originalRequest.allHTTPHeaderFields, @"X-Apple-I-SRL-NO") != nil ||
                                  nuwa_get_ci_dict_value(task.originalRequest.allHTTPHeaderFields, @"X-Apple-I-MLB") != nil ||
                                  nuwa_get_ci_dict_value(task.originalRequest.allHTTPHeaderFields, @"X-Apple-I-ROM") != nil) ? 1 : 0);
            if ([arg1 isKindOfClass:NSDictionary.class]) {
                NSMutableDictionary *m = [(NSDictionary *)arg1 mutableCopy];
                alignDict(m);
                out1 = [m copy];
            } else if ([arg1 isKindOfClass:NSURLRequest.class]) {
                NSMutableURLRequest *mr = [(NSURLRequest *)arg1 mutableCopy];
                NSMutableDictionary *m = mr.allHTTPHeaderFields ? [mr.allHTTPHeaderFields mutableCopy] : [NSMutableDictionary dictionary];
                alignDict(m);
                nuwa_strip_headers_from_mreq(mr);
                mr.allHTTPHeaderFields = m;
                out1 = [mr copy];
            }
            if ([arg2 isKindOfClass:NSDictionary.class]) {
                NSMutableDictionary *m = [(NSDictionary *)arg2 mutableCopy];
                alignDict(m);
                out2 = [m copy];
            } else if ([arg2 isKindOfClass:NSURLRequest.class]) {
                NSMutableURLRequest *mr = [(NSURLRequest *)arg2 mutableCopy];
                NSMutableDictionary *m = mr.allHTTPHeaderFields ? [mr.allHTTPHeaderFields mutableCopy] : [NSMutableDictionary dictionary];
                alignDict(m);
                nuwa_strip_headers_from_mreq(mr);
                mr.allHTTPHeaderFields = m;
                out2 = [mr copy];
            }
            {
                NSDictionary *outHdrs = [out1 isKindOfClass:NSDictionary.class] ? (NSDictionary *)out1
                    : ([out1 isKindOfClass:NSURLRequest.class] ? [(NSURLRequest *)out1 allHTTPHeaderFields] : nil);
                NSString *mdV = nuwa_get_ci_dict_value(outHdrs, @"X-Apple-I-MD");
                NSString *mdmV = nuwa_get_ci_dict_value(outHdrs, @"X-Apple-I-MD-M");
                NSString *rinfoV = nuwa_get_ci_dict_value(outHdrs, @"X-Apple-I-MD-RINFO");
                NSString *ctV = nuwa_get_ci_dict_value(outHdrs, @"X-Apple-I-Client-Time");
                NSString *okeys = nuwa_sorted_header_keys_csv(outHdrs);
                NSString *origKeys = nuwa_sorted_header_keys_csv(task.originalRequest.allHTTPHeaderFields);
                nuwa_diag_write_line("reqor_meta mdLen=%lu mdmLen=%lu rinfo=%s ct=%s",
                                     (unsigned long)([mdV isKindOfClass:NSString.class] ? mdV.length : 0),
                                     (unsigned long)([mdmV isKindOfClass:NSString.class] ? mdmV.length : 0),
                                     [rinfoV isKindOfClass:NSString.class] ? rinfoV.UTF8String : "",
                                     [ctV isKindOfClass:NSString.class] ? ctV.UTF8String : "");
                nuwa_diag_write_line("reqor_keys orig=%s", origKeys.UTF8String ?: "");
                nuwa_diag_write_line("reqor_keys out1=%s", okeys.UTF8String ?: "");
            }
        }
        if (completion) completion(ok, out1, out2);
    };
    ((void (*)(id, SEL, NSURLSession *, NSURLSessionTask *, NSURLResponse *, void (^)(BOOL, id, id)))gOrigAkUrlSessReqOrHdrs)(
        self, _cmd, sess, task, resp, wrapped);
}

// ============================================================================
// App Store Mescal / FairPlay SAP signing via on-device Unicorn x86_64 sapd (127.0.0.1:8099)
// ============================================================================
static IMP gOrigMescalPromise, gOrigMescalSessSign, gOrigMescalSessSignBag, gOrigMescalFpInit, gOrigMescalFpComplete, gOrigMescalFpSign;
static BOOL gHookedMescalPromise, gHookedMescalSessSign, gHookedMescalSessSignBag, gHookedMescalFpInit, gHookedMescalFpComplete, gHookedMescalFpSign;
static IMP gOrigPatFetch;
static BOOL gHookedPatFetch;
static IMP gOrigAmsPromiseFinishErr;
static BOOL gHookedAmsPromiseFinishErr;
static IMP gOrigAmsRespDecode;
static BOOL gHookedAmsRespDecode;
static IMP gOrigAmsUrlResultObj;
static BOOL gHookedAmsUrlResultObj;
static IMP gOrigAmsSessDataTask;
static BOOL gHookedAmsSessDataTask;
static IMP gOrigAmsAnisetteHdrs;
static BOOL gHookedAmsAnisetteHdrs;
static IMP gOrigKbSyncAcct, gOrigKbSyncLegacy, gOrigKbSyncSwift;
static BOOL gHookedKbSyncAcct, gHookedKbSyncLegacy, gHookedKbSyncSwift;
static void nuwa_sapd_log(NSString *msg);

static void nuwa_sapd_log(NSString *msg) {
    (void)msg;
    /* Legacy :8099 sapd logger retired; signing now goes directly to redwood_anisetted 127.0.0.1:6969. */
}

static NSDictionary *nuwa_fpengine_get_json(NSString *path) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return nil;
    struct timeval tv = {15, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    struct sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(6969);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return nil;
    }
    char req[256];
    int rl = snprintf(req, sizeof(req), "GET %s HTTP/1.1\r\nHost: 127.0.0.1:6969\r\nConnection: close\r\n\r\n", path.UTF8String);
    (void)send(fd, req, (size_t)rl, 0);
    NSMutableData *resp = [NSMutableData data];
    char buf[2048];
    ssize_t n;
    while ((n = recv(fd, buf, sizeof(buf), 0)) > 0) [resp appendBytes:buf length:(size_t)n];
    close(fd);
    NSData *sep = [@"\r\n\r\n" dataUsingEncoding:NSASCIIStringEncoding];
    NSRange r = [resp rangeOfData:sep options:0 range:NSMakeRange(0, resp.length)];
    if (r.location == NSNotFound) return nil;
    NSData *body = [resp subdataWithRange:NSMakeRange(NSMaxRange(r), resp.length - NSMaxRange(r))];
    id parsed = [NSJSONSerialization JSONObjectWithData:body options:0 error:nil];
    return [parsed isKindOfClass:NSDictionary.class] ? (NSDictionary *)parsed : nil;
}

static uint64_t nuwa_extract_dsid(id obj) {
    if (!obj) return 0;
    if ([obj isKindOfClass:NSNumber.class]) return [(NSNumber *)obj unsignedLongLongValue];
    if ([obj isKindOfClass:NSString.class]) return strtoull([(NSString *)obj UTF8String], NULL, 10);
    if ([obj respondsToSelector:sel_registerName("ams_DSID")]) {
        id v = ((id (*)(id, SEL))objc_msgSend)(obj, sel_registerName("ams_DSID"));
        return nuwa_extract_dsid(v);
    }
    return 0;
}

static NSDictionary *nuwa_fetch_fpengine_amd(void) {
    NSDictionary *d = nuwa_fpengine_get_json(@"/store");
    if (!d) return nil;
    NSString *otp = d[@"X-Apple-AMD"];
    NSString *mid = d[@"X-Apple-AMD-M"];
    NSString *rinfo = d[@"X-Apple-AMD-RINFO"] ?: @"17106176";
    if (![otp isKindOfClass:NSString.class] || otp.length == 0 ||
        ![mid isKindOfClass:NSString.class] || mid.length == 0) {
        return nil;
    }
    return @{
        @"X-Apple-AMD": otp,
        @"X-Apple-AMD-M": mid,
        @"X-Apple-AMD-RINFO": rinfo,
    };
}

static id nuwa_ams_anisette_ihdrs(id self, SEL _cmd, id req, id account, long type) {
    if (type == 2L) {
        NSDictionary *amd = nuwa_fetch_fpengine_amd();
        if (amd) {
            nuwa_sapd_log([NSString stringWithFormat:@"AMD[%s] type=2 -> fpengine X-Apple-AMD(%lu) X-Apple-AMD-M(%lu) rinfo=%@",
                           getprogname() ?: "?",
                           (unsigned long)[amd[@"X-Apple-AMD"] length],
                           (unsigned long)[amd[@"X-Apple-AMD-M"] length],
                           amd[@"X-Apple-AMD-RINFO"]]);
            return amd;
        }
        nuwa_sapd_log([NSString stringWithFormat:@"AMD[%s] type=2 -> fpengine NIL, fallback", getprogname() ?: "?"]);
    } else if (type == 1L) {
        uint64_t dsid = nuwa_extract_dsid(account);
        if (dsid != 0ULL && dsid != UINT64_MAX && dsid != UINT64_MAX - 1ULL) {
            NSDictionary *d = nuwa_fpengine_get_json([NSString stringWithFormat:@"/md?dsid=%llu", (unsigned long long)dsid]);
            NSString *otp = d[@"X-Apple-MD"];
            NSString *mid = d[@"X-Apple-MD-M"];
            if ([otp isKindOfClass:NSString.class] && otp.length > 0 && [mid isKindOfClass:NSString.class] && mid.length > 0) {
                nuwa_sapd_log([NSString stringWithFormat:@"MD[%s] type=1 dsid=%llu -> X-Apple-MD(%lu)", getprogname() ?: "?", (unsigned long long)dsid, (unsigned long)otp.length]);
                return @{ @"X-Apple-MD": otp, @"X-Apple-MD-M": mid };
            }
            return @{};
        }
    }
    return ((id (*)(id, SEL, id, id, long))gOrigAmsAnisetteHdrs)(self, _cmd, req, account, type);
}

static id nuwa_kb_sync_common(IMP orig, id self, SEL _cmd, id accountID, unsigned int txType, NSError **error) {
    uint64_t dsid = nuwa_extract_dsid(accountID);
    if (dsid != 0ULL) {
        NSDictionary *d = nuwa_fpengine_get_json([NSString stringWithFormat:@"/kbsync?dsid=%llu", (unsigned long long)dsid]);
        NSString *b64 = d[@"kbsync"];
        if ([b64 isKindOfClass:NSString.class] && b64.length > 0) {
            NSData *pkt = [[NSData alloc] initWithBase64EncodedString:b64 options:0];
            if (pkt.length > 0) {
                nuwa_sapd_log([NSString stringWithFormat:@"KBSYNC[%s] dsid=%llu tx=%u -> %luB", getprogname() ?: "?", (unsigned long long)dsid, txType, (unsigned long)pkt.length]);
                if (error) *error = nil;
                return pkt;
            }
        }
    }
    return orig ? ((id (*)(id, SEL, id, unsigned int, NSError **))orig)(self, _cmd, accountID, txType, error) : nil;
}

static id nuwa_kb_sync_acct(id self, SEL _cmd, id accountID, unsigned int txType, NSError **error) {
    return nuwa_kb_sync_common(gOrigKbSyncAcct, self, _cmd, accountID, txType, error);
}
static id nuwa_kb_sync_legacy(id self, SEL _cmd, id accountID, unsigned int txType, NSError **error) {
    return nuwa_kb_sync_common(gOrigKbSyncLegacy, self, _cmd, accountID, txType, error);
}
static id nuwa_kb_sync_swift(id self, SEL _cmd, id accountID, unsigned int txType, NSError **error) {
    return nuwa_kb_sync_common(gOrigKbSyncSwift, self, _cmd, accountID, txType, error);
}

static BOOL nuwa_is_interesting_url(NSString *url) {
    if (!url.length) return NO;
    return [url containsString:@"auth.itunes"] || [url containsString:@"buy.itunes"] ||
           [url containsString:@"-buy.itunes"] || [url containsString:@"authenticate"] ||
           [url containsString:@"buyProduct"];
}

static id nuwa_ams_sess_data_task(id self, SEL _cmd, NSURLRequest *req) {
    @try {
        NSString *url = req.URL.absoluteString ?: @"";
        if (nuwa_is_interesting_url(url)) {
            NSDictionary *hdrs = req.allHTTPHeaderFields ?: @{};
            NSMutableArray *hk = [NSMutableArray array];
            for (NSString *k in hdrs) {
                NSString *v = hdrs[k];
                if ([k.lowercaseString containsString:@"cookie"] || [k.lowercaseString containsString:@"token"]) {
                    [hk addObject:[NSString stringWithFormat:@"%@=<%luB>", k, (unsigned long)v.length]];
                } else {
                    [hk addObject:[NSString stringWithFormat:@"%@=%@", k, v.length > 60 ? [[v substringToIndex:60] stringByAppendingString:@"..."] : v]];
                }
            }
            nuwa_sapd_log([NSString stringWithFormat:@"REQ[%s] %@ %@ body=%luB hdrs={%@}",
                           getprogname() ?: "?", req.HTTPMethod ?: @"?", url,
                           (unsigned long)req.HTTPBody.length, [hk componentsJoinedByString:@"; "]]);
        }
    } @catch (NSException *ex) {}
    return ((id (*)(id, SEL, NSURLRequest *))gOrigAmsSessDataTask)(self, _cmd, req);
}

static void nuwa_dump_url_result(const char *tag, id respObj, NSData *data, id decodedObj, NSError *err) {
    @try {
        NSString *url = [respObj respondsToSelector:@selector(URL)] ? [[respObj URL] absoluteString] : @"";
        if (!nuwa_is_interesting_url(url)) return;
        NSInteger code = [respObj respondsToSelector:@selector(statusCode)] ? [(NSHTTPURLResponse *)respObj statusCode] : 0;
        NSDictionary *rh = [respObj respondsToSelector:@selector(allHeaderFields)] ? [(NSHTTPURLResponse *)respObj allHeaderFields] : @{};
        NSMutableArray *rhl = [NSMutableArray array];
        for (NSString *k in rh) {
            NSString *lk = k.lowercaseString;
            if ([lk hasPrefix:@"x-apple"] || [lk isEqualToString:@"content-type"] || [lk isEqualToString:@"set-cookie"]) {
                NSString *v = [NSString stringWithFormat:@"%@", rh[k]];
                if ([lk isEqualToString:@"set-cookie"]) v = [NSString stringWithFormat:@"<%luB>", (unsigned long)v.length];
                [rhl addObject:[NSString stringWithFormat:@"%@=%@", k, v]];
            }
        }
        NSString *body = data ? [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding] : @"";
        if (!body && data.length > 0) body = [NSString stringWithFormat:@"<bin %luB hex=%@>", (unsigned long)data.length, [[data subdataWithRange:NSMakeRange(0, MIN((NSUInteger)32, data.length))] description]];
        if (body.length > 1500) body = [body substringToIndex:1500];
        nuwa_sapd_log([NSString stringWithFormat:@"RESP[%s/%s] HTTP %ld %@ len=%lu obj=%@ err=%@ rh={%@} body=%@",
                       getprogname() ?: "?", tag, (long)code, url, (unsigned long)data.length,
                       decodedObj ? NSStringFromClass([decodedObj class]) : @"(null)",
                       err ? [NSString stringWithFormat:@"%@(%ld)", err.domain, (long)err.code] : @"nil",
                       [rhl componentsJoinedByString:@"; "], body ?: @""]);
    } @catch (NSException *ex) {}
}

static id nuwa_ams_url_result_obj(id self, SEL _cmd) {
    id obj = ((id (*)(id, SEL))gOrigAmsUrlResultObj)(self, _cmd);
    @try {
        id resp = [self respondsToSelector:@selector(response)] ? [self valueForKey:@"response"] : nil;
        NSData *data = [self respondsToSelector:@selector(data)] ? [self valueForKey:@"data"] : nil;
        nuwa_dump_url_result("URLResult", resp, data, obj, nil);
    } @catch (NSException *ex) {}
    return obj;
}

static id nuwa_ams_resp_decode(id self, SEL _cmd, id result, NSError **err) {
    id out = ((id (*)(id, SEL, id, NSError **))gOrigAmsRespDecode)(self, _cmd, result, err);
    @try {
        id resp = [result respondsToSelector:@selector(response)] ? [result valueForKey:@"response"] : nil;
        NSData *data = [result respondsToSelector:@selector(data)] ? [result valueForKey:@"data"] : nil;
        id obj = [out respondsToSelector:@selector(object)] ? [out valueForKey:@"object"] : out;
        nuwa_dump_url_result("Decoder", resp, data, obj, err ? *err : nil);
    } @catch (NSException *ex) {}
    return out;
}

static BOOL nuwa_ams_promise_finish_err(id self, SEL _cmd, NSError *err) {
    if (err) {
        NSString *dom = err.domain ?: @"?";
        if ([dom containsString:@"AMS"] || [dom containsString:@"AK"] || [dom containsString:@"AppleAccount"] ||
            [dom containsString:@"URL"] || [dom containsString:@"ASD"] || [dom containsString:@"Store"]) {
            if (!([dom isEqualToString:@"AMSErrorDomain"] && (err.code == 7 || err.code == 107))) {
                nuwa_sapd_log([NSString stringWithFormat:@"ERR[%s] %@(%ld) %@ info=%@",
                               getprogname() ?: "?", dom, (long)err.code,
                               err.localizedDescription ?: @"", err.userInfo ?: @{}]);
            }
        }
    }
    return ((BOOL (*)(id, SEL, NSError *))gOrigAmsPromiseFinishErr)(self, _cmd, err);
}

static uint64_t gSapBackoffUntilMs = 0;
static uint32_t gSapFailStreak = 0;
static inline uint64_t nuwa_now_ms(void) {
    struct timespec ts = {};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000ULL);
}

static NSData *nuwa_sapd_sign(NSData *payload) {
    if (!payload) return nil;
    uint64_t now = nuwa_now_ms();
    if (now < gSapBackoffUntilMs) return nil;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return nil;
    struct timeval tv = {12, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    struct sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(6969);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        uint32_t shift = gSapFailStreak < 3u ? gSapFailStreak : 3u;
        gSapBackoffUntilMs = now + (2000ULL << shift);
        if (gSapFailStreak < 16u) gSapFailStreak++;
        if (gSapFailStreak <= 3u) {
            os_log(gLog, "NuwaMescal: anisetted /sign connect(127.0.0.1:6969) failed errno=%d", errno);
        }
        close(fd);
        return nil;
    }
    char hdr[256];
    int hl = snprintf(hdr, sizeof(hdr),
                      "POST /sign HTTP/1.1\r\nHost: 127.0.0.1:6969\r\nContent-Type: application/octet-stream\r\nContent-Length: %lu\r\nConnection: close\r\n\r\n",
                      (unsigned long)payload.length);
    send(fd, hdr, (size_t)hl, 0);
    if (payload.length > 0) send(fd, payload.bytes, payload.length, 0);
    NSMutableData *resp = [NSMutableData data];
    char buf[2048];
    ssize_t n;
    while ((n = recv(fd, buf, sizeof(buf), 0)) > 0) {
        [resp appendBytes:buf length:(NSUInteger)n];
    }
    close(fd);
    NSData *sep = [@"\r\n\r\n" dataUsingEncoding:NSUTF8StringEncoding];
    NSRange r = [resp rangeOfData:sep options:0 range:NSMakeRange(0, resp.length)];
    if (r.location == NSNotFound) {
        gSapBackoffUntilMs = now + 2000ULL;
        return nil;
    }
    NSString *statusLine = [[NSString alloc] initWithBytes:resp.bytes length:MIN((NSUInteger)32, r.location) encoding:NSUTF8StringEncoding];
    if (![statusLine containsString:@"200"]) {
        uint32_t shift = gSapFailStreak < 3u ? gSapFailStreak : 3u;
        gSapBackoffUntilMs = now + (2000ULL << shift);
        if (gSapFailStreak < 16u) gSapFailStreak++;
        return nil;
    }
    NSData *sig = [resp subdataWithRange:NSMakeRange(NSMaxRange(r), resp.length - NSMaxRange(r))];
    if (sig.length > 0) {
        gSapFailStreak = 0;
        gSapBackoffUntilMs = 0;
        return sig;
    }
    return nil;
}

static IMP gOrigMescalSyncSign = NULL;
static BOOL gHookedMescalSyncSign = NO;
static id nuwa_mescal_sync_sign(id self, SEL _cmd, id data, NSInteger type, id bag, NSError **err) {
    NSData *sig = [data isKindOfClass:NSData.class] ? nuwa_sapd_sign((NSData *)data) : nil;
    if (sig.length > 0) {
        if (err) *err = nil;
        return sig;
    }
    return gOrigMescalSyncSign ? ((id (*)(id, SEL, id, NSInteger, id, NSError **))gOrigMescalSyncSign)(self, _cmd, data, type, bag, err) : nil;
}

static NSString *nuwa_storefront(void) {
    static NSString *sStorefront = nil;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        NSString *txt = [NSString stringWithContentsOfFile:@"/private/var/hakios_sapd/storefront.txt"
                                                  encoding:NSUTF8StringEncoding error:nil];
        txt = [txt stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
        sStorefront = txt.length > 0 ? txt : @"143465-19,29";
    });
    return sStorefront;
}

static BOOL gHookedSf1 = NO, gHookedSf2 = NO, gHookedSf3 = NO, gHookedSf4 = NO, gHookedSf5 = NO;
static BOOL gHookedRemSig1 = NO, gHookedRemSig2 = NO, gHookedAcdMoc = NO, gHookedMreqUrl = NO;
static IMP gOrigSf1 = NULL, gOrigSf2 = NULL, gOrigSf3 = NULL, gOrigSf4 = NULL, gOrigSf5 = NULL;
static IMP gOrigAcdMoc = NULL, gOrigMreqUrl = NULL;

static id nuwa_sf_fallback0(id self, SEL _cmd) {
    id was = gOrigSf1 ? ((id (*)(id, SEL))gOrigSf1)(self, _cmd) : nil;
    return was ?: nuwa_storefront();
}
static id nuwa_sf_fallback1_media(id self, SEL _cmd, id mt) {
    id was = gOrigSf2 ? ((id (*)(id, SEL, id))gOrigSf2)(self, _cmd, mt) : nil;
    return was ?: nuwa_storefront();
}
static id nuwa_sf_cached(id self, SEL _cmd) {
    id was = gOrigSf3 ? ((id (*)(id, SEL))gOrigSf3)(self, _cmd) : nil;
    return was ?: nuwa_storefront();
}
static id nuwa_sf_fixed(id self, SEL _cmd, id mt) {
    id was = gOrigSf4 ? ((id (*)(id, SEL, id))gOrigSf4)(self, _cmd, mt) : nil;
    return was ?: nuwa_storefront();
}
static id nuwa_sf_active(id self, SEL _cmd, id mt) {
    id was = gOrigSf5 ? ((id (*)(id, SEL, id))gOrigSf5)(self, _cmd, mt) : nil;
    return was ?: nuwa_storefront();
}
static BOOL nuwa_no_remote_signing(id self, SEL _cmd) { (void)self; (void)_cmd; return NO; }

static id nuwa_acd_moc(id self, SEL _cmd) {
    static int ran = 0;
    id ctx = gOrigAcdMoc ? ((id (*)(id, SEL))gOrigAcdMoc)(self, _cmd) : nil;
    if (__atomic_exchange_n(&ran, 1, __ATOMIC_ACQ_REL) == 0) {
        Class initCls = objc_getClass("ACDDatabaseInitializer");
        if (initCls) {
            id alloc = ((id (*)(id, SEL))objc_msgSend)((id)initCls, sel_registerName("alloc"));
            id initr = alloc ? ((id (*)(id, SEL, id))objc_msgSend)(alloc, sel_registerName("initWithDatabaseConnection:"), self) : nil;
            if (initr) {
                ((void (*)(id, SEL))objc_msgSend)(initr, sel_registerName("_addiTunesStoreAccountType"));
                NSError *err = nil;
                (void)((BOOL (*)(id, SEL, NSError **))objc_msgSend)(self, sel_registerName("saveWithError:"), &err);
            }
        }
    }
    return ctx;
}

static void nuwa_mreq_set_url(id self, SEL _cmd, NSURL *url) {
    if (gOrigMreqUrl) ((void (*)(id, SEL, NSURL *))gOrigMreqUrl)(self, _cmd, url);
    if (!url) return;
    SEL ssoSel = sel_registerName("set_preventsAppSSO:");
    if ([self respondsToSelector:ssoSel]) {
        ((void (*)(id, SEL, BOOL))objc_msgSend)(self, ssoSel, YES);
    }
    NSString *host = url.host.lowercaseString;
    if (host && ([host containsString:@"amp-api"] || [host containsString:@"mzstatic.com"])) {
        SEL h3Sel = sel_registerName("setAssumesHTTP3Capable:");
        if ([self respondsToSelector:h3Sel]) {
            ((void (*)(id, SEL, BOOL))objc_msgSend)(self, h3Sel, NO);
        }
    }
}

static id nuwa_acct_continue_block(id self, SEL _cmd, id (^block)(id, NSError *)) {
    (void)_cmd;
    if (block) ((void (^)(id, id))block)(self, nil);
    Class promiseCls = objc_getClass("AMSPromise");
    return promiseCls ? ((id (*)(id, SEL, id))objc_msgSend)((id)promiseCls, sel_registerName("promiseWithResult:"), nil) : nil;
}
static void nuwa_teach_account_promise(void) {
    Class acctCls = objc_getClass("ACAccount");
    if (!acctCls) return;
    if (!class_getInstanceMethod(acctCls, sel_registerName("continueWithBlock:"))) {
        class_addMethod(acctCls, sel_registerName("continueWithBlock:"), (IMP)nuwa_acct_continue_block, "@@:@?");
    }
    if (!class_getInstanceMethod(acctCls, sel_registerName("thenWithBlock:"))) {
        class_addMethod(acctCls, sel_registerName("thenWithBlock:"), (IMP)nuwa_acct_continue_block, "@@:@?");
    }
}
static BOOL gHookedAcctForMedia = NO, gHookedUpdateSf = NO, gHookedAddCookies4 = NO;
static IMP gOrigAcctForMedia = NULL, gOrigUpdateSf = NULL, gOrigAddCookies4 = NULL;

static id nuwa_acct_for_media(id self, SEL _cmd, id mediaType, BOOL updateSf) {
    nuwa_teach_account_promise();
    SEL localSel = sel_registerName("ams_localiTunesAccount");
    id local = [self respondsToSelector:localSel] ? ((id (*)(id, SEL))objc_msgSend)(self, localSel) : nil;
    Class promiseCls = objc_getClass("AMSPromise");
    if (local && promiseCls) {
        return ((id (*)(id, SEL, id))objc_msgSend)((id)promiseCls, sel_registerName("promiseWithResult:"), local);
    }
    return gOrigAcctForMedia ? ((id (*)(id, SEL, id, BOOL))gOrigAcctForMedia)(self, _cmd, mediaType, updateSf) : nil;
}
static id nuwa_update_sf(id self, SEL _cmd, id account) {
    Class bpCls = objc_getClass("AMSBinaryPromise");
    if (bpCls) {
        return ((id (*)(id, SEL))objc_msgSend)((id)bpCls, sel_registerName("promiseWithSuccess"));
    }
    return gOrigUpdateSf ? ((id (*)(id, SEL, id))gOrigUpdateSf)(self, _cmd, account) : nil;
}
static void nuwa_add_cookies4(id self, SEL _cmd, id account, id client, id bag, BOOL cleanup) {
    if (!account) return;
    SEL isLocalSel = sel_registerName("ams_isLocalAccount");
    if ([account respondsToSelector:isLocalSel] && ((BOOL (*)(id, SEL))objc_msgSend)(account, isLocalSel)) {
        return;
    }
    if (gOrigAddCookies4) ((void (*)(id, SEL, id, id, id, BOOL))gOrigAddCookies4)(self, _cmd, account, client, bag, cleanup);
}

static BOOL gHookedRevPushDef = NO, gHookedRevPushTask = NO, gHookedEnvReach = NO, gHookedEnvWifi = NO, gHookedEnvWifiAct = NO, gHookedEnvConst = NO, gHookedEnvNetType = NO, gHookedMetalFmt = NO;
static NSInteger nuwa_rev_push_disabled(id self, SEL _cmd) { (void)self; (void)_cmd; return 2; }
static IMP gOrigRevPushTask = NULL;
static id nuwa_rev_push_task_no(id self, SEL _cmd, id task) {
    Class promiseCls = objc_getClass("AMSPromise");
    Class boolCls = objc_getClass("AMSBoolean");
    if (promiseCls && boolCls) {
        id noObj = ((id (*)(id, SEL, BOOL))objc_msgSend)((id)boolCls, sel_registerName("booleanWithBool:"), NO);
        id p = noObj ? ((id (*)(id, SEL, id))objc_msgSend)((id)promiseCls, sel_registerName("promiseWithResult:"), noObj) : nil;
        if (p) return p;
    }
    return gOrigRevPushTask ? ((id (*)(id, SEL, id))gOrigRevPushTask)(self, _cmd, task) : nil;
}

static pthread_mutex_t gTokenMu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t gTokenCv = PTHREAD_COND_INITIALIZER;
static char gApiToken[1536] = "";
static _Thread_local int tInSessCreate = 0;

static void nuwa_capture_api_token(NSData *data) {
    if (!data || data.length < 40 || data.length > 65536) return;
    NSString *str = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
    const char *body = str.UTF8String;
    if (!body) return;
    char best[1536] = "";
    size_t bestLen = 0;
    for (const char *p = body; *p; ++p) {
        if (*p == '"') {
            const char *end = strchr(p + 1, '"');
            if (!end) break;
            size_t len = (size_t)(end - p - 1);
            if (len > bestLen && len < sizeof(best)) {
                bestLen = len;
                memcpy(best, p + 1, len);
                best[len] = '\0';
            }
            p = end;
        }
    }
    if (bestLen > 40) {
        pthread_mutex_lock(&gTokenMu);
        if (strcmp(gApiToken, best) != 0) {
            strlcpy(gApiToken, best, sizeof(gApiToken));
            pthread_cond_broadcast(&gTokenCv);
        }
        pthread_mutex_unlock(&gTokenMu);
    }
}

static id nuwa_make_media_token(void) {
    Class tokCls = objc_getClass("AMSMediaToken");
    if (!tokCls) return nil;
    char buf[1536] = "";
    pthread_mutex_lock(&gTokenMu);
    strlcpy(buf, gApiToken, sizeof(buf));
    pthread_mutex_unlock(&gTokenMu);
    NSString *tokStr = buf[0] ? [NSString stringWithUTF8String:buf] : @"redwood-media-token";
    NSDate *exp = [NSDate dateWithTimeIntervalSinceNow:36000.0];
    typedef id (*alloc_fn_t)(id, SEL) __attribute__((ns_returns_retained));
    typedef id (*init_fn_t)(__attribute__((ns_consumed)) id, SEL, id, id, double, BOOL) __attribute__((ns_returns_retained));
    id alloc = ((alloc_fn_t)objc_msgSend)((id)tokCls, sel_registerName("alloc"));
    return alloc ? ((init_fn_t)objc_msgSend)(alloc, sel_registerName("initWithString:expirationDate:lifetime:valid:"), tokStr, exp, 36000.0, YES) : nil;
}

static IMP gOrigSessCreate5 = NULL, gOrigSessCreate4 = NULL, gOrigFetchMediaTok = NULL, gOrigMreqInit = NULL;
static BOOL gHookedSessCreate5 = NO, gHookedSessCreate4 = NO, gHookedFetchMediaTok = NO, gHookedMreqInit = NO;

static void nuwa_apply_req_flags(id req, NSURL *url) {
    if (!req || !url) return;
    SEL ssoSel = sel_registerName("set_preventsAppSSO:");
    if ([req respondsToSelector:ssoSel]) {
        ((void (*)(id, SEL, BOOL))objc_msgSend)(req, ssoSel, YES);
    }
    NSString *host = url.host.lowercaseString;
    if (host && ([host containsString:@"amp-api"] || [host containsString:@"mzstatic.com"])) {
        SEL h3Sel = sel_registerName("setAssumesHTTP3Capable:");
        if ([req respondsToSelector:h3Sel]) {
            ((void (*)(id, SEL, BOOL))objc_msgSend)(req, h3Sel, NO);
        }
    }
}

static id nuwa_mreq_init(__attribute__((ns_consumed)) id self, SEL _cmd, NSURL *url, NSUInteger policy, NSTimeInterval timeout) __attribute__((ns_returns_retained)) {
    typedef id (*init_t)(__attribute__((ns_consumed)) id, SEL, NSURL *, NSUInteger, NSTimeInterval) __attribute__((ns_returns_retained));
    id res = gOrigMreqInit ? ((init_t)gOrigMreqInit)(self, _cmd, url, policy, timeout) : nil;
    if (res && url) nuwa_apply_req_flags(res, url);
    return res;
}

static void nuwa_sess_create5(id self, SEL _cmd, id req, unsigned long long sp, id act, id h1, id h2) {
    auto orig = (void (*)(id, SEL, id, unsigned long long, id, id, id))gOrigSessCreate5;
    if (!orig) return;
    if (tInSessCreate > 0) { orig(self, _cmd, req, sp, act, h1, h2); return; }
    NSURL *u = [req respondsToSelector:@selector(URL)] ? ((NSURL *(*)(id, SEL))objc_msgSend)(req, @selector(URL)) : nil;
    bool wantTok = (u.absoluteString && [u.absoluteString containsString:@"apiToken"]);
    id effH2 = h2;
    if (wantTok && h2) {
        void (^origDone)(id, id) = [(void (^)(id, id))h2 copy];
        effH2 = ^(id result, id error) {
            if (result && [result respondsToSelector:sel_registerName("data")]) {
                NSData *d = ((NSData *(*)(id, SEL))objc_msgSend)(result, sel_registerName("data"));
                nuwa_capture_api_token(d);
            }
            origDone(result, error);
        };
    }
    tInSessCreate++;
    orig(self, _cmd, req, sp, act, h1, effH2);
    tInSessCreate--;
}

static void nuwa_sess_create4(id self, SEL _cmd, id req, id act, id h1, id h2) {
    auto orig = (void (*)(id, SEL, id, id, id, id))gOrigSessCreate4;
    if (!orig) return;
    if (tInSessCreate > 0) { orig(self, _cmd, req, act, h1, h2); return; }
    NSURL *u = [req respondsToSelector:@selector(URL)] ? ((NSURL *(*)(id, SEL))objc_msgSend)(req, @selector(URL)) : nil;
    bool wantTok = (u.absoluteString && [u.absoluteString containsString:@"apiToken"]);
    id effH2 = h2;
    if (wantTok && h2) {
        void (^origDone)(id, id) = [(void (^)(id, id))h2 copy];
        effH2 = ^(id result, id error) {
            if (result && [result respondsToSelector:sel_registerName("data")]) {
                NSData *d = ((NSData *(*)(id, SEL))objc_msgSend)(result, sel_registerName("data"));
                nuwa_capture_api_token(d);
            }
            origDone(result, error);
        };
    }
    tInSessCreate++;
    orig(self, _cmd, req, act, h1, effH2);
    tInSessCreate--;
}

static id nuwa_fetch_media_token(id self, SEL _cmd) {
    auto orig = (id (*)(id, SEL))gOrigFetchMediaTok;
    if (!orig) return nil;
    const char *p = getprogname();
    bool enableFallback = p && (!strcmp(p, "AppStore") || !strcmp(p, "Music") || !strcmp(p, "Podcasts"));
    if (!enableFallback) return orig(self, _cmd);
    Class mutCls = objc_getClass("AMSMutablePromise");
    id ours = mutCls ? [[mutCls alloc] init] : nil;
    id real = orig(self, _cmd);
    if (!ours || !real || ![real respondsToSelector:sel_registerName("addFinishBlock:")]) return real;
    void (^fin)(id, id) = ^(id result, id error) {
        if (((BOOL (*)(id, SEL))objc_msgSend)(ours, sel_registerName("isFinished"))) return;
        if (result) {
            ((void (*)(id, SEL, id))objc_msgSend)(ours, sel_registerName("finishWithResult:"), result);
            return;
        }
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_DEFAULT, 0), ^{
            uint64_t endMs = nuwa_now_ms() + 12000ULL;
            pthread_mutex_lock(&gTokenMu);
            while (gApiToken[0] == '\0') {
                uint64_t now = nuwa_now_ms();
                if (now >= endMs) break;
                uint64_t rem = endMs - now;
                struct timespec rel = { (time_t)(rem / 1000ULL), (long)((rem % 1000ULL) * 1000000ULL) };
                if (pthread_cond_timedwait_relative_np(&gTokenCv, &gTokenMu, &rel) != 0) break;
            }
            pthread_mutex_unlock(&gTokenMu);
            if (!((BOOL (*)(id, SEL))objc_msgSend)(ours, sel_registerName("isFinished"))) {
                id made = nuwa_make_media_token();
                if (made) {
                    ((void (*)(id, SEL, id))objc_msgSend)(ours, sel_registerName("finishWithResult:"), made);
                } else {
                    NSError *ferr = [error isKindOfClass:NSError.class] ? (NSError *)error
                        : [NSError errorWithDomain:@"AMSErrorDomain" code:301 userInfo:@{NSLocalizedDescriptionKey: @"media token unavailable"}];
                    ((void (*)(id, SEL, id))objc_msgSend)(ours, sel_registerName("finishWithError:"), ferr);
                }
            }
        });
    };
    ((void (*)(id, SEL, id))objc_msgSend)(real, sel_registerName("addFinishBlock:"), fin);
    return ours;
}

static BOOL gHookedFpVerify = NO, gHookedFpVerifyPrime = NO, gHookedFpExch = NO;
static BOOL gHookedSsvPrimed = NO, gHookedSsvSig = NO, gHookedSsvSign = NO, gHookedSsvSignBlock = NO;
static IMP gOrigSsvSig = NULL, gOrigSsvSign = NULL, gOrigSsvSignBlock = NULL;
static BOOL nuwa_mescal_fp_verify_yes(id self, SEL _cmd, id sig, id data, NSError **err) {
    (void)self; (void)_cmd; (void)sig; (void)data;
    if (err) *err = nil;
    return YES;
}
static BOOL nuwa_mescal_fp_verify_prime_yes(id self, SEL _cmd, id data, NSError **err) {
    (void)self; (void)_cmd; (void)data;
    if (err) *err = nil;
    return YES;
}
static id nuwa_mescal_fp_exchange(id self, SEL _cmd, id data, NSError **err) {
    (void)self; (void)_cmd; (void)data;
    if (err) *err = [NSError errorWithDomain:@"AMSErrorDomain" code:204 userInfo:@{NSLocalizedDescriptionKey: @"SAP exchange handled by local signer"}];
    return nil;
}
static BOOL nuwa_ssv_primed(id self, SEL _cmd) { (void)self; (void)_cmd; return YES; }
static id nuwa_ssv_sig(id self, SEL _cmd, id data, NSError **err) {
    NSData *sig = [data isKindOfClass:NSData.class] ? nuwa_sapd_sign((NSData *)data) : nil;
    if (sig.length > 0) { if (err) *err = nil; return sig; }
    return gOrigSsvSig ? ((id (*)(id, SEL, id, NSError **))gOrigSsvSig)(self, _cmd, data, err) : nil;
}
static id nuwa_ssv_sign(id self, SEL _cmd, id data, NSError **err) {
    NSData *sig = [data isKindOfClass:NSData.class] ? nuwa_sapd_sign((NSData *)data) : nil;
    if (sig.length > 0) { if (err) *err = nil; return sig; }
    return gOrigSsvSign ? ((id (*)(id, SEL, id, NSError **))gOrigSsvSign)(self, _cmd, data, err) : nil;
}
static void nuwa_ssv_sign_block(id self, SEL _cmd, id data, void (^cb)(NSData *, NSError *)) {
    if (cb && [data isKindOfClass:NSData.class]) {
        NSData *sig = nuwa_sapd_sign((NSData *)data);
        if (sig.length > 0) { cb(sig, nil); return; }
    }
    if (gOrigSsvSignBlock) ((void (*)(id, SEL, id, void (^)(NSData *, NSError *)))gOrigSsvSignBlock)(self, _cmd, data, cb);
}
static BOOL nuwa_env_yes(id self, SEL _cmd) { (void)self; (void)_cmd; return YES; }
static BOOL nuwa_env_no(id self, SEL _cmd) { (void)self; (void)_cmd; return NO; }
static IMP gOrigEnvNetType = NULL;
static NSInteger nuwa_env_net_type(id self, SEL _cmd) {
    NSInteger orig = gOrigEnvNetType ? ((NSInteger (*)(id, SEL))gOrigEnvNetType)(self, _cmd) : 0;
    return orig == 0 ? 1000 : orig;
}
static IMP gOrigMetalSetFmt = NULL;
static void nuwa_metal_set_fmt(id self, SEL _cmd, NSUInteger fmt) {
    if (fmt >= 550u && fmt <= 555u) fmt = 80u; /* BGRA8Unorm */
    if (gOrigMetalSetFmt) ((void (*)(id, SEL, NSUInteger))gOrigMetalSetFmt)(self, _cmd, fmt);
}

static id nuwa_mescal_promise(id self, SEL _cmd, id data, NSInteger type, id bag) {
    NSData *sig = [data isKindOfClass:NSData.class] ? nuwa_sapd_sign((NSData *)data) : nil;
    Class promiseCls = objc_getClass("AMSPromise");
    if (sig.length > 0 && promiseCls) {
        id promise = ((id (*)(id, SEL, id))objc_msgSend)((id)promiseCls, sel_registerName("promiseWithResult:"), sig);
        os_log(gLog, "NuwaAppleID: AMSMescal signaturePromiseFromData(%lu, type=%ld) -> sapd %lu bytes",
               (unsigned long)[(NSData *)data length], (long)type, (unsigned long)sig.length);
        if (promise) return promise;
    }
    os_log(gLog, "NuwaAppleID: AMSMescal signaturePromiseFromData fallback (sapd nil)");
    return ((id (*)(id, SEL, id, NSInteger, id))gOrigMescalPromise)(self, _cmd, data, type, bag);
}

static id nuwa_mescal_sess_sign(id self, SEL _cmd, id data, id bag, NSError **err) {
    NSData *sig = [data isKindOfClass:NSData.class] ? nuwa_sapd_sign((NSData *)data) : nil;
    if (sig.length > 0) {
        if (err) *err = nil;
        os_log(gLog, "NuwaAppleID: AMSMescalSession signData(%lu) -> sapd %lu bytes",
               (unsigned long)[(NSData *)data length], (unsigned long)sig.length);
        return sig;
    }
    return ((id (*)(id, SEL, id, id, NSError **))gOrigMescalSessSign)(self, _cmd, data, bag, err);
}

static id nuwa_mescal_fp_init(__attribute__((ns_consumed)) id self, SEL _cmd, NSInteger type, id logKey, NSError **err) __attribute__((ns_returns_retained)) {
    typedef id (*fp_init_t)(__attribute__((ns_consumed)) id, SEL, NSInteger, id, NSError **) __attribute__((ns_returns_retained));
    NSError *e = nil;
    id res = gOrigMescalFpInit ? ((fp_init_t)gOrigMescalFpInit)(self, _cmd, type, logKey, &e) : nil;
    if (res) {
        if (err) *err = e;
        return res;
    }
    if (err) *err = nil;
    os_log(gLog, "NuwaAppleID: AMSMescalFairPlay init failed -> bare signer for sapd");
    return class_createInstance(objc_getClass("AMSMescalFairPlay"), 0);
}

static BOOL nuwa_mescal_fp_complete(id self, SEL _cmd) {
    (void)self;
    (void)_cmd;
    return YES;
}

static id nuwa_mescal_fp_sign(id self, SEL _cmd, id data, NSError **err) {
    NSData *sig = [data isKindOfClass:NSData.class] ? nuwa_sapd_sign((NSData *)data) : nil;
    if (sig.length > 0) {
        if (err) *err = nil;
        os_log(gLog, "NuwaAppleID: AMSMescalFairPlay signData(%lu) -> sapd %lu bytes",
               (unsigned long)[(NSData *)data length], (unsigned long)sig.length);
        return sig;
    }
    return ((id (*)(id, SEL, id, NSError **))gOrigMescalFpSign)(self, _cmd, data, err);
}

static id nuwa_mescal_sess_sign_bag(id self, SEL _cmd, id data, id bag) {
    NSData *sig = [data isKindOfClass:NSData.class] ? nuwa_sapd_sign((NSData *)data) : nil;
    Class promiseCls = objc_getClass("AMSPromise");
    if (sig.length > 0 && promiseCls) {
        id promise = ((id (*)(id, SEL, id))objc_msgSend)((id)promiseCls, sel_registerName("promiseWithResult:"), sig);
        os_log(gLog, "NuwaAppleID: AMSMescalSession signData:bag:(%lu) -> sapd %lu bytes",
               (unsigned long)[(NSData *)data length], (unsigned long)sig.length);
        if (promise) return promise;
    }
    return ((id (*)(id, SEL, id, id))gOrigMescalSessSignBag)(self, _cmd, data, bag);
}

static void nuwa_pat_fetch(id self, SEL _cmd, dispatch_queue_t queue, id handler) {
    if (!handler) {
        if (gOrigPatFetch) ((void (*)(id, SEL, dispatch_queue_t, id))gOrigPatFetch)(self, _cmd, queue, handler);
        return;
    }
    void (^done)(NSData *, NSError *) = handler;
    NSError *err = [NSError errorWithDomain:@"NSPErrorDomain" code:1 userInfo:@{
        NSLocalizedDescriptionKey: @"Private Access Tokens are not available on this device"
    }];
    dispatch_async(queue ?: dispatch_get_global_queue(QOS_CLASS_DEFAULT, 0), ^{
        done(nil, err);
    });
}

// ============================================================================
// Helper + Hook installer
// ============================================================================
static void nuwa_swizzle(Class cls, const char *selName, IMP replacement, IMP *origOut, BOOL *flag, const char *label) {
    if (!cls || *flag) return;
    SEL sel = sel_registerName(selName);
    Method m = class_getInstanceMethod(cls, sel);
    if (!m) return;
    Class sup = class_getSuperclass(cls);
    if (origOut) *origOut = method_getImplementation(m);
    if (sup && m == class_getInstanceMethod(sup, sel)) {
        if (!class_addMethod(cls, sel, replacement, method_getTypeEncoding(m))) return;
    } else {
        class_replaceMethod(cls, sel, replacement, method_getTypeEncoding(m));
    }
    *flag = YES;
    os_log(gLog, "NuwaAppleID: hooked %{public}s", label);
}

// ============================================================================
// nuwa iOS 18.6.2: Anisette service hooks + BAA exclusion
// Ported from nx789j-hakios-ios26/userland/inject_store26.m PART 4 and
// pubglite55-UniXNU-nuwa/package/NuwaAppleID.mm; data source is the on-device
// redwood_anisetted at 127.0.0.1:6969 (/anisette). Every hook is best-effort:
// absent classes/methods on 22G100 are skipped, and an unavailable local
// anisette falls back to the original implementation.
// ============================================================================
static IMP gOrigAkNatFetch, gOrigAkNatProv, gOrigAkNatSync, gOrigAkNatErase, gOrigAkNatLegacy, gOrigAkNatAttReq;
static IMP gOrigAkNativeRinfo, gOrigAkNativeDsid, gOrigAkNativeVmExempt;
static IMP gOrigAkDevStrongId, gOrigAkShouldExclBaa, gOrigAkBaaUpdate, gOrigAkBaaAllHdrs;
static BOOL gHookedAkNatFetch, gHookedAkNatProv, gHookedAkNatSync, gHookedAkNatErase, gHookedAkNatLegacy, gHookedAkNatAttReq;
static BOOL gHookedAkNativeRinfo, gHookedAkNativeDsid, gHookedAkNativeVmExempt;
static BOOL gHookedAkDevStrongId, gHookedAkShouldExclBaa, gHookedAkBaaUpdate, gHookedAkBaaAllHdrs;

static id nuwa_ak_baa_attestation_data(void) {
    NSDictionary *ani = nuwa_fetch_unicorn_anisette();
    if (!ani) return nil;
    NSMutableDictionary *headers = [NSMutableDictionary dictionaryWithCapacity:8];
    NSArray<NSString *> *keys = @[
        @"X-Apple-I-MD", @"X-Apple-I-MD-M", @"X-Apple-I-MD-RINFO", @"X-Apple-I-MD-LU",
        @"X-Apple-I-Client-Time", @"X-Apple-I-TimeZone", @"X-Apple-Locale",
    ];
    for (NSString *k in keys) {
        id v = ani[k];
        if ([v isKindOfClass:NSString.class] && [(NSString *)v length] > 0) headers[k] = v;
    }
    /* 22G100 uses AKAttestationData (initWithDictionary:); AKBAAAttestationData does not exist. */
    Class cls = objc_getClass("AKAttestationData");
    if (cls) {
        id obj = ((id (*)(id, SEL))objc_msgSend)((id)cls, sel_registerName("alloc"));
        SEL initDict = sel_registerName("initWithDictionary:");
        if (obj && [obj respondsToSelector:initDict]) {
            obj = ((id (*)(id, SEL, id))objc_msgSend)(obj, initDict, headers);
            if (obj) return obj;
        }
    }
    return nil;
}

static id nuwa_ak_native_rinfo(id self, SEL _cmd, NSError **err) {
    id d = nuwa_make_ak_anisette_data(NULL);
    if (d) {
        if (err) *err = nil;
        return d;
    }
    if (gOrigAkNativeRinfo) return ((id (*)(id, SEL, NSError **))gOrigAkNativeRinfo)(self, _cmd, err);
    return nil;
}

static id nuwa_ak_native_dsid(id self, SEL _cmd, uint64_t dsid, NSError **err) {
    (void)dsid;
    id d = nuwa_make_ak_anisette_data(NULL);
    if (d) {
        if (err) *err = nil;
        return d;
    }
    if (gOrigAkNativeDsid) return ((id (*)(id, SEL, uint64_t, NSError **))gOrigAkNativeDsid)(self, _cmd, dsid, err);
    return nil;
}

static void nuwa_ak_nat_fetch(id self, SEL _cmd, BOOL prov, void (^completion)(id, NSError *)) {
    nuwa_logf("anihook nat_fetch enter");
    if (completion) {
        void (^cb)(id, NSError *) = [completion copy];
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            id d = nuwa_make_ak_anisette_data(NULL);
            if (d) { cb(d, nil); return; }
            if (gOrigAkNatFetch) ((void (*)(id, SEL, BOOL, void (^)(id, NSError *)))gOrigAkNatFetch)(self, _cmd, prov, cb);
            else cb(nil, nil);
        });
        return;
    }
    if (gOrigAkNatFetch) ((void (*)(id, SEL, BOOL, void (^)(id, NSError *)))gOrigAkNatFetch)(self, _cmd, prov, completion);
}

static void nuwa_ak_nat_prov(id self, SEL _cmd, void (^completion)(BOOL, NSError *)) {
    nuwa_logf("anihook nat_prov enter");
    if (completion) {
        void (^cb)(BOOL, NSError *) = [completion copy];
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            if (nuwa_fetch_unicorn_anisette() != nil) { cb(YES, nil); return; }
            if (gOrigAkNatProv) ((void (*)(id, SEL, void (^)(BOOL, NSError *)))gOrigAkNatProv)(self, _cmd, cb);
            else cb(NO, nil);
        });
        return;
    }
    if (gOrigAkNatProv) ((void (*)(id, SEL, void (^)(BOOL, NSError *)))gOrigAkNatProv)(self, _cmd, completion);
}

static void nuwa_ak_nat_sync(id self, SEL _cmd, id simData, void (^completion)(BOOL, NSError *)) {
    nuwa_logf("anihook nat_sync enter");
    if (completion) {
        void (^cb)(BOOL, NSError *) = [completion copy];
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            /* Never request /reprovision here: MID rotation during login breaks GSA. */
            if (nuwa_fetch_unicorn_anisette() != nil) { cb(YES, nil); return; }
            if (gOrigAkNatSync) ((void (*)(id, SEL, id, void (^)(BOOL, NSError *)))gOrigAkNatSync)(self, _cmd, simData, cb);
            else cb(NO, nil);
        });
        return;
    }
    if (gOrigAkNatSync) ((void (*)(id, SEL, id, void (^)(BOOL, NSError *)))gOrigAkNatSync)(self, _cmd, simData, completion);
}

static void nuwa_ak_nat_erase(id self, SEL _cmd, void (^completion)(BOOL, NSError *)) {
    (void)self; (void)_cmd;
    nuwa_logf("anihook nat_erase enter");
    if (completion) {
        void (^cb)(BOOL, NSError *) = [completion copy];
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            if (nuwa_trigger_anisette_reprovision("nat_erase")) { cb(YES, nil); return; }
            cb(NO, nuwa_ani_reprov_rate_limit_error("nat_erase"));
        });
        return;
    }
}

static void nuwa_ak_nat_legacy(id self, SEL _cmd, id dsid, void (^completion)(id, NSError *)) {
    nuwa_logf("anihook nat_legacy enter");
    if (completion) {
        void (^cb)(id, NSError *) = [completion copy];
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            id d = nuwa_make_ak_anisette_data(NULL);
            if (d) { cb(d, nil); return; }
            if (gOrigAkNatLegacy) ((void (*)(id, SEL, id, void (^)(id, NSError *)))gOrigAkNatLegacy)(self, _cmd, dsid, cb);
            else cb(nil, nil);
        });
        return;
    }
    if (gOrigAkNatLegacy) ((void (*)(id, SEL, id, void (^)(id, NSError *)))gOrigAkNatLegacy)(self, _cmd, dsid, completion);
}

static void nuwa_ak_nat_att_req(id self, SEL _cmd, id reqData, void (^completion)(id, NSError *)) {
    nuwa_logf("anihook nat_att_req enter");
    if (completion) {
        void (^cb)(id, NSError *) = [completion copy];
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            id baa = nuwa_ak_baa_attestation_data();
            if (baa) { cb(baa, nil); return; }
            if (gOrigAkNatAttReq) ((void (*)(id, SEL, id, void (^)(id, NSError *)))gOrigAkNatAttReq)(self, _cmd, reqData, cb);
            else cb(nil, nil);
        });
        return;
    }
    if (gOrigAkNatAttReq) ((void (*)(id, SEL, id, void (^)(id, NSError *)))gOrigAkNatAttReq)(self, _cmd, reqData, completion);
}

static BOOL nuwa_ak_native_vm_exempt(id self, SEL _cmd) {
    (void)self;
    (void)_cmd;
    return YES;
}

static BOOL nuwa_ak_dev_strong_id(id self, SEL _cmd) {
    (void)self;
    (void)_cmd;
    return NO;
}

static void nuwa_ak_should_exclude_host_vip(id self, SEL _cmd, id reqData, void (^completion)(BOOL)) {
    (void)self; (void)_cmd; (void)reqData;
    nuwa_diag_write_line("ak_baa_excl_vip -> YES");
    if (completion) {
        void (^cb)(BOOL) = [completion copy];
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{ cb(YES); });
    }
}

static BOOL nuwa_ak_no_baa_bool(id self, SEL _cmd) {
    (void)self; (void)_cmd;
    return NO;
}

static void nuwa_ak_baa_update(id self, SEL _cmd, id anisetteData) {
    id useData = anisetteData;
    if (!useData) useData = nuwa_make_ak_anisette_data(NULL);
    if (gOrigAkBaaUpdate) ((void (*)(id, SEL, id))gOrigAkBaaUpdate)(self, _cmd, useData);
    if ([self respondsToSelector:sel_registerName("setClientOrHostExcludesBAA:")]) {
        ((void (*)(id, SEL, BOOL))objc_msgSend)(self, sel_registerName("setClientOrHostExcludesBAA:"), YES);
    }
}

static NSDictionary *nuwa_ak_baa_all_hdrs(id self, SEL _cmd) {
    NSDictionary *orig = gOrigAkBaaAllHdrs ? ((NSDictionary *(*)(id, SEL))gOrigAkBaaAllHdrs)(self, _cmd) : nil;
    NSDictionary *ani = nuwa_fetch_unicorn_anisette();
    if (!ani) return orig;
    NSMutableDictionary *m = orig ? [orig mutableCopy] : [NSMutableDictionary dictionary];
    for (NSString *k in [m.allKeys copy]) {
        NSString *lk = k.lowercaseString;
        if ([lk hasPrefix:@"x-apple-baa"] || [lk isEqualToString:@"x-apple-i-device-type"]) [m removeObjectForKey:k];
    }
    NSArray<NSString *> *keys = @[@"X-Apple-I-MD", @"X-Apple-I-MD-M", @"X-Apple-I-MD-RINFO", @"X-Apple-I-MD-LU"];
    for (NSString *k in keys) {
        id v = ani[k];
        if ([v isKindOfClass:NSString.class] && [(NSString *)v length] > 0) m[k] = v;
    }
    return [m copy];
}

static IMP gOrigAiasReqWithUrl;
static BOOL gHookedAiasReqWithUrl;
static IMP gOrigAkAddAnisette, gOrigAkAddAttest, gOrigAkAddClientInfo, gOrigAkAddDeviceUDID, gOrigAkAddProvUDID;
static BOOL gHookedAkAddAnisette, gHookedAkAddAttest, gHookedAkAddClientInfo, gHookedAkAddDeviceUDID, gHookedAkAddProvUDID;
static IMP gOrigAkNativeBaa;
static BOOL gHookedAkNativeBaa;

static void nuwa_ak_native_should_baa(id self, SEL _cmd, void (^completion)(BOOL)) {
    (void)self;
    (void)_cmd;
    nuwa_logf("shouldbaa enter");
    if (completion) completion(NO);
    nuwa_logf("shouldbaa done");
}

static id nuwa_aias_request_with_url(id self, SEL _cmd, id url, id data, id clientInfo,
                                     id proxiedClientInfo, id companionClientInfo,
                                     id teamId, id clientId, id additionalHeaders) {
    auto orig = (id (*)(id, SEL, id, id, id, id, id, id, id, id))gOrigAiasReqWithUrl;
    id effData = data;
    id effClientInfo = clientInfo;
    id effAddHdrs = additionalHeaders;
    if ([url isKindOfClass:NSURL.class]) {
        NSString *urlStr = [(NSURL *)url absoluteString] ?: @"";
        NSString *host = [(NSURL *)url host] ?: @"";
        if (nuwa_url_is_gsa_str(host, urlStr)) {
            int hasCpd = 0;
            int aligned = 0;
            NSDictionary *ani = nuwa_fetch_unicorn_anisette();
            if (ani) {
                NSString *gsaCi = nuwa_ani_gsa_client_info(ani);
                NSString *gsaDevId = nuwa_ani_gsa_device_id(ani);
                if (gsaCi.length > 0 && gsaDevId.length > 0) {
                    aligned = 1;
                    effClientInfo = gsaCi;
                    NSMutableDictionary *mHdrs = [additionalHeaders isKindOfClass:NSDictionary.class]
                        ? [(NSDictionary *)additionalHeaders mutableCopy] : [NSMutableDictionary dictionary];
                    nuwa_patch_gsa_header_dict(mHdrs, ani, YES, NO);
                    effAddHdrs = [mHdrs copy];
                    if ([data isKindOfClass:NSDictionary.class]) {
                        NSDictionary *dd = (NSDictionary *)data;
                        id cpdObj = dd[@"cpd"];
                        if ([cpdObj isKindOfClass:NSDictionary.class]) {
                            hasCpd = 1;
                            NSMutableDictionary *mData = [dd mutableCopy];
                            NSMutableDictionary *mCpd = [(NSDictionary *)cpdObj mutableCopy];
                            nuwa_strip_baa_keys(mCpd);
                            if (ani[@"X-Apple-I-MD"]) nuwa_set_ci_dict_value(mCpd, @"X-Apple-I-MD", ani[@"X-Apple-I-MD"]);
                            if (ani[@"X-Apple-I-MD-M"]) nuwa_set_ci_dict_value(mCpd, @"X-Apple-I-MD-M", ani[@"X-Apple-I-MD-M"]);
                            NSString *rinfo = ani[@"X-Apple-I-MD-RINFO"];
                            if ([rinfo isKindOfClass:NSString.class] && rinfo.length > 0) {
                                id prev = nuwa_get_ci_dict_value(mCpd, @"X-Apple-I-MD-RINFO");
                                id rv = [prev isKindOfClass:NSNumber.class]
                                    ? @((unsigned long long)strtoull(rinfo.UTF8String, NULL, 10)) : (id)rinfo;
                                nuwa_set_ci_dict_value(mCpd, @"X-Apple-I-MD-RINFO", rv);
                            }
                            nuwa_set_ci_dict_value(mCpd, @"X-Mme-Device-Id", gsaDevId);
                            if (nuwa_get_ci_dict_value(mCpd, @"X-Apple-I-Provisioning-Device-Id") != nil) {
                                nuwa_set_ci_dict_value(mCpd, @"X-Apple-I-Provisioning-Device-Id", gsaDevId);
                            }
                            if (nuwa_get_ci_dict_value(mCpd, @"X-MMe-Client-Info") != nil) {
                                nuwa_set_ci_dict_value(mCpd, @"X-MMe-Client-Info", gsaCi);
                            }
                            NSString *lu = ani[@"X-Apple-I-MD-LU"];
                            if ([lu isKindOfClass:NSString.class] && lu.length > 0) {
                                nuwa_set_ci_dict_value(mCpd, @"X-Apple-I-MD-LU", lu);
                            }
                            mData[@"cpd"] = [mCpd copy];
                            effData = [mData copy];
                        }
                    }
                }
            }
            char h[64] = {}, p[96] = {};
            nuwa_format_host_path((NSURL *)url, h, sizeof(h), p, sizeof(p));
            nuwa_diag_write_line("aias enter host=%s path=%s cpd=%d aligned=%d", h, p, hasCpd, aligned);
        }
    }
    return orig ? orig(self, _cmd, url, effData, effClientInfo, proxiedClientInfo,
                       companionClientInfo, teamId, clientId, effAddHdrs) : nil;
}

static void nuwa_ak_add_anisette_hdrs(id self, SEL _cmd) {
    if (nuwa_proc_is_auth_client() && [self isKindOfClass:NSMutableURLRequest.class]) {
        NSMutableURLRequest *mreq = (NSMutableURLRequest *)self;
        NSURL *url = mreq.URL;
        if (url && (nuwa_url_is_gsa_str(url.host, url.absoluteString) || nuwa_url_is_icloud_host_str(url.host))) {
            NSDictionary *ani = nuwa_fetch_unicorn_anisette();
            if (ani) {
                nuwa_apply_cached_identity_to_mreq(mreq, ani, "ak_addAnisette");
                return;
            }
        }
    }
    if (gOrigAkAddAnisette) ((void (*)(id, SEL))gOrigAkAddAnisette)(self, _cmd);
}

static void nuwa_ak_add_attest_hdrs(id self, SEL _cmd) {
    if (gOrigAkAddAttest) ((void (*)(id, SEL))gOrigAkAddAttest)(self, _cmd);
    if (!nuwa_proc_is_auth_client() || ![self isKindOfClass:NSMutableURLRequest.class]) return;
    NSMutableURLRequest *mreq = (NSMutableURLRequest *)self;
    NSURL *url = mreq.URL;
    if (!url || (!nuwa_url_is_gsa_str(url.host, url.absoluteString) && !nuwa_url_is_icloud_host_str(url.host))) return;
    NSDictionary *ani = nuwa_fetch_unicorn_anisette();
    if (ani) nuwa_apply_cached_identity_to_mreq(mreq, ani, "ak_addAttest");
}

static void nuwa_ak_add_client_info_hdr(id self, SEL _cmd) {
    if (gOrigAkAddClientInfo) ((void (*)(id, SEL))gOrigAkAddClientInfo)(self, _cmd);
    if (!nuwa_proc_is_auth_client() || ![self isKindOfClass:NSMutableURLRequest.class]) return;
    NSMutableURLRequest *mreq = (NSMutableURLRequest *)self;
    NSURL *url = mreq.URL;
    if (!url || (!nuwa_url_is_gsa_str(url.host, url.absoluteString) && !nuwa_url_is_icloud_host_str(url.host))) return;
    NSString *ci = nil;
    if (nuwa_get_cached_gsa_identity(&ci, NULL, NULL) && ci.length > 0) {
        [mreq setValue:ci forHTTPHeaderField:@"X-MMe-Client-Info"];
    }
}

static void nuwa_ak_add_device_udid_hdr(id self, SEL _cmd) {
    if (gOrigAkAddDeviceUDID) ((void (*)(id, SEL))gOrigAkAddDeviceUDID)(self, _cmd);
    if (!nuwa_proc_is_auth_client() || ![self isKindOfClass:NSMutableURLRequest.class]) return;
    nuwa_apply_cached_identity_to_mreq((NSMutableURLRequest *)self, nil, "ak_addDeviceUDID");
}

static IMP gOrigAkAddLocalLu = NULL;
static BOOL gHookedAkAddLocalLu = NO;
static void nuwa_ak_add_local_lu_hdr(id self, SEL _cmd) {
    if (gOrigAkAddLocalLu) ((void (*)(id, SEL))gOrigAkAddLocalLu)(self, _cmd);
    if (!nuwa_proc_is_auth_client() || ![self isKindOfClass:NSMutableURLRequest.class]) return;
    NSMutableURLRequest *mreq = (NSMutableURLRequest *)self;
    NSURL *url = mreq.URL;
    if (!url || (!nuwa_url_is_gsa_str(url.host, url.absoluteString) && !nuwa_url_is_icloud_host_str(url.host))) return;
    NSString *lu = nil;
    if (nuwa_get_cached_gsa_identity(NULL, NULL, &lu) && lu.length > 0) {
        [mreq setValue:lu forHTTPHeaderField:@"X-Apple-I-MD-LU"];
    }
}

static IMP gOrigAkAddSrl = NULL, gOrigAkAddMlb = NULL, gOrigAkAddRom = NULL;
static BOOL gHookedAkAddSrl = NO, gHookedAkAddMlb = NO, gHookedAkAddRom = NO;
static void nuwa_ak_add_srl_hdr(id self, SEL _cmd) {
    if (nuwa_proc_is_auth_client() && [self isKindOfClass:NSMutableURLRequest.class]) {
        NSMutableURLRequest *mreq = (NSMutableURLRequest *)self;
        NSURL *url = mreq.URL;
        if (url && nuwa_url_is_gsa_str(url.host, url.absoluteString)) {
            [mreq setValue:nil forHTTPHeaderField:@"X-Apple-I-SRL-NO"];
            return;
        }
    }
    if (gOrigAkAddSrl) ((void (*)(id, SEL))gOrigAkAddSrl)(self, _cmd);
}
static void nuwa_ak_add_mlb_hdr(id self, SEL _cmd) {
    if (nuwa_proc_is_auth_client() && [self isKindOfClass:NSMutableURLRequest.class]) {
        NSMutableURLRequest *mreq = (NSMutableURLRequest *)self;
        NSURL *url = mreq.URL;
        if (url && nuwa_url_is_gsa_str(url.host, url.absoluteString)) {
            [mreq setValue:nil forHTTPHeaderField:@"X-Apple-I-MLB"];
            return;
        }
    }
    if (gOrigAkAddMlb) ((void (*)(id, SEL))gOrigAkAddMlb)(self, _cmd);
}
static void nuwa_ak_add_rom_hdr(id self, SEL _cmd) {
    if (nuwa_proc_is_auth_client() && [self isKindOfClass:NSMutableURLRequest.class]) {
        NSMutableURLRequest *mreq = (NSMutableURLRequest *)self;
        NSURL *url = mreq.URL;
        if (url && nuwa_url_is_gsa_str(url.host, url.absoluteString)) {
            [mreq setValue:nil forHTTPHeaderField:@"X-Apple-I-ROM"];
            return;
        }
    }
    if (gOrigAkAddRom) ((void (*)(id, SEL))gOrigAkAddRom)(self, _cmd);
}

static void nuwa_ak_add_prov_udid_hdr(id self, SEL _cmd) {
    if (gOrigAkAddProvUDID) ((void (*)(id, SEL))gOrigAkAddProvUDID)(self, _cmd);
    if (!nuwa_proc_is_auth_client() || ![self isKindOfClass:NSMutableURLRequest.class]) return;
    NSMutableURLRequest *mreq = (NSMutableURLRequest *)self;
    NSURL *url = mreq.URL;
    if (!url || (!nuwa_url_is_gsa_str(url.host, url.absoluteString) && !nuwa_url_is_icloud_host_str(url.host))) return;
    NSString *did = nil;
    if (nuwa_get_cached_gsa_identity(NULL, &did, NULL) && did.length > 0) {
        [mreq setValue:did forHTTPHeaderField:@"X-Apple-I-Provisioning-Device-Id"];
    }
}

/* ---- AKAnisetteProvisioningService XPC hooks (inside akd) ---- */
static IMP gOrigSvcFetchCtx, gOrigSvcProvCtx, gOrigSvcSyncCtx, gOrigSvcLegacyCtx;
static IMP gOrigSvcFetchDev, gOrigSvcProvDev, gOrigSvcSyncDev, gOrigSvcEraseDev;
static IMP gOrigSvcResetId, gOrigSvcSetTimeAdj, gOrigSvcRefreshBaa, gOrigSvcLegacyDev;
static IMP gOrigSvcAttReq, gOrigSvcAttDev;
static BOOL gHookedSvcFetchCtx, gHookedSvcProvCtx, gHookedSvcSyncCtx, gHookedSvcLegacyCtx;
static BOOL gHookedSvcFetchDev, gHookedSvcProvDev, gHookedSvcSyncDev, gHookedSvcEraseDev;
static BOOL gHookedSvcResetId, gHookedSvcSetTimeAdj, gHookedSvcRefreshBaa, gHookedSvcLegacyDev;
static BOOL gHookedSvcAttReq, gHookedSvcAttDev;

static void nuwa_svc_fetch_ctx(id self, SEL _cmd, id ctx, BOOL prov, void (^completion)(id, NSError *)) {
    nuwa_diag_write_line("svc fetch_ctx enter prov=%d", prov ? 1 : 0);
    if (completion) {
        void (^cb)(id, NSError *) = [completion copy];
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            id d = nuwa_make_ak_anisette_data(NULL);
            if (d) { cb(d, nil); return; }
            if (gOrigSvcFetchCtx) ((void (*)(id, SEL, id, BOOL, void (^)(id, NSError *)))gOrigSvcFetchCtx)(self, _cmd, ctx, prov, cb);
            else cb(nil, nil);
        });
        return;
    }
    if (gOrigSvcFetchCtx) ((void (*)(id, SEL, id, BOOL, void (^)(id, NSError *)))gOrigSvcFetchCtx)(self, _cmd, ctx, prov, completion);
}

static void nuwa_svc_prov_ctx(id self, SEL _cmd, id ctx, void (^completion)(BOOL, NSError *)) {
    nuwa_diag_write_line("svc prov_ctx enter");
    if (completion) {
        void (^cb)(BOOL, NSError *) = [completion copy];
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            if (nuwa_fetch_unicorn_anisette() != nil) { cb(YES, nil); return; }
            if (gOrigSvcProvCtx) ((void (*)(id, SEL, id, void (^)(BOOL, NSError *)))gOrigSvcProvCtx)(self, _cmd, ctx, cb);
            else cb(NO, nil);
        });
        return;
    }
    if (gOrigSvcProvCtx) ((void (*)(id, SEL, id, void (^)(BOOL, NSError *)))gOrigSvcProvCtx)(self, _cmd, ctx, completion);
}

static void nuwa_svc_sync_ctx(id self, SEL _cmd, id ctx, id simData, void (^completion)(BOOL, NSError *)) {
    nuwa_diag_write_line("svc sync_ctx enter");
    if (completion) {
        void (^cb)(BOOL, NSError *) = [completion copy];
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            if (nuwa_fetch_unicorn_anisette() != nil) { cb(YES, nil); return; }
            if (gOrigSvcSyncCtx) ((void (*)(id, SEL, id, id, void (^)(BOOL, NSError *)))gOrigSvcSyncCtx)(self, _cmd, ctx, simData, cb);
            else cb(NO, nil);
        });
        return;
    }
    if (gOrigSvcSyncCtx) ((void (*)(id, SEL, id, id, void (^)(BOOL, NSError *)))gOrigSvcSyncCtx)(self, _cmd, ctx, simData, completion);
}

static void nuwa_svc_fetch_dev(id self, SEL _cmd, BOOL prov, id device, void (^completion)(id, NSError *)) {
    nuwa_diag_write_line("svc fetch_dev enter prov=%d", prov ? 1 : 0);
    if (completion) {
        void (^cb)(id, NSError *) = [completion copy];
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            id d = nuwa_make_ak_anisette_data(NULL);
            if (d) { cb(d, nil); return; }
            if (gOrigSvcFetchDev) ((void (*)(id, SEL, BOOL, id, void (^)(id, NSError *)))gOrigSvcFetchDev)(self, _cmd, prov, device, cb);
            else cb(nil, nil);
        });
        return;
    }
    if (gOrigSvcFetchDev) ((void (*)(id, SEL, BOOL, id, void (^)(id, NSError *)))gOrigSvcFetchDev)(self, _cmd, prov, device, completion);
}

static void nuwa_svc_prov_dev(id self, SEL _cmd, id device, void (^completion)(BOOL, NSError *)) {
    nuwa_diag_write_line("svc prov_dev enter");
    if (completion) {
        void (^cb)(BOOL, NSError *) = [completion copy];
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            if (nuwa_fetch_unicorn_anisette() != nil) { cb(YES, nil); return; }
            if (gOrigSvcProvDev) ((void (*)(id, SEL, id, void (^)(BOOL, NSError *)))gOrigSvcProvDev)(self, _cmd, device, cb);
            else cb(NO, nil);
        });
        return;
    }
    if (gOrigSvcProvDev) ((void (*)(id, SEL, id, void (^)(BOOL, NSError *)))gOrigSvcProvDev)(self, _cmd, device, completion);
}

static void nuwa_svc_sync_dev(id self, SEL _cmd, id simData, id device, void (^completion)(BOOL, NSError *)) {
    nuwa_diag_write_line("svc sync_dev enter");
    if (completion) {
        void (^cb)(BOOL, NSError *) = [completion copy];
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            if (nuwa_fetch_unicorn_anisette() != nil) { cb(YES, nil); return; }
            if (gOrigSvcSyncDev) ((void (*)(id, SEL, id, id, void (^)(BOOL, NSError *)))gOrigSvcSyncDev)(self, _cmd, simData, device, cb);
            else cb(NO, nil);
        });
        return;
    }
    if (gOrigSvcSyncDev) ((void (*)(id, SEL, id, id, void (^)(BOOL, NSError *)))gOrigSvcSyncDev)(self, _cmd, simData, device, completion);
}

static void nuwa_svc_erase_dev(id self, SEL _cmd, id device, void (^completion)(BOOL, NSError *)) {
    (void)self; (void)_cmd; (void)device;
    nuwa_diag_write_line("svc erase_dev enter");
    if (completion) {
        void (^cb)(BOOL, NSError *) = [completion copy];
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            if (nuwa_trigger_anisette_reprovision("svc_erase_dev")) { cb(YES, nil); return; }
            cb(NO, nuwa_ani_reprov_rate_limit_error("svc_erase_dev"));
        });
        return;
    }
}

static void nuwa_svc_reset_id(id self, SEL _cmd, void (^completion)(NSError *)) {
    (void)self; (void)_cmd;
    nuwa_diag_write_line("svc reset_id enter");
    if (completion) {
        void (^cb)(NSError *) = [completion copy];
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            if (nuwa_trigger_anisette_reprovision("svc_reset_id")) { cb(nil); return; }
            cb(nuwa_ani_reprov_rate_limit_error("svc_reset_id"));
        });
        return;
    }
}

/* Verified 22G100 ABI: 1-arg completion void (^)(NSError *). */
static void nuwa_svc_set_time_adj(id self, SEL _cmd, id serverTime, void (^completion)(NSError *)) {
    (void)self; (void)_cmd; (void)serverTime;
    nuwa_diag_write_line("svc set_time_adj enter");
    if (completion) {
        void (^cb)(NSError *) = [completion copy];
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{ cb(nil); });
    }
}

static void nuwa_svc_refresh_baa(id self, SEL _cmd, void (^completion)(NSError *)) {
    (void)self; (void)_cmd;
    if (completion) {
        void (^cb)(NSError *) = [completion copy];
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{ cb(nil); });
    }
}

static void nuwa_svc_legacy_dev(id self, SEL _cmd, id dsid, id device, void (^completion)(id, NSError *)) {
    nuwa_diag_write_line("svc legacy_dev enter");
    if (completion) {
        void (^cb)(id, NSError *) = [completion copy];
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            id d = nuwa_make_ak_anisette_data(NULL);
            if (d) { cb(d, nil); return; }
            if (gOrigSvcLegacyDev) ((void (*)(id, SEL, id, id, void (^)(id, NSError *)))gOrigSvcLegacyDev)(self, _cmd, dsid, device, cb);
            else cb(nil, nil);
        });
        return;
    }
    if (gOrigSvcLegacyDev) ((void (*)(id, SEL, id, id, void (^)(id, NSError *)))gOrigSvcLegacyDev)(self, _cmd, dsid, device, completion);
}

static void nuwa_svc_legacy_ctx(id self, SEL _cmd, id ctx, id dsid, void (^completion)(id, NSError *)) {
    nuwa_diag_write_line("svc legacy_ctx enter");
    if (completion) {
        void (^cb)(id, NSError *) = [completion copy];
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            id d = nuwa_make_ak_anisette_data(NULL);
            if (d) { cb(d, nil); return; }
            if (gOrigSvcLegacyCtx) ((void (*)(id, SEL, id, id, void (^)(id, NSError *)))gOrigSvcLegacyCtx)(self, _cmd, ctx, dsid, cb);
            else cb(nil, nil);
        });
        return;
    }
    if (gOrigSvcLegacyCtx) ((void (*)(id, SEL, id, id, void (^)(id, NSError *)))gOrigSvcLegacyCtx)(self, _cmd, ctx, dsid, completion);
}

static void nuwa_svc_att_req(id self, SEL _cmd, id reqData, void (^completion)(id, NSError *)) {
    if (completion) {
        void (^cb)(id, NSError *) = [completion copy];
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            id baa = nuwa_ak_baa_attestation_data();
            if (baa) { cb(baa, nil); return; }
            if (gOrigSvcAttReq) ((void (*)(id, SEL, id, void (^)(id, NSError *)))gOrigSvcAttReq)(self, _cmd, reqData, cb);
            else cb(nil, nil);
        });
        return;
    }
    if (gOrigSvcAttReq) ((void (*)(id, SEL, id, void (^)(id, NSError *)))gOrigSvcAttReq)(self, _cmd, reqData, completion);
}

static void nuwa_svc_att_dev(id self, SEL _cmd, id device, id req, void (^completion)(id, NSError *)) {
    if (completion) {
        void (^cb)(id, NSError *) = [completion copy];
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            id baa = nuwa_ak_baa_attestation_data();
            if (baa) { cb(baa, nil); return; }
            if (gOrigSvcAttDev) ((void (*)(id, SEL, id, id, void (^)(id, NSError *)))gOrigSvcAttDev)(self, _cmd, device, req, cb);
            else cb(nil, nil);
        });
        return;
    }
    if (gOrigSvcAttDev) ((void (*)(id, SEL, id, id, void (^)(id, NSError *)))gOrigSvcAttDev)(self, _cmd, device, req, completion);
}

/* ---- Missing AKAnisetteProvisioningController hooks ---- */
static IMP gOrigApcResetId, gOrigApcSetTimeAdj, gOrigApcLegacyComp, gOrigApcAttReq, gOrigApcAttData;
static BOOL gHookedApcResetId, gHookedApcSetTimeAdj, gHookedApcLegacyComp, gHookedApcAttReq, gHookedApcAttData;

static void nuwa_ak_apc_reset_id(id self, SEL _cmd, void (^completion)(NSError *)) {
    (void)self; (void)_cmd;
    nuwa_diag_write_line("apc reset_id enter");
    if (completion) {
        void (^cb)(NSError *) = [completion copy];
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            if (nuwa_trigger_anisette_reprovision("apc_reset_id")) { cb(nil); return; }
            cb(nuwa_ani_reprov_rate_limit_error("apc_reset_id"));
        });
        return;
    }
}

static void nuwa_ak_apc_set_time_adj(id self, SEL _cmd, id serverTime, void (^completion)(NSError *)) {
    (void)self; (void)_cmd; (void)serverTime;
    nuwa_diag_write_line("apc set_time_adj enter");
    if (completion) {
        void (^cb)(NSError *) = [completion copy];
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{ cb(nil); });
    }
}

static void nuwa_ak_apc_legacy_comp(id self, SEL _cmd, id dsid, void (^completion)(id, NSError *)) {
    nuwa_diag_write_line("apc legacy enter");
    if (completion) {
        void (^cb)(id, NSError *) = [completion copy];
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            id d = nuwa_make_ak_anisette_data(NULL);
            if (d) { cb(d, nil); return; }
            if (gOrigApcLegacyComp) ((void (*)(id, SEL, id, void (^)(id, NSError *)))gOrigApcLegacyComp)(self, _cmd, dsid, cb);
            else cb(nil, nil);
        });
        return;
    }
    if (gOrigApcLegacyComp) ((void (*)(id, SEL, id, void (^)(id, NSError *)))gOrigApcLegacyComp)(self, _cmd, dsid, completion);
}

static void nuwa_ak_apc_att_req(id self, SEL _cmd, id req, void (^completion)(id, NSError *)) {
    if (completion) {
        void (^cb)(id, NSError *) = [completion copy];
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            id baa = nuwa_ak_baa_attestation_data();
            if (baa) { cb(baa, nil); return; }
            if (gOrigApcAttReq) ((void (*)(id, SEL, id, void (^)(id, NSError *)))gOrigApcAttReq)(self, _cmd, req, cb);
            else cb(nil, nil);
        });
        return;
    }
    if (gOrigApcAttReq) ((void (*)(id, SEL, id, void (^)(id, NSError *)))gOrigApcAttReq)(self, _cmd, req, completion);
}

static void nuwa_ak_apc_att_data(id self, SEL _cmd, id reqData, void (^completion)(id, NSError *)) {
    if (completion) {
        void (^cb)(id, NSError *) = [completion copy];
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            id baa = nuwa_ak_baa_attestation_data();
            if (baa) { cb(baa, nil); return; }
            if (gOrigApcAttData) ((void (*)(id, SEL, id, void (^)(id, NSError *)))gOrigApcAttData)(self, _cmd, reqData, cb);
            else cb(nil, nil);
        });
        return;
    }
    if (gOrigApcAttData) ((void (*)(id, SEL, id, void (^)(id, NSError *)))gOrigApcAttData)(self, _cmd, reqData, completion);
}

/* ---- AppleAccount token-exchange & AAURLSessionContext hooks ---- */
static IMP gOrigAaLoginDelReq, gOrigAaLoginAcctReq, gOrigAaLoginOrCreateReq, gOrigAaAddDevId;
static IMP gOrigAaCtxAbsinthe, gOrigAaCtxAppleIdHdrs;
static BOOL gHookedAaLoginDelReq, gHookedAaLoginAcctReq, gHookedAaLoginOrCreateReq, gHookedAaAddDevId;
static BOOL gHookedAaCtxAbsinthe, gHookedAaCtxAppleIdHdrs;

static id nuwa_aa_align_req_obj(id reqObj, const char *tag) {
    if (![reqObj isKindOfClass:NSURLRequest.class] || !nuwa_proc_is_auth_client()) return reqObj;
    NSURL *url = [(NSURLRequest *)reqObj URL];
    if (!url || (!nuwa_url_is_icloud_host_str(url.host) && !nuwa_url_is_aa_token_exchange(url.absoluteString))) {
        return reqObj;
    }
    NSMutableURLRequest *mreq = [reqObj isKindOfClass:NSMutableURLRequest.class]
        ? (NSMutableURLRequest *)reqObj : [(NSURLRequest *)reqObj mutableCopy];
    if (!mreq) return reqObj;
    bool isTokenExch = nuwa_url_is_aa_token_exchange(url.absoluteString);
    NSDictionary *ani = isTokenExch ? nuwa_fetch_unicorn_anisette() : nil;
    nuwa_apply_cached_identity_to_mreq(mreq, ani, tag);
    return mreq;
}

static id nuwa_aa_login_del_req(id self, SEL _cmd) {
    id r = gOrigAaLoginDelReq ? ((id (*)(id, SEL))gOrigAaLoginDelReq)(self, _cmd) : nil;
    return nuwa_aa_align_req_obj(r, "AALoginDelReq");
}

static id nuwa_aa_login_acct_req(id self, SEL _cmd) {
    id r = gOrigAaLoginAcctReq ? ((id (*)(id, SEL))gOrigAaLoginAcctReq)(self, _cmd) : nil;
    return nuwa_aa_align_req_obj(r, "AALoginAcctReq");
}

static id nuwa_aa_login_or_create_req(id self, SEL _cmd) {
    id r = gOrigAaLoginOrCreateReq ? ((id (*)(id, SEL))gOrigAaLoginOrCreateReq)(self, _cmd) : nil;
    return nuwa_aa_align_req_obj(r, "AALoginOrCreateReq");
}

static void nuwa_aa_add_devid_hdr(id self, SEL _cmd) {
    if (gOrigAaAddDevId) ((void (*)(id, SEL))gOrigAaAddDevId)(self, _cmd);
    if (nuwa_proc_is_auth_client() && [self isKindOfClass:NSMutableURLRequest.class]) {
        nuwa_apply_cached_identity_to_mreq((NSMutableURLRequest *)self, nil, "aa_addDeviceID");
    }
}

/* Verified 22G100 ABI: 2-arg -[AAURLSessionContext _additionalAbsintheHeadersForData:completion:] */
static void nuwa_aa_ctx_absinthe(id self, SEL _cmd, NSData *data, void (^completion)(NSDictionary *, NSError *)) {
    struct NuwaNacConf conf = {};
    if (nuwa_read_nac_conf(&conf)) {
        if (gOrigAaCtxAbsinthe) {
            ((void (*)(id, SEL, NSData *, void (^)(NSDictionary *, NSError *)))gOrigAaCtxAbsinthe)(self, _cmd, data, completion);
        } else if (completion) {
            completion(nil, nil);
        }
        return;
    }
    nuwa_diag_write_line("AAURLSessionCtx skip absinthe (nac disabled)");
    if (completion) {
        void (^cb)(NSDictionary *, NSError *) = [completion copy];
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{ cb(nil, nil); });
    }
}

static void nuwa_aa_ctx_appleid_hdrs(id self, SEL _cmd, id session, id task, id response,
                                     void (^completion)(BOOL, NSDictionary *)) {
    if (!gOrigAaCtxAppleIdHdrs) {
        if (completion) completion(NO, nil);
        return;
    }
    NSURL *url = nil;
    if ([task respondsToSelector:@selector(currentRequest)]) {
        id req = ((id (*)(id, SEL))objc_msgSend)(task, @selector(currentRequest));
        if ([req isKindOfClass:NSURLRequest.class]) url = [(NSURLRequest *)req URL];
    }
    if (!url && [task respondsToSelector:@selector(originalRequest)]) {
        id req = ((id (*)(id, SEL))objc_msgSend)(task, @selector(originalRequest));
        if ([req isKindOfClass:NSURLRequest.class]) url = [(NSURLRequest *)req URL];
    }
    if (!nuwa_proc_is_auth_client() || !url || !nuwa_url_is_icloud_host_str(url.host)) {
        ((void (*)(id, SEL, id, id, id, void (^)(BOOL, NSDictionary *)))gOrigAaCtxAppleIdHdrs)(self, _cmd, session, task, response, completion);
        return;
    }
    void (^cb)(BOOL, NSDictionary *) = completion ? [completion copy] : nil;
    ((void (*)(id, SEL, id, id, id, void (^)(BOOL, NSDictionary *)))gOrigAaCtxAppleIdHdrs)(
        self, _cmd, session, task, response, ^(BOOL shouldRetry, NSDictionary *hdrsIn) {
            nuwa_log_http_resp_diag("AAURLSessionCtx", url, response, shouldRetry);
            if (shouldRetry) {
                NSString *ci = nil, *did = nil, *lu = nil;
                if (nuwa_get_cached_gsa_identity(&ci, &did, &lu) && ci.length > 0 && did.length > 0) {
                    NSMutableDictionary *m = [hdrsIn isKindOfClass:NSDictionary.class]
                        ? [hdrsIn mutableCopy] : [NSMutableDictionary dictionary];
                    nuwa_set_ci_dict_value(m, @"X-MMe-Client-Info", ci);
                    nuwa_set_ci_dict_value(m, @"X-Mme-Device-Id", did);
                    nuwa_set_ci_dict_value(m, @"Device-UDID", did);
                    nuwa_set_ci_dict_value(m, @"X-Apple-I-Provisioning-Device-Id", did);
                    nuwa_set_ci_dict_value(m, @"X-Apple-Device-Id", did);
                    if (lu.length > 0) nuwa_set_ci_dict_value(m, @"X-Apple-I-MD-LU", lu);
                    if (cb) cb(shouldRetry, [m copy]);
                    return;
                }
            }
            if (cb) cb(shouldRetry, hdrsIn);
        });
}

static void nuwa_install_ak_anisette_hooks(void) {
    Class nat = objc_getClass("AKNativeAnisetteService");
    if (nat) {
        nuwa_swizzle(nat, "_tq_anisetteDataWithRoutingInfoForLastKnownDSIDWithError:", (IMP)nuwa_ak_native_rinfo, &gOrigAkNativeRinfo, &gHookedAkNativeRinfo, "-[AKNativeAnisetteService _tq_anisetteDataWithRoutingInfoForLastKnownDSIDWithError:]");
        nuwa_swizzle(nat, "_tq_anisetteDataForDSID:withError:", (IMP)nuwa_ak_native_dsid, &gOrigAkNativeDsid, &gHookedAkNativeDsid, "-[AKNativeAnisetteService _tq_anisetteDataForDSID:withError:]");
        nuwa_swizzle(nat, "fetchAnisetteDataAndProvisionIfNecessary:withCompletion:", (IMP)nuwa_ak_nat_fetch, &gOrigAkNatFetch, &gHookedAkNatFetch, "-[AKNativeAnisetteService fetchAnisetteDataAndProvisionIfNecessary:withCompletion:]");
        nuwa_swizzle(nat, "provisionAnisetteWithCompletion:", (IMP)nuwa_ak_nat_prov, &gOrigAkNatProv, &gHookedAkNatProv, "-[AKNativeAnisetteService provisionAnisetteWithCompletion:]");
        nuwa_swizzle(nat, "syncAnisetteWithSIMData:completion:", (IMP)nuwa_ak_nat_sync, &gOrigAkNatSync, &gHookedAkNatSync, "-[AKNativeAnisetteService syncAnisetteWithSIMData:completion:]");
        nuwa_swizzle(nat, "eraseAnisetteWithCompletion:", (IMP)nuwa_ak_nat_erase, &gOrigAkNatErase, &gHookedAkNatErase, "-[AKNativeAnisetteService eraseAnisetteWithCompletion:]");
        nuwa_swizzle(nat, "legacyAnisetteDataForDSID:withCompletion:", (IMP)nuwa_ak_nat_legacy, &gOrigAkNatLegacy, &gHookedAkNatLegacy, "-[AKNativeAnisetteService legacyAnisetteDataForDSID:withCompletion:]");
        nuwa_swizzle(nat, "fetchAttestationDataForRequestData:completion:", (IMP)nuwa_ak_nat_att_req, &gOrigAkNatAttReq, &gHookedAkNatAttReq, "-[AKNativeAnisetteService fetchAttestationDataForRequestData:completion:]");
        nuwa_swizzle(nat, "_isProcessExemptedFromVMBAA", (IMP)nuwa_ak_native_vm_exempt, &gOrigAkNativeVmExempt, &gHookedAkNativeVmExempt, "-[AKNativeAnisetteService _isProcessExemptedFromVMBAA]");
        /* 22G100 exact sync BAA gates (replaces non-existent _shouldAddBAAV1HeadersWithCompletion:). */
        static BOOL gHookedAkShouldAddBaa = NO, gHookedAkClientAllowBaa = NO;
        nuwa_swizzle(nat, "_shouldAddBAAHeaders", (IMP)nuwa_ak_no_baa_bool, NULL, &gHookedAkShouldAddBaa, "-[AKNativeAnisetteService _shouldAddBAAHeaders]");
        nuwa_swizzle(nat, "_isClientAllowedForBAA", (IMP)nuwa_ak_no_baa_bool, NULL, &gHookedAkClientAllowBaa, "-[AKNativeAnisetteService _isClientAllowedForBAA]");
        nuwa_swizzle(nat, "_shouldAddBAAV1HeadersWithCompletion:", (IMP)nuwa_ak_native_should_baa, &gOrigAkNativeBaa, &gHookedAkNativeBaa, "-[AKNativeAnisetteService _shouldAddBAAV1HeadersWithCompletion:]");
    }
    Class akDev = objc_getClass("AKDevice");
    if (akDev) {
        nuwa_swizzle(akDev, "isStrongDeviceIdentitySupported", (IMP)nuwa_ak_dev_strong_id, &gOrigAkDevStrongId, &gHookedAkDevStrongId, "-[AKDevice isStrongDeviceIdentitySupported]");
    }
    Class akStrong = objc_getClass("AKStrongDeviceIdentitySigner");
    if (akStrong) {
        /* 22G100 exact selector: 1-arg completion void (^)(BOOL). */
        nuwa_swizzle(akStrong, "_shouldExcludeHostVIPForRequestData:completion:", (IMP)nuwa_ak_should_exclude_host_vip, &gOrigAkShouldExclBaa, &gHookedAkShouldExclBaa, "-[AKStrongDeviceIdentitySigner _shouldExcludeHostVIPForRequestData:completion:]");
    }
    Class akBaa = objc_getClass("AKBAAAttestationData");
    if (akBaa) {
        nuwa_swizzle(akBaa, "updateFromAnisetteData:", (IMP)nuwa_ak_baa_update, &gOrigAkBaaUpdate, &gHookedAkBaaUpdate, "-[AKBAAAttestationData updateFromAnisetteData:]");
        nuwa_swizzle(akBaa, "allHeaders", (IMP)nuwa_ak_baa_all_hdrs, &gOrigAkBaaAllHdrs, &gHookedAkBaaAllHdrs, "-[AKBAAAttestationData allHeaders]");
    }
    Class svc = objc_getClass("AKAnisetteProvisioningService");
    if (svc) {
        nuwa_swizzle(svc, "fetchAnisetteDataForContext:provisionIfNecessary:withCompletion:", (IMP)nuwa_svc_fetch_ctx, &gOrigSvcFetchCtx, &gHookedSvcFetchCtx, "svc.fetchCtx");
        nuwa_swizzle(svc, "provisionAnisetteForContext:withCompletion:", (IMP)nuwa_svc_prov_ctx, &gOrigSvcProvCtx, &gHookedSvcProvCtx, "svc.provCtx");
        nuwa_swizzle(svc, "syncAnisetteForContext:withSIMData:completion:", (IMP)nuwa_svc_sync_ctx, &gOrigSvcSyncCtx, &gHookedSvcSyncCtx, "svc.syncCtx");
        nuwa_swizzle(svc, "fetchAnisetteDataAndProvisionIfNecessary:device:completion:", (IMP)nuwa_svc_fetch_dev, &gOrigSvcFetchDev, &gHookedSvcFetchDev, "svc.fetchDev");
        nuwa_swizzle(svc, "provisionAnisetteForDevice:completion:", (IMP)nuwa_svc_prov_dev, &gOrigSvcProvDev, &gHookedSvcProvDev, "svc.provDev");
        nuwa_swizzle(svc, "syncAnisetteWithSIMData:device:completion:", (IMP)nuwa_svc_sync_dev, &gOrigSvcSyncDev, &gHookedSvcSyncDev, "svc.syncDev");
        nuwa_swizzle(svc, "eraseAnisetteForDevice:completion:", (IMP)nuwa_svc_erase_dev, &gOrigSvcEraseDev, &gHookedSvcEraseDev, "svc.eraseDev");
        nuwa_swizzle(svc, "resetDeviceIdentityWithCompletion:", (IMP)nuwa_svc_reset_id, &gOrigSvcResetId, &gHookedSvcResetId, "svc.resetId");
        nuwa_swizzle(svc, "setTimeAdjustmentWithServerTime:completion:", (IMP)nuwa_svc_set_time_adj, &gOrigSvcSetTimeAdj, &gHookedSvcSetTimeAdj, "svc.setTimeAdj");
        nuwa_swizzle(svc, "refreshBAADeviceTokenWithCompletion:", (IMP)nuwa_svc_refresh_baa, &gOrigSvcRefreshBaa, &gHookedSvcRefreshBaa, "svc.refreshBaa");
        nuwa_swizzle(svc, "legacyAnisetteDataForDSID:device:completion:", (IMP)nuwa_svc_legacy_dev, &gOrigSvcLegacyDev, &gHookedSvcLegacyDev, "svc.legacyDev");
        nuwa_swizzle(svc, "legacyAnisetteDataForContext:DSID:withCompletion:", (IMP)nuwa_svc_legacy_ctx, &gOrigSvcLegacyCtx, &gHookedSvcLegacyCtx, "svc.legacyCtx");
        nuwa_swizzle(svc, "attestationDataForRequestData:completion:", (IMP)nuwa_svc_att_req, &gOrigSvcAttReq, &gHookedSvcAttReq, "svc.attReq");
        nuwa_swizzle(svc, "attestationDataForDevice:withRequest:completion:", (IMP)nuwa_svc_att_dev, &gOrigSvcAttDev, &gHookedSvcAttDev, "svc.attDev");
    }
    Class apc = objc_getClass("AKAnisetteProvisioningController");
    if (apc) {
        nuwa_swizzle(apc, "anisetteDataWithError:", (IMP)nuwa_ak_ani_err, &gOrigAkAniErr, &gHookedAkAniErr, "-[AKAnisetteProvisioningController anisetteDataWithError:]");
        nuwa_swizzle(apc, "anisetteDataWithCompletion:", (IMP)nuwa_ak_ani_comp, &gOrigAkAniComp, &gHookedAkAniComp, "-[AKAnisetteProvisioningController anisetteDataWithCompletion:]");
        nuwa_swizzle(apc, "anisetteDataForURLRequest:error:", (IMP)nuwa_ak_ani_req_err, &gOrigAkAniReqErr, &gHookedAkAniReqErr, "-[AKAnisetteProvisioningController anisetteDataForURLRequest:error:]");
        nuwa_swizzle(apc, "anisetteDataForURLRequest:completion:", (IMP)nuwa_ak_ani_req_comp, &gOrigAkAniReqComp, &gHookedAkAniReqComp, "-[AKAnisetteProvisioningController anisetteDataForURLRequest:completion:]");
        nuwa_swizzle(apc, "fetchAnisetteDataAndProvisionIfNecessary:error:", (IMP)nuwa_ak_fetch_err, &gOrigAkFetchErr, &gHookedAkFetchErr, "-[AKAnisetteProvisioningController fetchAnisetteDataAndProvisionIfNecessary:error:]");
        nuwa_swizzle(apc, "fetchAnisetteDataAndProvisionIfNecessary:withCompletion:", (IMP)nuwa_ak_fetch_comp, &gOrigAkFetchComp, &gHookedAkFetchComp, "-[AKAnisetteProvisioningController fetchAnisetteDataAndProvisionIfNecessary:withCompletion:]");
        nuwa_swizzle(apc, "_fetchAnisetteDataAndProvisionIfNecessary:error:", (IMP)nuwa_ak_priv_fetch_err, &gOrigAkPrivFetchErr, &gHookedAkPrivFetchErr, "-[AKAnisetteProvisioningController _fetchAnisetteDataAndProvisionIfNecessary:error:]");
        nuwa_swizzle(apc, "_fetchAnisetteDataAndProvisionIfNecessary:withCompletion:", (IMP)nuwa_ak_priv_fetch_comp, &gOrigAkPrivFetchComp, &gHookedAkPrivFetchComp, "-[AKAnisetteProvisioningController _fetchAnisetteDataAndProvisionIfNecessary:withCompletion:]");
        nuwa_swizzle(apc, "provisionWithCompletion:", (IMP)nuwa_ak_apc_prov_comp, &gOrigAkApcProvComp, &gHookedAkApcProvComp, "-[AKAnisetteProvisioningController provisionWithCompletion:]");
        nuwa_swizzle(apc, "syncWithSIMData:completion:", (IMP)nuwa_ak_apc_sync_comp, &gOrigAkApcSyncComp, &gHookedAkApcSyncComp, "-[AKAnisetteProvisioningController syncWithSIMData:completion:]");
        nuwa_swizzle(apc, "eraseWithCompletion:", (IMP)nuwa_ak_apc_erase_comp, &gOrigAkApcEraseComp, &gHookedAkApcEraseComp, "-[AKAnisetteProvisioningController eraseWithCompletion:]");
        nuwa_swizzle(apc, "resetDeviceIdentityWithCompletion:", (IMP)nuwa_ak_apc_reset_id, &gOrigApcResetId, &gHookedApcResetId, "apc.resetId");
        nuwa_swizzle(apc, "setTimeAdjustmentWithServerTime:completion:", (IMP)nuwa_ak_apc_set_time_adj, &gOrigApcSetTimeAdj, &gHookedApcSetTimeAdj, "apc.setTimeAdj");
        nuwa_swizzle(apc, "legacyAnisetteDataForDSID:withCompletion:", (IMP)nuwa_ak_apc_legacy_comp, &gOrigApcLegacyComp, &gHookedApcLegacyComp, "apc.legacy");
        nuwa_swizzle(apc, "attestationDataForRequest:completion:", (IMP)nuwa_ak_apc_att_req, &gOrigApcAttReq, &gHookedApcAttReq, "apc.attReq");
        nuwa_swizzle(apc, "attestationDataForRequestData:completion:", (IMP)nuwa_ak_apc_att_data, &gOrigApcAttData, &gHookedApcAttData, "apc.attData");
    }
    Class devProv = objc_getClass("AADeviceProvisioningSession");
    if (devProv) {
        nuwa_swizzle(devProv, "deviceProvisioningInfo", (IMP)nuwa_aa_dev_prov_info, &gOrigAaDevProvAdd, &gHookedAaDevProvAdd, "-[AADeviceProvisioningSession deviceProvisioningInfo]");
    }
    Class mutReq = objc_getClass("NSMutableURLRequest");
    if (mutReq) {
        nuwa_swizzle(mutReq, "ak_addAnisetteHeaders", (IMP)nuwa_ak_add_anisette_hdrs, &gOrigAkAddAnisette, &gHookedAkAddAnisette, "-[NSMutableURLRequest ak_addAnisetteHeaders]");
        nuwa_swizzle(mutReq, "ak_addAttestationDataHeaders", (IMP)nuwa_ak_add_attest_hdrs, &gOrigAkAddAttest, &gHookedAkAddAttest, "-[NSMutableURLRequest ak_addAttestationDataHeaders]");
        nuwa_swizzle(mutReq, "ak_addClientInfoHeader", (IMP)nuwa_ak_add_client_info_hdr, &gOrigAkAddClientInfo, &gHookedAkAddClientInfo, "-[NSMutableURLRequest ak_addClientInfoHeader]");
        nuwa_swizzle(mutReq, "ak_addDeviceUDIDHeader", (IMP)nuwa_ak_add_device_udid_hdr, &gOrigAkAddDeviceUDID, &gHookedAkAddDeviceUDID, "-[NSMutableURLRequest ak_addDeviceUDIDHeader]");
        nuwa_swizzle(mutReq, "ak_addProvisioningUDIDHeader", (IMP)nuwa_ak_add_prov_udid_hdr, &gOrigAkAddProvUDID, &gHookedAkAddProvUDID, "-[NSMutableURLRequest ak_addProvisioningUDIDHeader]");
        nuwa_swizzle(mutReq, "ak_addLocalUserUUIDHashHeader", (IMP)nuwa_ak_add_local_lu_hdr, &gOrigAkAddLocalLu, &gHookedAkAddLocalLu, "-[NSMutableURLRequest ak_addLocalUserUUIDHashHeader]");
        nuwa_swizzle(mutReq, "ak_addDeviceSerialNumberHeader", (IMP)nuwa_ak_add_srl_hdr, &gOrigAkAddSrl, &gHookedAkAddSrl, "-[NSMutableURLRequest ak_addDeviceSerialNumberHeader]");
        nuwa_swizzle(mutReq, "ak_addDeviceMLBHeader", (IMP)nuwa_ak_add_mlb_hdr, &gOrigAkAddMlb, &gHookedAkAddMlb, "-[NSMutableURLRequest ak_addDeviceMLBHeader]");
        nuwa_swizzle(mutReq, "ak_addDeviceROMHeader", (IMP)nuwa_ak_add_rom_hdr, &gOrigAkAddRom, &gHookedAkAddRom, "-[NSMutableURLRequest ak_addDeviceROMHeader]");
    }
    const char *prog = getprogname();
    if (prog && !strcmp(prog, "akd")) {
        Class aias = objc_getClass("AIASSession");
        if (aias) {
            nuwa_swizzle(aias, "requestWithURL:data:clientInfo:proxiedClientInfo:companionClientInfo:appleITeamId:appleIClientId:additionalHeaders:", (IMP)nuwa_aias_request_with_url, &gOrigAiasReqWithUrl, &gHookedAiasReqWithUrl, "-[AIASSession requestWithURL:data:clientInfo:proxiedClientInfo:companionClientInfo:appleITeamId:appleIClientId:additionalHeaders:]");
        }
        static bool loggedAias = false;
        if (!loggedAias && (aias || gHookedAiasReqWithUrl)) {
            loggedAias = true;
            nuwa_diag_write_line("aias_hook cls=%d hooked=%d", aias != Nil, gHookedAiasReqWithUrl ? 1 : 0);
        }
    }
}

static BOOL gHookedHactivate;

static void nuwa_install_apsd_hooks(void);
static void nuwa_install_torch_hooks(void);
static void nuwa_install_cdpd_hooks(void);
static void nuwa_install_cloudd_hooks(void);
static void nuwa_install_sbd_hooks(void);
static void nuwa_install_signout_and_ids_hooks(void);
static void nuwa_install_hooks(void) {
    os_unfair_lock_lock(&gLock);

    if (gRoles & kRoleActivation) {
        Class devType = objc_getClass("DeviceType");
        nuwa_swizzle(devType, "should_hactivate", (IMP)nuwa_should_hactivate, NULL, &gHookedHactivate, "-[DeviceType should_hactivate]");
    }

    if (gRoles & kRoleKeychain) {
        Class acd = objc_getClass("ACDKeychain");
        if (acd) {
            Class meta = object_getClass(acd);
            nuwa_swizzle(meta, "addItemWithServiceName:username:accessGroup:passwordData:options:error:", (IMP)nuwa_acd_add, &gOrigAcdAdd, &gHookedAcdAdd, "+[ACDKeychain addItem]");
            nuwa_swizzle(meta, "updateItemForServiceName:username:accessGroup:newValues:options:error:", (IMP)nuwa_acd_update, &gOrigAcdUpdate, &gHookedAcdUpdate, "+[ACDKeychain updateItem]");
        }
        Class mgr = objc_getClass("ACDKeychainManager");
        if (mgr) {
            Class meta = object_getClass(mgr);
            nuwa_swizzle(meta, "_keychainLock_addItem:forServiceName:username:accessGroup:accessibility:syncable:requiresTouchID:error:", (IMP)nuwa_acd_mgr_add, &gOrigAcdMgrAdd, &gHookedAcdMgrAdd, "+[ACDKeychainManager addItem]");
            nuwa_swizzle(meta, "_keychainLock_setItem:forServiceName:username:accessGroup:accessibility:syncable:requiresTouchID:options:error:", (IMP)nuwa_acd_mgr_set, &gOrigAcdMgrSet, &gHookedAcdMgrSet, "+[ACDKeychainManager setItem]");
        }
    }

    if (gRoles & kRoleBagShim) {
        Class shim = objc_getClass("ISAMSBagShim");
        Class bv = objc_getClass("AMSBagValue");
        Class fbv = objc_getClass("AMSBagFailingDataSource");
        if (bv && !gBagValueClass) {
            Method fm = class_getClassMethod(bv, sel_registerName("frozenBagValueWithKey:value:valueType:"));
            if (fm) {
                gBagValueClass = bv;
                gFrozenBagImp = method_getImplementation(fm);
            }
        }
        if (fbv) gFailingBagValueClass = fbv;
        if (shim) {
            nuwa_swizzle(shim, "arrayForKey:", (IMP)nuwa_bag_array_for_key, &gOrigBagArray, &gHookedBagArray, "-[ISAMSBagShim arrayForKey:]");
            nuwa_swizzle(shim, "_bagValueForKey:valueType:", (IMP)nuwa_bag_value_for_key, &gOrigBagValue, &gHookedBagValue, "-[ISAMSBagShim _bagValueForKey:valueType:]");
        }
    }

    if (gRoles & kRoleFairPlayUA) {
        Class ua = objc_getClass("AMSUserAgent");
        nuwa_swizzle(ua, "_sharedComponentFairPlayDeviceType", (IMP)nuwa_fp_device_type, NULL, &gHookedFpUA, "-[AMSUserAgent _sharedComponentFairPlayDeviceType]");
    }

    if (gRoles & kRoleAbsinthe) {
        Class signer = objc_getClass("AAAbsintheSigner");
        nuwa_swizzle(signer, "signatureForData:completion:", (IMP)nuwa_aa_signer_sig_for_data, &gOrigAaSigner, &gHookedAaSigner, "-[AAAbsintheSigner signatureForData:completion:]");
        Class devInfo = objc_getClass("AADeviceInfo");
        nuwa_swizzle(devInfo, "serialNumber", (IMP)nuwa_aa_serial_number, &gOrigAaSerial, &gHookedAaSerial, "-[AADeviceInfo serialNumber]");
        Class aaResp = objc_getClass("AAResponse");
        nuwa_swizzle(aaResp, "initWithHTTPResponse:data:bodyIsPlist:", (IMP)nuwa_aa_response_init, &gOrigAaResponseInit, &gHookedAaResponse, "-[AAResponse initWithHTTPResponse:data:bodyIsPlist:]");
        nuwa_swizzle(aaResp, "initWithHTTPResponse:data:mediaType:", (IMP)nuwa_aa_response_init_media, &gOrigAaResponseInitMedia, &gHookedAaResponseMedia, "-[AAResponse initWithHTTPResponse:data:mediaType:]");
        Class aaLoginResp = objc_getClass("AALoginAccountResponse");
        nuwa_swizzle(aaLoginResp, "_parseResponse:responseBody:", (IMP)nuwa_aa_login_acct_parse, &gOrigAaLoginAcctParse, &gHookedAaLoginAcctParse, "-[AALoginAccountResponse _parseResponse:responseBody:]");
        Class aaReq = objc_getClass("AARequest");
        nuwa_swizzle(aaReq, "urlRequest", (IMP)nuwa_aa_url_request, &gOrigAaUrlRequest, &gHookedAaUrlRequest, "-[AARequest urlRequest]");
        Class aaDelReq = objc_getClass("AALoginDelegatesRequest");
        nuwa_swizzle(aaDelReq, "urlRequest", (IMP)nuwa_aa_login_del_req, &gOrigAaLoginDelReq, &gHookedAaLoginDelReq, "-[AALoginDelegatesRequest urlRequest]");
        Class aaAcctReq = objc_getClass("AALoginAccountRequest");
        nuwa_swizzle(aaAcctReq, "urlRequest", (IMP)nuwa_aa_login_acct_req, &gOrigAaLoginAcctReq, &gHookedAaLoginAcctReq, "-[AALoginAccountRequest urlRequest]");
        Class aaLocReq = objc_getClass("AALoginOrCreateDelegatesRequest");
        nuwa_swizzle(aaLocReq, "urlRequest", (IMP)nuwa_aa_login_or_create_req, &gOrigAaLoginOrCreateReq, &gHookedAaLoginOrCreateReq, "-[AALoginOrCreateDelegatesRequest urlRequest]");
        Class aaCtx = objc_getClass("AAURLSessionContext");
        if (aaCtx) {
            nuwa_swizzle(aaCtx, "_additionalAbsintheHeadersForData:completion:", (IMP)nuwa_aa_ctx_absinthe, &gOrigAaCtxAbsinthe, &gHookedAaCtxAbsinthe, "-[AAURLSessionContext _additionalAbsintheHeadersForData:completion:]");
            nuwa_swizzle(aaCtx, "URLSession:task:getAppleIDHeadersForResponse:completionHandler:", (IMP)nuwa_aa_ctx_appleid_hdrs, &gOrigAaCtxAppleIdHdrs, &gHookedAaCtxAppleIdHdrs, "-[AAURLSessionContext URLSession:task:getAppleIDHeadersForResponse:completionHandler:]");
        }
        Class mutReq = objc_getClass("NSMutableURLRequest");
        nuwa_swizzle(mutReq, "aa_addDeviceIDHeader", (IMP)nuwa_aa_add_devid_hdr, &gOrigAaAddDevId, &gHookedAaAddDevId, "-[NSMutableURLRequest aa_addDeviceIDHeader]");
    }

    if (gRoles & (kRoleAbsinthe | kRoleAnisette | kRoleMescal)) {
        Class nsSess = objc_getClass("NSURLSession");
        nuwa_swizzle(nsSess, "dataTaskWithRequest:", (IMP)nuwa_ns_data_task, &gOrigNsDataTask, &gHookedNsDataTask, "-[NSURLSession dataTaskWithRequest:]");
        nuwa_swizzle(nsSess, "dataTaskWithRequest:completionHandler:", (IMP)nuwa_ns_data_task_comp, &gOrigNsDataTaskComp, &gHookedNsDataTaskComp, "-[NSURLSession dataTaskWithRequest:completionHandler:]");
    }

    if (gRoles & kRoleAnisette) {
        Class akSess = objc_getClass("AKAppleIDSession");
        nuwa_swizzle(akSess, "appleIDHeadersForRequest:", (IMP)nuwa_ak_sess_appleid_hdrs_sync, &gOrigAkSessAppleIdHdrs, &gHookedAkSessAppleIdHdrs, "-[AKAppleIDSession appleIDHeadersForRequest:]");
        nuwa_swizzle(akSess, "URLSession:task:getAppleIDHeadersForResponse:completionHandler:", (IMP)nuwa_ak_urlsess_hdrs, &gOrigAkUrlSessHdrs, &gHookedAkUrlSessHdrs, "-[AKAppleIDSession URLSession:task:getAppleIDHeadersForResponse:completionHandler:]");
        nuwa_swizzle(akSess, "URLSession:task:getAppleIDRequestOrHeadersForResponse:completionHandler:", (IMP)nuwa_ak_urlsess_req_or_hdrs, &gOrigAkUrlSessReqOrHdrs, &gHookedAkUrlSessReqOrHdrs, "-[AKAppleIDSession URLSession:task:getAppleIDRequestOrHeadersForResponse:completionHandler:]");
        nuwa_install_ak_anisette_hooks();
    }

    if (gRoles & kRoleApsd) {
        nuwa_install_apsd_hooks();
    }
    if (gRoles & kRoleCdpd) {
        nuwa_install_cdpd_hooks();
    }
    if (gRoles & kRoleCloudd) {
        nuwa_install_cloudd_hooks();
    }
    if (gRoles & kRoleSbd) {
        nuwa_install_sbd_hooks();
    }
    if (gRoles & kRoleTorch) {
        nuwa_install_torch_hooks();
    }
    {
        const char *sp = getprogname();
        if (sp && (!strcmp(sp, "Preferences") || !strcmp(sp, "appleaccountd") || !strcmp(sp, "accountsd"))) {
            nuwa_install_signout_and_ids_hooks();
        }
    }
    if (gRoles & kRoleMescal) {
        Class mescal = objc_getClass("AMSMescal");
        if (mescal) {
            Class meta = object_getClass(mescal);
            nuwa_swizzle(meta, "signaturePromiseFromData:type:bag:", (IMP)nuwa_mescal_promise, &gOrigMescalPromise, &gHookedMescalPromise, "+[AMSMescal signaturePromiseFromData:type:bag:]");
            nuwa_swizzle(meta, "signatureFromData:type:bag:error:", (IMP)nuwa_mescal_sync_sign, &gOrigMescalSyncSign, &gHookedMescalSyncSign, "+[AMSMescal signatureFromData:type:bag:error:]");
        }
        if (Class amsDef = objc_getClass("AMSDefaults")) {
            Class meta = object_getClass(amsDef);
            nuwa_swizzle(meta, "reversePushEnabled", (IMP)nuwa_rev_push_disabled, NULL, &gHookedRevPushDef, "+[AMSDefaults reversePushEnabled]");
            nuwa_swizzle(meta, "enableRemoteSecuritySigning", (IMP)nuwa_no_remote_signing, NULL, &gHookedRemSig1, "+[AMSDefaults enableRemoteSecuritySigning]");
        }
        nuwa_swizzle(objc_getClass("AMSURLRequestEncoder"), "enableRemoteSecuritySigning", (IMP)nuwa_no_remote_signing, NULL, &gHookedRemSig2, "-[AMSURLRequestEncoder enableRemoteSecuritySigning]");
        const char *progName = getprogname();
        bool isAccountsd = progName && !strcmp(progName, "accountsd");
        if (Class amsPh = objc_getClass("AMSURLProtocolHandler")) {
            Method rpm = class_getInstanceMethod(amsPh, sel_registerName("shouldEnableReversePushForTask:"));
            if (rpm) {
                char *rt = method_copyReturnType(rpm);
                if (rt && rt[0] == '@') {
                    nuwa_swizzle(amsPh, "shouldEnableReversePushForTask:", (IMP)nuwa_rev_push_task_no, &gOrigRevPushTask, &gHookedRevPushTask, "-[AMSURLProtocolHandler shouldEnableReversePushForTask:]");
                }
                free(rt);
            }
        }
        if (!isAccountsd) {
            nuwa_swizzle(objc_getClass("ACAccount"), "ams_storefront", (IMP)nuwa_sf_fallback0, &gOrigSf1, &gHookedSf1, "-[ACAccount ams_storefront]");
            nuwa_swizzle(objc_getClass("ACAccount"), "ams_storefrontForMediaType:", (IMP)nuwa_sf_fallback1_media, &gOrigSf2, &gHookedSf2, "-[ACAccount ams_storefrontForMediaType:]");
            nuwa_swizzle(objc_getClass("AMSBagNetworkDataSource"), "cachedStorefront", (IMP)nuwa_sf_cached, &gOrigSf3, &gHookedSf3, "-[AMSBagNetworkDataSource cachedStorefront]");
            nuwa_swizzle(objc_getClass("AMSBagFixedAccountProvider"), "bagStorefrontForAccountMediaType:", (IMP)nuwa_sf_fixed, &gOrigSf4, &gHookedSf4, "-[AMSBagFixedAccountProvider bagStorefrontForAccountMediaType:]");
            nuwa_swizzle(objc_getClass("AMSBagActiveAccountProvider"), "bagStorefrontForAccountMediaType:", (IMP)nuwa_sf_active, &gOrigSf5, &gHookedSf5, "-[AMSBagActiveAccountProvider bagStorefrontForAccountMediaType:]");
            nuwa_swizzle(objc_getClass("ACAccountStore"), "_ams_localiTunesAccountForAccountMediaType:updateStorefront:", (IMP)nuwa_acct_for_media, &gOrigAcctForMedia, &gHookedAcctForMedia, "-[ACAccountStore _ams_localiTunesAccountForAccountMediaType:updateStorefront:]");
            nuwa_swizzle(objc_getClass("ACAccountStore"), "_updateStorefrontInLocalAccount:", (IMP)nuwa_update_sf, &gOrigUpdateSf, &gHookedUpdateSf, "-[ACAccountStore _updateStorefrontInLocalAccount:]");
            nuwa_swizzle(objc_getClass("NSMutableURLRequest"), "ams_addCookiesForAccount:clientInfo:bag:cleanupGlobalCookies:", (IMP)nuwa_add_cookies4, &gOrigAddCookies4, &gHookedAddCookies4, "-[NSMutableURLRequest ams_addCookiesForAccount:clientInfo:bag:cleanupGlobalCookies:]");
            nuwa_swizzle(objc_getClass("AMSURLSession"), "createDataTaskWithRequest:signpostID:activity:dataTaskCreationCompletionHandler:requestCompletionHandler:", (IMP)nuwa_sess_create5, &gOrigSessCreate5, &gHookedSessCreate5, "-[AMSURLSession createDataTaskWithRequest:signpostID:...]");
            nuwa_swizzle(objc_getClass("AMSURLSession"), "createDataTaskWithRequest:activity:dataTaskCreationCompletionHandler:requestCompletionHandler:", (IMP)nuwa_sess_create4, &gOrigSessCreate4, &gHookedSessCreate4, "-[AMSURLSession createDataTaskWithRequest:activity:...]");
            nuwa_swizzle(objc_getClass("AMSMediaTokenService"), "fetchMediaToken", (IMP)nuwa_fetch_media_token, &gOrigFetchMediaTok, &gHookedFetchMediaTok, "-[AMSMediaTokenService fetchMediaToken]");
        }
        nuwa_swizzle(objc_getClass("NSMutableURLRequest"), "setURL:", (IMP)nuwa_mreq_set_url, &gOrigMreqUrl, &gHookedMreqUrl, "-[NSMutableURLRequest setURL:]");
        nuwa_swizzle(objc_getClass("NSMutableURLRequest"), "initWithURL:cachePolicy:timeoutInterval:", (IMP)nuwa_mreq_init, &gOrigMreqInit, &gHookedMreqInit, "-[NSMutableURLRequest initWithURL:cachePolicy:timeoutInterval:]");
        if (isAccountsd) {
            nuwa_swizzle(objc_getClass("ACDDatabaseConnection"), "managedObjectContext", (IMP)nuwa_acd_moc, &gOrigAcdMoc, &gHookedAcdMoc, "-[ACDDatabaseConnection managedObjectContext]");
        }
        if (Class ssv = objc_getClass("SSVFairPlaySAPSession")) {
            nuwa_swizzle(ssv, "primed", (IMP)nuwa_ssv_primed, NULL, &gHookedSsvPrimed, "-[SSVFairPlaySAPSession primed]");
            nuwa_swizzle(ssv, "signatureWithData:error:", (IMP)nuwa_ssv_sig, &gOrigSsvSig, &gHookedSsvSig, "-[SSVFairPlaySAPSession signatureWithData:error:]");
            nuwa_swizzle(ssv, "_signData:error:", (IMP)nuwa_ssv_sign, &gOrigSsvSign, &gHookedSsvSign, "-[SSVFairPlaySAPSession _signData:error:]");
            nuwa_swizzle(ssv, "signData:completionBlock:", (IMP)nuwa_ssv_sign_block, &gOrigSsvSignBlock, &gHookedSsvSignBlock, "-[SSVFairPlaySAPSession signData:completionBlock:]");
        }
        if (Class mfp2 = objc_getClass("AMSMescalFairPlay")) {
            nuwa_swizzle(mfp2, "exchangeData:error:", (IMP)nuwa_mescal_fp_exchange, NULL, &gHookedFpExch, "-[AMSMescalFairPlay exchangeData:error:]");
            nuwa_swizzle(mfp2, "verifySignature:forData:error:", (IMP)nuwa_mescal_fp_verify_yes, NULL, &gHookedFpVerify, "-[AMSMescalFairPlay verifySignature:forData:error:]");
            nuwa_swizzle(mfp2, "verifyPrimeSignature:error:", (IMP)nuwa_mescal_fp_verify_prime_yes, NULL, &gHookedFpVerifyPrime, "-[AMSMescalFairPlay verifyPrimeSignature:error:]");
        }
        if (Class envMon = objc_getClass("ICEnvironmentMonitor")) {
            nuwa_swizzle(envMon, "isRemoteServerLikelyReachable", (IMP)nuwa_env_yes, NULL, &gHookedEnvReach, "-[ICEnvironmentMonitor isRemoteServerLikelyReachable]");
            nuwa_swizzle(envMon, "isWiFiAssociated", (IMP)nuwa_env_yes, NULL, &gHookedEnvWifi, "-[ICEnvironmentMonitor isWiFiAssociated]");
            nuwa_swizzle(envMon, "isWiFiActive", (IMP)nuwa_env_yes, NULL, &gHookedEnvWifiAct, "-[ICEnvironmentMonitor isWiFiActive]");
            nuwa_swizzle(envMon, "isNetworkConstrained", (IMP)nuwa_env_no, NULL, &gHookedEnvConst, "-[ICEnvironmentMonitor isNetworkConstrained]");
            nuwa_swizzle(envMon, "networkType", (IMP)nuwa_env_net_type, &gOrigEnvNetType, &gHookedEnvNetType, "-[ICEnvironmentMonitor networkType]");
        }
        if (Class mtl = objc_getClass("CAMetalLayer")) {
            const char *p = getprogname();
            if (p && (!strcmp(p, "Weather") || !strcmp(p, "WeatherWidget") || !strcmp(p, "WeatherPoster"))) {
                nuwa_swizzle(mtl, "setPixelFormat:", (IMP)nuwa_metal_set_fmt, &gOrigMetalSetFmt, &gHookedMetalFmt, "-[CAMetalLayer setPixelFormat:]");
            }
        }
        Class msess = objc_getClass("AMSMescalSession");
        nuwa_swizzle(msess, "signData:bag:error:", (IMP)nuwa_mescal_sess_sign, &gOrigMescalSessSign, &gHookedMescalSessSign, "-[AMSMescalSession signData:bag:error:]");
        nuwa_swizzle(msess, "signData:bag:", (IMP)nuwa_mescal_sess_sign_bag, &gOrigMescalSessSignBag, &gHookedMescalSessSignBag, "-[AMSMescalSession signData:bag:]");
        Class mfp = objc_getClass("AMSMescalFairPlay");
        nuwa_swizzle(mfp, "initWithMescalType:logKey:error:", (IMP)nuwa_mescal_fp_init, &gOrigMescalFpInit, &gHookedMescalFpInit, "-[AMSMescalFairPlay initWithMescalType:logKey:error:]");
        nuwa_swizzle(mfp, "isComplete", (IMP)nuwa_mescal_fp_complete, &gOrigMescalFpComplete, &gHookedMescalFpComplete, "-[AMSMescalFairPlay isComplete]");
        nuwa_swizzle(mfp, "signData:error:", (IMP)nuwa_mescal_fp_sign, &gOrigMescalFpSign, &gHookedMescalFpSign, "-[AMSMescalFairPlay signData:error:]");
        Class pat = objc_getClass("NSPPrivateAccessTokenFetcher");
        nuwa_swizzle(pat, "fetchTokenWithQueue:completionHandler:", (IMP)nuwa_pat_fetch, &gOrigPatFetch, &gHookedPatFetch, "-[NSPPrivateAccessTokenFetcher fetchTokenWithQueue:completionHandler:]");
        Class mp = objc_getClass("AMSMutablePromise");
        nuwa_swizzle(mp, "finishWithError:", (IMP)nuwa_ams_promise_finish_err, &gOrigAmsPromiseFinishErr, &gHookedAmsPromiseFinishErr, "-[AMSMutablePromise finishWithError:]");
        Class dec = objc_getClass("AMSURLResponseDecoder");
        nuwa_swizzle(dec, "resultFromResult:error:", (IMP)nuwa_ams_resp_decode, &gOrigAmsRespDecode, &gHookedAmsRespDecode, "-[AMSURLResponseDecoder resultFromResult:error:]");
        Class ures = objc_getClass("AMSURLResult");
        nuwa_swizzle(ures, "object", (IMP)nuwa_ams_url_result_obj, &gOrigAmsUrlResultObj, &gHookedAmsUrlResultObj, "-[AMSURLResult object]");
        Class usess = objc_getClass("AMSURLSession");
        nuwa_swizzle(usess, "dataTaskPromiseWithRequest:", (IMP)nuwa_ams_sess_data_task, &gOrigAmsSessDataTask, &gHookedAmsSessDataTask, "-[AMSURLSession dataTaskPromiseWithRequest:]");
        Class amsAni = objc_getClass("AMSAnisette");
        if (amsAni) {
            Class meta = object_getClass(amsAni);
            nuwa_swizzle(meta, "_headersForRequest:account:type:", (IMP)nuwa_ams_anisette_ihdrs, &gOrigAmsAnisetteHdrs, &gHookedAmsAnisetteHdrs, "+[AMSAnisette _headersForRequest:account:type:]");
        }
        Class amsKb = objc_getClass("AMSKeybag");
        if (amsKb) {
            nuwa_swizzle(amsKb, "keybagSyncDataWithAccountID:transactionType:error:", (IMP)nuwa_kb_sync_acct, &gOrigKbSyncAcct, &gHookedKbSyncAcct, "-[AMSKeybag keybagSyncDataWithAccountID:transactionType:error:]");
            nuwa_swizzle(amsKb, "keybagSyncData:transactionType:outError:", (IMP)nuwa_kb_sync_legacy, &gOrigKbSyncLegacy, &gHookedKbSyncLegacy, "-[AMSKeybag keybagSyncData:transactionType:outError:]");
            nuwa_swizzle(amsKb, "keybagSyncDataWithAccountID:transactionType:errorForSwift:", (IMP)nuwa_kb_sync_swift, &gOrigKbSyncSwift, &gHookedKbSyncSwift, "-[AMSKeybag keybagSyncDataWithAccountID:transactionType:errorForSwift:]");
        }
    }

    os_unfair_lock_unlock(&gLock);
}

static void nuwa_install_akd_aps_hook(void);

static bool nuwa_image_may_need_hooks(const struct mach_header *mh) {
    if (!mh) return true;
    Dl_info info = {};
    if (!dladdr(mh, &info) || !info.dli_fname || !info.dli_fname[0]) {
        return true;
    }
    const char *path = info.dli_fname;
    /* Skip unrelated PreferenceBundles and non-account bundles loaded during
     * Preferences / Settings cold launch (#44). */
    static const char *const kTargetSubs[] = {
        "AuthKit",
        "AppleAccount",
        "AppleAccountUI",
        "AppleAccountSettingsUI",
        "AppleIDSSOAuthentication",
        "CommunicationsSetupUI",
        "IDS",
        "CoreCDP",
        "CloudKit",
        "C2",
        "UserManagement",
        "ApplePushService",
        "CloudServices",
        "FamilyCircle",
        "iCloudNotification",
        "AppleMediaServices",
        "Accounts",
        "StoreServices",
        "iTunesStore",
        "AppStore",
        "MobileStore",
        "CommerceKit",
        "FairPlay",
        "ADI",
        "CoreADI",
        "Security",
        "CFNetwork",
        "Foundation",
        "AppleID",
        "SetupAssistant",
        "akd",
        "accountsd",
        "appleaccountd",
        "appstored",
        "itunesstored",
        "amsaccountsd",
        "amsengagementd",
        "mobileactivationd",
        "storekitd",
        "cdpd",
        "cloudd",
        "apsd",
        "ind",
        "familycircled",
        "com.apple.sbd",
        "libNuwaAppleID",
    };
    for (size_t i = 0; i < sizeof(kTargetSubs) / sizeof(kTargetSubs[0]); ++i) {
        if (strstr(path, kTargetSubs[i]) != NULL) return true;
    }
    return false;
}

static void nuwa_image_added(const struct mach_header *mh, intptr_t slide) {
    (void)slide;
    if (!nuwa_image_may_need_hooks(mh)) return;
    nuwa_install_hooks();
    const char *p = getprogname();
    if (p && !strcmp(p, "akd")) nuwa_install_akd_aps_hook();
}

static NSData *(*orig_ak_public_aps_token)(id, SEL) = nullptr;
static _Thread_local int t_in_ak_aps_probe = 0;

static NSData *nuwa_ak_public_aps_token(id self, SEL _cmd) {
    if (t_in_ak_aps_probe > 0 || !self) {
        return orig_ak_public_aps_token ? orig_ak_public_aps_token(self, _cmd) : nil;
    }
    Class cls = object_getClass(self);
    Ivar q_ivar = cls ? class_getInstanceVariable(cls, "_pushServiceQueue") : NULL;
    Ivar conn_ivar = cls ? class_getInstanceVariable(cls, "_apsConnection") : NULL;
    if (!q_ivar || !conn_ivar || ivar_getOffset(q_ivar) <= 0 || ivar_getOffset(conn_ivar) <= 0) {
        return orig_ak_public_aps_token ? orig_ak_public_aps_token(self, _cmd) : nil;
    }
    id q_obj = object_getIvar(self, q_ivar);
    if (!q_obj) return orig_ak_public_aps_token ? orig_ak_public_aps_token(self, _cmd) : nil;
    dispatch_queue_t q = (dispatch_queue_t)q_obj;
    __block bool has_tok = false;
    SEL pub_sel = sel_registerName("publicToken");
    t_in_ak_aps_probe++;
    const char *cur_lbl = dispatch_queue_get_label(DISPATCH_CURRENT_QUEUE_LABEL);
    const char *q_lbl = dispatch_queue_get_label(q);
    if (cur_lbl && q_lbl && q_lbl[0] && strcmp(cur_lbl, q_lbl) == 0) {
        id conn = object_getIvar(self, conn_ivar);
        if (conn && [conn respondsToSelector:pub_sel]) {
            has_tok = (((NSData *(*)(id, SEL))objc_msgSend)(conn, pub_sel) != nil);
        }
    } else {
        dispatch_sync(q, ^{
            id conn = object_getIvar(self, conn_ivar);
            if (conn && [conn respondsToSelector:pub_sel]) {
                has_tok = (((NSData *(*)(id, SEL))objc_msgSend)(conn, pub_sel) != nil);
            }
        });
    }
    t_in_ak_aps_probe--;
    if (has_tok) {
        return orig_ak_public_aps_token ? orig_ak_public_aps_token(self, _cmd) : nil;
    }
    nuwa_diag_write_line("akd _publicAPSToken fast-nil");
    return nil;
}

static BOOL (*orig_ak_should_process_push)(id, SEL, id, id) = nullptr;
static BOOL nuwa_ak_should_process_push(id self, SEL _cmd, id message, id account) {
    if (message != nil) {
        SEL cmd_sel = sel_registerName("command");
        if ([message respondsToSelector:cmd_sel]) {
            unsigned long long cmd = ((NSUInteger (*)(id, SEL))objc_msgSend)(message, cmd_sel);
            /* 22G100 cmd=100 (0x64) calls ADIGenerateOTPCode (-45017 -> AKAnisetteError -8004) without SEP. */
            if (cmd == 100ULL) {
                nuwa_diag_write_line("push_suppress cmd=100");
                return NO;
            }
        }
    }
    return orig_ak_should_process_push ? orig_ak_should_process_push(self, _cmd, message, account) : NO;
}

static void nuwa_install_akd_aps_hook(void) {
    static bool donePub = false;
    static bool donePush = false;
    static bool loggedMiss = false;
    Class cls = objc_getClass("AKAppleIDPushHelperService");
    if (!cls) return;
    if (!donePub) {
        Method m = class_getInstanceMethod(cls, sel_registerName("_publicAPSToken"));
        if (m) {
            orig_ak_public_aps_token = (NSData *(*)(id, SEL))method_getImplementation(m);
            method_setImplementation(m, (IMP)nuwa_ak_public_aps_token);
            donePub = true;
            nuwa_diag_write_line("akd_aps_hook cls=1 m=1");
        } else if (!loggedMiss) {
            loggedMiss = true;
            nuwa_diag_write_line("akd_aps_hook cls=1 m=0");
        }
    }
    if (!donePush) {
        Method mp = class_getInstanceMethod(cls, sel_registerName("_shouldProcessPushMessage:withAccount:"));
        if (mp) {
            orig_ak_should_process_push = (BOOL (*)(id, SEL, id, id))method_getImplementation(mp);
            method_setImplementation(mp, (IMP)nuwa_ak_should_process_push);
            donePush = true;
            nuwa_diag_write_line("akd_push_cmd100_guard=1");
        }
    }
}

/* ---- Clean sign-out & IDSSignInController 5s cap (Preferences / appleaccountd / accountsd) ---- */
static double (*gOrigIdsTimeout)(id, SEL) = nullptr;
static void (*gOrigIdsSignInCred)(id, SEL, id, id, unsigned long long, BOOL, id) = nullptr;
static void (*gOrigIdsSignInUser)(id, SEL, id, unsigned long long, BOOL, id) = nullptr;
static BOOL (*gOrigAauiDlsKnown)(id, SEL) = nullptr;
static BOOL (*gOrigAauiDlsEnabled)(id, SEL) = nullptr;
static BOOL (*gOrigAcdCanRemove)(id, SEL, id, id, NSError *__autoreleasing *) = nullptr;
static BOOL gHookedIdsTimeout, gHookedIdsCred, gHookedIdsUser;
static BOOL gHookedAaBetterSo, gHookedAauiSoRedesign, gHookedSoConvDone, gHookedSoDone;
static BOOL gHookedDlsKnown, gHookedDlsEn, gHookedAauiSoOpts, gHookedAcdCanRm;

static double nuwa_ids_timeout_cap(id self, SEL _cmd) {
    double orig = gOrigIdsTimeout ? gOrigIdsTimeout(self, _cmd) : 5.0;
    return (orig > 5.0 || orig <= 0.0) ? 5.0 : orig;
}

static void nuwa_ids_signin_cred(id self, SEL _cmd, id user, id cred, unsigned long long svc, BOOL waitReg, id comp) {
    if (waitReg) nuwa_diag_write_line("IDS waitReg=1->0 svc=%llu", svc);
    if (gOrigIdsSignInCred) gOrigIdsSignInCred(self, _cmd, user, cred, svc, NO, comp);
}

static void nuwa_ids_signin_user(id self, SEL _cmd, id user, unsigned long long svc, BOOL waitReg, id comp) {
    if (waitReg) nuwa_diag_write_line("IDS(noCred) waitReg=1->0 svc=%llu", svc);
    if (gOrigIdsSignInUser) gOrigIdsSignInUser(self, _cmd, user, svc, NO, comp);
}

static BOOL nuwa_so_no(id self, SEL _cmd) { (void)self; (void)_cmd; return NO; }
static BOOL nuwa_dls_known(id self, SEL _cmd) {
    (void)(gOrigAauiDlsKnown ? gOrigAauiDlsKnown(self, _cmd) : NO);
    return YES;
}
static BOOL nuwa_dls_enabled(id self, SEL _cmd) {
    (void)(gOrigAauiDlsEnabled ? gOrigAauiDlsEnabled(self, _cmd) : NO);
    return NO;
}
static id nuwa_aaui_so_opts(id self, SEL _cmd) { (void)self; (void)_cmd; return @{}; }
static void nuwa_so_completed_restore(id self, SEL _cmd, id comp) {
    (void)self; (void)_cmd;
    nuwa_diag_write_line("SignOut completedRestore->YES");
    void (^cb)(BOOL) = comp;
    if (cb) cb(YES);
}

static BOOL nuwa_acd_can_remove(id self, SEL _cmd, id account, id store, NSError *__autoreleasing *error) {
    NSError *localErr = nil;
    BOOL ok = gOrigAcdCanRemove ? gOrigAcdCanRemove(self, _cmd, account, store, &localErr) : YES;
    if (!ok && localErr) {
        const char *acctTypeC = NULL;
        if (account && [account respondsToSelector:sel_registerName("accountType")]) {
            id at = ((id (*)(id, SEL))objc_msgSend)(account, sel_registerName("accountType"));
            if (at && [at respondsToSelector:sel_registerName("identifier")]) {
                id ident = ((id (*)(id, SEL))objc_msgSend)(at, sel_registerName("identifier"));
                if ([ident isKindOfClass:NSString.class]) acctTypeC = [(NSString *)ident UTF8String];
            }
        }
        const char *domC = localErr.domain ? localErr.domain.UTF8String : NULL;
        if (nuwa_acd_should_allow_remove_override(acctTypeC, domC, (long)localErr.code)) {
            nuwa_diag_write_line("ACDAccountNotifier.canRemove override=1");
            if (error) *error = nil;
            return YES;
        }
    }
    if (error) *error = localErr;
    return ok;
}

static void nuwa_install_signout_and_ids_hooks(void) {
    const char *p = getprogname();
    if (!p) return;
    if (!strcmp(p, "Preferences")) {
        if (Class ids = objc_getClass("IDSSignInController")) {
            nuwa_swizzle(ids, "signInTimeout", (IMP)nuwa_ids_timeout_cap, (IMP *)&gOrigIdsTimeout, &gHookedIdsTimeout, "IDSSignInController.signInTimeout");
            nuwa_swizzle(ids, "signInUsername:withProvidedCredential:onService:waitUntilRegistered:completion:", (IMP)nuwa_ids_signin_cred, (IMP *)&gOrigIdsSignInCred, &gHookedIdsCred, "IDSSignInController.signInCred");
            nuwa_swizzle(ids, "signInUsername:onService:waitUntilRegistered:withCompletion:", (IMP)nuwa_ids_signin_user, (IMP *)&gOrigIdsSignInUser, &gHookedIdsUser, "IDSSignInController.signInUser");
        }
    }
    if (!strcmp(p, "Preferences") || !strcmp(p, "appleaccountd")) {
        if (Class so = objc_getClass("AASignOutFlowController")) {
            nuwa_swizzle(so, "isBetterSignOutFeatureEnabled", (IMP)nuwa_so_no, NULL, &gHookedAaBetterSo, "AASignOutFlowController.isBetterSignOutFeatureEnabled");
        }
        if (Class ff = objc_getClass("AAUIFeatureFlags")) {
            nuwa_swizzle(object_getClass(ff), "isSignOutRedesignEnabled", (IMP)nuwa_so_no, NULL, &gHookedAauiSoRedesign, "+AAUIFeatureFlags.isSignOutRedesignEnabled");
        }
        if (Class del = objc_getClass("AAUISignOutFlowControllerDelegate")) {
            nuwa_swizzle(del, "_completedRestoreFromiCloud:", (IMP)nuwa_so_completed_restore, NULL, &gHookedSoDone, "AAUISignOutFlowControllerDelegate._completedRestoreFromiCloud:");
        }
        if (Class cdel = objc_getClass("AAUIAccountConversionSignOutFlowControllerDelegate")) {
            nuwa_swizzle(cdel, "_completedRestoreFromiCloud:", (IMP)nuwa_so_completed_restore, NULL, &gHookedSoConvDone, "AAUIAccountConversionSignOutFlowControllerDelegate._completedRestoreFromiCloud:");
        }
        if (Class dls = objc_getClass("AAUIDeviceLocatorService")) {
            nuwa_swizzle(dls, "isStateKnown", (IMP)nuwa_dls_known, (IMP *)&gOrigAauiDlsKnown, &gHookedDlsKnown, "AAUIDeviceLocatorService.isStateKnown");
            nuwa_swizzle(dls, "isEnabled", (IMP)nuwa_dls_enabled, (IMP *)&gOrigAauiDlsEnabled, &gHookedDlsEn, "AAUIDeviceLocatorService.isEnabled");
        }
        if (Class sc = objc_getClass("AAUISignOutController")) {
            nuwa_swizzle(sc, "_dataclassOptions", (IMP)nuwa_aaui_so_opts, NULL, &gHookedAauiSoOpts, "AAUISignOutController._dataclassOptions");
        }
    }
    if (!strcmp(p, "accountsd")) {
        if (Class notifier = objc_getClass("ACDAccountNotifier")) {
            nuwa_swizzle(notifier, "canRemoveAccount:inStore:error:", (IMP)nuwa_acd_can_remove, (IMP *)&gOrigAcdCanRemove, &gHookedAcdCanRm, "ACDAccountNotifier.canRemoveAccount:inStore:error:");
        }
    }
}

/* ---- CoreCDP (cdpd) non-interactive guards (22G100 exact names; clearFollowUp untouched) ---- */
static void (*gOrigCdpHandleState)(id, SEL, id, id, void (^)(BOOL, BOOL, NSError *)) = nullptr;
static void (*gOrigCdpRepairCdp)(id, SEL, id, id, void (^)(BOOL, NSError *)) = nullptr;
static void (*gOrigCdpRepairEdp)(id, SEL, id, id, void (^)(BOOL, NSError *)) = nullptr;
static BOOL gHookedCdpHandle, gHookedCdpRepCdp, gHookedCdpRepEdp;
static BOOL gHookedCdpShouldRep, gHookedCdpShouldAuth, gHookedCdpShouldSilent, gHookedCdpPostFu, gHookedCdpEnroll;

static void nuwa_cdp_handle_state(id self, SEL _cmd, id ctx, id uiProvider, void (^comp)(BOOL, BOOL, NSError *)) {
    if (uiProvider != nil) {
        nuwa_diag_write_line("cdpd handleState short-circuit");
        if (comp) {
            void (^cb)(BOOL, BOOL, NSError *) = [comp copy];
            dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{ cb(YES, NO, nil); });
        }
        return;
    }
    if (gOrigCdpHandleState) gOrigCdpHandleState(self, _cmd, ctx, uiProvider, comp);
}
static void nuwa_cdp_repair_cdp(id self, SEL _cmd, id ctx, id uiProvider, void (^comp)(BOOL, NSError *)) {
    if (uiProvider != nil) {
        nuwa_diag_write_line("cdpd repairCDP short-circuit");
        if (comp) {
            void (^cb)(BOOL, NSError *) = [comp copy];
            dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{ cb(YES, nil); });
        }
        return;
    }
    if (gOrigCdpRepairCdp) gOrigCdpRepairCdp(self, _cmd, ctx, uiProvider, comp);
}
static void nuwa_cdp_repair_edp(id self, SEL _cmd, id ctx, id uiProvider, void (^comp)(BOOL, NSError *)) {
    if (uiProvider != nil) {
        nuwa_diag_write_line("cdpd repairEDP short-circuit");
        if (comp) {
            void (^cb)(BOOL, NSError *) = [comp copy];
            dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{ cb(YES, nil); });
        }
        return;
    }
    if (gOrigCdpRepairEdp) gOrigCdpRepairEdp(self, _cmd, ctx, uiProvider, comp);
}
static void nuwa_cdp_async_no(id self, SEL _cmd, id ctx, BOOL flag, void (^comp)(BOOL, NSError *)) {
    (void)self; (void)_cmd; (void)ctx; (void)flag;
    if (comp) {
        void (^cb)(BOOL, NSError *) = [comp copy];
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{ cb(NO, nil); });
    }
}
static void nuwa_cdp_post_fu(id self, SEL _cmd, id fctx, void (^comp)(BOOL, NSError *)) {
    (void)self; (void)_cmd; (void)fctx;
    nuwa_diag_write_line("cdpd postFollowUp suppressed");
    if (comp) {
        void (^cb)(BOOL, NSError *) = [comp copy];
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{ cb(YES, nil); });
    }
}
static BOOL nuwa_cdp_allow_enroll(id self, SEL _cmd) { (void)self; (void)_cmd; return NO; }

static void nuwa_install_cdpd_hooks(void) {
    if (Class ch = objc_getClass("CDPDClientHandler")) {
        nuwa_swizzle(ch, "handleCloudDataProtectionStateWithContext:uiProvider:completion:", (IMP)nuwa_cdp_handle_state, (IMP *)&gOrigCdpHandleState, &gHookedCdpHandle, "CDPDClientHandler.handleState");
        nuwa_swizzle(ch, "repairCloudDataProtectionStateWithContext:uiProvider:completion:", (IMP)nuwa_cdp_repair_cdp, (IMP *)&gOrigCdpRepairCdp, &gHookedCdpRepCdp, "CDPDClientHandler.repairCDP");
        /* 22G100 exact name (repairPDPState does not exist on 22G100). */
        nuwa_swizzle(ch, "repairEDPStateWithContext:uiProvider:completion:", (IMP)nuwa_cdp_repair_edp, (IMP *)&gOrigCdpRepairEdp, &gHookedCdpRepEdp, "CDPDClientHandler.repairEDP");
        nuwa_swizzle(ch, "shouldPerformRepairForContext:forceFetch:completion:", (IMP)nuwa_cdp_async_no, NULL, &gHookedCdpShouldRep, "CDPDClientHandler.shouldRepair");
        nuwa_swizzle(ch, "shouldPerformAuthenticatedRepairForContext:forceFetch:completion:", (IMP)nuwa_cdp_async_no, NULL, &gHookedCdpShouldAuth, "CDPDClientHandler.shouldAuthRepair");
        nuwa_swizzle(ch, "shouldPerformSilentEscrowRecordRepairWithContext:usingCache:completion:", (IMP)nuwa_cdp_async_no, NULL, &gHookedCdpShouldSilent, "CDPDClientHandler.shouldSilentEscrow");
        nuwa_swizzle(ch, "postFollowUpWithContext:completion:", (IMP)nuwa_cdp_post_fu, NULL, &gHookedCdpPostFu, "CDPDClientHandler.postFollowUp");
    }
    if (Class sm = objc_getClass("CDPDStateMachine")) {
        nuwa_swizzle(sm, "shouldAllowCDPEnrollment", (IMP)nuwa_cdp_allow_enroll, NULL, &gHookedCdpEnroll, "CDPDStateMachine.shouldAllowCDPEnrollment");
    }
}

/* ---- CloudKitDaemon (cloudd): C2 identity alignment & icloud-content.com HTTP/3 opt-out ---- */
static id (*gOrigC2SessionCfg)(id, SEL, NSString *) = nullptr;
static id (*gOrigC2CopyReq)(id, SEL, id) = nullptr;
static id (*gOrigC2DecorateTask)(id, SEL, id) = nullptr;
static BOOL gHookedC2Cfg, gHookedC2Req, gHookedC2Task;

static bool nuwa_c2_should_disable_h3(id c2Opts, NSString *cfgName) {
    if (cfgName && [cfgName isKindOfClass:NSString.class] &&
        nuwa_core_contains_ci(cfgName.UTF8String, "icloud-content.com")) {
        return true;
    }
    if (!c2Opts) return false;
    SEL origHostSel = sel_registerName("originalHost");
    if ([c2Opts respondsToSelector:origHostSel]) {
        id h = ((id (*)(id, SEL))objc_msgSend)(c2Opts, origHostSel);
        if ([h isKindOfClass:NSString.class] && nuwa_host_is_icloud_content([(NSString *)h UTF8String])) {
            return true;
        }
    }
    SEL invUrlSel = sel_registerName("invokedURL");
    if ([c2Opts respondsToSelector:invUrlSel]) {
        id u = ((id (*)(id, SEL))objc_msgSend)(c2Opts, invUrlSel);
        if ([u isKindOfClass:NSURL.class] && nuwa_host_is_icloud_content([(NSURL *)u host].UTF8String)) {
            return true;
        }
    }
    return false;
}

static id nuwa_c2_session_cfg(id self, SEL _cmd, NSString *name) {
    id cfg = gOrigC2SessionCfg ? gOrigC2SessionCfg(self, _cmd, name) : nil;
    if (cfg && nuwa_c2_should_disable_h3(self, name)) {
        SEL setH3 = sel_registerName("set_allowsHTTP3:");
        if ([cfg respondsToSelector:setH3]) {
            ((void (*)(id, SEL, BOOL))objc_msgSend)(cfg, setH3, NO);
        }
    }
    return cfg;
}

static id nuwa_c2_copy_req(id self, SEL _cmd, id req) {
    id dec = gOrigC2CopyReq ? gOrigC2CopyReq(self, _cmd, req) : nil;
    if ([dec isKindOfClass:NSMutableURLRequest.class]) {
        NSMutableURLRequest *mreq = (NSMutableURLRequest *)dec;
        NSURL *u = mreq.URL;
        if (u && nuwa_host_is_icloud(u.host.UTF8String)) {
            NSString *ci = nil, *did = nil, *lu = nil;
            if (nuwa_get_cached_gsa_identity(&ci, &did, &lu) && ci.length > 0 && did.length > 0) {
                [mreq setValue:ci forHTTPHeaderField:@"X-MMe-Client-Info"];
                if ([mreq valueForHTTPHeaderField:@"X-CloudKit-DeviceID"] != nil) {
                    [mreq setValue:did forHTTPHeaderField:@"X-CloudKit-DeviceID"];
                }
                if ([mreq valueForHTTPHeaderField:@"X-Mme-Device-Id"] != nil) {
                    [mreq setValue:did forHTTPHeaderField:@"X-Mme-Device-Id"];
                }
                if ([mreq valueForHTTPHeaderField:@"X-Apple-Device-Id"] != nil) {
                    [mreq setValue:did forHTTPHeaderField:@"X-Apple-Device-Id"];
                }
            }
        }
        if (u && nuwa_host_is_icloud_content(u.host.UTF8String)) {
            SEL setH3 = sel_registerName("setAssumesHTTP3Capable:");
            if ([mreq respondsToSelector:setH3]) {
                ((void (*)(id, SEL, BOOL))objc_msgSend)(mreq, setH3, NO);
            }
        }
    }
    return dec;
}

static id nuwa_c2_decorate_task(id self, SEL _cmd, id task) {
    id out = gOrigC2DecorateTask ? gOrigC2DecorateTask(self, _cmd, task) : task;
    if (out && nuwa_c2_should_disable_h3(self, nil)) {
        SEL setH3 = sel_registerName("set_assumesHTTP3Capable:");
        if ([out respondsToSelector:setH3]) {
            ((void (*)(id, SEL, BOOL))objc_msgSend)(out, setH3, NO);
        }
        SEL setQuic = sel_registerName("set_allowsQUIC:");
        if ([out respondsToSelector:setQuic]) {
            ((void (*)(id, SEL, BOOL))objc_msgSend)(out, setQuic, NO);
        }
    }
    return out;
}

static void nuwa_install_cloudd_hooks(void) {
    if (Class c2 = objc_getClass("C2RequestOptions")) {
        nuwa_swizzle(c2, "sessionConfigurationWithName:", (IMP)nuwa_c2_session_cfg, (IMP *)&gOrigC2SessionCfg, &gHookedC2Cfg, "C2RequestOptions.sessionConfigurationWithName:");
        nuwa_swizzle(c2, "copyAndDecorateRequest:", (IMP)nuwa_c2_copy_req, (IMP *)&gOrigC2CopyReq, &gHookedC2Req, "C2RequestOptions.copyAndDecorateRequest:");
        nuwa_swizzle(c2, "decorateTask:", (IMP)nuwa_c2_decorate_task, (IMP *)&gOrigC2DecorateTask, &gHookedC2Task, "C2RequestOptions.decorateTask:");
    }
}

/* ---- SecureBackupDaemon (com.apple.sbd): LakituRequest identity align ---- */
static id (*gOrigLakituUrlReq)(id, SEL) = nullptr;
static BOOL gHookedLakituReq;
static id nuwa_lakitu_url_req(id self, SEL _cmd) {
    id r = gOrigLakituUrlReq ? gOrigLakituUrlReq(self, _cmd) : nil;
    return nuwa_aa_align_req_obj(r, "LakituReq");
}
static void nuwa_install_sbd_hooks(void) {
    if (Class lk = objc_getClass("LakituRequest")) {
        nuwa_swizzle(lk, "urlRequest", (IMP)nuwa_lakitu_url_req, (IMP *)&gOrigLakituUrlReq, &gHookedLakituReq, "LakituRequest.urlRequest");
    }
}

static SecIdentityRef gApsdIdentity = NULL;
static int64_t gApsdLastMissMs = 0;
static BOOL (*gOrigApsBaaEnabled)(id, SEL);
static BOOL (*gOrigApsUseMulti)(id, SEL);
static BOOL (*gOrigApsDevIdSup)(id, SEL);
static BOOL (*gOrigApsAlbertSup)(id, SEL);
static void (*gOrigApsCopyId)(id, SEL, SecIdentityRef *);
static BOOL (*gOrigApsHasChanged)(id, SEL);
static BOOL gHookedApsBaa, gHookedApsMulti, gHookedApsDevId, gHookedApsAlbert, gHookedApsCopy, gHookedApsChanged;

static bool nuwa_apsd_read_file_strict(const char *path, size_t minSz, size_t maxSz,
                                       uint8_t *buf, size_t *outLen, bool checkModeStrict) {
    if (outLen) *outLen = 0;
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st = {};
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd);
        return false;
    }
    if (checkModeStrict && (st.st_mode & (S_IWGRP | S_IROTH | S_IWOTH)) != 0) {
        nuwa_diag_write_line("apsd p12 reject mode=%o", (unsigned)(st.st_mode & 0777));
        close(fd);
        return false;
    }
    if (st.st_size < (off_t)minSz || st.st_size > (off_t)maxSz) {
        close(fd);
        return false;
    }
    size_t want = (size_t)st.st_size;
    size_t got = 0;
    while (got < want) {
        ssize_t n = read(fd, buf + got, want - got);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            close(fd);
            return false;
        }
        got += (size_t)n;
    }
    close(fd);
    if (outLen) *outLen = got;
    return true;
}

static void nuwa_apsd_zero(void *p, size_t n) {
    volatile uint8_t *vp = (volatile uint8_t *)p;
    for (size_t i = 0; i < n; ++i) vp[i] = 0;
}

static SecIdentityRef nuwa_apsd_copy_identity(void) {
    os_unfair_lock_lock(&gLock);
    if (gApsdIdentity) {
        SecIdentityRef out = (SecIdentityRef)CFRetain(gApsdIdentity);
        os_unfair_lock_unlock(&gLock);
        return out;
    }
    int64_t now = nuwa_mono_ms();
    if (gApsdLastMissMs == 0 || (now - gApsdLastMissMs) >= 5000) {
        static const char *const kP12Paths[] = {
            "/private/var/hakios_sapd/apns_identity.p12",
            "/private/var/mobile/Library/ApplePushService/apns_identity.p12",
        };
        static const char *const kPassPaths[] = {
            "/private/var/hakios_sapd/apns_identity.pass",
            "/private/var/mobile/Library/ApplePushService/apns_identity.pass",
        };
        uint8_t *p12Buf = (uint8_t *)calloc(1, 65536u);
        uint8_t passBuf[257] = {};
        if (p12Buf) {
            for (size_t i = 0; i < sizeof(kP12Paths) / sizeof(kP12Paths[0]) && !gApsdIdentity; ++i) {
                size_t p12Len = 0;
                if (!nuwa_apsd_read_file_strict(kP12Paths[i], 128u, 65536u, p12Buf, &p12Len, true)) {
                    continue;
                }
                size_t passLen = 0;
                passBuf[0] = '\0';
                if (nuwa_apsd_read_file_strict(kPassPaths[i], 0u, 256u, passBuf, &passLen, false)) {
                    while (passLen > 0 && (passBuf[passLen - 1] == '\n' || passBuf[passLen - 1] == '\r')) {
                        passBuf[--passLen] = '\0';
                    }
                    passBuf[passLen] = '\0';
                }
                NSData *p12 = [NSData dataWithBytes:p12Buf length:p12Len];
                NSString *pass = [[NSString alloc] initWithBytes:passBuf length:passLen encoding:NSUTF8StringEncoding] ?: @"";
                CFArrayRef items = NULL;
                NSDictionary *opts = @{ (__bridge id)kSecImportExportPassphrase : pass };
                OSStatus st = SecPKCS12Import((__bridge CFDataRef)p12, (__bridge CFDictionaryRef)opts, &items);
                if (st == errSecSuccess && items) {
                    for (CFIndex j = 0; j < CFArrayGetCount(items); ++j) {
                        CFTypeRef elem = CFArrayGetValueAtIndex(items, j);
                        if (!elem || CFGetTypeID(elem) != CFDictionaryGetTypeID()) continue;
                        CFTypeRef val = CFDictionaryGetValue((CFDictionaryRef)elem, kSecImportItemIdentity);
                        if (val && CFGetTypeID(val) == SecIdentityGetTypeID()) {
                            SecIdentityRef cand = (SecIdentityRef)val;
                            SecCertificateRef cert = NULL;
                            SecKeyRef key = NULL;
                            OSStatus cs = SecIdentityCopyCertificate(cand, &cert);
                            OSStatus ks = SecIdentityCopyPrivateKey(cand, &key);
                            if (cert) CFRelease(cert);
                            if (key) CFRelease(key);
                            if (cs == errSecSuccess && ks == errSecSuccess) {
                                gApsdIdentity = (SecIdentityRef)CFRetain(cand);
                                nuwa_diag_write_line("apsd identity=LOADED bytes=%lu idx=%lu",
                                                     (unsigned long)p12Len, (unsigned long)i);
                                break;
                            }
                        }
                    }
                    CFRelease(items);
                } else {
                    nuwa_diag_write_line("apsd p12 import_fail st=%d idx=%lu", (int)st, (unsigned long)i);
                }
                nuwa_apsd_zero(passBuf, sizeof(passBuf));
                nuwa_apsd_zero(p12Buf, p12Len);
            }
            free(p12Buf);
        }
        if (!gApsdIdentity) gApsdLastMissMs = now;
    }
    SecIdentityRef out = gApsdIdentity ? (SecIdentityRef)CFRetain(gApsdIdentity) : NULL;
    os_unfair_lock_unlock(&gLock);
    return out;
}
static BOOL nuwa_apsd_has_id(void) {
    SecIdentityRef idRef = nuwa_apsd_copy_identity();
    if (idRef) { CFRelease(idRef); return YES; }
    return NO;
}
static BOOL nuwa_aps_baa_enabled(id self, SEL _cmd) { return nuwa_apsd_has_id() ? NO : (gOrigApsBaaEnabled ? gOrigApsBaaEnabled(self, _cmd) : NO); }
static BOOL nuwa_aps_use_multi(id self, SEL _cmd) { return nuwa_apsd_has_id() ? NO : (gOrigApsUseMulti ? gOrigApsUseMulti(self, _cmd) : NO); }
static BOOL nuwa_aps_dev_id_sup(id self, SEL _cmd) { return nuwa_apsd_has_id() ? NO : (gOrigApsDevIdSup ? gOrigApsDevIdSup(self, _cmd) : NO); }
static BOOL nuwa_aps_albert_sup(id self, SEL _cmd) { return nuwa_apsd_has_id() ? YES : (gOrigApsAlbertSup ? gOrigApsAlbertSup(self, _cmd) : NO); }
static void nuwa_aps_copy_id(id self, SEL _cmd, SecIdentityRef *outId) {
    SecIdentityRef idRef = nuwa_apsd_copy_identity();
    if (idRef) {
        if (outId) *outId = idRef; else CFRelease(idRef);
        return;
    }
    if (gOrigApsCopyId) gOrigApsCopyId(self, _cmd, outId);
}
static BOOL nuwa_aps_has_changed(id self, SEL _cmd) { return nuwa_apsd_has_id() ? NO : (gOrigApsHasChanged ? gOrigApsHasChanged(self, _cmd) : NO); }

static void nuwa_install_apsd_hooks(void) {
    static BOOL loggedInit = NO;
    if (!loggedInit) {
        loggedInit = YES;
        SecIdentityRef testId = nuwa_apsd_copy_identity();
        os_log_error(gLog, "NuwaAppleID[apsd]: init identity=%{public}s", testId ? "LOADED" : "NULL");
        if (testId) CFRelease(testId);
    }
    Class util = objc_getClass("APSIdentityUtilities");
    if (util) {
        Class utilMeta = object_getClass(util);
        nuwa_swizzle(util, "baaPushIdentityEnabled", (IMP)nuwa_aps_baa_enabled, (IMP *)&gOrigApsBaaEnabled, &gHookedApsBaa, "APSIdentityUtilities.baa");
        if (!gHookedApsBaa && utilMeta) nuwa_swizzle(utilMeta, "baaPushIdentityEnabled", (IMP)nuwa_aps_baa_enabled, (IMP *)&gOrigApsBaaEnabled, &gHookedApsBaa, "+APSIdentityUtilities.baa");
        nuwa_swizzle(util, "useMultiIdentityProvider", (IMP)nuwa_aps_use_multi, (IMP *)&gOrigApsUseMulti, &gHookedApsMulti, "APSIdentityUtilities.multi");
        if (!gHookedApsMulti && utilMeta) nuwa_swizzle(utilMeta, "useMultiIdentityProvider", (IMP)nuwa_aps_use_multi, (IMP *)&gOrigApsUseMulti, &gHookedApsMulti, "+APSIdentityUtilities.multi");
        nuwa_swizzle(util, "deviceIdentitySupported", (IMP)nuwa_aps_dev_id_sup, (IMP *)&gOrigApsDevIdSup, &gHookedApsDevId, "APSIdentityUtilities.devid");
        if (!gHookedApsDevId && utilMeta) nuwa_swizzle(utilMeta, "deviceIdentitySupported", (IMP)nuwa_aps_dev_id_sup, (IMP *)&gOrigApsDevIdSup, &gHookedApsDevId, "+APSIdentityUtilities.devid");
        nuwa_swizzle(util, "albertIdentitySupported", (IMP)nuwa_aps_albert_sup, (IMP *)&gOrigApsAlbertSup, &gHookedApsAlbert, "APSIdentityUtilities.albert");
        if (!gHookedApsAlbert && utilMeta) nuwa_swizzle(utilMeta, "albertIdentitySupported", (IMP)nuwa_aps_albert_sup, (IMP *)&gOrigApsAlbertSup, &gHookedApsAlbert, "+APSIdentityUtilities.albert");
    }
    Class kc = objc_getClass("APSKeychainClientIdentityProvider");
    if (kc) {
        nuwa_swizzle(kc, "_copyClientIdentityFromKeychain:", (IMP)nuwa_aps_copy_id, (IMP *)&gOrigApsCopyId, &gHookedApsCopy, "APSKeychain.copyId");
        nuwa_swizzle(kc, "hasUnderlyingIdentityChanged", (IMP)nuwa_aps_has_changed, (IMP *)&gOrigApsHasChanged, &gHookedApsChanged, "APSKeychain.changed");
    }
}

#include <sys/sysctl.h>
#include <mach/mach.h>

static float gNuwaTorchLevel = 0.0f;
static bool gHookedAvfHas = false, gHookedAvfInit = false, gHookedAvfAvail = false, gHookedAvfOver = false;
static bool gHookedAvfLevel = false, gHookedAvfOn = false, gHookedAvfOff = false, gHookedAvfSet = false;
static bool gHookedAvfBeam = false, gHookedSbHas = false, gHookedSbAvail = false, gHookedSbOver = false;
static bool gHookedSbSetLevel = false, gHookedSbOn = false, gHookedSbOff = false, gHookedSbPrivOn = false, gHookedSbPrivOff = false;
static IMP gOrigAvfDummy = NULL;
static void (*gOrigSbSetLevel)(id, SEL, NSUInteger) = NULL;
static void (*gOrigSbOn)(id, SEL, id) = NULL;
static void (*gOrigSbOff)(id, SEL, id) = NULL;
static void (*gOrigSbPrivOn)(id, SEL) = NULL;
static void (*gOrigSbPrivOff)(id, SEL) = NULL;
static void nuwa_torch_write_sysctl(float level);

static void nuwa_sb_privOn(id self, SEL _cmd) {
    if (gOrigSbPrivOn) gOrigSbPrivOn(self, _cmd);
    if (gNuwaTorchLevel <= 0.0f) gNuwaTorchLevel = 0.5f;
    nuwa_torch_write_sysctl(gNuwaTorchLevel);
}

static void nuwa_sb_privOff(id self, SEL _cmd) {
    if (gOrigSbPrivOff) gOrigSbPrivOff(self, _cmd);
    gNuwaTorchLevel = 0.0f;
    nuwa_torch_write_sysctl(0.0f);
}

static void nuwa_sb_setLevel(id self, SEL _cmd, NSUInteger level) {
    if (gOrigSbSetLevel) gOrigSbSetLevel(self, _cmd, level);
    float f = (level == 0) ? 0.0f : ((level >= 4) ? 1.0f : (float)level * 0.25f);
    nuwa_torch_write_sysctl(f);
}

static void nuwa_sb_turnOn(id self, SEL _cmd, id reason) {
    if (gOrigSbOn) gOrigSbOn(self, _cmd, reason);
    if (gNuwaTorchLevel <= 0.0f) {
        gNuwaTorchLevel = 0.5f;
        nuwa_torch_write_sysctl(0.5f);
    }
}

static void nuwa_sb_turnOff(id self, SEL _cmd, id reason) {
    if (gOrigSbOff) gOrigSbOff(self, _cmd, reason);
    gNuwaTorchLevel = 0.0f;
    nuwa_torch_write_sysctl(0.0f);
}

static id nuwa_avf_init(id self, SEL _cmd) {
    (void)_cmd;
    // Bypass AVFlashlight's real -init (which calls _setupFlashlight and returns nil without a camera).
    return self;
}

static BOOL nuwa_avf_beamWidthSupported(id self, SEL _cmd) {
    (void)self; (void)_cmd;
    return NO;
}

static uint32_t gTorchConn = 0;

static void nuwa_torch_write_sysctl(float level) {
    if (level < 0.0f) level = 0.0f;
    if (level > 1.0f) level = 1.0f;
    int pct = (int)(level * 100.0f + 0.5f);
    if (level > 0.0f && pct == 0) pct = 1;
    // Try IOKit ShengAudioService selector 9 first (works inside SpringBoard sandbox)
    static void *iokit = NULL;
    typedef CFMutableDictionaryRef (*fn_match)(const char *);
    typedef uint32_t (*fn_get)(uint32_t, CFDictionaryRef);
    typedef int (*fn_open)(uint32_t, uint32_t, uint32_t, uint32_t *);
    typedef int (*fn_call)(uint32_t, uint32_t, const uint64_t *, uint32_t, uint64_t *, uint32_t *);
    typedef int (*fn_rel)(uint32_t);
    static fn_match pMatch = NULL;
    static fn_get pGet = NULL;
    static fn_open pOpen = NULL;
    static fn_call pCall = NULL;
    static fn_rel pRel = NULL;
    if (!iokit) {
        iokit = dlopen("/System/Library/Frameworks/IOKit.framework/IOKit", RTLD_LAZY);
        if (iokit) {
            pMatch = (fn_match)dlsym(iokit, "IOServiceMatching");
            pGet = (fn_get)dlsym(iokit, "IOServiceGetMatchingService");
            pOpen = (fn_open)dlsym(iokit, "IOServiceOpen");
            pCall = (fn_call)dlsym(iokit, "IOConnectCallScalarMethod");
            pRel = (fn_rel)dlsym(iokit, "IOObjectRelease");
        }
    }
    static int gLastSentPct = -1;
    if (pct == gLastSentPct) return;
    if (!gTorchConn && pMatch && pGet && pOpen) {
        uint32_t svc = pGet(0, pMatch("ShengAudio"));
        if (svc) {
            pOpen(svc, mach_task_self(), 0, &gTorchConn);
            if (pRel) pRel(svc);
        }
    }
    if (gTorchConn && pCall) {
        uint64_t arg = (uint64_t)pct;
        int kr = pCall(gTorchConn, 9, &arg, 1, NULL, NULL);
        if (kr == 0) {
            gLastSentPct = pct;
            return;
        }
    }
    (void)sysctlbyname("kern.nuwa_torch", NULL, NULL, &pct, sizeof(pct));
}

static BOOL nuwa_avf_hasFlashlight(id self, SEL _cmd) {
    (void)self; (void)_cmd;
    return YES;
}

static BOOL nuwa_avf_isAvailable(id self, SEL _cmd) {
    (void)self; (void)_cmd;
    return YES;
}

static BOOL nuwa_avf_isOverheated(id self, SEL _cmd) {
    (void)self; (void)_cmd;
    return NO;
}

static float nuwa_avf_flashlightLevel(id self, SEL _cmd) {
    (void)self; (void)_cmd;
    return gNuwaTorchLevel;
}

static BOOL nuwa_avf_turnPowerOn(id self, SEL _cmd, NSError **outError) {
    (void)_cmd;
    if (outError) *outError = nil;
    if (gNuwaTorchLevel <= 0.0f) {
        [self willChangeValueForKey:@"flashlightLevel"];
        gNuwaTorchLevel = 0.5f;
        nuwa_torch_write_sysctl(gNuwaTorchLevel);
        [self didChangeValueForKey:@"flashlightLevel"];
    }
    return YES;
}

static void nuwa_avf_turnPowerOff(id self, SEL _cmd) {
    (void)_cmd;
    [self willChangeValueForKey:@"flashlightLevel"];
    gNuwaTorchLevel = 0.0f;
    nuwa_torch_write_sysctl(0.0f);
    [self didChangeValueForKey:@"flashlightLevel"];
}

static BOOL nuwa_avf_setFlashlightLevel(id self, SEL _cmd, float level, NSError **outError) {
    (void)_cmd;
    if (outError) *outError = nil;
    if (level < 0.0f) level = 0.0f;
    if (level > 1.0f) level = 1.0f;
    [self willChangeValueForKey:@"flashlightLevel"];
    gNuwaTorchLevel = level;
    nuwa_torch_write_sysctl(level);
    [self didChangeValueForKey:@"flashlightLevel"];
    return YES;
}

static void nuwa_install_torch_hooks(void) {
    Class avf = objc_getClass("AVFlashlight");
    if (avf) {
        Class avfMeta = object_getClass((id)avf);
        if (avfMeta) nuwa_swizzle(avfMeta, "hasFlashlight", (IMP)nuwa_avf_hasFlashlight, &gOrigAvfDummy, &gHookedAvfHas, "+AVFlashlight.hasFlashlight");
        nuwa_swizzle(avf, "init", (IMP)nuwa_avf_init, &gOrigAvfDummy, &gHookedAvfInit, "AVFlashlight.init");
        nuwa_swizzle(avf, "isAvailable", (IMP)nuwa_avf_isAvailable, &gOrigAvfDummy, &gHookedAvfAvail, "AVFlashlight.isAvailable");
        nuwa_swizzle(avf, "isOverheated", (IMP)nuwa_avf_isOverheated, &gOrigAvfDummy, &gHookedAvfOver, "AVFlashlight.isOverheated");
        nuwa_swizzle(avf, "flashlightLevel", (IMP)nuwa_avf_flashlightLevel, &gOrigAvfDummy, &gHookedAvfLevel, "AVFlashlight.flashlightLevel");
        nuwa_swizzle(avf, "turnPowerOnWithError:", (IMP)nuwa_avf_turnPowerOn, &gOrigAvfDummy, &gHookedAvfOn, "AVFlashlight.turnPowerOn");
        nuwa_swizzle(avf, "turnPowerOff", (IMP)nuwa_avf_turnPowerOff, &gOrigAvfDummy, &gHookedAvfOff, "AVFlashlight.turnPowerOff");
        nuwa_swizzle(avf, "setFlashlightLevel:withError:", (IMP)nuwa_avf_setFlashlightLevel, &gOrigAvfDummy, &gHookedAvfSet, "AVFlashlight.setFlashlightLevel");
        nuwa_swizzle(avf, "beamWidthControlSupported", (IMP)nuwa_avf_beamWidthSupported, &gOrigAvfDummy, &gHookedAvfBeam, "AVFlashlight.beamWidth");
    }
    Class sb = objc_getClass("SBUIFlashlightController");
    if (sb) {
        Class sbMeta = object_getClass((id)sb);
        if (sbMeta) nuwa_swizzle(sbMeta, "deviceSupportsFlashlight", (IMP)nuwa_avf_hasFlashlight, &gOrigAvfDummy, &gHookedSbHas, "+SBUIFlashlightController.supports");
        nuwa_swizzle(sb, "isAvailable", (IMP)nuwa_avf_isAvailable, &gOrigAvfDummy, &gHookedSbAvail, "SBUIFlashlightController.isAvailable");
        nuwa_swizzle(sb, "isOverheated", (IMP)nuwa_avf_isOverheated, &gOrigAvfDummy, &gHookedSbOver, "SBUIFlashlightController.isOverheated");
        nuwa_swizzle(sb, "setLevel:", (IMP)nuwa_sb_setLevel, (IMP *)&gOrigSbSetLevel, &gHookedSbSetLevel, "SBUIFlashlightController.setLevel");
        nuwa_swizzle(sb, "turnFlashlightOnForReason:", (IMP)nuwa_sb_turnOn, (IMP *)&gOrigSbOn, &gHookedSbOn, "SBUIFlashlightController.turnOn");
        nuwa_swizzle(sb, "turnFlashlightOffForReason:", (IMP)nuwa_sb_turnOff, (IMP *)&gOrigSbOff, &gHookedSbOff, "SBUIFlashlightController.turnOff");
        nuwa_swizzle(sb, "_turnPowerOn", (IMP)nuwa_sb_privOn, (IMP *)&gOrigSbPrivOn, &gHookedSbPrivOn, "SBUIFlashlightController._turnPowerOn");
        nuwa_swizzle(sb, "_turnPowerOff", (IMP)nuwa_sb_privOff, (IMP *)&gOrigSbPrivOff, &gHookedSbPrivOff, "SBUIFlashlightController._turnPowerOff");
    }
}

static NSDictionary *nuwa_loc_compute_cohort_map(id self, SEL _cmd, id graph) {
    (void)self; (void)_cmd; (void)graph;
    return @{};
}

static void nuwa_loc_enable_auto_cohort(id self, SEL _cmd, id path) {
    (void)self; (void)_cmd; (void)path;
}

static void nuwa_install_locationd_hooks(void) {
    dlopen("/System/Library/PrivateFrameworks/LocationSupport.framework/LocationSupport", RTLD_NOW);
    Class cls = objc_getClass("CLAutoCohortUtilities");
    int hooked = 0;
    if (cls) {
        Class meta = object_getClass((id)cls);
        Method m1 = class_getClassMethod(cls, sel_registerName("computeAutoCohortMapWithStarterGraph:"));
        if (m1) {
            method_setImplementation(m1, (IMP)nuwa_loc_compute_cohort_map);
            hooked++;
        } else if (meta) {
            class_addMethod(meta, sel_registerName("computeAutoCohortMapWithStarterGraph:"), (IMP)nuwa_loc_compute_cohort_map, "@@:@");
            hooked++;
        }
        Method m2 = class_getClassMethod(cls, sel_registerName("enableAutoCohortingForProcessAtPath:"));
        if (m2) {
            method_setImplementation(m2, (IMP)nuwa_loc_enable_auto_cohort);
            hooked++;
        }
    }
    int fd = open("/dev/console", O_WRONLY | O_NOCTTY);
    if (fd >= 0) {
        char buf[96];
        int n = snprintf(buf, sizeof buf, "[nuwa-loc] CLAutoCohortUtilities disabled (cls=%d hooked=%d)\n", cls != Nil, hooked);
        if (n > 0) (void)write(fd, buf, (size_t)n);
        close(fd);
    }
}

typedef struct NuwaFrameRateRange {
    float minimum;
    float maximum;
    float preferred;
} NuwaFrameRateRange;

static inline NuwaFrameRateRange nuwa_lift_120(NuwaFrameRateRange r) {
    // Only lift explicit active animation frame rates (20..119 Hz, e.g. 30 Hz scroll/page-dot tail).
    // Never touch preferred == 0 (default/auto) or <= 15 Hz (idle/1 Hz clock).
    if (r.preferred >= 20.0f && r.preferred < 120.0f) {
        r.minimum = 120.0f;
        r.maximum = 120.0f;
        r.preferred = 120.0f;
    }
    return r;
}

static void (*gOrigDLSetRange)(id, SEL, NuwaFrameRateRange);
static void nuwa_dl_set_range(id self, SEL _cmd, NuwaFrameRateRange r) {
    if (gOrigDLSetRange) gOrigDLSetRange(self, _cmd, nuwa_lift_120(r));
}

static void (*gOrigAnimSetRange)(id, SEL, NuwaFrameRateRange);
static void nuwa_anim_set_range(id self, SEL _cmd, NuwaFrameRateRange r) {
    if (gOrigAnimSetRange) gOrigAnimSetRange(self, _cmd, nuwa_lift_120(r));
}

static void (*gOrigUILinkSetRange)(id, SEL, NuwaFrameRateRange);
static void nuwa_uilink_set_range(id self, SEL _cmd, NuwaFrameRateRange r) {
    if (gOrigUILinkSetRange) gOrigUILinkSetRange(self, _cmd, nuwa_lift_120(r));
}

static void (*gOrigDLSetFps)(id, SEL, NSInteger);
static void nuwa_dl_set_fps(id self, SEL _cmd, NSInteger fps) {
    if (fps >= 20 && fps < 120) fps = 120;
    if (gOrigDLSetFps) gOrigDLSetFps(self, _cmd, fps);
}

static void nuwa_install_springboard_120hz_hooks(void) {
    SEL selRange = sel_registerName("setPreferredFrameRateRange:");
    SEL selFps = sel_registerName("setPreferredFramesPerSecond:");
    if (Class c = objc_getClass("CADisplayLink")) {
        if (Method m = class_getInstanceMethod(c, selRange))
            gOrigDLSetRange = (void (*)(id, SEL, NuwaFrameRateRange))method_setImplementation(m, (IMP)nuwa_dl_set_range);
        if (Method m = class_getInstanceMethod(c, selFps))
            gOrigDLSetFps = (void (*)(id, SEL, NSInteger))method_setImplementation(m, (IMP)nuwa_dl_set_fps);
    }
    if (Class c = objc_getClass("CAAnimation")) {
        if (Method m = class_getInstanceMethod(c, selRange))
            gOrigAnimSetRange = (void (*)(id, SEL, NuwaFrameRateRange))method_setImplementation(m, (IMP)nuwa_anim_set_range);
    }
    if (Class c = objc_getClass("UIUpdateLink") ?: objc_getClass("_UIUpdateLink")) {
        if (Method m = class_getInstanceMethod(c, selRange))
            gOrigUILinkSetRange = (void (*)(id, SEL, NuwaFrameRateRange))method_setImplementation(m, (IMP)nuwa_uilink_set_range);
    }
}

__attribute__((constructor)) static void nuwa_appleid_init(void) {
    const char *prog = getprogname();
    gLog = os_log_create("org.unixnu.nuwa.appleid", "compat");
    if (!prog) return;
    nuwa_logf("init prog=%s", prog);
    if (!strcmp(prog, "locationd")) {
        nuwa_install_locationd_hooks();
        return;
    }
    if (!strcmp(prog, "mobileactivationd")) {
        gRoles = kRoleActivation;
    } else if (!strcmp(prog, "akd")) {
        gRoles = kRoleKeychain | kRoleAnisette;
        nuwa_install_akd_aps_hook();
    } else if (!strcmp(prog, "accountsd")) {
        gRoles = kRoleKeychain | kRoleAbsinthe | kRoleBagShim | kRoleFairPlayUA | kRoleAnisette | kRoleMescal;
    } else if (!strcmp(prog, "appstored") ||
               !strcmp(prog, "itunesstored") || !strcmp(prog, "amsaccountsd") ||
               !strcmp(prog, "amsengagementd") || !strcmp(prog, "storekitd") ||
               !strcmp(prog, "jetpackassetd") || !strcmp(prog, "storebookkeeperd") ||
               !strcmp(prog, "AppStore") || !strcmp(prog, "MobileStore")) {
        gRoles = kRoleKeychain | kRoleBagShim | kRoleFairPlayUA | kRoleAnisette | kRoleMescal;
        if (!strcmp(prog, "AppStore") || !strcmp(prog, "MobileStore")) {
            nuwa_install_springboard_120hz_hooks();
        }
    } else if (!strcmp(prog, "appleaccountd") || !strcmp(prog, "ind") || !strcmp(prog, "familycircled")) {
        gRoles = kRoleKeychain | kRoleAbsinthe | kRoleAnisette;
    } else if (!strcmp(prog, "cdpd")) {
        gRoles = kRoleKeychain | kRoleCdpd;
    } else if (!strcmp(prog, "cloudd")) {
        gRoles = kRoleKeychain | kRoleCloudd;
    } else if (!strcmp(prog, "com.apple.sbd")) {
        gRoles = kRoleKeychain | kRoleSbd;
    } else if (!strcmp(prog, "Preferences")) {
        gRoles = kRoleKeychain | kRoleAbsinthe | kRoleFairPlayUA | kRoleAnisette | kRoleMescal;
        nuwa_install_springboard_120hz_hooks();
    } else if (!strcmp(prog, "Weather") || !strcmp(prog, "weatherd") || !strcmp(prog, "WeatherWidget") ||
               !strcmp(prog, "WeatherPoster") || !strcmp(prog, "com.apple.weatherkit.authservice") ||
               !strcmp(prog, "Stocks") || !strcmp(prog, "StocksWidget") ||
               !strcmp(prog, "Music") || !strcmp(prog, "itunescloudd") ||
               !strcmp(prog, "Maps") || !strcmp(prog, "Podcasts") ||
               !strcmp(prog, "Books") || !strcmp(prog, "bookassetd") || !strcmp(prog, "bookdatastored") ||
               !strcmp(prog, "AppleTV") || !strcmp(prog, "TV") ||
               !strcmp(prog, "Tips") || !strcmp(prog, "tipsd") ||
               !strcmp(prog, "Translate") || !strcmp(prog, "translationd")) {
        gRoles = kRoleBagShim | kRoleFairPlayUA | kRoleAnisette | kRoleMescal;
        if (!strcmp(prog, "Weather") || !strcmp(prog, "Music") || !strcmp(prog, "Maps") ||
            !strcmp(prog, "Podcasts") || !strcmp(prog, "Books") || !strcmp(prog, "AppleTV") ||
            !strcmp(prog, "TV") || !strcmp(prog, "Stocks") || !strcmp(prog, "Tips") ||
            !strcmp(prog, "Translate")) {
            nuwa_install_springboard_120hz_hooks();
        }
    } else if (!strcmp(prog, "apsd")) {
        gRoles = kRoleKeychain | kRoleApsd;
        nuwa_install_apsd_hooks();
    } else if (!strcmp(prog, "SpringBoard")) {
        gRoles = kRoleTorch;
        nuwa_install_torch_hooks();
        nuwa_install_springboard_120hz_hooks();
    }
    if (gRoles != kRoleNone) {
        os_log(gLog, "NuwaAppleID: loaded in %{public}s roles=0x%x", prog, gRoles);
        nuwa_logf("install roles=0x%x", gRoles);
        nuwa_install_hooks();
        nuwa_logf("install done");
        _dyld_register_func_for_add_image(nuwa_image_added);
    }
}
