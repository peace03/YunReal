// Item 195: the one translation unit that compiles the header-only V-HACD 4.1 implementation
// (kmammou/v-hacd, BSD-3-Clause; THIRD_PARTY_LICENSES.md). Third-party code: warnings off.
#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#define ENABLE_VHACD_IMPLEMENTATION 1
#include <VHACD.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif
