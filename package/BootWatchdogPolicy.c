// SPDX-License-Identifier: MIT
// Explicit temporary bring-up policy for an unavailable watchdog backend.
// Runs after writable scratch Data mounts, before the unchanged launchd exec.
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/proc.h>
#include <sys/sysproto.h>
#include <sys/fcntl.h>
#include <sys/stat.h>
#include <pexpert/pexpert.h>

extern void boot_log_startup_result(const char *, int) __attribute__((weak_import));
static int policy_step(const char *stage, int result) {
 if (&boot_log_startup_result) boot_log_startup_result(stage, result);
 return result;
}
#define POLICY_CALL(stage, expression) (policy_step(stage " enter", 0), policy_step(stage " returned", (expression)))

static const char policy_head[] =
 "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
 "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
 "<plist version=\"1.0\"><dict>";
static const char policy_watchdogd[]="<key>com.apple.watchdogd</key><true/>";
// Bring-up isolation: hardware stacks show identityservicesd, contextstored and locationd in a
// cycle of synchronous XPC waits. A disabled job makes its Mach service lookups fail instead of hang.
// disable-jobs=<label>[,<label>...] (restricted label characters, bounded length).
static const char policy_tail[]="</dict></plist>\n";
// Keep locationd isolated; allow CommCenter (noncellular variant on no-baseband boards) so SpringBoard stops
// resetting the idle auto-lock timer at 1 Hz via TelephonyManager:UpdateSB (#19). Allow IDS/AMS/ADID by default.
// Pass nuwa-ids=0 to isolate identityservicesd explicitly if needed.
static const char lite_ids_job[]="com.apple.identityservicesd";
static const char lite_jobs[]=
 "com.apple.photoanalysisd,com.apple.mediaanalysisd,com.apple.mediastream.mstreamd,com.apple.icloud.searchpartyd,"
 "com.apple.findmy.findmybeaconingd,com.apple.familycircled,com.apple.financed,com.apple.softwareupdateservicesd,com.apple.mobile.softwareupdated,"
 "com.apple.ndoagent,com.apple.biomesyncd,com.apple.email.maild,com.apple.eyereliefd,"
 // Crash or respawn loops seen on hardware (int-176): fairplayd.A2 is KeepAlive and exits at once (22 launches in 6 minutes), passd crashes,
 // obliteration is a data-wipe daemon with nothing to do here. iconservicesagent also dies in CI::GLContext::init, but disabling it leaves
 // the icons missing (seen on hardware), so the usual lite policy keeps it enabled. coreduetd keeps one thread above 50 % of a core for the whole boot
 // (the kernel's "burning CPU" report in i480 to i556), holding a big core and the P domain at its top clock.
 "com.apple.fairplayd.A2,com.apple.fairplayd.H2,com.apple.adid,com.apple.passd,com.apple.mobile.obliteration,com.apple.coreduetd,"
 // Advice and statistics services with nothing to advise on here (untagged-3f2bd680: PerfPowerServices alone held 1.8 of 7 CPUs while it
 // wrote its power database, BackgroundShortcutRunner 0.3 to 0.5 all boot, duetexpertd 0.17 in Safari). Temporarily disabled to measure.
 // PerfPowerServices/PerfPowerServicesExtended are gated by boot-arg nuwa-perfpower (default 1 for Settings > Battery, #32).
 "com.apple.perfpowermetricd,com.apple.siriinferenced,"
 "com.apple.siriknowledged,com.apple.duetexpertd,com.apple.modelcatalogd,"
 // Align with fuxi r675 (keep siriactionsd for iOS 27 Control Center WidgetKit) and disable noisy/crashing daemons.
 "com.apple.coresymbolicationd,com.apple.aonsensed,"
 "com.apple.fskitd,com.apple.fskit.fskitd,com.apple.FSKit.fskitd,com.apple.filesystems.fskitd,com.apple.pfd,com.apple.mobile.backupd,com.apple.backupd,"
 "com.apple.momentsd,com.apple.adprivacyd,com.apple.fitnesscoachingd,com.apple.metrickitd,com.apple.symptomsd-diag,com.apple.ASPCarryLog,"
 // Spam/crash storms observed on 22G100 (7f6cdd8 SHLOG001 & live syslog, a5bf52e SHLOG001): voicemaild (vmd) burned 70% CPU and spammed
 // ~200 syslog lines/sec, nearbyd and mobileassetd crash-loop every 10s, and lskdd/airplayd crashed 153 times in 2 minutes flooding msgbuf.
 "com.apple.voicemail.vmd,com.apple.nearbyd,com.apple.mobileassetd,com.apple.lskdd,com.apple.airplayd,"
 // Stage 2A thermal fix: disable cameracaptured (150 MB OOM loop + .nm_probe spam) until camera=1 enables Phase 2/3 camera HAL.
 // Stage 2B enables patched 24A446 bluetoothd + QcaBTType0.dylib + BlueTool.
 // Stage 2C: SoftwareAES unblocks IOKit busy=0 -> en0 up; gamed (missing group container/fairplayd) and dasd (companion coreduetd/duetexpertd disabled) hit +[NSURL fileURLWithPath:nil] NSInvalidArgumentException.
 "com.apple.ReportMemoryException,com.apple.WorkflowKit.BackgroundShortcutRunner,com.apple.intelligenceflowd,com.apple.gamed,com.apple.dasd,"
 // Task 3.3 background noise & telemetry cleanup (observed running in procs_t3_1.txt; spotlightknowledged SIGTRAP).
 "com.apple.spotlightknowledged,com.apple.suggestd,com.apple.mlhostd,com.apple.analyticsd,com.apple.osanalyticshelper,"
 "com.apple.rtcreportingd,com.apple.diagnosticspushd,com.apple.CloudTelemetryService,com.apple.promotedcontentd,"
 "com.apple.triald,com.apple.OTACrashCopier,com.apple.parsec-fbf,com.apple.UsageTrackingAgent,"
 "com.apple.PerfPowerTelemetryClientRegistrationService,com.apple.spaceattributiond";
// The board's always-on switches (pexpert/gen/bootargs.c reads them after the command line, which wins), so the boot loader's line,
// at most 1000 bytes, carries only what changes between images: the staged system apps' view over /Applications (their icons), the
// data-protection class kept on the unencrypted Data volume (PosterBoard's wallpaper store), and the camera daemon enabled for the
// Phase 1 AppleH13CamIn + H13ISP.mediacapture HAL (pass camera=0 in boot-args to disable the service and mount).
// The scheduler hygiene checks of a development kernel are off, as a shipping (release) kernel has none. Their default mode (2)
// panics: an interrupts-off window of 786 us in a work queue thread's priority change panicked the board (untagged-203fd45bf).
// Mode 1 (trace) reports only to kdebug and DTrace, which nothing on this board records, and keeps the whole measurement: every outermost
// preemption disable masks interrupts and takes a three-frame backtrace and a timestamp, every matching enable another timestamp
// (osfmk/arm/preemption_disable.c). The interrupt check of xnu-12377 takes a timestamp at every interrupt mask and unmask in any
// mode, as long as its static key is on (osfmk/arm/machine_routines_common.c; xnu-10063 takes it only while a mode is on). So both
// modes are 0 and validation_disables turns the two static keys off (0x10000 preemption, 0x40 interrupts; this takes a kernel whose
// static keys read the built-in arguments, otherwise only the modes apply). Its bit 0x1000 stops the development kernel from
// zero-filling every other page a process releases with madvise (madvise_free_debug_sometimes, osfmk/vm/vm_object.c), which a
// release kernel never does. The checks that find kernel defects (assertions 0x800, mapping list 0x4, process reference tracking
// 0x20000) stay on.
// The command line wins: validation_disables=0 sched_preemption_disable_debug_mode=1 interrupt-masked-debug-mode=1 traces again.
// macOS 27.3 also takes here the switches only its kernel reads, which do not fit the command line any more: userspace reads the
// scaled timebase itself, signatures are authenticated per block at first use, the cover touchpad takes a lone contact, the
// scheduler's two-cluster matrix, the boot payload's memory returned, the thermal probe (sampled every 100 ms) and the level macOS
// reads from it, and the board clock. The Metal plugin reads its own switches from kern.bootargs, so they stay on the command line.
// NuwaDpu9Backend.cpp now detects nuwa's real 2-LM VIG0+VIG1 topology (720x3200/LM) and preserves the bootloader's QSEED4 scaler
// for fullscreen linear BGRA while supporting 2-LM full reprogram for NV12/P010/UBWC. Pass dpu9=0 in boot-args to fall back.
// 0x20 (KF_COMPRSV_OVRD) disables DEVELOPMENT 4 KiB vm_compressor=2 write_protect_c_segs TLB shootdown storm (#39).
char PE_builtin_boot_args[]="owner-staged-apps=1 owner-dataprotect=1 uefi-watchdog=1 appsync=1 sched_preemption_disable_debug_mode=0 interrupt-masked-debug-mode=0 validation_disables=0x11060 dpu9=1 nuwa-panel-hz=120 nuwa-te-sync=1 nuwa-dpu-idle-drop=1 native-ufs-ah8=0 vm_compressor=2 jetsam-min-mb=256 lite=1 gpu-power=9 gpu-metal=1 gpu-addon=1 gpu-dcvs=1 gpu-dcvs-span=3 gpu-dcvs-display-top=0 gpu-dcvs-min=1 gpu-dcvs-active-min=3 gpu-dcvs-boost-ms=500 fb-gpu=1 backlight=2 log=0 offline-key-events=1 aks-sls=3 gpu-owned-coherent=1 armcpu-edge=1 thermal=1 thermal-level=1 cpufreq=4 cpufreq-boost=1 offline-hid-input=1 offline-hid-home=1 touch=4 touch-hid=1 buttons=1 banner=0 armcpu-psci-idle=1 edge-ep-bg-keep=1 edge-gold-spill-e=1 adsp=2 sensors=2 battery=1 charge-auth=1 usb-sdp-ma=900 audio=5 wifi=5 bluetooth=1 kt_fixed_zones=120 use_contiguous_hint=0 native-source-storage=1 offline-mobile-graphics-load=1 offline-legacy-register=1 offline-legacy-gop=1 offline-legacy-phase=4 offline-legacy-pm=1 offline-legacy-validate=1 offline-legacy-transfer=1 offline-legacy-cpu-present=1 aks=1 smp=1 armcpu-spi-ipi=1 armcpu-self-ipi=1 armcpu-idle-latency-us=12 data-persist=2 disable-watchdogd=1 vsync-fixed=1 fb-logical-w=1284 fb-logical-h=2856 dpu-scanout=2 gop-fence-missed-global=1 camera=1 baseband=1 bb-glink=1"
#if XNU_TARGET_OS_OSX
    " timebase-user=1 cs-lazy=1 keyboard-lone=1 armcpu-edge=1 boot-payload-release=1 thermal=1 thermal-ms=100 thermal-level=1 board-clock=7 gpu-pool=0"
#endif
    ;
static char policy[6144],jobs[200],enable_jobs[200];
volatile int sheng_watchdog_policy_status=-1;

// setup=1 or data-reset=2 (the install entry's "show Hello" choice): remove Setup's completion flags once, so this boot shows the Hello page.
// iPadOS writes them again when Setup finishes, so later boots do not show it. Absent files are fine.
static int sheng_boot_setup_reset(proc_t p,uint64_t scratch) {
 static const char *const files[]={
  "/private/var/mobile/Library/Preferences/com.apple.purplebuddy.plist",
  "/private/var/mobile/Library/Preferences/com.apple.purplebuddy.notbackedup.plist"};
 for(unsigned i=0;i<sizeof(files)/sizeof(files[0]);++i) {
  int32_t result=0;
  int error=copyout(files[i],scratch,strlen(files[i])+1);
  if(error)return error;
  struct unlink_args rm={.path=scratch};
  error=unlink(p,&rm,&result);
  if(error && error!=ENOENT)return error;
 }
 return 0;
}

// Append one label with its launchd disabled state and advance past the comma.
static int append_job_state(const char **cursor,int disabled) {
 const char *c=*cursor,*e=c;while(*e && *e!=',')++e;
 if(e>c) {
  if(strlcat(policy,"<key>",sizeof(policy))>=sizeof(policy))return EINVAL;
  size_t at=strlen(policy);if(at+(size_t)(e-c)+1>=sizeof(policy))return EINVAL;
  memcpy(policy+at,c,(size_t)(e-c));policy[at+(size_t)(e-c)]=0;
  if(strlcat(policy,disabled?"</key><true/>":"</key><false/>",sizeof(policy))>=sizeof(policy))return EINVAL;
 }
 *cursor=*e?e+1:e;return 0;
}

static void nuwa_seed_time_and_location(proc_t p, uint64_t scratch) {
 int32_t res_chk=0;
 /* One-time MobileGestalt cache invalidation aligned with SpringBoardHome table[19] (42 pt) fixup. */
 const char *mg_mark="/private/var/db/.nuwa_mg_corner_v7";
 if(copyout(mg_mark,scratch,strlen(mg_mark)+1)==0) {
  struct open_args mo={.path=scratch,.flags=O_RDONLY|O_NOFOLLOW,.mode=0};
  if(open(p,&mo,&res_chk)!=0) {
   const char *mg_cache="/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.mobilegestaltcache/Library/Caches/com.apple.MobileGestalt.plist";
   if(copyout(mg_cache,scratch,strlen(mg_cache)+1)==0) {
    struct unlink_args rm={.path=scratch};
    (void)unlink(p,&rm,&res_chk);
   }
   if(copyout(mg_mark,scratch,strlen(mg_mark)+1)==0) {
    struct open_args mc={.path=scratch,.flags=O_WRONLY|O_CREAT|O_NOFOLLOW,.mode=0644};
    if(open(p,&mc,&res_chk)==0) {
     struct close_args cl={.fd=res_chk};
     (void)sys_close(p,&cl,&res_chk);
    }
   }
  } else {
   struct close_args cl={.fd=res_chk};
   (void)sys_close(p,&cl,&res_chk);
  }
 }
 /* Always ensure /private/var/hakios_sapd exists (even on warm boot) for NAC config delivery. */
 {
  static const char sapd_dir[]="/private/var/hakios_sapd";
  if(copyout(sapd_dir,scratch,sizeof(sapd_dir))==0) {
   struct mkdir_args smd={.path=scratch,.mode=0755};
   int32_t sres=0;
   int serr=mkdir(p,&smd,&sres);
   if(serr==0 || serr==EEXIST) {
    struct open_args sop={.path=scratch,.flags=O_RDONLY|O_DIRECTORY|O_NOFOLLOW,.mode=0};
    if(open(p,&sop,&sres)==0) {
     int sfd=sres;
     struct fchown_args sow={.fd=sfd,.uid=0,.gid=0};
     struct fchmod_args smod={.fd=sfd,.mode=0755};
     struct close_args scl={.fd=sfd};
     (void)fchown(p,&sow,&sres);
     (void)fchmod(p,&smod,&sres);
     (void)sys_close(p,&scl,&sres);
    }
   }
  }
 }
 /* Always ensure locationd and timed directories/plists idempotently (even on warm boot). */
 static const struct {
  const char *path;
  uid_t uid;
  gid_t gid;
  mode_t mode;
 } dirs[]={
  {"/private/var/root", 0, 0, 0755},
  {"/private/var/root/Library", 0, 0, 0755},
  {"/private/var/root/Library/Preferences", 0, 0, 0755},
  {"/private/var/root/Library/Caches", 0, 0, 0755},
  {"/private/var/root/Library/Caches/locationd", 0, 0, 0755},
  {"/private/var/db/locationd", 0, 0, 0755},
  {"/private/var/db/timed", 266, 266, 0755},
  {"/private/var/db/timed/Library", 266, 266, 0755},
  {"/private/var/db/timed/Library/Preferences", 266, 266, 0755},
  {"/private/var/db/timezone", 0, 0, 0755},
  {"/private/var/mobile/Library/locationd", 501, 501, 0755},
  {"/private/var/mobile/Library/Caches/com.nativeadreno.metal", 501, 501, 0777},
  {"/private/var/mobile/Library/Caches/com.nativeadreno.metal/air-v3", 501, 501, 0777},
  {"/private/var/mobile/Library/Caches/com.nativeadreno.metal/pso-v1", 501, 501, 0777},
  {"/private/var/mobile/Library/Caches/com.nativeadreno.metal/pso-v2", 501, 501, 0777},
  {"/private/var/mobile/Library/Caches/com.nativeadreno.metal/nircache", 501, 501, 0777},
 };
 // Preserve cache-mount env slots at scratch+0x400, +0x500, +0x600: only use +0x000 and +0x100 (< +0x300).
 for(unsigned i=0;i<sizeof(dirs)/sizeof(dirs[0]);++i) {
  int32_t result=0;
  if(copyout(dirs[i].path,scratch,strlen(dirs[i].path)+1)!=0)continue;
  struct mkdir_args md={.path=scratch,.mode=dirs[i].mode};
  int err=mkdir(p,&md,&result);
  if(err!=0 && err!=EEXIST)continue;
  struct open_args op={.path=scratch,.flags=O_RDONLY|O_DIRECTORY|O_NOFOLLOW,.mode=0};
  if(open(p,&op,&result)==0) {
   int dfd=result;
   struct fchown_args ow={.fd=dfd,.uid=dirs[i].uid,.gid=dirs[i].gid};
   struct fchmod_args md_arg={.fd=dfd,.mode=dirs[i].mode};
   struct close_args cl={.fd=dfd};
   (void)fchown(p,&ow,&result);
   (void)fchmod(p,&md_arg,&result);
   (void)sys_close(p,&cl,&result);
  }
 }
 static const char timed_xml[]=
  "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
  "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
  "<plist version=\"1.0\"><dict>"
  "<key>TMAutomaticTimeEnabled</key><true/>"
  "<key>TMAutomaticTimeOnlyEnabled</key><true/>"
  "<key>TMAutomaticTimeZoneEnabled</key><false/>"
  "</dict></plist>\n";
 static const char loc_xml[]=
  "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
  "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
  "<plist version=\"1.0\"><dict>"
  "<key>LocationServicesEnabledIn8.0</key><true/>"
  "</dict></plist>\n";
 static const char dt_xml[]=
  "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
  "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
  "<plist version=\"1.0\"><dict>"
  "<key>timezoneset</key><true/>"
  "</dict></plist>\n";
 static const struct {
  const char *path;
  const char *xml;
  size_t len;
  uid_t uid;
  gid_t gid;
 } seeds[]={
  {"/private/var/db/timed/Library/Preferences/com.apple.timed.plist", timed_xml, sizeof(timed_xml)-1, 266, 266},
  {"/private/var/db/timed/com.apple.timed.plist", timed_xml, sizeof(timed_xml)-1, 266, 266},
  {"/private/var/mobile/Library/Preferences/com.apple.timed.plist", timed_xml, sizeof(timed_xml)-1, 501, 501},
  {"/private/var/mobile/Library/Preferences/com.apple.locationd.plist", loc_xml, sizeof(loc_xml)-1, 501, 501},
  {"/private/var/root/Library/Preferences/com.apple.locationd.plist", loc_xml, sizeof(loc_xml)-1, 0, 0},
  {"/private/var/mobile/Library/Preferences/com.apple.preferences.datetime.plist", dt_xml, sizeof(dt_xml)-1, 501, 501},
 };
 for(unsigned i=0;i<sizeof(seeds)/sizeof(seeds[0]);++i) {
  int32_t result=0;
  if(copyout(seeds[i].path,scratch,strlen(seeds[i].path)+1)!=0)continue;
  struct open_args op={.path=scratch,.flags=O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,.mode=0600};
  if(open(p,&op,&result)==0) {
   int tfd=result;
   if(copyout(seeds[i].xml,scratch+0x100,seeds[i].len)==0) {
    struct write_args wr={.fd=tfd,.cbuf=scratch+0x100,.nbyte=seeds[i].len};
    user_ssize_t written=0;
    (void)write(p,&wr,&written);
   }
   struct fchown_args ow={.fd=tfd,.uid=seeds[i].uid,.gid=seeds[i].gid};
   struct fchmod_args md_arg={.fd=tfd,.mode=0600};
   struct close_args cl={.fd=tfd};
   (void)fchown(p,&ow,&result);
   (void)fchmod(p,&md_arg,&result);
   (void)sys_close(p,&cl,&result);
  }
 }
 static const char tz_target[]="/var/db/timezone/zoneinfo/Asia/Shanghai";
 static const char tz_link[]="/private/var/db/timezone/localtime";
 int32_t result=0;
 if(copyout(tz_target,scratch,sizeof(tz_target))==0 &&
    copyout(tz_link,scratch+0x100,sizeof(tz_link))==0) {
  struct symlink_args sa={.path=scratch,.link=scratch+0x100};
  (void)symlink(p,&sa,&result);
 }
}

static void nuwa_ensure_purplebuddy_complete(proc_t p, uint64_t scratch) {
 /* Self-heal ForceNoBuddy=true in mobile/root com.apple.purplebuddy.plist so bluetoothd,
  * audioaccessoryd, and sharingd never stall on buddyHasNotCompleted=true (AirPods popup / #14).
  * Uses only scratch + 0x000..0x3ff and skips writes if ForceNoBuddy is already present. */
 static const char xml[] =
  "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
  "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
  "<plist version=\"1.0\"><dict>"
  "<key>ForceNoBuddy</key><true/>"
  "<key>SetupDone</key><true/>"
  "<key>SetupFinishedAllSteps</key><true/>"
  "<key>SetupVersion</key><integer>27</integer>"
  "<key>UserChoseLanguage</key><true/>"
  "<key>SetupLastExit</key><date>2026-01-01T00:00:00Z</date>"
  "<key>daemonizeNeedsToRun</key><false/>"
  "</dict></plist>\n";
 static const struct { const char *path; uid_t uid; gid_t gid; } targets[] = {
  { "/private/var/mobile/Library/Preferences/com.apple.purplebuddy.plist", 501, 501 },
  { "/private/var/root/Library/Preferences/com.apple.purplebuddy.plist", 0, 0 },
 };
 const size_t xlen = sizeof(xml) - 1;
 for (unsigned i = 0; i < 2; ++i) {
  int32_t res = 0;
  int need_write = 1;
  if (copyout(targets[i].path, scratch, strlen(targets[i].path) + 1) != 0) continue;
  struct open_args ro = { .path = scratch, .flags = O_RDONLY | O_NOFOLLOW, .mode = 0 };
  if (open(p, &ro, &res) == 0) {
   int fd = res;
   char buf[384];
   memset(buf, 0, sizeof(buf));
   struct read_args rd = { .fd = fd, .cbuf = scratch + 0x100, .nbyte = 383 };
   user_ssize_t got = 0;
   if (read(p, &rd, &got) == 0 && got > 0) {
    if ((size_t)got > sizeof(buf) - 1) got = (user_ssize_t)(sizeof(buf) - 1);
    if (copyin(scratch + 0x100, buf, (size_t)got) == 0) {
     buf[got] = 0;
     for (user_ssize_t j = 0; j + 12 <= got; ++j) {
      if (memcmp(buf + j, "ForceNoBuddy", 12) == 0) { need_write = 0; break; }
     }
    }
   }
   struct close_args cl = { .fd = fd };
   (void)sys_close(p, &cl, &res);
  }
  if (!need_write) continue;
  if (copyout(targets[i].path, scratch, strlen(targets[i].path) + 1) != 0) continue;
  struct open_args wo = { .path = scratch, .flags = O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, .mode = 0644 };
  if (open(p, &wo, &res) == 0) {
   int fd = res;
   if (xlen <= 0x300 && copyout(xml, scratch + 0x100, xlen) == 0) {
    struct write_args wr = { .fd = fd, .cbuf = scratch + 0x100, .nbyte = xlen };
    user_ssize_t written = 0;
    (void)write(p, &wr, &written);
   }
   struct fchown_args ow = { .fd = fd, .uid = targets[i].uid, .gid = targets[i].gid };
   struct fchmod_args md = { .fd = fd, .mode = 0644 };
   struct close_args cl = { .fd = fd };
   (void)fchown(p, &ow, &res);
   (void)fchmod(p, &md, &res);
   (void)sys_close(p, &cl, &res);
  }
 }
}

static int append_job(const char **cursor) {return append_job_state(cursor,1);}

int sheng_boot_watchdog_policy(void *process, uint64_t scratch) {
 proc_t p=process;
 int enabled=0,error=0,fd=-1;int32_t result=0;
 PE_parse_boot_argn("disable-watchdogd",&enabled,sizeof(enabled));
 if(!PE_parse_boot_argn("disable-jobs",jobs,sizeof(jobs)))jobs[0]=0;
 jobs[sizeof(jobs)-1]=0;
 if(!PE_parse_boot_argn("enable-jobs",enable_jobs,sizeof(enable_jobs)))enable_jobs[0]=0;
 enable_jobs[sizeof(enable_jobs)-1]=0;
 int lite=0;PE_parse_boot_argn("lite",&lite,sizeof(lite));if(lite!=1 && lite!=2)lite=0;
 if(enabled!=1)enabled=0;
 for(const char *c=enable_jobs;*c;++c)if(!((*c>='a'&&*c<='z')||(*c>='A'&&*c<='Z')||(*c>='0'&&*c<='9')||*c=='.'||*c=='-'||*c==','))return EINVAL;
 for(const char *c=jobs;*c;++c)if(!((*c>='a'&&*c<='z')||(*c>='A'&&*c<='Z')||(*c>='0'&&*c<='9')||*c=='.'||*c=='-'||*c==','))return EINVAL;
 int setup=0,reset=0;
 PE_parse_boot_argn("setup",&setup,sizeof(setup));
 PE_parse_boot_argn("data-reset",&reset,sizeof(reset));   // 2 = erase Data and show the Hello page; 1 = erase Data, Setup stays skipped
 if(reset==2)setup=1;
 if(setup==1 && (error=sheng_boot_setup_reset(p,scratch))) {
  sheng_watchdog_policy_status=error;
  printf("sheng setup flags reset failed: %d\n",error);
  return error;
 }
 if(setup!=1 && reset!=2) nuwa_ensure_purplebuddy_complete(p,scratch);
 if(setup==1)printf("sheng setup flags reset: Hello page on this boot\n");
 if(!enabled && !jobs[0] && !enable_jobs[0] && !lite)return 0;
 policy[0]=0;strlcat(policy,policy_head,sizeof(policy));
 if(enabled)strlcat(policy,policy_watchdogd,sizeof(policy));
 if(lite) {
  int ids=0;
  PE_parse_boot_argn("nuwa-ids",&ids,sizeof(ids));
  if(ids==0) {
   const char *label=lite_ids_job;
   if((error=append_job(&label)))return error;
  }
  int cam=0;
  PE_parse_boot_argn("camera",&cam,sizeof(cam));
  if(cam!=1) {
   const char *cam_job="com.apple.cameracaptured";
   if((error=append_job(&cam_job)))return error;
  }
  int perfpower=1;
  PE_parse_boot_argn("nuwa-perfpower",&perfpower,sizeof(perfpower));
  if(perfpower==0) {
   const char *pps_jobs="com.apple.PerfPowerServices,com.apple.PerfPowerServicesExtended";
   for(const char *pc=pps_jobs;*pc;) {if((error=append_job(&pc)))return error;}
  }
  for(const char *c=lite_jobs;*c;) {if((error=append_job(&c)))return error;}
 }
 if(lite==2) {
  const char *icon_agent="com.apple.iconservices.iconservicesagent";
  if((error=append_job(&icon_agent)))return error;
 }
 for(const char *c=jobs;*c;) {if((error=append_job(&c)))return error;}
 for(const char *c=enable_jobs;*c;) {if((error=append_job_state(&c,0)))return error;}
 strlcat(policy,policy_tail,sizeof(policy));
 const char *directory="/private/var/db/com.apple.xpc.launchd";
 const char *path="/private/var/db/com.apple.xpc.launchd/disabled.plist";
 if((error=copyout(directory,scratch,strlen(directory)+1)))goto done;
 struct mkdir_args md={.path=scratch,.mode=0755};
 error=POLICY_CALL("launch policy mkdir", mkdir(p,&md,&result));
 if(error && error!=EEXIST)goto done;
 if((error=copyout(path,scratch,strlen(path)+1)))goto done;
 /* Warm-boot fast path: skip O_TRUNC + fsync when existing disabled.plist matches byte-for-byte. */
 {
  const size_t want_len=strlen(policy);
  struct open_args rop={.path=scratch,.flags=O_RDONLY|O_NOFOLLOW,.mode=0};
  if(open(p,&rop,&result)==0) {
   int rfd=result;
   size_t off=0;
   int same=1;
   while(off<want_len && same) {
    size_t chunk=want_len-off<0x1f0?want_len-off:0x1f0;
    struct read_args rd={.fd=rfd,.cbuf=scratch+0x200,.nbyte=chunk};
    user_ssize_t got=0;
    if(read(p,&rd,&got)!=0 || got!=(user_ssize_t)chunk){same=0;break;}
    char tmp[0x1f0];
    if(copyin(scratch+0x200,tmp,chunk)!=0 || memcmp(tmp,policy+off,chunk)!=0){same=0;break;}
    off+=chunk;
   }
   if(same) {
    char extra=0;
    struct read_args rd={.fd=rfd,.cbuf=scratch+0x200,.nbyte=1};
    user_ssize_t got=0;
    if(read(p,&rd,&got)!=0 || got!=0)same=0;
    (void)extra;
   }
   struct close_args rcl={.fd=rfd};
   (void)sys_close(p,&rcl,&result);
   if(same){error=0;goto done;}
  }
 }
 // With persistent Data the previous boot's file is there: this policy is rewritten in place on every boot (it must follow the
 // boot arguments). Symlinks are still refused (O_NOFOLLOW) and the fstat check below insists on a root-owned regular file.
 struct open_args op={.path=scratch,.flags=O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW,.mode=0644};
 if((error=POLICY_CALL("launch policy open", open(p,&op,&result))))goto done;
 fd=result;
 // The scratch page keeps the cache-mount environment slots at +0x400, so the policy (the lite list makes it longer than 0x200 bytes) goes
 // out in pieces through the 0x200 bytes at +0x200.
 for(size_t sent=0,total=strlen(policy);sent<total;) {
  size_t piece=total-sent<0x1f0?total-sent:0x1f0;
  if((error=copyout(policy+sent,scratch+0x200,piece)))goto done;
  struct write_args wr={.fd=fd,.cbuf=scratch+0x200,.nbyte=piece};
  user_ssize_t written=0;
  if((error=POLICY_CALL("launch policy write", write(p,&wr,&written))))goto done;
  if(written!=(user_ssize_t)piece){error=EIO;goto done;}
  sent+=piece;
 }
 struct fchown_args owner={.fd=fd,.uid=0,.gid=0};
 if((error=POLICY_CALL("launch policy chown", fchown(p,&owner,&result))))goto done;
 struct fchmod_args mode={.fd=fd,.mode=0644};
 if((error=POLICY_CALL("launch policy chmod", fchmod(p,&mode,&result))))goto done;
 struct fsync_args sync={.fd=fd};
 if((error=POLICY_CALL("launch policy fsync", fsync(p,&sync,&result))))goto done;
 // Preserve the cache-mount environment slots at +0x400, +0x500, +0x600.
 struct fstat64_args sa={.fd=fd,.ub=scratch+0x800};struct stat64 st={0};
 if((error=POLICY_CALL("launch policy stat", sys_fstat64(p,&sa,&result))) || (error=copyin(sa.ub,&st,sizeof(st))))goto done;
 if(st.st_uid!=0 || st.st_gid!=0 || !S_ISREG(st.st_mode) || (st.st_mode&0777)!=0644 || st.st_size!=(off_t)(strlen(policy)))error=EINVAL;
 done:
 if(fd>=0){struct close_args cl={.fd=fd};int e=POLICY_CALL("launch policy close", sys_close(p,&cl,&result));if(!error)error=e;}
 // A real empty migration marker selects the qualified modern override loader.
 if(!error) {
  const char *marker="/private/var/db/com.apple.xpc.launchd/disabled.migrated";
  error=copyout(marker,scratch,strlen(marker)+1);
  if(!error) {
   struct open_args mark={.path=scratch,.flags=O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,.mode=0644};
   error=POLICY_CALL("launch policy marker open", open(p,&mark,&result));
   if(!error){struct close_args cl={.fd=result};error=POLICY_CALL("launch policy close", sys_close(p,&cl,&result));}
   else if(error==EEXIST)error=0;
  }
 }
 if(!error)nuwa_seed_time_and_location(p,scratch);
 sheng_watchdog_policy_status=error;
 if(lite==2 && !error)printf("sheng launch policy: disabled com.apple.iconservices.iconservicesagent\n");
 printf("sheng bring-up watchdogd launch policy: %d (hardware watchdog not implemented)\n",error);
 return error;
}
