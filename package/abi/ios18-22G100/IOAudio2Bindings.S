// SPDX-License-Identifier: BSD-2-Clause-Patent
// Jump thunks into stock prelinked com.apple.iokit.IOAudio2Family (iOS 18.6.2 22G100).
// Generated from 22G100 kernelcache.decompressed (vtable=0xfffffff007d76890, 197 slots).
// Each target is vm_kernel_slide + unslid kernelcache VM address.
.macro IOA2_THUNK name, lo0, lo16, lo32, lo48
.p2align 2
.globl \name
\name:
    bti c
    adrp x16, _vm_kernel_slide@PAGE
    ldr x16, [x16, _vm_kernel_slide@PAGEOFF]
    movz x17, #\lo0
    movk x17, #\lo16, lsl #16
    movk x17, #\lo32, lsl #32
    movk x17, #\lo48, lsl #48
    add x16, x16, x17
    br x16
.endm

.text
// Constructor / Destructor
// IOAudio2Device::IOAudio2Device(const OSMetaClass *) @ 0xfffffff009b5c5b8
IOA2_THUNK __ZN14IOAudio2DeviceC2EPK11OSMetaClass, 0xc5b8, 0x09b5, 0xfff0, 0xffff
// IOAudio2Device::~IOAudio2Device() (D2) @ 0xfffffff009b5c620
IOA2_THUNK __ZN14IOAudio2DeviceD2Ev, 0xc620, 0x09b5, 0xfff0, 0xffff

// IOService overrides implemented by IOAudio2Device
// free() @ 0xfffffff009b5c810
IOA2_THUNK __ZN14IOAudio2Device4freeEv, 0xc810, 0x09b5, 0xfff0, 0xffff
IOA2_THUNK _native_ioa2_super_free, 0xc810, 0x09b5, 0xfff0, 0xffff
// init(OSDictionary *) @ 0xfffffff009b5c864
IOA2_THUNK __ZN14IOAudio2Device4initEP12OSDictionary, 0xc864, 0x09b5, 0xfff0, 0xffff
// setProperties(OSObject *) @ 0xfffffff009b5ccf8
IOA2_THUNK __ZN14IOAudio2Device13setPropertiesEP8OSObject, 0xccf8, 0x09b5, 0xfff0, 0xffff
// configureReport @ 0xfffffff009b5dc88
IOA2_THUNK __ZN14IOAudio2Device15configureReportEP19IOReportChannelListjPvS2_, 0xdc88, 0x09b5, 0xfff0, 0xffff
// updateReport @ 0xfffffff009b5db3c
IOA2_THUNK __ZN14IOAudio2Device12updateReportEP19IOReportChannelListjPvS2_, 0xdb3c, 0x09b5, 0xfff0, 0xffff
// start(IOService *) @ 0xfffffff009b5c960
IOA2_THUNK __ZN14IOAudio2Device5startEP9IOService, 0xc960, 0x09b5, 0xfff0, 0xffff
IOA2_THUNK _native_ioa2_super_start, 0xc960, 0x09b5, 0xfff0, 0xffff
// stop(IOService *) @ 0xfffffff009b5cc78
IOA2_THUNK __ZN14IOAudio2Device4stopEP9IOService, 0xcc78, 0x09b5, 0xfff0, 0xffff
// newUserClient @ 0xfffffff009b5d1a8
IOA2_THUNK __ZN14IOAudio2Device13newUserClientEP4taskPvjP12OSDictionaryPP12IOUserClient, 0xd1a8, 0x09b5, 0xfff0, 0xffff

// IOAudio2Device virtual methods (vt+0x540 .. vt+0x620)
// 0x540 isIOEngineRunning() const @ 0xfffffff009b5cdf8
IOA2_THUNK __ZNK14IOAudio2Device17isIOEngineRunningEv, 0xcdf8, 0x09b5, 0xfff0, 0xffff
// 0x548 startIOEngine() @ 0xfffffff009b5ce04
IOA2_THUNK __ZN14IOAudio2Device13startIOEngineEv, 0xce04, 0x09b5, 0xfff0, 0xffff
IOA2_THUNK _native_ioa2_super_startIOEngine, 0xce04, 0x09b5, 0xfff0, 0xffff
// 0x550 stopIOEngine() @ 0xfffffff009b5cf30
IOA2_THUNK __ZN14IOAudio2Device12stopIOEngineEv, 0xcf30, 0x09b5, 0xfff0, 0xffff
IOA2_THUNK _native_ioa2_super_stopIOEngine, 0xcf30, 0x09b5, 0xfff0, 0xffff
// 0x558 startIOEngineWithFlags(uint32_t, uint64_t *) @ 0xfffffff009b5d05c
IOA2_THUNK __ZN14IOAudio2Device22startIOEngineWithFlagsEjPy, 0xd05c, 0x09b5, 0xfff0, 0xffff
IOA2_THUNK _native_ioa2_super_startIOEngineWithFlags, 0xd05c, 0x09b5, 0xfff0, 0xffff
// 0x560 stopIOEngineWithFlags(uint32_t, uint64_t *) @ 0xfffffff009b5d0c4
IOA2_THUNK __ZN14IOAudio2Device21stopIOEngineWithFlagsEjPy, 0xd0c4, 0x09b5, 0xfff0, 0xffff
IOA2_THUNK _native_ioa2_super_stopIOEngineWithFlags, 0xd0c4, 0x09b5, 0xfff0, 0xffff
// 0x568 @ 0xfffffff009b5d12c
IOA2_THUNK __ZN14IOAudio2Device12_ioa2Slot568Eyyyyyy, 0xd12c, 0x09b5, 0xfff0, 0xffff
// 0x570 getIOEngineStatus() const @ 0xfffffff009b5d168
IOA2_THUNK __ZNK14IOAudio2Device17getIOEngineStatusEv, 0xd168, 0x09b5, 0xfff0, 0xffff
IOA2_THUNK _native_ioa2_super_getIOEngineStatus, 0xd168, 0x09b5, 0xfff0, 0xffff
// 0x578 @ 0xfffffff009b5d138
IOA2_THUNK __ZN14IOAudio2Device12_ioa2Slot578Ejjj, 0xd138, 0x09b5, 0xfff0, 0xffff
// 0x580 @ 0xfffffff009b5d148
IOA2_THUNK __ZN14IOAudio2Device12_ioa2Slot580Ejj, 0xd148, 0x09b5, 0xfff0, 0xffff
// 0x588 @ 0xfffffff009b5d158
IOA2_THUNK __ZN14IOAudio2Device12_ioa2Slot588Eyyyyyy, 0xd158, 0x09b5, 0xfff0, 0xffff
// 0x590 @ 0xfffffff009b5d494
IOA2_THUNK __ZN14IOAudio2Device12_ioa2Slot590EP24IOAudio2DeviceUserClient, 0xd494, 0x09b5, 0xfff0, 0xffff
// 0x598 registerNotificationPort @ 0xfffffff009b5d550
IOA2_THUNK __ZN14IOAudio2Device24registerNotificationPortEP8ipc_portjj, 0xd550, 0x09b5, 0xfff0, 0xffff
// 0x5a0 sendSingleNotification @ 0xfffffff009b5d580
IOA2_THUNK __ZN14IOAudio2Device22sendSingleNotificationEjjjjyy, 0xd580, 0x09b5, 0xfff0, 0xffff
// 0x5a8 sendMultiNotification @ 0xfffffff009b5d5ec
IOA2_THUNK __ZN14IOAudio2Device21sendMultiNotificationEjPK20IOAudio2Notification, 0xd5ec, 0x09b5, 0xfff0, 0xffff
// 0x5b0 clientMemoryForType @ 0xfffffff009b5d6e0
IOA2_THUNK __ZN14IOAudio2Device19clientMemoryForTypeEjPjPP18IOMemoryDescriptor, 0xd6e0, 0x09b5, 0xfff0, 0xffff
// 0x5b8 setControlValue @ 0xfffffff009b5d868
IOA2_THUNK __ZN14IOAudio2Device15setControlValueEjjPj, 0xd868, 0x09b5, 0xfff0, 0xffff
// 0x5c0 setMultiControlValue @ 0xfffffff009b5d880
IOA2_THUNK __ZN14IOAudio2Device20setMultiControlValueEPjS0_yPy, 0xd880, 0x09b5, 0xfff0, 0xffff
// 0x5c8 moveBlockControlData @ 0xfffffff009b5d890
IOA2_THUNK __ZN14IOAudio2Device20moveBlockControlDataEjjj, 0xd890, 0x09b5, 0xfff0, 0xffff
// 0x5d0 requestConfigChange @ 0xfffffff009b5d8a0
IOA2_THUNK __ZN14IOAudio2Device19requestConfigChangeEjjyy, 0xd8a0, 0x09b5, 0xfff0, 0xffff
// 0x5d8 handleConfigChange @ 0xfffffff009b5d9c8
IOA2_THUNK __ZN14IOAudio2Device18handleConfigChangeEP20IOAudio2Notificationy, 0xd9c8, 0x09b5, 0xfff0, 0xffff
// 0x5e0 @ 0xfffffff009b5dab8
IOA2_THUNK __ZN14IOAudio2Device12_ioa2Slot5e0EPvy, 0xdab8, 0x09b5, 0xfff0, 0xffff
// 0x5e8 requestStreamFormatChange @ 0xfffffff009b5dac8
IOA2_THUNK __ZN14IOAudio2Device25requestStreamFormatChangeEjP14IOAudio2Formaty, 0xdac8, 0x09b5, 0xfff0, 0xffff
// 0x5f0 setStreamActive @ 0xfffffff009b5dad8
IOA2_THUNK __ZN14IOAudio2Device15setStreamActiveEjj, 0xdad8, 0x09b5, 0xfff0, 0xffff
// 0x5f8 exchangeData @ 0xfffffff009b5dae4
IOA2_THUNK __ZN14IOAudio2Device12exchangeDataEjjj, 0xdae4, 0x09b5, 0xfff0, 0xffff
// 0x600 setClientDescription @ 0xfffffff009b5daf4
IOA2_THUNK __ZN14IOAudio2Device20setClientDescriptionEyx, 0xdaf4, 0x09b5, 0xfff0, 0xffff
// 0x608 getIOBufferForStream @ 0xfffffff009b5db00
IOA2_THUNK __ZN14IOAudio2Device20getIOBufferForStreamEjPjPP18IOMemoryDescriptor, 0xdb00, 0x09b5, 0xfff0, 0xffff
// 0x610 getDataExchangeBlock @ 0xfffffff009b5db10
IOA2_THUNK __ZN14IOAudio2Device20getDataExchangeBlockEjPjPP18IOMemoryDescriptor, 0xdb10, 0x09b5, 0xfff0, 0xffff
// 0x618 getBlockControlBuffer @ 0xfffffff009b5db20
IOA2_THUNK __ZN14IOAudio2Device21getBlockControlBufferEjPjPP18IOMemoryDescriptor, 0xdb20, 0x09b5, 0xfff0, 0xffff
// 0x620 performConfigChange @ 0xfffffff009b5db30
IOA2_THUNK __ZN14IOAudio2Device19performConfigChangeEP20IOAudio2Notification, 0xdb30, 0x09b5, 0xfff0, 0xffff
