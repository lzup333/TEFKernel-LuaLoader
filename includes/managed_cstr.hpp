#pragma once

#include <cstdlib>

#if defined(_WIN32)
#include <windows.h>
#endif

namespace lualoader {

// Desktop patchlib uses Marshal.AllocHGlobal for UTF-8 strings.
inline void free_managed_cstr(char *p) {
#if defined(_WIN32)
    if (p)
        LocalFree(static_cast<HLOCAL>(p));
#else
    std::free(p);
#endif
}

} // namespace lualoader
