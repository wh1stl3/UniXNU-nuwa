/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Static-link (-Wl,-static) weak/pending stubs for Adreno740 & NativeGOPPresenter
 * during Phase 3 Step 1 (while NativeLegacyDisplay remains --cpu-only and
 * firmware blobs / DCVS / pmap user-mapping hooks are not yet linked). */

.text
#if !defined(NUWA_USB_DEBUG) || !NUWA_USB_DEBUG
.align 2
.globl _boot_log_export_put
_boot_log_export_put:
	mov x0, #0
	ret

.globl _nuwa_usb_debug_install
.set _nuwa_usb_debug_install, 0
#endif

.align 2
.globl _native_pmap_user_mappings
_native_pmap_user_mappings:
	mov x0, #0
	ret
