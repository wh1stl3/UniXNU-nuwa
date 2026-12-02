// SPDX-License-Identifier: MIT
#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>

extern "C" void nuwa_halt_ctor(void) __asm__("__GLOBAL__sub_I_NuwaHaltRestart.cpp");
extern "C" IOService *nuwa_halt_allocate(void);

extern "C" void nuwa_halt_install(IOService *parent);
extern "C" void nuwa_halt_install(IOService *parent)
{
  void *handle = OSMetaClass::preModLoad("__kernel__");
  if (!handle) return;
  nuwa_halt_ctor();
  if (OSMetaClass::postModLoad(handle) != kOSReturnSuccess) return;
  IOService *service = nuwa_halt_allocate();
  if (!service) return;
  if (!service->init()) { service->release(); return; }
  if (!service->attach(parent)) { service->release(); return; }
  if (!service->start(parent)) { service->detach(parent); service->release(); return; }
  service->registerService(kIOServiceSynchronous);
}
