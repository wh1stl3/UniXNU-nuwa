// SPDX-License-Identifier: BSD-2-Clause-Patent
// Publishes the native IOKit "AppleH13CamIn" service matched by iOS 18.6.2 (22G100 / D64AP)
// CMCapture.framework ProbeCameraDriverService table entry 1:
//   "AppleH13CamIn" -> "/System/Library/MediaCapture/H13ISP.mediacapture" -> "H13ISPCaptureDeviceCreate".
// UserClient adapted from Kerfand-UniXNU-fuxi/package/FuxiCameraService.cpp (BSD-2-Clause-Patent).
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOLib.h>

extern "C" {
// [0] state (1 published; negative on failure), [1] postModLoad status, [2..3] reserved
volatile int32_t native_camera_service[4];
extern char native_cam_probe_text[256];
extern int proc_selfname(char *buf, int size);
IOBufferMemoryDescriptor *nuwa_cam_get_dma_buf(void) __attribute__((weak_import));
int nuwa_cam_stream_start(uint32_t sensorId, uint32_t modeId,
                          uint32_t *outW, uint32_t *outH, uint32_t *outStride) __attribute__((weak_import));
int nuwa_cam_stream_stop(void) __attribute__((weak_import));
}

static uint32_t gUcOpens = 0;
static uint32_t gUcEmCalls = 0;
static char gUcWho[17] = "-";
static uint32_t gUcLastType = 0;
static uint32_t gHalBits = 0;
static uint32_t gHalLast = 0;
static char gHalWho[17] = "-";

static void nuwa_cam_update_diag_text(void) {
    if (strncmp(native_cam_probe_text, "CAM live", 8) == 0) return;
    snprintf(native_cam_probe_text, 256, "CAM uc=%u(%s,t=%x) em=%u hb=%x l=%x(%s)",
             gUcOpens, gUcWho, gUcLastType, gUcEmCalls, gHalBits, gHalLast, gHalWho);
}

class NuwaCameraUserClient : public IOUserClient {
    OSDeclareDefaultStructors(NuwaCameraUserClient)
private:
    bool mOwnsStream = false;
public:
    bool initWithTask(task_t task, void *security, UInt32 type, OSDictionary *properties) override {
        char who[17] = {};
        proc_selfname(who, sizeof(who));
        if ((type & 0xFF000000u) == 0x4E000000u) {
            uint32_t code = type & 0xFFFFu;
            if (code < 32u) gHalBits |= (1u << code);
            gHalLast = code;
            strlcpy(gHalWho, who, sizeof(gHalWho));
            nuwa_cam_update_diag_text();
            return false;
        }
        strlcpy(gUcWho, who, sizeof(gUcWho));
        gUcLastType = type;
        return IOUserClient::initWithTask(task, security, type, properties);
    }
    bool start(IOService *provider) override {
        if (!IOUserClient::start(provider)) return false;
        gUcOpens++;
        if (gUcOpens <= 3u) IOLog("[nuwa-camera] NuwaCameraUserClient opened #%u by %s type=0x%x\n", gUcOpens, gUcWho, gUcLastType);
        nuwa_cam_update_diag_text();
        return true;
    }
    IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *args,
                            IOExternalMethodDispatch *, OSObject *, void *) override {
        gUcEmCalls++;
        if (selector == 0) {
            if (!nuwa_cam_stream_start) return kIOReturnNotReady;
            uint32_t sensorId = (args && args->scalarInputCount >= 1) ? (uint32_t)args->scalarInput[0] : 1u;
            uint32_t modeId = (args && args->scalarInputCount >= 2) ? (uint32_t)args->scalarInput[1] : 0u;
            uint32_t w = 0, h = 0, stride = 0;
            int rc = nuwa_cam_stream_start(sensorId, modeId, &w, &h, &stride);
            IOLog("[nuwa-camera] stream_start(s=%u m=%u) -> %d\n", sensorId, modeId, rc);
            if (rc != 0) {
                snprintf(native_cam_probe_text, 256, "CAM uc=%u em=%u s=%u rc=%d", gUcOpens, gUcEmCalls, sensorId, rc);
                return kIOReturnError;
            }
            mOwnsStream = true;
            if (args && args->scalarOutput && args->scalarOutputCount >= 3) {
                args->scalarOutput[0] = w;
                args->scalarOutput[1] = h;
                args->scalarOutput[2] = stride;
                args->scalarOutputCount = 3;
            }
            return kIOReturnSuccess;
        }
        if (selector == 1) {
            if (mOwnsStream && nuwa_cam_stream_stop) nuwa_cam_stream_stop();
            mOwnsStream = false;
            return kIOReturnSuccess;
        }
        if (selector == 99) {
            uint64_t code = (args && args->scalarInputCount >= 1) ? args->scalarInput[0] : 0;
            uint64_t arg = (args && args->scalarInputCount >= 2) ? args->scalarInput[1] : 0;
            IOLog("[nuwa-camera] hal_trace code=%llu arg=0x%llx\n",
                  (unsigned long long)code, (unsigned long long)arg);
            gHalLast = (uint32_t)(code & 0xFFFFu);
            nuwa_cam_update_diag_text();
            return kIOReturnSuccess;
        }
        return kIOReturnBadArgument;
    }
    IOReturn clientMemoryForType(UInt32 type, IOOptionBits *options, IOMemoryDescriptor **memory) override {
        if (type != 0 || !memory || !nuwa_cam_get_dma_buf) return kIOReturnNotReady;
        IOBufferMemoryDescriptor *buf = nuwa_cam_get_dma_buf();
        if (!buf) return kIOReturnNotReady;
        buf->retain();
        *memory = buf;
        if (options) *options = kIOMapInhibitCache;
        return kIOReturnSuccess;
    }
    IOReturn clientClose(void) override {
        if (mOwnsStream && nuwa_cam_stream_stop) nuwa_cam_stream_stop();
        mOwnsStream = false;
        terminate();
        return kIOReturnSuccess;
    }
};
OSDefineMetaClassAndStructors(NuwaCameraUserClient, IOUserClient)

class AppleH16CamIn : public IOService {
    OSDeclareDefaultStructors(AppleH16CamIn)
public:
    bool startCamera() {
        setProperty("NativeSandboxGrantProcess", "*");
        setProperty("IOUserClientClass", "NuwaCameraUserClient");
        setProperty("NuwaCameraPhase", "2-live-ready");
        if (IORegistryEntry *armIo = IORegistryEntry::fromPath("/arm-io", gIODTPlane)) {
            const uint32_t one = 1;
            setProperty("camera-front", (void *)&one, sizeof(one));
            setProperty("camera-rear", (void *)&one, sizeof(one));
            setProperty("device_type", (void *)"isp", 4);
            setName("isp", gIODTPlane);
            attachToParent(armIo, gIODTPlane);
            armIo->release();
        }
        registerService();
        return true;
    }
};
OSDefineMetaClassAndStructors(AppleH16CamIn, IOService)

extern "C" void nuwa_camera_service_static_init(void) __asm__("__GLOBAL__sub_I_NuwaCameraService.cpp");
extern "C" void nuwa_camera_service_init_and_start(void) {
    nuwa_camera_service_static_init();
}

extern "C" void nuwa_camera_service_start(void) {
    AppleH16CamIn *cam = OSTypeAlloc(AppleH16CamIn);
    if (!cam || !cam->init() || !cam->attach(IOService::getPlatform())) {
        if (cam) cam->release();
        native_camera_service[0] = -1;
        IOLog("[nuwa-camera] AppleH16CamIn attach failed\n");
        return;
    }
    if (!cam->start(IOService::getPlatform()) || !cam->startCamera()) {
        native_camera_service[0] = -2;
        cam->detach(IOService::getPlatform());
        cam->release();
        IOLog("[nuwa-camera] AppleH16CamIn start failed\n");
        return;
    }
    native_camera_service[0] = 1;
    cam->release();
    IOLog("[nuwa-camera] AppleH16CamIn service published\n");
}
