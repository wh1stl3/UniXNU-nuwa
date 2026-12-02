// SPDX-License-Identifier: MIT
#pragma once

enum : unsigned {
  NuwaPsciSystemOff = 0x84000008u,
  NuwaPsciSystemReset = 0x84000009u,
};

static int nuwa_halt_dispatch(unsigned type, int (*call)(unsigned))
{
  unsigned function;
  if (type == kPERestartCPU) function = NuwaPsciSystemReset;
  else if (type == kPEHaltCPU) function = NuwaPsciSystemOff;
  else return -1;
  int result = call(function);
  return result < 0 ? result : -1;
}
