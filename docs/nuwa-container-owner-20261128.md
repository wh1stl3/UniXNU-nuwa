# nuwa SystemGroup read-only snapshots — 2026-11-29

**Withdrawn 2026-11-29:** CFX/SGM/SGD/MCM were removed from the worktree and
will not be used on device. The description and commands below are historical;
they do not describe the current source or authorize a device operation.

Status: host source and fixtures only, `self-checked`; no kernel or image
build, seed change, device operation, independent verifier or `deep_reviewer`
review. The earlier ownership-changing candidate and its historical review
are recorded separately in [the candidate record](nuwa-container-owner-candidate-20261128.md).
That candidate is not this source revision.

## Scope and capture time

The previous three-root owner setter has been removed from this source
candidate. After the Data device, APFS type and requested mount direction
verify, and while the mountpoint vnode is held, the code takes one CFX, SGM
and SGD snapshot before initproc exec. A nonblocking atomic one-shot claim
prevents a second invocation from taking those snapshots. It does not create directories, change
ownership or parse plists. Results are published by the existing first-mount
completion latch; a failed mount has no snapshot rows. These snapshots show
the mounted overlay at that time, not continuously refreshed state.
The claim bounds snapshot entry; it does not establish how competing mount
attempts interact with the existing first-result latch.

The MCM process snapshot is taken by the first existing SpringBoard process
walk after successful Data completion. It is cached; it may precede MCM
starting and `NONE` does not mean MCM never ran. The 16-byte
`containermanager` process-name prefix can collide. No new process walk is
added. The existing SB sampler continues; the one MCM sample may extend its
walk until both names are found.

The probes request only lookups, directory attributes and directory reads;
they do not request writes or chown. Filesystem or pre-existing mount/storage
code can have other side effects, including storage writes: host fixtures do
not prove zero physical writes, persistence, ownership correctness, or
durability. No result establishes that a container has been registered.

## CFX

`CFX a=W b=E c=E ea=0 ec=2 ucrt=1 mcmdir=ok` reports lookup outcomes for
the `mobileactivationd`, `pisco.suinfo` and `regulatory_images` roots in that
order. **`W` now means witnessed lookup success, not a write**; `E` is
lookup failure. `ea` and `ec` are the respective raw lookup errnos; `b`'s
errno is also printed in the console as `eb`.

If `a` lookup succeeds, one additional lookup checks its `Library/ucrt`:
`1` means success, `0` means ENOENT, and `-` means `a` failed or the ucrt
lookup had another error (the console gives `ucrt_err`). `mcmdir` is `ok`
or the lookup errno for
`/private/var/mobile/Library/Caches/com.apple.containermanagerd`. This is an
observed iOS MCM cache-path candidate, not proof it is the iOS 16 index or
contains any index. The public installation-error example is
[iOSGods, error on Sideloadly at 40%](https://iosgods.com/topic/155007-error-on-sideloadly-at-40/);
the path was visible in the search index, but a direct fetch returned HTTP 500
and its exact iOS version is not established. A separate indexed
[iOS 8.4.1 report](https://reddit.com/r/LegacyJailbreak/comments/o4vc0l/question_sideloadly_windows_ios_841_error_around)
shows the same path; neither establishes its iOS 16.7.16 role. A lookup success does not check
whether the terminal object is a directory or whether its contents are correct.

## SGM

`nuwa-container-scan` defaults to `1`; `0` skips the 34 lookups and suppresses
the row. `SGM hit=34/34 m=3ffffffff` gives the number of successful lookups
and a 34-bit hexadecimal success map, least-significant bit first. A zero bit
means lookup failed, not necessarily ENOENT: `nuwa_container_scan_errno[bit]`
retains the exact errno and failed bits are logged as `SGM bit=<bit> err=<n>`.
Every lookup uses `VNODE_LOOKUP_NOFOLLOW` and successful vnodes are put.
The bitmap proves only lookup success, not type, contents, ownership or
registration.

Each suffix below has prefix
`/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.`:

| Bit | Suffix | Bit | Suffix |
|---:|---|---:|---|
| 0 | AssetCacheServices.diskCache | 17 | lsd.iconscache |
| 1 | DeviceActivity | 18 | lskdrl |
| 2 | ReportMemoryException | 19 | media.books.managed |
| 3 | WiFiAssist | 20 | media.shared.books |
| 4 | appstored | 21 | mobile.installationhelperlogs |
| 5 | bluetooth | 22 | mobileactivationd |
| 6 | cfpreferences.managed | 23 | mobilegestaltcache |
| 7 | configurationprofiles | 24 | mobilestorageproxy |
| 8 | coreanalytics | 25 | nearbyd.datastore |
| 9 | dt.previews | 26 | nsurlstoragedresources |
| 10 | geod | 27 | ondemandresources |
| 11 | icloud.findmydevice.managed | 28 | osanalytics |
| 12 | icloud.ifccd | 29 | pisco.suinfo |
| 13 | icloud.searchpartyd.sharedsettings | 30 | powerlog |
| 14 | installcoordinationd | 31 | regulatory_images |
| 15 | logd_helper.FTABHarvest | 32 | sharedpclogging |
| 16 | lsd | 33 | userimagecache |

## SGD

`SGD tot=34 ext=0 u=0:0 mode=755 ex=-` reports the number of directory
entries classified as child directories, the number of entries of any type
not in the 34-name inventory, the parent directory's reported UID, GID and
mode, and the first extra **directory** name (at most 12 printable
characters, nonprintable bytes replaced by `?`; `-` if none). `.` and `..`
are excluded from totals.

Starting from the verified `/private/var` vnode, each of `containers`,
`Shared`, and `SystemGroup` is resolved relative to its held parent with
`vnode_lookupat` and `VNODE_LOOKUP_NOFOLLOW`. Every component must have
`vnode_vtype() == VDIR` and belong to the verified Data mount; no
`vnode_open` is used. The parent is then read with `VNOP_READDIR` into a
fixed 2048-byte UIO buffer; multiple bounded read calls may be necessary for
one enumeration. Each record's header, step, alignment, name and buffer
bounds are checked. An unknown dirent type is resolved by one no-follow
lookup and the resulting vnode is put.

At most 128 raw records are processed, **including** `.` and `..`. A `+`
after `tot` means more buffered records or a non-EOF continuation remained;
the shown counts and sample are then partial. Lookup, wrong-type, cross-mount,
attribute, UIO, malformed-record, non-progress and readdir failures produce
`SGD err=<errno>` rather than a complete count. `ENOENT` is not a complete
empty-directory result. All acquired vnodes and UIO state are released on
success and failure. Actual APFS's acceptance of readdir without an open and
its returned type fields have not been tested on device.

## MCM, layout and provenance

`MCM <pid>:RUN` (or another sampled process state) and `MCM NONE` are a
one-time process sample, not evidence of service initialization. There is no
MCM row until the sample completes. The diagnostic page uses CFX/SGM/SGD
rows 11/12/13 and MCM row 14 unless the existing panic log needs it. Live
banner priority is CFX, SGM, SGD, MCM, XP, after the existing protected
diagnostics. A restricted banner may omit lower-priority rows. D1–D3, RG,
SBTH, PIX and SB are not reassigned. `XP` retains the previous single
`XP p<pid> pc=<hex> b=<hex>` format; no new XP ring is present.

VFS API source: Apple `xnu-8796.141.3`, local source commit
`1b191cb58250d0705d8a51287127505aa4bc0789`, APSL-2.0,
`bsd/sys/vnode.h`, `bsd/sys/vnode_if.h`, `bsd/sys/uio_internal.h` and
`bsd/vfs/vfs_subr.c`. The local board scaffold is UniXNU-nuwa base
`535fed8620fd7e9d395ed16d51bd70a3492a4c8a` (BSD-2-Clause-Patent).

## Host checks and review boundary

Run in WSL root from this worktree, using the existing pinned r35l source and
recipe from `../worktree-ufs-owner-api-20261126/out/nuwa-r35l-regs-full-20261121`:

```sh
p=/home/wh1stl3/.local/bin/python3.11
r=../worktree-ufs-owner-api-20261126/out/nuwa-r35l-regs-full-20261121
t=/mnt/c/Users/Administrator/AppData/Local/Temp/opencode
$p -B tests/test-nuwa-container-owner.py --xnu-syntax-only \
  --write-renderer "$t/nuwa-sgm-xp-renderer.c" \
  --write-ordinary-renderer "$t/nuwa-sgm-xp-renderer-ordinary.c"
$p -B tests/test-nuwa-sgd.py
$p -B scripts/test-nuwa-postevent.py --source-only --build-dir "$r" --r35-dir "$r" \
  --renderer "$t/nuwa-sgm-xp-renderer.c"
$p -B scripts/test-nuwa-postevent.py --source-only --build-dir "$r" --r35-dir "$r" \
  --renderer "$t/nuwa-sgm-xp-renderer-ordinary.c"
$p -B scripts/test-handoff-xr.py
$p -B tests/test-nuwa-sb-threads.py
GIT_DIR=/mnt/d/Code/PortingiOS/nuwa/UniXNU-nuwa/.git/worktrees/worktree-container-owner-20261128 \
GIT_WORK_TREE=/mnt/d/Code/PortingiOS/nuwa/worktree-container-owner-20261128 git diff --check
```

From `/mnt/d/Code/PortingiOS/UniXNU`, check the record and working-tree areas:

```sh
export GIT_DIR=/mnt/d/Code/PortingiOS/nuwa/UniXNU-nuwa/.git/worktrees/worktree-container-owner-20261128
export GIT_WORK_TREE=/mnt/d/Code/PortingiOS/nuwa/worktree-container-owner-20261128
p=/home/wh1stl3/.local/bin/python3.11
$p -B scripts/porting-record.py check --device ../nuwa/worktree-container-owner-20261128 --base origin/main
$p -B -c 'import runpy,tomllib,subprocess; from pathlib import Path; d=Path("../nuwa/worktree-container-owner-20261128"); m=runpy.run_path("scripts/porting-record.py"); old=tomllib.loads(subprocess.check_output(["git","-C",str(d),"show","origin/main:porting.toml"],text=True)); new=tomllib.loads((d/"porting.toml").read_text()); paths=[s[3:] for s in subprocess.check_output(["git","-C",str(d),"status","--porcelain=v1","-uall"],text=True).splitlines()]; assert (d/".cache").is_symlink(); paths=[p for p in paths if p!=".cache"]; m["check_changes"]({a["id"]:a for a in old["area"]},{a["id"]:a for a in new["area"]},paths); print("working-tree area check:",len(paths),"paths")'
```

The excluded existing `.cache` junction is ignored as a directory by Windows
Git but appears as an untracked symlink to WSL Git. It is not source evidence.

`deep_reviewer` must assess lookup/mountpoint lifetime, APFS `VNOP_READDIR`
without open, UIO buffer/dirent bounds and EOF behavior, possible filesystem
side effects, first-attempt publication and the nonblocking snapshot and process-sampling
claim/extended SB walk. Linked ABI, hardware, exact iOS 16 MCM path, actual
panel output and independent verification remain unproven.
