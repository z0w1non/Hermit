#ifndef HERMIT_WINDOWS_API_HPP
#define HERMIT_WINDOWS_API_HPP

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef STRICT
#define STRICT
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <tlhelp32.h>
#ifdef IN
#undef IN
#endif
#ifdef OUT
#undef OUT
#endif
#ifdef NEAR
#undef NEAR
#endif
#ifdef FAR
#undef FAR
#endif

#endif
