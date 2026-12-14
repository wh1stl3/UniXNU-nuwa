// SPDX-License-Identifier: MIT
#pragma once

enum : unsigned {
  NuwaPsciSystemOff = 0x84000008u,
  NuwaPsciSystemReset = 0x84000009u,
};

static int nuwa_halt_dispatch(unsigned type, int (*call)(unsigned))
{
  unsigned function;
  if (type == kPERestartCPU) {
#if defined(NUWA_HALT_HOLD) && NUWA_HALT_HOLD
    return -1;
#else
    function = NuwaPsciSystemReset;
#endif
  } else if (type == kPEHaltCPU) function = NuwaPsciSystemOff;
  else return -1;
  int result = call(function);
  return result < 0 ? result : -1;
}
