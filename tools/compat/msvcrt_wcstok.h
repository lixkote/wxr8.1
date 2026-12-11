/* msvcrt_wcstok.h - build.sh only: distro MinGW-w64 declares the 2-argument msvcrt wcstok; the sources use the
   3-argument (UCRT/C95) form. Pulled in with -include before any source: maps it to msvcrt's wcstok_s (same signature). */
#include <string.h>
#include <wchar.h>
#define wcstok(s, d, c) wcstok_s(s, d, c)
/* Win8 HRESULT that winlibs' headers define and the distro's do not */
#ifndef E_BOUNDS
#define E_BOUNDS ((HRESULT)0x8000000BL)
#endif
