#include <cassert>
#include <cstdint>

enum { kPEHaltCPU, kPERestartCPU, kPEHangCPU, kPEUPSDelayHaltCPU,
       kPEPanicRestartCPU, kPEPanicSync };
#include "../package/nuwa-halt-restart/NuwaHaltPolicy.h"

static unsigned seen, count;
static int response;
static int mock(unsigned function) { seen = function; ++count; return response; }

int main()
{
  response = -1;
  assert(nuwa_halt_dispatch(kPERestartCPU, mock) == -1);
  assert(seen == NuwaPsciSystemReset && count == 1);
  response = -2;
  assert(nuwa_halt_dispatch(kPEHaltCPU, mock) == -2);
  assert(seen == NuwaPsciSystemOff && count == 2);
  response = 0;
  assert(nuwa_halt_dispatch(kPEHaltCPU, mock) == -1 && count == 3);
  response = 5;
  assert(nuwa_halt_dispatch(kPERestartCPU, mock) == -1 && count == 4);
  for (unsigned type = 2; type < 12; ++type)
    assert(nuwa_halt_dispatch(type, mock) == -1 && count == 4);
}
