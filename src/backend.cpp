#include "backend.h"
#include "gfn.h"
#include "luna.h"

namespace {
// Keep the build on the proven GFN path until Luna's authentication,
// provisioning and signalling contract is documented and implemented.
const BackendKind ACTIVE_BACKEND = BACKEND_LUNA;
}

const char* BackendName(BackendKind backend) {
	return backend == BACKEND_LUNA ? "Amazon Luna" : "GeForce NOW";
}

void BackendRun() {
	if (ACTIVE_BACKEND == BACKEND_LUNA)
		LunaRun();
	else
		GfnRun();
}
