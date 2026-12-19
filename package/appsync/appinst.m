// SPDX-License-Identifier: GPL-3.0-or-later
// Uses AppSync appinst's LSApplicationWorkspace install entry point.
#import <Foundation/Foundation.h>
#import <objc/runtime.h>
#import <dlfcn.h>
#import <errno.h>
#import <netinet/in.h>
#import <pthread.h>
#import <signal.h>
#import <stdint.h>
#import <stdio.h>
#import <stdlib.h>
#import <string.h>
#import <strings.h>
#import <sys/socket.h>
#import <sys/time.h>
#import <unistd.h>

@interface NSObject (UniXNUInstall)
+ (id)defaultWorkspace;
- (BOOL)installApplication:(NSURL *)url withOptions:(NSDictionary *)options error:(NSError **)error;
- (BOOL)applicationIsInstalled:(NSString *)bundleIdentifier;
- (BOOL)registerApplication:(NSURL *)url;
@end

static BOOL install_ipa_file(NSString *ipaPath, NSString *bundleId, NSError **outError) {
    dlopen("/System/Library/Frameworks/CoreServices.framework/CoreServices", RTLD_NOW);
    Class cls = objc_getClass("LSApplicationWorkspace");
    if (![cls respondsToSelector:@selector(defaultWorkspace)]) {
        if (outError) {
            *outError = [NSError errorWithDomain:@"UniXNUAppInst" code:3
                                        userInfo:@{NSLocalizedDescriptionKey: @"LSApplicationWorkspace unavailable"}];
        }
        return NO;
    }
    id workspace = [cls defaultWorkspace];
    if (![workspace respondsToSelector:@selector(installApplication:withOptions:error:)]) {
        if (outError) {
            *outError = [NSError errorWithDomain:@"UniXNUAppInst" code:3
                                        userInfo:@{NSLocalizedDescriptionKey: @"installApplication selector unavailable"}];
        }
        return NO;
    }
    NSFileManager *files = NSFileManager.defaultManager;
    NSString *directory = [NSTemporaryDirectory() stringByAppendingPathComponent:NSUUID.UUID.UUIDString];
    NSError *error = nil;
    if (![files createDirectoryAtPath:directory withIntermediateDirectories:NO
        attributes:@{NSFilePosixPermissions: @0755} error:&error]) {
        if (outError) *outError = error;
        return NO;
    }
    NSString *leaf = [ipaPath.lowercaseString hasSuffix:@".ipa"] ? @"install.ipa" : ipaPath.lastPathComponent;
    NSString *copy = [directory stringByAppendingPathComponent:leaf];
    BOOL installed = NO;
    @try {
        // MobileInstallation may consume the input. Keep the caller's IPA.
        if ([files copyItemAtPath:ipaPath toPath:copy error:&error]) {
            NSDictionary *opts = (bundleId.length > 0)
                ? @{@"CFBundleIdentifier": bundleId, @"ApplicationType": @"User"}
                : @{@"ApplicationType": @"User"};
            installed = [workspace installApplication:[NSURL fileURLWithPath:copy]
                                          withOptions:opts
                                                error:&error];
        }
    } @catch (NSException *exception) {
        error = [NSError errorWithDomain:@"UniXNUAppInst" code:5
                                userInfo:@{NSLocalizedDescriptionKey: exception.reason ?: exception.name}];
    } @finally {
        [files removeItemAtPath:directory error:NULL];
    }
    if (!installed && outError) *outError = error;
    return installed;
}

static NSString *list_user_apps(BOOL do_reconcile) {
    dlopen("/System/Library/Frameworks/CoreServices.framework/CoreServices", RTLD_NOW);
    Class cls = objc_getClass("LSApplicationWorkspace");
    id workspace = [cls respondsToSelector:@selector(defaultWorkspace)] ? [cls defaultWorkspace] : nil;
    BOOL can_check = workspace && [workspace respondsToSelector:@selector(applicationIsInstalled:)];

    NSFileManager *fm = NSFileManager.defaultManager;
    NSString *base = @"/private/var/containers/Bundle/Application";
    NSMutableString *out = [NSMutableString string];
    NSArray<NSString *> *uuids = [fm contentsOfDirectoryAtPath:base error:nil];
    for (NSString *u in uuids) {
        NSString *udir = [base stringByAppendingPathComponent:u];
        NSArray<NSString *> *items = [fm contentsOfDirectoryAtPath:udir error:nil];
        for (NSString *item in items) {
            if (![item hasSuffix:@".app"]) continue;
            NSString *appPath = [udir stringByAppendingPathComponent:item];
            NSDictionary *info = [NSDictionary dictionaryWithContentsOfFile:
                [appPath stringByAppendingPathComponent:@"Info.plist"]];
            NSString *bid = info[@"CFBundleIdentifier"];
            if (![bid isKindOfClass:[NSString class]] || bid.length == 0) continue;
            BOOL installed = can_check ? [workspace applicationIsInstalled:bid] : NO;
            if (do_reconcile && !installed) {
                NSError *rerr = nil;
                BOOL ok = install_ipa_file(appPath, bid, &rerr);
                fprintf(stderr, "unixnu-appinst: reconcile %s (%s) -> %d (%s)\n",
                        bid.UTF8String, appPath.UTF8String, ok ? 1 : 0,
                        rerr ? rerr.localizedDescription.UTF8String : "ok");
                if (ok && can_check) installed = [workspace applicationIsInstalled:bid];
            }
            [out appendFormat:@"%@ installed=%d %@\n", bid, installed ? 1 : 0, appPath];
        }
    }
    return out;
}

static void reconcile_user_apps(void) {
    @autoreleasepool {
        (void)list_user_apps(YES);
    }
}

static void *reconcile_thread(void *arg) {
    (void)arg;
    static const unsigned delays[] = { 15, 20, 25, 30, 30 };
    for (size_t i = 0; i < sizeof(delays) / sizeof(delays[0]); ++i) {
        sleep(delays[i]);
        reconcile_user_apps();
    }
    return NULL;
}

static void send_http_response(int fd, int status, const char *reason, const char *body) {
    char buf[4096];
    size_t blen = body ? strlen(body) : 0;
    int hlen = snprintf(buf, sizeof(buf),
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: text/plain; charset=utf-8\r\n"
        "Content-Length: %zu\r\n"
        "Connection: close\r\n\r\n",
        status, reason, blen);
    if (hlen > 0) {
        (void)write(fd, buf, (size_t)hlen);
    }
    if (blen > 0) {
        (void)write(fd, body, blen);
    }
}

static void handle_client(int cfd) {
    struct timeval tv = { .tv_sec = 30, .tv_usec = 0 };
    (void)setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    (void)setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    char hdr[8193];
    size_t total = 0;
    char *hdr_end = NULL;
    while (total < sizeof(hdr) - 1) {
        ssize_t n = read(cfd, hdr + total, sizeof(hdr) - 1 - total);
        if (n <= 0) break;
        total += (size_t)n;
        hdr[total] = '\0';
        hdr_end = strstr(hdr, "\r\n\r\n");
        if (hdr_end) break;
    }
    if (!hdr_end) {
        send_http_response(cfd, 400, "Bad Request", "invalid HTTP header\n");
        return;
    }

    size_t hdr_bytes = (size_t)(hdr_end - hdr) + 4;
    size_t extra_len = total - hdr_bytes;
    *hdr_end = '\0';

    char method[16] = {0};
    char target[512] = {0};
    if (sscanf(hdr, "%15s %511s", method, target) != 2) {
        send_http_response(cfd, 400, "Bad Request", "malformed request line\n");
        return;
    }

    if (strcmp(method, "GET") == 0 && strcmp(target, "/health") == 0) {
        send_http_response(cfd, 200, "OK", "nuwa-appinst-ok\n");
        return;
    }

    if (strcmp(method, "GET") == 0 && strcmp(target, "/apps") == 0) {
        NSString *listing = list_user_apps(NO);
        send_http_response(cfd, 200, "OK", listing.UTF8String ?: "");
        return;
    }

    if (strcmp(method, "POST") == 0 && strcmp(target, "/reconcile") == 0) {
        NSString *listing = list_user_apps(YES);
        send_http_response(cfd, 200, "OK", listing.UTF8String ?: "");
        return;
    }

    if (strcmp(method, "POST") == 0 &&
        (strcmp(target, "/install") == 0 || strncmp(target, "/install?", 9) == 0)) {
        NSString *bundleId = nil;
        const char *q = strchr(target, '?');
        if (q) {
            const char *bid = strstr(q + 1, "bundle_id=");
            if (bid) {
                bid += 10;
                const char *amp = strchr(bid, '&');
                size_t blen = amp ? (size_t)(amp - bid) : strlen(bid);
                if (blen > 0 && blen < 256) {
                    bundleId = [[NSString alloc] initWithBytes:bid length:blen encoding:NSUTF8StringEncoding];
                }
            }
        }

        uint64_t content_len = 0;
        BOOL has_cl = NO;
        char *line = strstr(hdr, "\r\n");
        while (line) {
            line += 2;
            char *next = strstr(line, "\r\n");
            if (next) *next = '\0';
            if (strncasecmp(line, "Content-Length:", 15) == 0) {
                const char *val = line + 15;
                while (*val == ' ' || *val == '\t') val++;
                char *endp = NULL;
                unsigned long long parsed = strtoull(val, &endp, 10);
                if (endp != val && (*endp == '\0' || *endp == ' ' || *endp == '\t')) {
                    content_len = (uint64_t)parsed;
                    has_cl = YES;
                }
                break;
            }
            line = next;
        }

        if (!has_cl || content_len == 0) {
            send_http_response(cfd, 400, "Bad Request", "missing or zero Content-Length\n");
            return;
        }
        if (content_len > 512ULL * 1024ULL * 1024ULL) {
            send_http_response(cfd, 413, "Payload Too Large", "ipa exceeds 512 MiB limit\n");
            return;
        }

        NSString *tmpIpa = [NSTemporaryDirectory()
            stringByAppendingPathComponent:[NSString stringWithFormat:@"nuwa-push-%@.ipa", NSUUID.UUID.UUIDString]];
        FILE *fp = fopen(tmpIpa.fileSystemRepresentation, "wb");
        if (!fp) {
            send_http_response(cfd, 500, "Internal Server Error", "failed to open temp ipa\n");
            return;
        }

        uint64_t written = 0;
        BOOL io_ok = YES;
        if (extra_len > 0) {
            size_t take = (extra_len > content_len) ? (size_t)content_len : extra_len;
            if (fwrite(hdr_end + 4, 1, take, fp) != take) io_ok = NO;
            written += take;
        }

        uint8_t chunk[65536];
        while (io_ok && written < content_len) {
            uint64_t rem = content_len - written;
            size_t want = (rem > sizeof(chunk)) ? sizeof(chunk) : (size_t)rem;
            ssize_t n = read(cfd, chunk, want);
            if (n <= 0) {
                io_ok = NO;
                break;
            }
            if (fwrite(chunk, 1, (size_t)n, fp) != (size_t)n) {
                io_ok = NO;
                break;
            }
            written += (uint64_t)n;
        }
        fclose(fp);

        if (!io_ok || written != content_len) {
            unlink(tmpIpa.fileSystemRepresentation);
            send_http_response(cfd, 400, "Bad Request", "incomplete ipa upload\n");
            return;
        }

        NSError *error = nil;
        BOOL ok = install_ipa_file(tmpIpa, bundleId, &error);
        unlink(tmpIpa.fileSystemRepresentation);

        if (ok) {
            sync();
            send_http_response(cfd, 200, "OK", "OK\n");
        } else {
            NSString *msg = [NSString stringWithFormat:@"Install failed: %@\n",
                             error ? error.localizedDescription : @"unknown error"];
            send_http_response(cfd, 500, "Internal Server Error", msg.UTF8String);
        }
        return;
    }

    send_http_response(cfd, 404, "Not Found", "not found\n");
}

static int run_daemon(uint16_t port) {
    signal(SIGPIPE, SIG_IGN);
    int sfd = socket(AF_INET, SOCK_STREAM, 0);
    if (sfd < 0) {
        perror("socket");
        return 1;
    }
    int yes = 1;
    (void)setsockopt(sfd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);

    if (bind(sfd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind");
        close(sfd);
        return 1;
    }
    if (listen(sfd, 4) < 0) {
        perror("listen");
        close(sfd);
        return 1;
    }

    fprintf(stderr, "unixnu-appinst daemon listening on 0.0.0.0:%u\n", port);
    pthread_t rth;
    if (pthread_create(&rth, NULL, reconcile_thread, NULL) == 0) {
        pthread_detach(rth);
    }
    for (;;) {
        int cfd = accept(sfd, NULL, NULL);
        if (cfd < 0) {
            if (errno == EINTR) continue;
            perror("accept");
            break;
        }
        @autoreleasepool {
            handle_client(cfd);
        }
        close(cfd);
    }
    close(sfd);
    return 0;
}

int main(int argc, const char **argv) {
    @autoreleasepool {
        if (argc >= 2 && strcmp(argv[1], "--daemon") == 0) {
            uint16_t port = 18444;
            if (argc >= 3) {
                unsigned long p = strtoul(argv[2], NULL, 10);
                if (p == 0 || p > 65535) {
                    fprintf(stderr, "invalid port: %s\n", argv[2]);
                    return 2;
                }
                port = (uint16_t)p;
            }
            return run_daemon(port);
        }
        if (argc != 2 && argc != 3) {
            fprintf(stderr, "usage: unixnu-appinst [--daemon [PORT]] | [BUNDLE_ID] FILE.ipa\n");
            return 2;
        }
        NSError *error = nil;
        NSString *ipaPath = @(argv[argc - 1]);
        NSString *bundleId = (argc == 3) ? @(argv[1]) : nil;
        BOOL installed = install_ipa_file(ipaPath, bundleId, &error);
        if (!installed) {
            NSLog(@"Install failed: %@", error);
        }
        return installed ? 0 : 1;
    }
}
