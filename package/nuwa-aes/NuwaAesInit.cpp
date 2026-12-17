// SPDX-License-Identifier: BSD-2-Clause-Patent
// Late-register and start NativeAES (IOAESAccelerator) after IOCryptoAcceleratorFamily
// and corecrypto are loaded, unblocking AppleImage4::start() -> waitForService("IOAESAccelerator")
// so IOKitWaitQuiet / InterfaceNamer / wifid complete cleanly on 20H392.
#include <IOKit/IOLib.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOService.h>
#include <libkern/c++/OSMetaClass.h>
#include <libkern/crypto/aes.h>
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wextern-c-compat"
#include <libkern/crypto/crypto_internal.h>
#pragma clang diagnostic pop
#include <corecrypto/ccmode.h>
#include <mach/kmod.h>
#include <kern/thread.h>
#include <libkern/libkern.h>

extern "C" {
extern kmod_info_t g_kernel_kmod_info;
kern_return_t OSKextLoadKextWithIdentifier(const char *);
void nuwa_native_aes_static_init(void) __asm__("__GLOBAL__sub_I_NuwaNativeAES.cpp");
volatile int32_t nuwa_aes_init_rc = 0;
volatile uint32_t nuwa_aes_step = 0;
extern volatile uint32_t native_aes_kat_status;
extern volatile uint32_t native_aes_registered;
extern volatile uint32_t native_aes_interface_status;
extern volatile uint32_t native_aes_completed;
}

extern "C" void nuwa_aes_probe_row(char *buf, size_t cap) {
	const auto *cf = g_crypto_funcs;
	const auto *enc = cf ? cf->ccaes_cbc_encrypt : nullptr;
	const auto *dec = cf ? cf->ccaes_cbc_decrypt : nullptr;
	const OSSymbol *sym = OSSymbol::withCStringNoCopy("IOAESAccelerator");
	const OSMetaClass *mc = sym ? OSMetaClass::getMetaClassWithName(sym) : nullptr;
	if (sym) sym->release();
	snprintf(buf, cap,
	         "AES_PROBE cf=%p enc=%p(sz=%lu) dec=%p(sz=%lu) ctx=%lu ioaes_mc=%p step=%u rc=%d\r\n",
	         cf, enc, static_cast<unsigned long>(enc ? enc->size : 0),
	         dec, static_cast<unsigned long>(dec ? dec->size : 0),
	         static_cast<unsigned long>(sizeof(aes_encrypt_ctx)),
	         mc, __atomic_load_n(&nuwa_aes_step, __ATOMIC_RELAXED),
	         __atomic_load_n(&nuwa_aes_init_rc, __ATOMIC_RELAXED));
}

static void nuwa_aes_worker(void *, wait_result_t) {
	__atomic_store_n(&nuwa_aes_step, 1u, __ATOMIC_RELEASE);
	if (OSKextLoadKextWithIdentifier("com.apple.kec.corecrypto") != KERN_SUCCESS) {
		__atomic_store_n(&nuwa_aes_init_rc, -1, __ATOMIC_RELEASE);
		IOLog("NuwaAES: corecrypto kext load failed\n");
		return;
	}
	__atomic_store_n(&nuwa_aes_step, 2u, __ATOMIC_RELEASE);
	if (OSKextLoadKextWithIdentifier("com.apple.iokit.IOCryptoAcceleratorFamily") != KERN_SUCCESS) {
		__atomic_store_n(&nuwa_aes_init_rc, -2, __ATOMIC_RELEASE);
		IOLog("NuwaAES: IOCryptoAcceleratorFamily kext load failed\n");
		return;
	}

	__atomic_store_n(&nuwa_aes_step, 3u, __ATOMIC_RELEASE);
	void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
	if (!handle) {
		__atomic_store_n(&nuwa_aes_init_rc, -3, __ATOMIC_RELEASE);
		IOLog("NuwaAES: preModLoad failed\n");
		return;
	}
	__atomic_store_n(&nuwa_aes_step, 4u, __ATOMIC_RELEASE);
	nuwa_native_aes_static_init();
	OSReturn regRc = OSMetaClass::postModLoad(handle);
	if (regRc != kOSReturnSuccess) {
		__atomic_store_n(&nuwa_aes_init_rc, -4, __ATOMIC_RELEASE);
		IOLog("NuwaAES: postModLoad failed rc=0x%x\n", static_cast<unsigned>(regRc));
		return;
	}

	IOService *plat = IOService::getPlatform();
	if (!plat) {
		__atomic_store_n(&nuwa_aes_init_rc, -5, __ATOMIC_RELEASE);
		IOLog("NuwaAES: no platform expert\n");
		return;
	}

	__atomic_store_n(&nuwa_aes_step, 5u, __ATOMIC_RELEASE);
	IOService *aes = OSDynamicCast(IOService, OSMetaClass::allocClassWithName("NativeAES"));
	if (!aes) {
		__atomic_store_n(&nuwa_aes_init_rc, -6, __ATOMIC_RELEASE);
		IOLog("NuwaAES: allocClassWithName failed\n");
		return;
	}
	if (!aes->init()) {
		aes->release();
		__atomic_store_n(&nuwa_aes_init_rc, -7, __ATOMIC_RELEASE);
		IOLog("NuwaAES: init failed\n");
		return;
	}
	if (!aes->attach(plat)) {
		aes->release();
		__atomic_store_n(&nuwa_aes_init_rc, -8, __ATOMIC_RELEASE);
		IOLog("NuwaAES: attach(platform) failed\n");
		return;
	}
	__atomic_store_n(&nuwa_aes_step, 6u, __ATOMIC_RELEASE);
	if (!aes->start(plat)) {
		aes->detach(plat);
		aes->release();
		__atomic_store_n(&nuwa_aes_init_rc, -9, __ATOMIC_RELEASE);
		IOLog("NuwaAES: start failed (kat=%u iface=%u)\n",
		      native_aes_kat_status, native_aes_interface_status);
		return;
	}
	aes->release();
	__atomic_store_n(&nuwa_aes_step, 7u, __ATOMIC_RELEASE);
	__atomic_store_n(&nuwa_aes_init_rc, 1, __ATOMIC_RELEASE);
	IOLog("NuwaAES: IOAESAccelerator registered (kat=%u reg=%u iface=%u)\n",
	      native_aes_kat_status, native_aes_registered, native_aes_interface_status);
}

extern "C" void nuwa_aes_install(void) {
	static bool done = false;
	if (done) {
		return;
	}
	done = true;
	thread_t th = THREAD_NULL;
	if (kernel_thread_start(nuwa_aes_worker, nullptr, &th) == KERN_SUCCESS && th != THREAD_NULL) {
		thread_deallocate(th);
	}
}
