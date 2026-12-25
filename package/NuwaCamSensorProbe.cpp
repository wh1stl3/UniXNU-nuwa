// SPDX-License-Identifier: BSD-2-Clause-Patent
// Xiaomi 13 Pro (nuwa, SM8550) Phase 1 camera sensor power-up & TLMM I2C Chip ID probe.
// Architecture adapted from Kerfand-UniXNU-fuxi/package/FuxiCamSensorProbe.cpp
// (BSD-2-Clause-Patent / scyx2611/fuxi-ios MIT).
// ALL sensor pins, CSIPHY indices, and PMIC voltages come strictly from stock nuwa
// OS4.0.2.0.XMBCNXM dtbo.img + vendor_boot_b.img base Kalama DTB via NuwaCamProbeCore.h.
//
// Default-OFF gated: runs ONLY when boot-arg nuwa-cam-probe=1 or camera=1 is set.
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceMemory.h>
#include <kern/thread.h>
#include <kern/clock.h>
#include <pexpert/pexpert.h>
#include <string.h>
#include "AppsSmmuLock.h"
#include "NuwaCamProbeCore.h"

extern "C" {
#include "QcomRpmh.h"

// [0] stage (0 off, 1 running, 2 done, <0 err), [1] ack_mask (bit per cell_index),
// [2] wide id, [3] front id, [4] ultra id, [5] tele id, [6] last err, [7] probed count
volatile int32_t native_cam_probe_stats[8];
char native_cam_probe_text[256] = "CAM off";

void nuwa_cam_status_row(char *buf, size_t cap) {
    if (!buf || !cap) return;
    snprintf(buf, cap, "%s", native_cam_probe_text);
}
}

namespace {
constexpr uint64_t kCmdDbPhys  = 0x81c60000ULL;
constexpr size_t   kCmdDbSize  = 0x20000u;
constexpr uint64_t kRscPhys    = 0x17a20000ULL;
constexpr uint64_t kGccWindow  = 0x00124000ULL; // GCC 0x100000 + 0x24000
constexpr uint32_t kGccCamAhb  = 0x2004u;
constexpr uint32_t kGccCamXo   = 0x2028u;
constexpr uint64_t kTlmmBase   = 0x0f100000ULL;
constexpr uint64_t kCamCcBase  = 0x0ade0000ULL;
constexpr uint32_t kTitanGdscr = 0x14058u;
constexpr uint32_t kGdscClk    = 0x1419cu;

// RPMh regulator modes (SM8550 PMIC, matching FuxiCamSensorProbe.cpp)
constexpr uint32_t kModeHpm     = 7u;
constexpr uint32_t kModeBobAuto = 6u;

struct Region {
    IOMemoryMap *map = nullptr;
    uintptr_t va = 0;
};

bool mapRegion(uint64_t pa, uint64_t bytes, Region &r) {
    IODeviceMemory *d = IODeviceMemory::withRange(pa, bytes);
    r.map = d ? d->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
    if (d) d->release();
    r.va = r.map ? static_cast<uintptr_t>(r.map->getVirtualAddress()) : 0;
    return r.va != 0;
}

void unmapRegion(Region &r) {
    if (r.map) { r.map->release(); r.map = nullptr; }
    r.va = 0;
}

inline uint32_t rd32(uintptr_t b, uint32_t o) {
    uint32_t v = *reinterpret_cast<volatile uint32_t *>(b + o);
    __asm__ volatile("dsb ld" ::: "memory");
    return v;
}

inline void wr32(uintptr_t b, uint32_t o, uint32_t v) {
    __asm__ volatile("dsb st" ::: "memory");
    *reinterpret_cast<volatile uint32_t *>(b + o) = v;
    __asm__ volatile("dsb st" ::: "memory");
}

bool waitBits(uintptr_t b, uint32_t o, uint32_t mask, uint32_t want, unsigned us) {
    for (unsigned i = 0; i <= us; i += 10) {
        if ((rd32(b, o) & mask) == want) return true;
        IODelay(10);
    }
    return false;
}

bool branchOn(uintptr_t base, uint32_t o) {
    const uint32_t v = rd32(base, o);
    if ((v & 2u) ? (v & 1u) : !(v & (1u << 31))) return true;
    wr32(base, o, v | 1u);
    return (rd32(base, o) & 2u) ? true : waitBits(base, o, 1u << 31, 0u, 2000u);
}

// Vote one RPMh regulator rail through TCS 2 under AppsSmmuLock.
// Never call with on=0 on shared rails (enforced by nuwa_cam_rail_is_shared).
int voteCamRail(const uint8_t *cmdDbCopy, const char *name, uint32_t mv, uint32_t mode, int on) {
    if (!cmdDbCopy || !name) return -22;
    if (!on && nuwa_cam_rail_is_shared(name)) return 0; // safety invariant
    if (on && mv == 0u) return -34; // refuse unverified voltage

    QcomRpmhResource res = {};
    if (qcom_cmd_db_find(cmdDbCopy, kCmdDbSize, name, &res) != 0) return -2;

    Region rsc;
    if (!mapRegion(kRscPhys, 0x10000u, rsc)) return -12;
    const QcomRscLayout layout = qcom_rsc_layout(rd32(rsc.va, 0));
    int rc = 0;
    {
        AppsSmmuLock tcsOwner;
        if (!tcsOwner.ready()) {
            rc = -16;
        } else {
            uint32_t addresses[3], values[3];
            unsigned count = 0;
            if (on) {
                addresses[count] = res.address;      values[count++] = mv;
                addresses[count] = res.address + 8u; values[count++] = mode;
                addresses[count] = res.address + 4u; values[count++] = 1u;
            } else {
                addresses[count] = res.address + 4u; values[count++] = 0u;
            }
            QcomRpmhWrite writes[16];
            const unsigned n = qcom_rpmh_active_request(&layout, 2, addresses, values, count, writes, 16);
            for (unsigned i = 0; i < n; ++i) wr32(rsc.va, 0xd00u + writes[i].offset, writes[i].value);
            IOSleep(2);
            const unsigned m = qcom_rpmh_finish(&layout, 2, writes, 16);
            for (unsigned i = 0; i < m; ++i) wr32(rsc.va, 0xd00u + writes[i].offset, writes[i].value);
        }
    }
    unmapRegion(rsc);
    return rc;
}

// TLMM open-drain bit-bang I2C (no CCI clocks needed for sensor identification).
uintptr_t gTlmm = 0;
struct Bus { uint16_t sda, scl; unsigned stuck; };

uint32_t ctlOf(unsigned g) { return rd32(gTlmm, g * 0x1000u); }
uint32_t pinCtl(uint32_t found, unsigned func, unsigned ma, unsigned pull, bool out) {
    const uint32_t egpio = (found & (1u << 11)) ? (1u << 11) | (1u << 12) : 0u;
    return egpio | (out ? 1u << 9 : 0u) | (((ma / 2u - 1u) & 7u) << 6) | ((func & 0xfu) << 2) | (pull & 3u);
}
void pinOut(unsigned g, bool high) {
    wr32(gTlmm, g * 0x1000u + 4u, high ? 2u : 0u);
    wr32(gTlmm, g * 0x1000u, pinCtl(ctlOf(g), 0u, 2u, 0u, true));
}
void line(unsigned g, bool high) {
    wr32(gTlmm, g * 0x1000u, pinCtl(ctlOf(g), 0u, 2u, 3u, !high));
}
bool level(unsigned g) { return (rd32(gTlmm, g * 0x1000u + 4u) & 1u) != 0; }
void half() { IODelay(5); }
bool sclHigh(Bus &b) {
    line(b.scl, true);
    for (unsigned w = 0; !level(b.scl); ++w) {
        if (w > 200u) { b.stuck++; return false; }
        half();
    }
    return true;
}
void i2cStart(Bus &b) { line(b.sda, true); (void)sclHigh(b); half(); line(b.sda, false); half(); line(b.scl, false); half(); }
void i2cStop(Bus &b) { line(b.sda, false); half(); (void)sclHigh(b); half(); line(b.sda, true); half(); }
int i2cBit(Bus &b, int out) {
    line(b.sda, out != 0); half();
    if (!sclHigh(b)) return -1;
    half();
    const int in = level(b.sda) ? 1 : 0;
    line(b.scl, false);
    return in;
}
int writeByte(Bus &b, uint8_t v) {
    for (int i = 7; i >= 0; --i) if (i2cBit(b, (v >> i) & 1) < 0) return -1;
    const int a = i2cBit(b, 1);
    return a < 0 ? -1 : !a;
}
int readByte(Bus &b, bool more) {
    unsigned v = 0;
    for (int i = 0; i < 8; ++i) {
        const int x = i2cBit(b, 1);
        if (x < 0) return -1;
        v = (v << 1) | static_cast<unsigned>(x);
    }
    return i2cBit(b, !more) < 0 ? -1 : static_cast<int>(v);
}
bool i2cIdle(Bus &b) { line(b.sda, true); line(b.scl, true); half(); return level(b.sda) && level(b.scl); }
bool i2cAck(Bus &b, uint8_t a) {
    if (!i2cIdle(b)) return false;
    i2cStart(b);
    const int r = writeByte(b, static_cast<uint8_t>(a << 1));
    i2cStop(b);
    return r == 1;
}
bool read16(Bus &b, uint8_t a, uint16_t reg, uint8_t *in, unsigned n) {
    if (!i2cIdle(b)) return false;
    i2cStart(b);
    bool ok = writeByte(b, static_cast<uint8_t>(a << 1)) == 1 &&
              writeByte(b, static_cast<uint8_t>(reg >> 8)) == 1 &&
              writeByte(b, static_cast<uint8_t>(reg & 0xffu)) == 1;
    if (ok) { i2cStart(b); ok = writeByte(b, static_cast<uint8_t>((a << 1) | 1u)) == 1; }
    for (unsigned i = 0; ok && i < n; ++i) {
        const int v = readByte(b, i + 1u < n);
        if (v < 0) ok = false; else in[i] = static_cast<uint8_t>(v);
    }
    i2cStop(b);
    return ok;
}
bool write16(Bus &b, uint8_t a, uint16_t reg, uint8_t v) {
    if (!i2cIdle(b)) return false;
    i2cStart(b);
    const bool ok = writeByte(b, static_cast<uint8_t>(a << 1)) == 1 &&
                    writeByte(b, static_cast<uint8_t>(reg >> 8)) == 1 &&
                    writeByte(b, static_cast<uint8_t>(reg & 0xffu)) == 1 &&
                    writeByte(b, v) == 1;
    i2cStop(b);
    return ok;
}

uint32_t probeOne(const NuwaCamSensorSpec &s, const uint8_t *cmdDb, uintptr_t gcc, uintptr_t camcc) {
    const uint32_t savedMclk = ctlOf(s.mclk_gpio);
    const uint32_t savedRst  = ctlOf(s.reset_gpio);
    const uint32_t savedSda  = ctlOf(s.sda_gpio);
    const uint32_t savedScl  = ctlOf(s.scl_gpio);
    const uint32_t savedAvdd = s.avdd_gpio ? ctlOf(s.avdd_gpio) : 0u;
    const uint32_t savedAv2  = s.avdd2_gpio ? ctlOf(s.avdd2_gpio) : 0u;
    const uint32_t savedOis  = s.ois_vaf_gpio ? ctlOf(s.ois_vaf_gpio) : 0u;

    pinOut(s.reset_gpio, false);
    IOSleep(1);

    // Vote verified rails one at a time
    bool railsOk = true;
    int rc = 0;
    struct RailReq { const char *name; uint32_t mv; uint32_t mode; };
    const RailReq reqs[] = {
        {s.bob_rail,  s.bob_mv,  kModeBobAuto},
        {s.vio_rail,  s.vio_mv,  kModeHpm},
        {s.vdig_rail, s.vdig_mv, kModeHpm},
        {s.vana_rail, s.vana_mv, kModeHpm},
        {s.vaf_rail,  s.vaf_mv,  kModeHpm},
    };
    for (unsigned i = 0; i < sizeof(reqs) / sizeof(reqs[0]) && railsOk; ++i) {
        if (!reqs[i].name) continue;
        IOLog("[nuwa-cam] %s rail %s %u mV\n", s.name, reqs[i].name, reqs[i].mv);
        IOSleep(25);
        rc = voteCamRail(cmdDb, reqs[i].name, reqs[i].mv, reqs[i].mode, 1);
        if (rc != 0) { railsOk = false; native_cam_probe_stats[6] = rc; }
        IOSleep(2);
    }
    if (railsOk) {
        if (s.avdd_gpio) pinOut(s.avdd_gpio, true);
        if (s.avdd2_gpio) pinOut(s.avdd2_gpio, true);
        if (s.ois_vaf_gpio) pinOut(s.ois_vaf_gpio, true);
        IOSleep(3);
    }

    const bool clk = railsOk && branchOn(gcc, kGccCamAhb) && branchOn(gcc, kGccCamXo) && branchOn(camcc, kGdscClk);
    bool gdsc = false, mclk = false;
    uint32_t gdscFound = 0;
    if (clk) {
        gdscFound = rd32(camcc, kTitanGdscr);
        wr32(camcc, kTitanGdscr, gdscFound & ~1u);
        gdsc = waitBits(camcc, kTitanGdscr + 4u, 1u << 16, 1u << 16, 100000u);
        if (gdsc) wr32(camcc, kTitanGdscr, rd32(camcc, kTitanGdscr) | (1u << 11));
    }
    const uint32_t cfg = gdsc ? rd32(camcc, s.mclk_rcg + 4u) : 0u;
    if (gdsc) {
        wr32(camcc, s.mclk_rcg + 4u, (cfg & ~0x371fu) | 1u); // XO 19.2 MHz / 1
        wr32(camcc, s.mclk_rcg, rd32(camcc, s.mclk_rcg) | 1u);
        mclk = waitBits(camcc, s.mclk_rcg, 1u, 0u, 10000u);
        if (mclk) {
            wr32(camcc, s.mclk_cbcr, rd32(camcc, s.mclk_cbcr) | 1u);
            mclk = waitBits(camcc, s.mclk_cbcr, 1u << 31, 0u, 10000u);
        }
        wr32(gTlmm, s.mclk_gpio * 0x1000u, pinCtl(savedMclk, 1u, s.cell_index == 1u ? 4u : 6u, 0u, false));
        IOSleep(4);
        pinOut(s.reset_gpio, true);
        IOSleep(20);
    }

    Bus b = {s.sda_gpio, s.scl_gpio, 0};
    wr32(gTlmm, s.sda_gpio * 0x1000u + 4u, 0u);
    wr32(gTlmm, s.scl_gpio * 0x1000u + 4u, 0u);
    line(s.sda_gpio, true); line(s.scl_gpio, true); IODelay(50);
    const bool busIdle = mclk && i2cIdle(b);
    bool aonWoken = false;
    bool hit = busIdle && i2cAck(b, s.i2c_slave_7bit);
    if (busIdle && !hit && s.i2c_aon_7bit && i2cAck(b, s.i2c_aon_7bit)) {
        aonWoken = write16(b, s.i2c_aon_7bit, 0x1000u, 0x00u) && write16(b, s.i2c_aon_7bit, 0x1001u, 0x04u);
        IOSleep(5);
        hit = i2cAck(b, s.i2c_slave_7bit);
    }
    uint8_t id[3] = {0, 0, 0};
    const bool idOk = hit && read16(b, s.i2c_slave_7bit, s.id_reg, id, s.id_bytes);
    uint32_t chipId = 0;
    for (unsigned i = 0; i < s.id_bytes; ++i) chipId = (chipId << 8) | id[i];

    char acks[32] = "";
    if (busIdle && !hit) {
        unsigned at = 0;
        for (unsigned a = 0x08u; a <= 0x77u && at + 4 < sizeof(acks); ++a) {
            if ((a < 0x50u || a > 0x5fu) && i2cAck(b, static_cast<uint8_t>(a)))
                at += static_cast<unsigned>(snprintf(acks + at, sizeof(acks) - at, "%s%02x", at ? "," : "", a));
        }
    }
    IOLog("[nuwa-cam] %s(%s) rails=%d clk=%d gdsc=%d mclk=%d idle=%d aon=%d slave=0x%02x ack=%d id=%d(0x%x) stuck=%u acks=[%s]\n",
          s.name, s.sensor_model, railsOk ? 1 : 0, clk ? 1 : 0, gdsc ? 1 : 0, mclk ? 1 : 0,
          busIdle ? 1 : 0, aonWoken ? 1 : 0, s.i2c_slave_7bit, hit ? 1 : 0, idOk ? 1 : 0, chipId, b.stuck, acks);
    {
        const size_t cur = strlen(native_cam_probe_text);
        if (cur + 4 < sizeof(native_cam_probe_text)) {
            snprintf(native_cam_probe_text + cur, sizeof(native_cam_probe_text) - cur,
                     " %c:%d%d%d%d%d/%d=%x[%s]",
                     s.name[0], railsOk ? 1 : 0, clk ? 1 : 0, gdsc ? 1 : 0, mclk ? 1 : 0,
                     busIdle ? 1 : 0, hit ? 1 : 0, chipId, acks);
        }
    }

    // Safe reverse power-down; shared rails are NEVER turned off.
    pinOut(s.reset_gpio, false);
    IOSleep(1);
    if (mclk) wr32(camcc, s.mclk_cbcr, rd32(camcc, s.mclk_cbcr) & ~1u);
    if (gdsc) { wr32(camcc, s.mclk_rcg + 4u, cfg); wr32(camcc, s.mclk_rcg, rd32(camcc, s.mclk_rcg) | 1u); }
    if (gdsc && (gdscFound & 1u)) wr32(camcc, kTitanGdscr, rd32(camcc, kTitanGdscr) | 1u);
    if (s.ois_vaf_gpio) pinOut(s.ois_vaf_gpio, false);
    if (s.avdd2_gpio) pinOut(s.avdd2_gpio, false);
    if (s.avdd_gpio) pinOut(s.avdd_gpio, false);
    for (int i = 4; i >= 0; --i) {
        if (reqs[i].name && !nuwa_cam_rail_is_shared(reqs[i].name)) {
            (void)voteCamRail(cmdDb, reqs[i].name, 0u, 0u, 0);
            IOSleep(2);
        }
    }
    wr32(gTlmm, s.mclk_gpio * 0x1000u, savedMclk);
    wr32(gTlmm, s.reset_gpio * 0x1000u, savedRst);
    wr32(gTlmm, s.sda_gpio * 0x1000u, savedSda);
    wr32(gTlmm, s.scl_gpio * 0x1000u, savedScl);
    if (s.avdd_gpio) wr32(gTlmm, s.avdd_gpio * 0x1000u, savedAvdd);
    if (s.avdd2_gpio) wr32(gTlmm, s.avdd2_gpio * 0x1000u, savedAv2);
    if (s.ois_vaf_gpio) wr32(gTlmm, s.ois_vaf_gpio * 0x1000u, savedOis);

    if (hit) native_cam_probe_stats[1] |= (1 << s.cell_index);
    return idOk ? chipId : 0u;
}

void probeThread(void *, wait_result_t) {
    IOSleep(25000); // wait until boot, audio, Wi-Fi settle
    native_cam_probe_stats[0] = 1;
    snprintf(native_cam_probe_text, sizeof(native_cam_probe_text), "CAM st=1 probing");

    uint8_t *cmdDb = static_cast<uint8_t *>(IOMallocData(kCmdDbSize));
    Region dbWin, gcc, tlmm, camcc;
    if (!cmdDb || !mapRegion(kCmdDbPhys, kCmdDbSize, dbWin) ||
        !mapRegion(kGccWindow, 0x4000u, gcc) || !mapRegion(kTlmmBase, 0x100000u, tlmm) ||
        !mapRegion(kCamCcBase, 0x20000u, camcc)) {
        native_cam_probe_stats[0] = -1;
        snprintf(native_cam_probe_text, sizeof(native_cam_probe_text), "CAM st=-1 map_fail");
    } else {
        for (size_t i = 0; i < kCmdDbSize; i += 4u) {
            const uint32_t w = rd32(dbWin.va, static_cast<uint32_t>(i));
            memcpy(cmdDb + i, &w, 4u);
        }
        unmapRegion(dbWin);
        gTlmm = tlmm.va;

        // Safe order: Front OV32C first (pure PMIC), then Wide IMX989, Ultra S5KJN1, Tele S5KJN1.
        native_cam_probe_text[0] = '\0';
        snprintf(native_cam_probe_text, sizeof(native_cam_probe_text), "CAM st=1");
        const unsigned order[4] = {1u, 0u, 2u, 3u};
        uint32_t ids[4] = {0, 0, 0, 0};
        for (unsigned i = 0; i < 4u; ++i) {
            const unsigned idx = order[i];
            if (nuwa_cam_probe_allowed(1, &kNuwaCamSensors[idx])) {
                ids[idx] = probeOne(kNuwaCamSensors[idx], cmdDb, gcc.va, camcc.va);
                native_cam_probe_stats[7] = native_cam_probe_stats[7] + 1;
            }
        }
        native_cam_probe_stats[2] = static_cast<int32_t>(ids[0]);
        native_cam_probe_stats[3] = static_cast<int32_t>(ids[1]);
        native_cam_probe_stats[4] = static_cast<int32_t>(ids[2]);
        native_cam_probe_stats[5] = static_cast<int32_t>(ids[3]);
        native_cam_probe_stats[0] = 2;
        if (native_cam_probe_text[7] == '1') native_cam_probe_text[7] = '2';
    }
    unmapRegion(camcc); unmapRegion(tlmm); unmapRegion(gcc); unmapRegion(dbWin);
    if (cmdDb) IOFreeData(cmdDb, kCmdDbSize);
    thread_terminate(current_thread());
}
} // namespace

extern "C" void nuwa_cam_sensor_probe(void) {
    unsigned enable = 0, cam = 0;
    PE_parse_boot_argn("nuwa-cam-probe", &enable, sizeof(enable));
    PE_parse_boot_argn("camera", &cam, sizeof(cam));
    if (enable != 1u && cam != 1u) return;
    thread_t th = nullptr;
    if (kernel_thread_start(probeThread, nullptr, &th) == KERN_SUCCESS) thread_deallocate(th);
}

// Phase 3 live DMA hooks (implemented next using SM8550 CSIPHY/CSID-Lite780/VFE-Lite0).
extern "C" class IOBufferMemoryDescriptor *nuwa_cam_get_dma_buf(void) { return nullptr; }
extern "C" int nuwa_cam_stream_start(uint32_t, uint32_t, uint32_t *, uint32_t *, uint32_t *) { return -1; }
extern "C" int nuwa_cam_stream_stop(void) { return 0; }
