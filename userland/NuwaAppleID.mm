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
#include <sys/socket.h>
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
};

static unsigned gRoles = kRoleNone;
static os_unfair_lock gLock = OS_UNFAIR_LOCK_INIT;
static os_log_t gLog = NULL;

static void nuwa_logf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void nuwa_logf(const char *fmt, ...) {
    static os_unfair_lock l = OS_UNFAIR_LOCK_INIT;
    char buf[320];
    struct timespec ts = {0, 0};
    clock_gettime(CLOCK_REALTIME, &ts);
    int n = snprintf(buf, sizeof(buf), "%ld.%03ld %s[%d] ", (long)ts.tv_sec,
                     (long)(ts.tv_nsec / 1000000), getprogname() ?: "?", getpid());
    if (n < 0 || n >= (int)sizeof(buf)) return;
    va_list ap;
    va_start(ap, fmt);
    int m = vsnprintf(buf + n, sizeof(buf) - (size_t)n - 1, fmt, ap);
    va_end(ap);
    if (m < 0) return;
    size_t len = strlen(buf);
    if (len < sizeof(buf) - 1) {
        buf[len++] = '\n';
        buf[len] = '\0';
    }
    os_unfair_lock_lock(&l);
    static int udp_fd = -1;
    if (udp_fd < 0) udp_fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (udp_fd >= 0) {
        struct sockaddr_in sa = {};
        sa.sin_family = AF_INET;
        sa.sin_port = htons(19999);
        sa.sin_addr.s_addr = inet_addr("192.168.1.2");
        ssize_t s = sendto(udp_fd, buf, len, 0, (struct sockaddr *)&sa, sizeof(sa));
        (void)s;
    }
    int fd = open("/private/var/mobile/Library/Logs/nuwa_appleid.log",
                  O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd < 0) {
        fd = open("/private/var/log/nuwa_appleid.log", O_WRONLY | O_CREAT | O_APPEND, 0666);
    }
    if (fd >= 0) {
        ssize_t w = write(fd, buf, len);
        (void)w;
        close(fd);
    }
    os_unfair_lock_unlock(&l);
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
static BOOL gHookedAaSigner, gHookedAaAddAbsinthe, gHookedAaSerial, gHookedAaResponse, gHookedAaUrlRequest;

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
    return urlStr;
}

/* Synchronous loopback GET via NSURLSession (nx789j inject_store26.m rw_sync_http_request pattern). */
static NSData *nuwa_http_get_sync(NSString *urlStr, int timeout_ms, long *statusOut) {
    if (statusOut) *statusOut = 0;
    NSURL *url = [NSURL URLWithString:urlStr];
    if (!url) return nil;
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

static NSDictionary *nuwa_fetch_unicorn_anisette_once(int timeout_ms) {
    NSString *urlStr = [nuwa_anisette_base_url() stringByAppendingString:@"/v1/headers"];
    long httpCode = 0;
    NSData *respData = nuwa_http_get_sync(urlStr, timeout_ms, &httpCode);
    if (httpCode != 200 || respData.length == 0) return nil;
    id obj = [NSJSONSerialization JSONObjectWithData:respData options:0 error:nil];
    if ([obj isKindOfClass:NSDictionary.class]) {
        NSDictionary *dict = (NSDictionary *)obj;
        id otp = dict[@"X-Apple-I-MD"];
        id mid = dict[@"X-Apple-I-MD-M"];
        BOOL hasAdi = [otp isKindOfClass:NSString.class] && [(NSString *)otp length] > 0 &&
                      [mid isKindOfClass:NSString.class] && [(NSString *)mid length] > 0;
        if (hasAdi || [dict[@"ok"] boolValue]) {
            return dict;
        }
    }
    nuwa_logf("ani headers parse fail len=%lu", (unsigned long)respData.length);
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

static os_unfair_lock gAniReprovLock = OS_UNFAIR_LOCK_INIT;
static int64_t gAniReprovLastMs = 0;

static BOOL nuwa_trigger_anisette_reprovision(const char *reason) {
    int64_t now = nuwa_mono_ms();
    BOOL doIt = NO;
    os_unfair_lock_lock(&gAniReprovLock);
    if (gAniReprovLastMs == 0 || now - gAniReprovLastMs >= 15000) {
        gAniReprovLastMs = now;
        doIt = YES;
    }
    os_unfair_lock_unlock(&gAniReprovLock);
    if (doIt) {
        NSString *urlStr = [nuwa_anisette_base_url() stringByAppendingString:@"/reprovision"];
        long st = 0;
        NSData *d = nuwa_http_get_sync(urlStr, 18000, &st);
        BOOL ok = (st == 200 && d.length > 0);
        nuwa_logf("ani reprovision %s st=%ld ok=%d", reason ?: "?", st, ok ? 1 : 0);
        if (ok) return YES;
    }
    return nuwa_fetch_unicorn_anisette() != nil;
}
static NSString *nuwa_iso_utc_now(void) {
    NSDateFormatter *df = [[NSDateFormatter alloc] init];
    df.locale = [NSLocale localeWithLocaleIdentifier:@"en_US_POSIX"];
    df.timeZone = [NSTimeZone timeZoneWithAbbreviation:@"UTC"];
    df.dateFormat = @"yyyy-MM-dd'T'HH:mm:ss'Z'";
    return [df stringFromDate:[NSDate date]];
}

static NSURLRequest *nuwa_aa_url_request(id self, SEL _cmd) {
    auto orig = (NSURLRequest *(*)(id, SEL))gOrigAaUrlRequest;
    NSURLRequest *req = orig(self, _cmd);
    if (!req || !req.URL) return req;
    NSString *urlStr = req.URL.absoluteString ?: @"";
    if ([urlStr containsString:@"icloud.com"] || [urlStr containsString:@"apple.com"]) {
        NSMutableURLRequest *mreq = [req isKindOfClass:NSMutableURLRequest.class]
            ? (NSMutableURLRequest *)req : [req mutableCopy];
        BOOL rewritten = NO;
        // Round 141: Do NOT rewrite /setup/signin/v2/login; test native absd + fairplayd.H2
        NSArray *hdrKeys = [mreq.allHTTPHeaderFields.allKeys sortedArrayUsingSelector:@selector(compare:)];
        NSString *bodyKeys = @"";
        if (mreq.HTTPBody.length > 0 && mreq.HTTPBody.length < 8192) {
            id plist = [NSPropertyListSerialization propertyListWithData:mreq.HTTPBody options:0 format:nil error:nil];
            if ([plist isKindOfClass:NSDictionary.class]) {
                NSArray *ks = [[(NSDictionary *)plist allKeys] sortedArrayUsingSelector:@selector(compare:)];
                bodyKeys = [ks componentsJoinedByString:@","];
            }
        }
        os_log(gLog, "NuwaAppleID: AARequest(native) method=%{public}@ bodyLen=%lu bodyKeys=%{public}@ url=%{public}@ hdrs=%{public}@",
               mreq.HTTPMethod ?: @"GET", (unsigned long)mreq.HTTPBody.length, bodyKeys,
               urlStr, [hdrKeys componentsJoinedByString:@","]);
        return mreq;
    }
    return req;
}

static NSData *nuwa_relay_absinthe_sign(NSData *payload) {
    if (!payload) return nil;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return nil;
    struct timeval tv = {10, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    struct sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(16969);
    inet_pton(AF_INET, "192.168.1.25", &addr.sin_addr);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return nil;
    }
    char hdr[256];
    int hl = snprintf(hdr, sizeof(hdr),
                      "POST /absinthe-sign HTTP/1.1\r\nHost: 192.168.1.25:16969\r\nContent-Length: %lu\r\nConnection: close\r\n\r\n",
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
    if (r.location == NSNotFound) return nil;
    NSData *sig = [resp subdataWithRange:NSMakeRange(NSMaxRange(r), resp.length - NSMaxRange(r))];
    return sig.length > 0 ? sig : nil;
}

static void nuwa_aa_signer_sig_for_data(id self, SEL _cmd, NSData *data, void (^completion)(NSData *sig, NSError *err)) {
    (void)self;
    (void)_cmd;
    NSData *copy = [data copy];
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSData *sig = nuwa_relay_absinthe_sign(copy);
        os_log(gLog, "NuwaAppleID: AAAbsintheSigner RELAY signed %lu bytes -> sigLen=%lu",
               (unsigned long)copy.length, (unsigned long)sig.length);
        if (completion) completion(sig, nil);
    });
}

static void nuwa_req_add_absinthe_header(id self, SEL _cmd) {
    (void)self;
    (void)_cmd;
    os_log(gLog, "NuwaAppleID: skipped aa_addAbsintheHeader");
}

static id nuwa_aa_serial_number(id self, SEL _cmd) {
    auto orig = (id (*)(id, SEL))gOrigAaSerial;
    id s = orig(self, _cmd);
    if ([s isKindOfClass:NSString.class] && [(NSString *)s length] > 0) return s;
    return @"C02FX24A4460";
}

static id nuwa_aa_response_init(id self, SEL _cmd, NSHTTPURLResponse *httpResp, NSData *data, BOOL isPlist) {
    auto orig = (id (*)(id, SEL, NSHTTPURLResponse *, NSData *, BOOL))gOrigAaResponseInit;
    id r = orig(self, _cmd, httpResp, data, isPlist);
    if (httpResp) {
        NSString *urlStr = httpResp.URL.absoluteString ?: @"(nil)";
        long code = (long)httpResp.statusCode;
        NSString *preview = @"";
        if (data.length > 0 && data.length < 4096) {
            preview = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding] ?: @"<binary>";
            preview = [[preview stringByReplacingOccurrencesOfString:@"\n" withString:@" "]
                       stringByReplacingOccurrencesOfString:@"\r" withString:@" "];
            if (preview.length > 480) preview = [preview substringToIndex:480];
        }
        NSString *reason = httpResp.allHeaderFields[@"x-apple-reason-code"]
            ?: httpResp.allHeaderFields[@"X-Apple-Reason-Code"] ?: @"";
        os_log(gLog, "NuwaAppleID: AAResponse status=%ld reason=%{public}@ url=%{public}@ len=%lu body=%{public}@",
               code, reason, urlStr, (unsigned long)data.length, preview);
    }
    return r;
}

// ============================================================================
// System-wide AuthKit Anisette (AKAnisetteProvisioningController + AKAppleIDSession)
// ============================================================================
static IMP gOrigAkAniErr, gOrigAkAniComp, gOrigAkAniReqErr, gOrigAkAniReqComp;
static IMP gOrigAkFetchErr, gOrigAkFetchComp, gOrigAkPrivFetchErr, gOrigAkPrivFetchComp;
static IMP gOrigAkSessGenTask, gOrigAkSessGenReq;
static IMP gOrigNsDataTask, gOrigNsDataTaskComp, gOrigAaDevProvAdd;
static BOOL gHookedAkAniErr, gHookedAkAniComp, gHookedAkAniReqErr, gHookedAkAniReqComp;
static BOOL gHookedAkFetchErr, gHookedAkFetchComp, gHookedAkPrivFetchErr, gHookedAkPrivFetchComp;
static BOOL gHookedAkSessGenTask, gHookedAkSessGenReq;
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

static NSURLSessionDataTask *nuwa_ns_data_task(id self, SEL _cmd, NSURLRequest *req) {
    NSURLRequest *patched = nuwa_apply_wire_headers(req);
    return ((NSURLSessionDataTask *(*)(id, SEL, NSURLRequest *))gOrigNsDataTask)(self, _cmd, patched);
}

static NSURLSessionDataTask *nuwa_ns_data_task_comp(id self, SEL _cmd, NSURLRequest *req,
                                                    void (^completion)(NSData *, NSURLResponse *, NSError *)) {
    NSURLRequest *patched = nuwa_apply_wire_headers(req);
    return ((NSURLSessionDataTask *(*)(id, SEL, NSURLRequest *, void (^)(NSData *, NSURLResponse *, NSError *)))gOrigNsDataTaskComp)(self, _cmd, patched, completion);
}

static void nuwa_aa_dev_prov_add(id self, SEL _cmd, NSMutableURLRequest *req, BOOL sendEmpty) {
    (void)self;
    (void)_cmd;
    (void)sendEmpty;
    NSDictionary *ani = nuwa_fetch_unicorn_anisette();
    if (ani && req) {
        if (ani[@"X-Apple-I-MD"]) [req setValue:ani[@"X-Apple-I-MD"] forHTTPHeaderField:@"X-Apple-I-MD"];
        if (ani[@"X-Apple-I-MD-M"]) [req setValue:ani[@"X-Apple-I-MD-M"] forHTTPHeaderField:@"X-Apple-I-MD-M"];
        if (ani[@"X-Apple-I-MD-RINFO"]) [req setValue:ani[@"X-Apple-I-MD-RINFO"] forHTTPHeaderField:@"X-Apple-I-MD-RINFO"];
        if (ani[@"X-Mme-Device-Id"]) [req setValue:ani[@"X-Mme-Device-Id"] forHTTPHeaderField:@"X-Mme-Device-Id"];
        [req setValue:@"53B61E30966EFBBD6F15539294FF5FA753B61E30966EFBBD6F15539294FF5FA7"
            forHTTPHeaderField:@"X-Apple-I-MD-LU"];
        os_log(gLog, "NuwaAppleID: AADeviceProvisioningSession injected Unicorn ADI");
        return;
    }
    ((void (*)(id, SEL, NSMutableURLRequest *, BOOL))gOrigAaDevProvAdd)(self, _cmd, req, sendEmpty);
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
    nuwa_logf("anihook apc_erase enter");
    if (completion) {
        void (^cb)(BOOL, NSError *) = [completion copy];
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            if (nuwa_trigger_anisette_reprovision("apc_erase")) { cb(YES, nil); return; }
            if (gOrigAkApcEraseComp) ((void (*)(id, SEL, void (^)(BOOL, NSError *)))gOrigAkApcEraseComp)(self, _cmd, cb);
            else cb(NO, nil);
        });
        return;
    }
    if (gOrigAkApcEraseComp) ((void (*)(id, SEL, void (^)(BOOL, NSError *)))gOrigAkApcEraseComp)(self, _cmd, completion);
}

// ---- GSA / iCloud identity alignment helpers (ported from pubglite55 NuwaAppleID.mm / nx789j inject_store26.m) ----
static NSString *const kNuwaMdLuFallback = @"53B61E30966EFBBD6F15539294FF5FA753B61E30966EFBBD6F15539294FF5FA7";
static NSString *const kNuwaGsaClientInfoFallback = @"<MacBookPro13,3> <Mac OS X;26.6;25F84> <com.apple.AuthKit/1 (com.apple.akd/1.0)>";

static NSString *nuwa_ani_gsa_client_info(NSDictionary *ani) {
    NSString *ci = ani[@"X-Redwood-GSA-Client-Info"];
    if ([ci isKindOfClass:NSString.class] && ci.length > 0) return ci;
    ci = ani[@"X-MMe-Client-Info"];
    if ([ci isKindOfClass:NSString.class] && ci.length > 0) return ci;
    return kNuwaGsaClientInfoFallback;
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
        NSString *lk = [(NSString *)k lowercaseString];
        if ([lk hasPrefix:@"x-apple-baa"] || [lk isEqualToString:@"x-apple-i-device-type"] ||
            [lk isEqualToString:@"x-mme-nas-e"]) {
            [dict removeObjectForKey:k];
        }
    }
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
    if (!m) return;
    nuwa_strip_baa_keys(m);
    NSString *mdLu = ani[@"X-Apple-I-MD-LU"] ?: kNuwaMdLuFallback;
    NSString *clientInfo = nuwa_ani_gsa_client_info(ani);
    NSString *devId = nuwa_ani_gsa_device_id(ani);
    NSString *srlNo = [ani[@"X-Apple-I-SRL-NO"] isKindOfClass:NSString.class]
        ? (NSString *)ani[@"X-Apple-I-SRL-NO"] : nil;
    if (ani) {
        if (ani[@"X-Apple-I-MD"]) nuwa_set_ci_dict_value(m, @"X-Apple-I-MD", ani[@"X-Apple-I-MD"]);
        if (ani[@"X-Apple-I-MD-M"]) nuwa_set_ci_dict_value(m, @"X-Apple-I-MD-M", ani[@"X-Apple-I-MD-M"]);
        if (ani[@"X-Apple-I-MD-RINFO"]) nuwa_set_ci_dict_value(m, @"X-Apple-I-MD-RINFO", ani[@"X-Apple-I-MD-RINFO"]);
    }
    nuwa_set_ci_dict_value(m, @"X-Apple-I-MD-LU", mdLu);
    if (isGsa || isIcloudSetup) {
        if (srlNo.length > 0) nuwa_set_ci_dict_value(m, @"X-Apple-I-SRL-NO", srlNo);
        nuwa_set_ci_dict_value(m, @"X-MMe-Client-Info", clientInfo);
        if (devId) {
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

static NSURLRequest *nuwa_patch_anisette_urlreq(NSURLRequest *req, NSDictionary *ani) {
    if (!req) return req;
    NSMutableURLRequest *mreq = [req isKindOfClass:NSMutableURLRequest.class]
        ? (NSMutableURLRequest *)req : [req mutableCopy];
    NSMutableDictionary *m = mreq.allHTTPHeaderFields ? [mreq.allHTTPHeaderFields mutableCopy] : [NSMutableDictionary dictionary];
    nuwa_patch_anisette_hdr_dict(m, ani, mreq.URL);
    mreq.allHTTPHeaderFields = m;
    return mreq;
}

static NSDictionary *nuwa_patch_ak_headers(NSDictionary *origHdrs, NSURL *url) {
    NSMutableDictionary *m = origHdrs ? [origHdrs mutableCopy] : [NSMutableDictionary dictionary];
    NSDictionary *ani = nuwa_fetch_unicorn_anisette();
    int used = 0;
    if (ani) {
        if (ani[@"X-Apple-I-MD"]) m[@"X-Apple-I-MD"] = ani[@"X-Apple-I-MD"];
        if (ani[@"X-Apple-I-MD-M"]) m[@"X-Apple-I-MD-M"] = ani[@"X-Apple-I-MD-M"];
        if (ani[@"X-Apple-I-MD-RINFO"]) m[@"X-Apple-I-MD-RINFO"] = ani[@"X-Apple-I-MD-RINFO"];
        if (ani[@"X-Mme-Device-Id"]) m[@"X-Mme-Device-Id"] = ani[@"X-Mme-Device-Id"];
        used = 1;
    }
    NSString *urlStr = url.absoluteString ?: @"";
    if ([urlStr containsString:@"/setup/prefpane/"] || [urlStr containsString:@"/setup/signin/"]) {
        m[@"X-MMe-Client-Info"] = @"<MacBookPro13,2> <macOS;13.1;22C65> <com.apple.AuthKit/1 (com.apple.dt.Xcode/3594.4.19)>";
    }
    NSArray *ks = [m.allKeys sortedArrayUsingSelector:@selector(compare:)];
    NSString *md = m[@"X-Apple-I-MD"];
    NSString *mdm = m[@"X-Apple-I-MD-M"];
    os_log(gLog, "NuwaAppleID: AKSessionHeaders adi=%d mdLen=%lu mdmLen=%lu rinfo=%{public}@ url=%{public}@ keys=%{public}@",
           used, (unsigned long)md.length, (unsigned long)mdm.length,
           m[@"X-Apple-I-MD-RINFO"] ?: @"", urlStr, [ks componentsJoinedByString:@","]);
    return m;
}

static void nuwa_ak_sess_gen_task(id self, SEL _cmd, NSURLSessionTask *task, void (^completion)(NSDictionary *, NSError *)) {
    NSURL *url = task.currentRequest.URL ?: task.originalRequest.URL;
    void (^wrapped)(NSDictionary *, NSError *) = ^(NSDictionary *hdrs, NSError *err) {
        NSDictionary *patched = nuwa_patch_ak_headers(hdrs, url);
        if (completion) completion(patched, err);
    };
    ((void (*)(id, SEL, NSURLSessionTask *, void (^)(NSDictionary *, NSError *)))gOrigAkSessGenTask)(self, _cmd, task, wrapped);
}

static NSDictionary *nuwa_ak_sess_gen_req(id self, SEL _cmd, NSURLRequest *req, NSError **err) {
    NSDictionary *hdrs = ((NSDictionary *(*)(id, SEL, NSURLRequest *, NSError **))gOrigAkSessGenReq)(self, _cmd, req, err);
    return nuwa_patch_ak_headers(hdrs, req.URL);
}

static IMP gOrigAkUrlSessHdrs, gOrigAkUrlSessReqOrHdrs;
static BOOL gHookedAkUrlSessHdrs, gHookedAkUrlSessReqOrHdrs;

static void nuwa_ak_urlsess_hdrs(id self, SEL _cmd, NSURLSession *sess, NSURLSessionTask *task,
                                 NSURLResponse *resp, void (^completion)(BOOL, NSDictionary *)) {
    nuwa_logf("akurlsess enter url=%s", (task.currentRequest.URL ?: task.originalRequest.URL).absoluteString.UTF8String ?: "?");
    NSURL *url = task.currentRequest.URL ?: task.originalRequest.URL;
    void (^wrapped)(BOOL, NSDictionary *) = ^(BOOL ok, NSDictionary *hdrs) {
        nuwa_logf("akurlsess cb ok=%d", ok ? 1 : 0);
        NSMutableDictionary *m = hdrs ? [hdrs mutableCopy] : [NSMutableDictionary dictionary];
        NSString *baaErr = m[@"x-apple-baa-error"] ?: m[@"X-Apple-BAA-Error"] ?: @"";
        NSDictionary *ani = nuwa_fetch_unicorn_anisette();
        nuwa_patch_anisette_hdr_dict(m, ani, url);
        NSArray *ks = [m.allKeys sortedArrayUsingSelector:@selector(compare:)];
        NSString *md = m[@"X-Apple-I-MD"];
        NSString *mdm = m[@"X-Apple-I-MD-M"];
        os_log(gLog, "NuwaAppleID: AKURLSessHdrs(clean) ok=%d strippedBaaErr=%{public}@ mdLen=%lu mdmLen=%lu rinfo=%{public}@ url=%{public}@ keys=%{public}@",
               ok ? 1 : 0, baaErr, (unsigned long)md.length, (unsigned long)mdm.length,
               m[@"X-Apple-I-MD-RINFO"] ?: @"",
               url.absoluteString ?: @"", [ks componentsJoinedByString:@","]);
        if (completion) completion(ok, m);
        nuwa_logf("akurlsess cb done");
    };
    nuwa_logf("akurlsess orig-call");
    ((void (*)(id, SEL, NSURLSession *, NSURLSessionTask *, NSURLResponse *, void (^)(BOOL, NSDictionary *)))gOrigAkUrlSessHdrs)(
        self, _cmd, sess, task, resp, wrapped);
    nuwa_logf("akurlsess orig-ret");
}

static void nuwa_ak_urlsess_req_or_hdrs(id self, SEL _cmd, NSURLSession *sess, NSURLSessionTask *task,
                                        NSURLResponse *resp, void (^completion)(BOOL, id, id)) {
    nuwa_logf("akurlsess reqor enter url=%s", (task.currentRequest.URL ?: task.originalRequest.URL).absoluteString.UTF8String ?: "?");
    NSURL *url = task.currentRequest.URL ?: task.originalRequest.URL;
    void (^wrapped)(BOOL, id, id) = ^(BOOL ok, id arg1, id arg2) {
        nuwa_logf("akurlsess reqor cb ok=%d a1=%s a2=%s", ok ? 1 : 0, object_getClassName(arg1), object_getClassName(arg2));
        id out1 = arg1;
        id out2 = arg2;
        if (ok) {
            NSDictionary *ani = nuwa_fetch_unicorn_anisette();
            if ([arg1 isKindOfClass:NSDictionary.class]) {
                NSMutableDictionary *m = [(NSDictionary *)arg1 mutableCopy];
                nuwa_patch_anisette_hdr_dict(m, ani, url);
                out1 = [m copy];
            } else if ([arg1 isKindOfClass:NSURLRequest.class]) {
                out1 = nuwa_patch_anisette_urlreq((NSURLRequest *)arg1, ani);
            }
            if ([arg2 isKindOfClass:NSDictionary.class]) {
                NSMutableDictionary *m = [(NSDictionary *)arg2 mutableCopy];
                nuwa_patch_anisette_hdr_dict(m, ani, url);
                out2 = [m copy];
            } else if ([arg2 isKindOfClass:NSURLRequest.class]) {
                out2 = nuwa_patch_anisette_urlreq((NSURLRequest *)arg2, ani);
            }
            NSDictionary *logDict = [out1 isKindOfClass:NSDictionary.class] ? (NSDictionary *)out1
                : ([out2 isKindOfClass:NSDictionary.class] ? (NSDictionary *)out2 : nil);
            os_log(gLog, "NuwaAppleID: AKURLSessReqOrHdrs(clean) ok=%d mdLen=%lu mdmLen=%lu rinfo=%{public}@ dev=%{public}@ url=%{public}@",
                   ok ? 1 : 0,
                   (unsigned long)[logDict[@"X-Apple-I-MD"] length],
                   (unsigned long)[logDict[@"X-Apple-I-MD-M"] length],
                   logDict[@"X-Apple-I-MD-RINFO"] ?: @"",
                   logDict[@"X-Mme-Device-Id"] ?: @"",
                   url.absoluteString ?: @"");
        }
        if (completion) completion(ok, out1, out2);
        nuwa_logf("akurlsess reqor cb done");
    };
    nuwa_logf("akurlsess reqor orig-call");
    ((void (*)(id, SEL, NSURLSession *, NSURLSessionTask *, NSURLResponse *, void (^)(BOOL, id, id)))gOrigAkUrlSessReqOrHdrs)(
        self, _cmd, sess, task, resp, wrapped);
    nuwa_logf("akurlsess reqor orig-ret");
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
static IMP gOrigNsSessDataTaskAuth;
static BOOL gHookedNsSessDataTaskAuth;
static IMP gOrigKbSyncAcct, gOrigKbSyncLegacy, gOrigKbSyncSwift;
static BOOL gHookedKbSyncAcct, gHookedKbSyncLegacy, gHookedKbSyncSwift;
static void nuwa_sapd_log(NSString *msg);

static id nuwa_ns_sess_data_task_auth(id self, SEL _cmd, NSURLRequest *req) {
    @try {
        NSURL *u = req.URL;
        if (u && [u.host isEqualToString:@"auth.itunes.apple.com"] && [u.path isEqualToString:@"/auth/v1/native"]) {
            NSURLComponents *comps = [NSURLComponents componentsWithURL:u resolvingAgainstBaseURL:NO];
            if (comps) {
                comps.path = @"/auth/v1/native/fast";
                NSMutableURLRequest *mreq = [req mutableCopy];
                mreq.URL = comps.URL;
                nuwa_sapd_log([NSString stringWithFormat:@"REWRITE[%s] /auth/v1/native -> /auth/v1/native/fast", getprogname() ?: "?"]);
                req = mreq;
            }
        }
    } @catch (NSException *ex) {}
    return ((id (*)(id, SEL, NSURLRequest *))gOrigNsSessDataTaskAuth)(self, _cmd, req);
}

static void nuwa_sapd_log(NSString *msg) {
    if (!msg.length) return;
    NSData *payload = [msg dataUsingEncoding:NSUTF8StringEncoding];
    if (!payload.length) return;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return;
    struct timeval tv = {2, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    struct sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(8099);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0) {
        char hdr[256];
        int hl = snprintf(hdr, sizeof(hdr),
                          "POST /log HTTP/1.1\r\nHost: 127.0.0.1:8099\r\nContent-Length: %lu\r\nConnection: close\r\n\r\n",
                          (unsigned long)payload.length);
        (void)send(fd, hdr, (size_t)hl, 0);
        (void)send(fd, payload.bytes, payload.length, 0);
    }
    close(fd);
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

static void nuwa_con_log(const char *fmt, ...) {
    static int con_fd = -2;
    if (con_fd == -2) {
        con_fd = open("/dev/console", O_WRONLY | O_NOCTTY);
    }
    if (con_fd < 0) return;
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf) - 1, fmt, ap);
    va_end(ap);
    if (n > 0) {
        if (n >= (int)sizeof(buf) - 1) n = (int)sizeof(buf) - 2;
        buf[n++] = '\n';
        (void)write(con_fd, buf, (size_t)n);
    }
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

static NSData *nuwa_sapd_sign(NSData *payload) {
    if (!payload) return nil;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return nil;
    struct timeval tv = {20, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    struct sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(8099);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        os_log(gLog, "NuwaMescal: sapd connect(127.0.0.1:8099) failed errno=%d", errno);
        close(fd);
        return nil;
    }
    char hdr[256];
    int hl = snprintf(hdr, sizeof(hdr),
                      "POST /sign HTTP/1.1\r\nHost: 127.0.0.1:8099\r\nContent-Type: application/octet-stream\r\nContent-Length: %lu\r\nConnection: close\r\n\r\n",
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
    if (r.location == NSNotFound) return nil;
    NSString *statusLine = [[NSString alloc] initWithBytes:resp.bytes length:MIN((NSUInteger)32, r.location) encoding:NSUTF8StringEncoding];
    if (![statusLine containsString:@"200"]) return nil;
    NSData *sig = [resp subdataWithRange:NSMakeRange(NSMaxRange(r), resp.length - NSMaxRange(r))];
    return sig.length > 0 ? sig : nil;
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

static id nuwa_mescal_fp_init(id self, SEL _cmd, id type, id logKey, NSError **err) {
    NSError *e = nil;
    id res = ((id (*)(id, SEL, id, id, NSError **))gOrigMescalFpInit)(self, _cmd, type, logKey, &e);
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
        ((void (*)(id, SEL, dispatch_queue_t, id))gOrigPatFetch)(self, _cmd, queue, handler);
        return;
    }
    struct {
        void *isa;
        int flags, reserved;
        void *invoke;
        struct {
            unsigned long reserved, size;
            void *rest[3];
        } *descriptor;
    } *b = (__bridge decltype(b))handler;
    const char *sig = (b && (b->flags & (1 << 30))) ? (const char *)b->descriptor->rest[(b->flags & (1 << 25)) ? 2 : 0] : NULL;
    if (!sig || strcmp(sig, "v24@?0@\"NSData\"8@\"NSError\"16") != 0) {
        ((void (*)(id, SEL, dispatch_queue_t, id))gOrigPatFetch)(self, _cmd, queue, handler);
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
    if (sup && m == class_getInstanceMethod(sup, sel)) return;
    if (origOut) *origOut = method_getImplementation(m);
    class_replaceMethod(cls, sel, replacement, method_getTypeEncoding(m));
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
    Class cls = objc_getClass("AKBAAAttestationData");
    if (!cls) return nil;
    id obj = ((id (*)(id, SEL))objc_msgSend)((id)cls, sel_registerName("alloc"));
    obj = obj ? ((id (*)(id, SEL))objc_msgSend)(obj, sel_registerName("init")) : nil;
    if (!obj) return nil;
    id akd = nuwa_make_ak_anisette_data(NULL);
    if (akd && [obj respondsToSelector:sel_registerName("updateFromAnisetteData:")]) {
        ((void (*)(id, SEL, id))objc_msgSend)(obj, sel_registerName("updateFromAnisetteData:"), akd);
    }
    if ([obj respondsToSelector:sel_registerName("setClientOrHostExcludesBAA:")]) {
        ((void (*)(id, SEL, BOOL))objc_msgSend)(obj, sel_registerName("setClientOrHostExcludesBAA:"), YES);
    }
    return obj;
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
    nuwa_logf("anihook nat_erase enter");
    if (completion) {
        void (^cb)(BOOL, NSError *) = [completion copy];
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            if (nuwa_trigger_anisette_reprovision("nat_erase")) { cb(YES, nil); return; }
            if (gOrigAkNatErase) ((void (*)(id, SEL, void (^)(BOOL, NSError *)))gOrigAkNatErase)(self, _cmd, cb);
            else cb(NO, nil);
        });
        return;
    }
    if (gOrigAkNatErase) ((void (*)(id, SEL, void (^)(BOOL, NSError *)))gOrigAkNatErase)(self, _cmd, completion);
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

static void nuwa_ak_should_exclude_baa(id self, SEL _cmd, id procName, id hostName, void (^completion)(BOOL, NSError *)) {
    (void)self; (void)_cmd; (void)procName; (void)hostName;
    if (completion) {
        void (^cb)(BOOL, NSError *) = [completion copy];
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{ cb(YES, nil); });
    }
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
        if ([host hasSuffix:@"gsa.apple.com"] || [host hasSuffix:@"gsas.apple.com"] ||
            [host hasSuffix:@"idmsa.apple.com"] || [urlStr containsString:@"/grandslam/GsService2"]) {
            NSDictionary *ani = nuwa_fetch_unicorn_anisette();
            if (ani) {
                NSString *gsaCi = nuwa_ani_gsa_client_info(ani);
                NSString *gsaDevId = nuwa_ani_gsa_device_id(ani);
                if (gsaCi.length > 0 && gsaDevId.length > 0) {
                    effClientInfo = gsaCi;
                    NSMutableDictionary *mHdrs = [additionalHeaders isKindOfClass:NSDictionary.class]
                        ? [(NSDictionary *)additionalHeaders mutableCopy] : [NSMutableDictionary dictionary];
                    nuwa_patch_gsa_header_dict(mHdrs, ani, YES, NO);
                    effAddHdrs = [mHdrs copy];
                    if ([data isKindOfClass:NSDictionary.class]) {
                        NSDictionary *dd = (NSDictionary *)data;
                        id cpdObj = dd[@"cpd"];
                        if ([cpdObj isKindOfClass:NSDictionary.class]) {
                            NSMutableDictionary *mData = [dd mutableCopy];
                            NSMutableDictionary *mCpd = [(NSDictionary *)cpdObj mutableCopy];
                            nuwa_strip_baa_keys(mCpd);
                            if (ani[@"X-Apple-I-MD"]) nuwa_set_ci_dict_value(mCpd, @"X-Apple-I-MD", ani[@"X-Apple-I-MD"]);
                            if (ani[@"X-Apple-I-MD-M"]) nuwa_set_ci_dict_value(mCpd, @"X-Apple-I-MD-M", ani[@"X-Apple-I-MD-M"]);
                            NSString *rinfo = ani[@"X-Apple-I-MD-RINFO"];
                            if (rinfo) {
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
                            nuwa_set_ci_dict_value(mCpd, @"X-Apple-I-MD-LU", ani[@"X-Apple-I-MD-LU"] ?: kNuwaMdLuFallback);
                            nuwa_set_ci_dict_value(mCpd, @"X-Apple-I-SRL-NO", ani[@"X-Apple-I-SRL-NO"] ?: @"0");
                            mData[@"cpd"] = [mCpd copy];
                            effData = [mData copy];
                        }
                    }
                    os_log(gLog, "NuwaAppleID: AIASSession aligned GSA identity dev=%{public}@ url=%{public}@", gsaDevId, urlStr);
                }
            }
        }
    }
    const char *aiasU = [url isKindOfClass:NSURL.class] ? [[(NSURL *)url absoluteString] UTF8String]
                       : ([url isKindOfClass:NSString.class] ? [(NSString *)url UTF8String] : "?");
    nuwa_logf("aias enter url=%s", aiasU ?: "?");
    nuwa_logf("aias orig-call");
    id aiasRet = orig ? orig(self, _cmd, url, effData, effClientInfo, proxiedClientInfo,
                       companionClientInfo, teamId, clientId, effAddHdrs) : nil;
    nuwa_logf("aias orig-ret %p", aiasRet);
    return aiasRet;
}

static void nuwa_akreq_patch_headers(id self, SEL _cmd, IMP orig) {
    nuwa_logf("akreq enter sel=%s cls=%s", sel_getName(_cmd), object_getClassName(self));
    if (orig) ((void (*)(id, SEL))orig)(self, _cmd);
    nuwa_logf("akreq orig-done sel=%s", sel_getName(_cmd));
    if (![self isKindOfClass:NSMutableURLRequest.class]) return;
    NSMutableURLRequest *mreq = (NSMutableURLRequest *)self;
    NSURL *url = mreq.URL;
    if (!url) return;
    NSString *host = url.host ?: @"";
    NSString *u = url.absoluteString ?: @"";
    BOOL isIcloud = [host isEqualToString:@"icloud.com"] || [host hasSuffix:@".icloud.com"];
    BOOL isGsa = [host hasSuffix:@"gsa.apple.com"] || [host hasSuffix:@"gsas.apple.com"] ||
                 [host hasSuffix:@"idmsa.apple.com"] || [u containsString:@"/grandslam/GsService2"];
    BOOL isSetup = [u containsString:@"/setup/signin"] || [u containsString:@"/setup/prefpane"] ||
                   [u containsString:@"/setup/iosbuddy"] || [u containsString:@"/setup/authenticate"];
    if (!(isIcloud || isGsa || isSetup)) return;
    NSMutableDictionary *m = mreq.allHTTPHeaderFields ? [mreq.allHTTPHeaderFields mutableCopy] : [NSMutableDictionary dictionary];
    NSDictionary *ani = nuwa_fetch_unicorn_anisette();
    if (!ani) { nuwa_logf("akreq no-ani sel=%s", sel_getName(_cmd)); return; }
    nuwa_patch_gsa_header_dict(m, ani, isGsa || isIcloud, isSetup || isIcloud);
    mreq.allHTTPHeaderFields = m;
    nuwa_logf("akreq done sel=%s", sel_getName(_cmd));
}

static void nuwa_ak_add_anisette_hdrs(id self, SEL _cmd) { nuwa_akreq_patch_headers(self, _cmd, gOrigAkAddAnisette); }
static void nuwa_ak_add_attest_hdrs(id self, SEL _cmd) { nuwa_akreq_patch_headers(self, _cmd, gOrigAkAddAttest); }
static void nuwa_ak_add_client_info_hdr(id self, SEL _cmd) { nuwa_akreq_patch_headers(self, _cmd, gOrigAkAddClientInfo); }
static void nuwa_ak_add_device_udid_hdr(id self, SEL _cmd) { nuwa_akreq_patch_headers(self, _cmd, gOrigAkAddDeviceUDID); }
static void nuwa_ak_add_prov_udid_hdr(id self, SEL _cmd) { nuwa_akreq_patch_headers(self, _cmd, gOrigAkAddProvUDID); }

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
        nuwa_swizzle(nat, "_shouldAddBAAV1HeadersWithCompletion:", (IMP)nuwa_ak_native_should_baa, &gOrigAkNativeBaa, &gHookedAkNativeBaa, "-[AKNativeAnisetteService _shouldAddBAAV1HeadersWithCompletion:]");
    }
    Class akDev = objc_getClass("AKDevice");
    if (akDev) {
        nuwa_swizzle(akDev, "isStrongDeviceIdentitySupported", (IMP)nuwa_ak_dev_strong_id, &gOrigAkDevStrongId, &gHookedAkDevStrongId, "-[AKDevice isStrongDeviceIdentitySupported]");
    }
    Class akStrong = objc_getClass("AKStrongDeviceIdentitySigner");
    if (akStrong) {
        nuwa_swizzle(akStrong, "_shouldExcludeBAAForProcess:host:completion:", (IMP)nuwa_ak_should_exclude_baa, &gOrigAkShouldExclBaa, &gHookedAkShouldExclBaa, "-[AKStrongDeviceIdentitySigner _shouldExcludeBAAForProcess:host:completion:]");
    }
    Class akBaa = objc_getClass("AKBAAAttestationData");
    if (akBaa) {
        nuwa_swizzle(akBaa, "updateFromAnisetteData:", (IMP)nuwa_ak_baa_update, &gOrigAkBaaUpdate, &gHookedAkBaaUpdate, "-[AKBAAAttestationData updateFromAnisetteData:]");
        nuwa_swizzle(akBaa, "allHeaders", (IMP)nuwa_ak_baa_all_hdrs, &gOrigAkBaaAllHdrs, &gHookedAkBaaAllHdrs, "-[AKBAAAttestationData allHeaders]");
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
    }
    Class devProv = objc_getClass("AADeviceProvisioningSession");
    if (devProv) {
        nuwa_swizzle(devProv, "addDeviceProvisioningData:sendEmpty:", (IMP)nuwa_aa_dev_prov_add, &gOrigAaDevProvAdd, &gHookedAaDevProvAdd, "-[AADeviceProvisioningSession addDeviceProvisioningData:sendEmpty:]");
    }
    Class mutReq = objc_getClass("NSMutableURLRequest");
    if (mutReq) {
        nuwa_swizzle(mutReq, "ak_addAnisetteHeaders", (IMP)nuwa_ak_add_anisette_hdrs, &gOrigAkAddAnisette, &gHookedAkAddAnisette, "-[NSMutableURLRequest ak_addAnisetteHeaders]");
        nuwa_swizzle(mutReq, "ak_addAttestationDataHeaders", (IMP)nuwa_ak_add_attest_hdrs, &gOrigAkAddAttest, &gHookedAkAddAttest, "-[NSMutableURLRequest ak_addAttestationDataHeaders]");
        nuwa_swizzle(mutReq, "ak_addClientInfoHeader", (IMP)nuwa_ak_add_client_info_hdr, &gOrigAkAddClientInfo, &gHookedAkAddClientInfo, "-[NSMutableURLRequest ak_addClientInfoHeader]");
        nuwa_swizzle(mutReq, "ak_addDeviceUDIDHeader", (IMP)nuwa_ak_add_device_udid_hdr, &gOrigAkAddDeviceUDID, &gHookedAkAddDeviceUDID, "-[NSMutableURLRequest ak_addDeviceUDIDHeader]");
        nuwa_swizzle(mutReq, "ak_addProvisioningUDIDHeader", (IMP)nuwa_ak_add_prov_udid_hdr, &gOrigAkAddProvUDID, &gHookedAkAddProvUDID, "-[NSMutableURLRequest ak_addProvisioningUDIDHeader]");
    }
    const char *prog = getprogname();
    if (prog && !strcmp(prog, "akd")) {
        Class aias = objc_getClass("AIASSession");
        if (aias) {
            nuwa_swizzle(aias, "requestWithURL:data:clientInfo:proxiedClientInfo:companionClientInfo:teamId:clientId:additionalHeaders:", (IMP)nuwa_aias_request_with_url, &gOrigAiasReqWithUrl, &gHookedAiasReqWithUrl, "-[AIASSession requestWithURL:data:clientInfo:...]");
        }
    }
}

static BOOL gHookedHactivate;

static void nuwa_install_apsd_hooks(void);
static void nuwa_install_torch_hooks(void);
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
            nuwa_swizzle(shim, "bagValueForKey:valueType:", (IMP)nuwa_bag_value_for_key, &gOrigBagValue, &gHookedBagValue, "-[ISAMSBagShim bagValueForKey:valueType:]");
        }
    }

    if (gRoles & kRoleFairPlayUA) {
        Class ua = objc_getClass("AMSUserAgent");
        nuwa_swizzle(ua, "_iOSComponentFairPlayDeviceType", (IMP)nuwa_fp_device_type, NULL, &gHookedFpUA, "-[AMSUserAgent _iOSComponentFairPlayDeviceType]");
    }

    if (gRoles & kRoleAbsinthe) {
        Class signer = objc_getClass("AAAbsintheSigner");
        nuwa_swizzle(signer, "signatureForData:completion:", (IMP)nuwa_aa_signer_sig_for_data, &gOrigAaSigner, &gHookedAaSigner, "-[AAAbsintheSigner signatureForData:completion:]");
        Class devInfo = objc_getClass("AADeviceInfo");
        nuwa_swizzle(devInfo, "serialNumber", (IMP)nuwa_aa_serial_number, &gOrigAaSerial, &gHookedAaSerial, "-[AADeviceInfo serialNumber]");
        Class aaResp = objc_getClass("AAResponse");
        nuwa_swizzle(aaResp, "initWithHTTPResponse:data:bodyIsPlist:", (IMP)nuwa_aa_response_init, &gOrigAaResponseInit, &gHookedAaResponse, "-[AAResponse initWithHTTPResponse:data:bodyIsPlist:]");
        Class aaReq = objc_getClass("AARequest");
        nuwa_swizzle(aaReq, "urlRequest", (IMP)nuwa_aa_url_request, &gOrigAaUrlRequest, &gHookedAaUrlRequest, "-[AARequest urlRequest]");
        Class nsSess = objc_getClass("NSURLSession");
        nuwa_swizzle(nsSess, "dataTaskWithRequest:", (IMP)nuwa_ns_data_task, &gOrigNsDataTask, &gHookedNsDataTask, "-[NSURLSession dataTaskWithRequest:]");
        nuwa_swizzle(nsSess, "dataTaskWithRequest:completionHandler:", (IMP)nuwa_ns_data_task_comp, &gOrigNsDataTaskComp, &gHookedNsDataTaskComp, "-[NSURLSession dataTaskWithRequest:completionHandler:]");
    }

    if (gRoles & kRoleAnisette) {
        Class akSess = objc_getClass("AKAppleIDSession");
        nuwa_swizzle(akSess, "URLSession:task:getAppleIDHeadersForResponse:completionHandler:", (IMP)nuwa_ak_urlsess_hdrs, &gOrigAkUrlSessHdrs, &gHookedAkUrlSessHdrs, "-[AKAppleIDSession URLSession:task:getAppleIDHeadersForResponse:completionHandler:]");
        nuwa_swizzle(akSess, "URLSession:task:getAppleIDRequestOrHeadersForResponse:completionHandler:", (IMP)nuwa_ak_urlsess_req_or_hdrs, &gOrigAkUrlSessReqOrHdrs, &gHookedAkUrlSessReqOrHdrs, "-[AKAppleIDSession URLSession:task:getAppleIDRequestOrHeadersForResponse:completionHandler:]");
        nuwa_install_ak_anisette_hooks();
    }

    if (gRoles & kRoleApsd) {
        nuwa_install_apsd_hooks();
    }
    if (gRoles & kRoleTorch) {
        nuwa_install_torch_hooks();
    }
    if (gRoles & kRoleMescal) {
        Class mescal = objc_getClass("AMSMescal");
        if (mescal) {
            Class meta = object_getClass(mescal);
            nuwa_swizzle(meta, "signaturePromiseFromData:type:bag:", (IMP)nuwa_mescal_promise, &gOrigMescalPromise, &gHookedMescalPromise, "+[AMSMescal signaturePromiseFromData:type:bag:]");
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
        const char *prog = getprogname();
        if (prog && !strcmp(prog, "accountsd")) {
            Class nsSess = objc_getClass("NSURLSession");
            nuwa_swizzle(nsSess, "dataTaskWithRequest:", (IMP)nuwa_ns_sess_data_task_auth, &gOrigNsSessDataTaskAuth, &gHookedNsSessDataTaskAuth, "-[NSURLSession dataTaskWithRequest:] (auth_native->fast)");
        }
    }

    os_unfair_lock_unlock(&gLock);
}

static void nuwa_install_akd_aps_hook(void);

static void nuwa_image_added(const struct mach_header *mh, intptr_t slide) {
    (void)mh;
    (void)slide;
    nuwa_install_hooks();
    const char *p = getprogname();
    if (p && !strcmp(p, "akd")) nuwa_install_akd_aps_hook();
}

static id (*orig_aps_publicToken)(id, SEL) = nullptr;
static id nuwa_aps_publicToken(id self, SEL _cmd) {
    id tok = orig_aps_publicToken ? orig_aps_publicToken(self, _cmd) : nil;
    if (tok) return tok;
    static const uint8_t kFallbackApsToken[32] = {
        0x46, 0x55, 0x58, 0x49, 0x41, 0x50, 0x53, 0x54,
        0x4f, 0x4b, 0x45, 0x4e, 0x32, 0x34, 0x41, 0x34,
        0x34, 0x36, 0x56, 0x35, 0x37, 0x41, 0x50, 0x01,
        0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09
    };
    return [NSData dataWithBytes:kFallbackApsToken length:sizeof(kFallbackApsToken)];
}

static void nuwa_install_akd_aps_hook(void) {
    static bool done = false;
    if (done) return;
    Class cls = objc_getClass("APSConnection");
    if (!cls) return;
    Method m = class_getInstanceMethod(cls, sel_registerName("publicToken"));
    if (!m) return;
    orig_aps_publicToken = (id (*)(id, SEL))method_getImplementation(m);
    method_setImplementation(m, (IMP)nuwa_aps_publicToken);
    done = true;
    os_log(gLog, "NuwaAppleID: hooked -[APSConnection publicToken] in akd (bypass 118s APSTokenPopulate stall)");
}

static SecIdentityRef gApsdIdentity = NULL;
static BOOL gApsdTriedLoad = NO;
static BOOL (*gOrigApsBaaEnabled)(id, SEL);
static BOOL (*gOrigApsUseMulti)(id, SEL);
static BOOL (*gOrigApsDevIdSup)(id, SEL);
static BOOL (*gOrigApsAlbertSup)(id, SEL);
static void (*gOrigApsCopyId)(id, SEL, SecIdentityRef *);
static BOOL (*gOrigApsHasChanged)(id, SEL);
static BOOL gHookedApsBaa, gHookedApsMulti, gHookedApsDevId, gHookedApsAlbert, gHookedApsCopy, gHookedApsChanged;

static SecIdentityRef nuwa_apsd_copy_identity(void) {
    os_unfair_lock_lock(&gLock);
    if (gApsdIdentity) {
        SecIdentityRef out = (SecIdentityRef)CFRetain(gApsdIdentity);
        os_unfair_lock_unlock(&gLock);
        return out;
    }
    if (!gApsdTriedLoad) {
        gApsdTriedLoad = YES;
        static const char *const kP12Paths[] = {
            "/usr/lib/apns_identity.p12",
            "/private/var/ngpu/fp-engines/apns_identity.p12",
            "/private/var/hakios_sapd/apns_identity.p12",
            "/private/var/mobile/Library/ApplePushService/apns_identity.p12",
        };
        static const char *const kPassPaths[] = {
            "/usr/lib/apns_identity.pass",
            "/private/var/ngpu/fp-engines/apns_identity.pass",
            "/private/var/hakios_sapd/apns_identity.pass",
            "/private/var/mobile/Library/ApplePushService/apns_identity.pass",
        };
        for (size_t i = 0; i < sizeof(kP12Paths) / sizeof(kP12Paths[0]) && !gApsdIdentity; ++i) {
            NSData *p12 = [NSData dataWithContentsOfFile:@(kP12Paths[i])];
            if (!p12 || p12.length < 128) continue;
            NSString *pass = [NSString stringWithContentsOfFile:@(kPassPaths[i]) encoding:NSUTF8StringEncoding error:nil];
            pass = pass ? [pass stringByTrimmingCharactersInSet:[NSCharacterSet newlineCharacterSet]] : @"";
            CFArrayRef items = NULL;
            NSDictionary *opts = @{ (__bridge id)kSecImportExportPassphrase : pass };
            OSStatus st = SecPKCS12Import((__bridge CFDataRef)p12, (__bridge CFDictionaryRef)opts, &items);
            if (st == errSecSuccess && items) {
                for (CFIndex j = 0; j < CFArrayGetCount(items); ++j) {
                    CFTypeRef elem = CFArrayGetValueAtIndex(items, j);
                    if (!elem || CFGetTypeID(elem) != CFDictionaryGetTypeID()) continue;
                    CFTypeRef val = CFDictionaryGetValue((CFDictionaryRef)elem, kSecImportItemIdentity);
                    if (val && CFGetTypeID(val) == SecIdentityGetTypeID()) {
                        gApsdIdentity = (SecIdentityRef)CFRetain(val);
                        os_log_error(gLog, "NuwaAppleID[apsd]: loaded standalone P12 identity from %{public}s (%lu bytes)", kP12Paths[i], (unsigned long)p12.length);
                        break;
                    }
                }
                CFRelease(items);
            } else {
                os_log_error(gLog, "NuwaAppleID[apsd]: SecPKCS12Import failed path=%{public}s st=%d", kP12Paths[i], (int)st);
            }
        }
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
    } else if (!strcmp(prog, "accountsd") || !strcmp(prog, "appstored") ||
               !strcmp(prog, "itunesstored") || !strcmp(prog, "amsaccountsd") ||
               !strcmp(prog, "AppStore")) {
        void *h = dlopen("/usr/lib/libRedwoodStore.dylib", RTLD_NOW);
        os_log(gLog, "NuwaAppleID: %{public}s dlopen(libRedwoodStore.dylib) -> %p err=%{public}s", prog, h, h ? "ok" : (dlerror() ?: "?"));
        if (h) return;
        gRoles = kRoleKeychain | kRoleBagShim | kRoleFairPlayUA | kRoleAnisette | kRoleMescal;
    } else if (!strcmp(prog, "appleaccountd")) {
        gRoles = kRoleKeychain | kRoleAbsinthe | kRoleAnisette;
    } else if (!strcmp(prog, "Preferences")) {
        gRoles = kRoleKeychain | kRoleAbsinthe | kRoleFairPlayUA | kRoleAnisette | kRoleMescal;
    } else if (!strcmp(prog, "Weather") || !strcmp(prog, "weatherd") || !strcmp(prog, "WeatherWidget") ||
               !strcmp(prog, "Stocks") || !strcmp(prog, "StocksWidget")) {
        gRoles = kRoleMescal;
    } else if (!strcmp(prog, "apsd")) {
        gRoles = kRoleApsd;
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
