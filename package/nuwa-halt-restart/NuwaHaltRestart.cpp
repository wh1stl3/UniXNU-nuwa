// Copyright (c) 2026, ArmCpu contributors. All rights reserved.
// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <IOKit/IOService.h>
#include <IOKit/IOPlatformExpert.h>
#include <stdint.h>
#include "NuwaHaltPolicy.h"

static int nuwa_psci_smc(unsigned function)
{
  register uint64_t x0 __asm__("x0") = function;
  register uint64_t x1 __asm__("x1") = 0;
  register uint64_t x2 __asm__("x2") = 0;
  register uint64_t x3 __asm__("x3") = 0;
  __asm__ volatile("smc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3) ::
      "memory", "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12",
      "x13", "x14", "x15", "x16", "x17");
  return static_cast<int32_t>(x0);
}

static int nuwa_halt_restart(unsigned type)
{
  return nuwa_halt_dispatch(type, nuwa_psci_smc);
}

class NuwaHaltRestart : public IOService {
  OSDeclareDefaultStructors(NuwaHaltRestart)
public:
  bool start(IOService *provider) override;
};

OSDefineMetaClassAndStructors(NuwaHaltRestart, IOService)

bool NuwaHaltRestart::start(IOService *provider)
{
  if (!IOService::start(provider)) return false;
  int (*expected)(unsigned) = nullptr;
  if (!__atomic_compare_exchange_n(&PE_halt_restart, &expected, nuwa_halt_restart,
                                   false, __ATOMIC_RELEASE, __ATOMIC_RELAXED))
    return false;
  return true;
}

extern "C" IOService *nuwa_halt_allocate(void);
extern "C" IOService *nuwa_halt_allocate(void)
{
  return new NuwaHaltRestart;
}
