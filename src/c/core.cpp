#include "internal.h"

extern "C" {

int pxs_api_version(void) { return PXS_C_API_VERSION; }
const char *pxs_version(void) { return PXS_CORE_VERSION_STRING; }
void pxs_free(void *p) { std::free(p); }

} // extern "C"
