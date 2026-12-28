#pragma once
// Empty shim for host PC unit tests (satisfies src/platform.h <winsockx.h>).
typedef unsigned int SOCKET;
struct IN_ADDR {
	unsigned long s_addr;
};
