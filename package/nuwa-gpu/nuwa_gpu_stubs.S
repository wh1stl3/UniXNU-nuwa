/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Static-link (-Wl,-static) weak/pending stubs for Adreno740 & NativeGOPPresenter
 * during Phase 3 Step 1 (while NativeLegacyDisplay remains --cpu-only and
 * firmware blobs / DCVS / pmap user-mapping hooks are not yet linked). */

.text
.align 2
.globl _native_legacy_gpu_complete
_native_legacy_gpu_complete:
	ret

.align 2
.globl _boot_log_export_put
_boot_log_export_put:
	mov x0, #0
	ret

.align 2
.globl _native_pmap_user_mappings
_native_pmap_user_mappings:
	mov x0, #0
	ret

.globl _native_gpu_dcvs
.set _native_gpu_dcvs, 0
