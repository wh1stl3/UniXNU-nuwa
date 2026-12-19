// SPDX-License-Identifier: GPL-3.0-or-later
// On-device UIKit installer for decrypted .ipa files on nuwa iOS 16 AppSync.
// Reuses UniXNU-upstream/scripts/appsync/appinst.m LSApplicationWorkspace install flow.
#import <UIKit/UIKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#import <objc/runtime.h>
#import <dlfcn.h>
#import <stdint.h>
#import <string.h>
#import <unistd.h>
#import <zlib.h>

static uint16_t read_le16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t read_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static NSString *extractBundleIDFromIPA(NSString *ipaPath) {
    NSData *zipData = [NSData dataWithContentsOfFile:ipaPath options:NSDataReadingMappedIfSafe error:nil];
    if (!zipData || zipData.length < 22) return nil;
    const uint8_t *bytes = (const uint8_t *)zipData.bytes;
    size_t len = zipData.length;

    size_t searchStart = (len > 65557) ? (len - 65557) : 0;
    size_t eocd = SIZE_MAX;
    for (size_t i = len - 22; ; --i) {
        if (read_le32(bytes + i) == 0x06054b50U) {
            eocd = i;
            break;
        }
        if (i == searchStart) break;
    }
    if (eocd == SIZE_MAX) return nil;

    uint16_t cdCount = read_le16(bytes + eocd + 10);
    uint32_t cdSize = read_le32(bytes + eocd + 12);
    uint32_t cdOffset = read_le32(bytes + eocd + 16);
    if ((uint64_t)cdOffset + cdSize > len) return nil;

    size_t pos = cdOffset;
    for (uint16_t idx = 0; idx < cdCount && pos + 46 <= (size_t)cdOffset + cdSize; ++idx) {
        if (read_le32(bytes + pos) != 0x02014b50U) break;
        uint16_t method = read_le16(bytes + pos + 10);
        uint32_t compSize = read_le32(bytes + pos + 20);
        uint32_t uncompSize = read_le32(bytes + pos + 24);
        uint16_t nameLen = read_le16(bytes + pos + 28);
        uint16_t extraLen = read_le16(bytes + pos + 30);
        uint16_t commentLen = read_le16(bytes + pos + 32);
        uint32_t lfhOff = read_le32(bytes + pos + 42);
        if (pos + 46 + nameLen + extraLen + commentLen > (size_t)cdOffset + cdSize) break;

        NSString *name = [[NSString alloc] initWithBytes:bytes + pos + 46
                                                  length:nameLen
                                                encoding:NSUTF8StringEncoding];
        pos += 46 + nameLen + extraLen + commentLen;

        if (!name || ![name hasPrefix:@"Payload/"] || ![name hasSuffix:@".app/Info.plist"]) continue;
        if (name.pathComponents.count != 3) continue;
        if (uncompSize == 0 || uncompSize > 4U * 1024U * 1024U) continue;
        if ((uint64_t)lfhOff + 30 > len || read_le32(bytes + lfhOff) != 0x04034b50U) continue;

        uint16_t lfhName = read_le16(bytes + lfhOff + 26);
        uint16_t lfhExtra = read_le16(bytes + lfhOff + 28);
        uint64_t dataOff = (uint64_t)lfhOff + 30 + lfhName + lfhExtra;
        if (dataOff + compSize > len) continue;

        NSData *plistData = nil;
        if (method == 0 && compSize == uncompSize) {
            plistData = [NSData dataWithBytes:bytes + dataOff length:uncompSize];
        } else if (method == 8) {
            NSMutableData *out = [NSMutableData dataWithLength:uncompSize];
            z_stream zs;
            memset(&zs, 0, sizeof(zs));
            zs.next_in = (Bytef *)(bytes + dataOff);
            zs.avail_in = (uInt)compSize;
            zs.next_out = (Bytef *)out.mutableBytes;
            zs.avail_out = (uInt)uncompSize;
            if (inflateInit2(&zs, -MAX_WBITS) == Z_OK) {
                int rc = inflate(&zs, Z_FINISH);
                inflateEnd(&zs);
                if (rc == Z_STREAM_END && zs.total_out == uncompSize) {
                    plistData = out;
                }
            }
        }
        if (!plistData) continue;
        id plist = [NSPropertyListSerialization propertyListWithData:plistData options:0 format:NULL error:nil];
        if ([plist isKindOfClass:[NSDictionary class]]) {
            NSString *bid = plist[@"CFBundleIdentifier"];
            if ([bid isKindOfClass:[NSString class]] && bid.length > 0) return bid;
        }
    }
    return nil;
}

@interface NSObject (UniXNUInstallerWorkspace)
+ (id)defaultWorkspace;
- (BOOL)installApplication:(NSURL *)url withOptions:(NSDictionary *)options error:(NSError **)error;
@end

@interface IPAInstallerViewController : UIViewController <UIDocumentPickerDelegate>
@property (nonatomic, strong) UILabel *titleLabel;
@property (nonatomic, strong) UILabel *subLabel;
@property (nonatomic, strong) UIButton *pickButton;
@property (nonatomic, strong) UIActivityIndicatorView *spinner;
@property (nonatomic, strong) UILabel *statusLabel;
@property (nonatomic, assign) BOOL installing;
- (void)installIPAAtURL:(NSURL *)url;
@end

@implementation IPAInstallerViewController

- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = [UIColor systemBackgroundColor];

    UIStackView *stack = [[UIStackView alloc] init];
    stack.axis = UILayoutConstraintAxisVertical;
    stack.alignment = UIStackViewAlignmentCenter;
    stack.spacing = 18.0;
    stack.translatesAutoresizingMaskIntoConstraints = NO;
    [self.view addSubview:stack];

    [NSLayoutConstraint activateConstraints:@[
        [stack.leadingAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.leadingAnchor constant:28.0],
        [stack.trailingAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.trailingAnchor constant:-28.0],
        [stack.centerYAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.centerYAnchor],
    ]];

    self.titleLabel = [[UILabel alloc] init];
    self.titleLabel.text = @"IPA Installer";
    self.titleLabel.font = [UIFont systemFontOfSize:28.0 weight:UIFontWeightBold];
    self.titleLabel.textAlignment = NSTextAlignmentCenter;

    self.subLabel = [[UILabel alloc] init];
    self.subLabel.text = @"On-device 4K AppSync Installer";
    self.subLabel.font = [UIFont systemFontOfSize:15.0 weight:UIFontWeightRegular];
    self.subLabel.textColor = [UIColor secondaryLabelColor];
    self.subLabel.textAlignment = NSTextAlignmentCenter;

    UIButtonConfiguration *cfg = [UIButtonConfiguration filledButtonConfiguration];
    cfg.title = @"Select .ipa from Files";
    cfg.cornerStyle = UIButtonConfigurationCornerStyleLarge;
    cfg.contentInsets = NSDirectionalEdgeInsetsMake(14, 24, 14, 24);
    self.pickButton = [UIButton buttonWithConfiguration:cfg primaryAction:nil];
    [self.pickButton addTarget:self action:@selector(pickTapped) forControlEvents:UIControlEventTouchUpInside];

    self.spinner = [[UIActivityIndicatorView alloc] initWithActivityIndicatorStyle:UIActivityIndicatorViewStyleLarge];
    self.spinner.hidesWhenStopped = YES;

    self.statusLabel = [[UILabel alloc] init];
    self.statusLabel.text = @"Ready. Pick any decrypted .ipa from Files or Safari Downloads.";
    self.statusLabel.font = [UIFont systemFontOfSize:14.0 weight:UIFontWeightMedium];
    self.statusLabel.textColor = [UIColor secondaryLabelColor];
    self.statusLabel.textAlignment = NSTextAlignmentCenter;
    self.statusLabel.numberOfLines = 0;

    [stack addArrangedSubview:self.titleLabel];
    [stack addArrangedSubview:self.subLabel];
    [stack addArrangedSubview:self.pickButton];
    [stack addArrangedSubview:self.spinner];
    [stack addArrangedSubview:self.statusLabel];
}

- (void)pickTapped {
    if (self.installing) return;
    UIDocumentPickerViewController *picker = [[UIDocumentPickerViewController alloc]
        initForOpeningContentTypes:@[UTTypeData] asCopy:YES];
    picker.delegate = self;
    picker.allowsMultipleSelection = NO;
    [self presentViewController:picker animated:YES completion:nil];
}

- (void)documentPicker:(UIDocumentPickerViewController *)controller didPickDocumentsAtURLs:(NSArray<NSURL *> *)urls {
    (void)controller;
    NSURL *url = urls.firstObject;
    if (url) {
        [self installIPAAtURL:url];
    }
}

- (void)installIPAAtURL:(NSURL *)url {
    if (self.installing || !url) return;
    self.installing = YES;
    self.pickButton.enabled = NO;
    [self.spinner startAnimating];
    self.statusLabel.textColor = [UIColor labelColor];
    self.statusLabel.text = [NSString stringWithFormat:@"Installing %@ ...\n(On-device 4K re-sign + MobileInstallation)", url.lastPathComponent];

    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        BOOL accessed = [url startAccessingSecurityScopedResource];
        NSFileManager *fm = NSFileManager.defaultManager;
        NSString *tmpDir = [NSTemporaryDirectory() stringByAppendingPathComponent:NSUUID.UUID.UUIDString];
        NSError *error = nil;
        BOOL ok = NO;
        @try {
            if ([fm createDirectoryAtPath:tmpDir withIntermediateDirectories:YES
                               attributes:@{NSFilePosixPermissions: @0755} error:&error]) {
                NSString *copyPath = [tmpDir stringByAppendingPathComponent:@"install.ipa"];
                if ([fm copyItemAtPath:url.path toPath:copyPath error:&error]) {
                    NSString *bundleId = extractBundleIDFromIPA(copyPath);
                    if (bundleId.length == 0) {
                        error = [NSError errorWithDomain:@"IPAInstaller" code:2
                                                userInfo:@{NSLocalizedDescriptionKey: @"CFBundleIdentifier not found in IPA"}];
                    } else {
                        dlopen("/System/Library/Frameworks/CoreServices.framework/CoreServices", RTLD_NOW);
                        Class cls = objc_getClass("LSApplicationWorkspace");
                        id ws = [cls respondsToSelector:@selector(defaultWorkspace)] ? [cls defaultWorkspace] : nil;
                        if (ws && [ws respondsToSelector:@selector(installApplication:withOptions:error:)]) {
                            ok = [ws installApplication:[NSURL fileURLWithPath:copyPath]
                                            withOptions:@{@"CFBundleIdentifier": bundleId, @"ApplicationType": @"User"}
                                                  error:&error];
                            if (ok) sync();
                        } else {
                            error = [NSError errorWithDomain:@"IPAInstaller" code:3
                                                    userInfo:@{NSLocalizedDescriptionKey: @"LSApplicationWorkspace unavailable"}];
                        }
                    }
                }
            }
        } @catch (NSException *ex) {
            error = [NSError errorWithDomain:@"IPAInstaller" code:5
                                    userInfo:@{NSLocalizedDescriptionKey: ex.reason ?: ex.name}];
        } @finally {
            [fm removeItemAtPath:tmpDir error:NULL];
            if (accessed) [url stopAccessingSecurityScopedResource];
        }

        NSString *name = url.lastPathComponent ?: @"app.ipa";
        dispatch_async(dispatch_get_main_queue(), ^{
            self.installing = NO;
            self.pickButton.enabled = YES;
            [self.spinner stopAnimating];
            if (ok) {
                self.statusLabel.textColor = [UIColor systemGreenColor];
                self.statusLabel.text = [NSString stringWithFormat:@"Installed %@!\nReturn to Home Screen to launch.", name];
            } else {
                self.statusLabel.textColor = [UIColor systemRedColor];
                self.statusLabel.text = [NSString stringWithFormat:@"Install failed (%@):\n%@",
                                         name, error ? error.localizedDescription : @"unknown error"];
            }
        });
    });
}

@end

@interface AppDelegate : UIResponder <UIApplicationDelegate>
@property (nonatomic, strong) UIWindow *window;
@property (nonatomic, strong) IPAInstallerViewController *rootVC;
@end

@implementation AppDelegate

- (BOOL)application:(UIApplication *)application didFinishLaunchingWithOptions:(NSDictionary *)launchOptions {
    (void)application;
    self.window = [[UIWindow alloc] initWithFrame:UIScreen.mainScreen.bounds];
    self.rootVC = [[IPAInstallerViewController alloc] init];
    self.window.rootViewController = self.rootVC;
    [self.window makeKeyAndVisible];
    NSURL *url = launchOptions[UIApplicationLaunchOptionsURLKey];
    if ([url isKindOfClass:[NSURL class]]) {
        [self.rootVC installIPAAtURL:url];
    }
    return YES;
}

- (BOOL)application:(UIApplication *)app openURL:(NSURL *)url options:(NSDictionary<UIApplicationOpenURLOptionsKey,id> *)options {
    (void)app;
    (void)options;
    [self.rootVC installIPAAtURL:url];
    return YES;
}

@end

int main(int argc, char *argv[]) {
    @autoreleasepool {
        return UIApplicationMain(argc, argv, nil, NSStringFromClass([AppDelegate class]));
    }
}
