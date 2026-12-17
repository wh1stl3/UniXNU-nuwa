/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Reused from pubglite55-UniXNU-nuwa/package/AppsSmmuLock.h (BSD-2-Clause-Patent).
 * Serializes concurrent apps-smmu (0x15000000) SMR/S2CR/CB programming across
 * USB, ADSP, Wi-Fi, and UFS drivers via Sm8550Platform Sm8550Gcc.c. */
#ifndef NUWA_APPS_SMMU_LOCK_H
#define NUWA_APPS_SMMU_LOCK_H

extern "C" bool sm8550_apps_smmu_lock(void) __attribute__((weak_import));
extern "C" void sm8550_apps_smmu_unlock(void) __attribute__((weak_import));

class AppsSmmuLock {
	bool held;
public:
	AppsSmmuLock()
	    : held(&sm8550_apps_smmu_lock != nullptr &&
	           &sm8550_apps_smmu_unlock != nullptr &&
	           sm8550_apps_smmu_lock()) {}
	~AppsSmmuLock() {
		if (held) sm8550_apps_smmu_unlock();
	}
	bool ready() const { return held || (&sm8550_apps_smmu_lock == nullptr); }
	void transfer() { held = false; }
	AppsSmmuLock(const AppsSmmuLock &) = delete;
	AppsSmmuLock &operator=(const AppsSmmuLock &) = delete;
};

#endif
