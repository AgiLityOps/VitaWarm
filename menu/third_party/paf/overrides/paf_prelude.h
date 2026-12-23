/*
This file is part of vitaQmBTLite.

Forced include (C++ only) for everything that touches the pinned ScePaf-RE headers.

Those headers were written against the official SDK's precompiled headers and rely on
`va_list` (paf/std/wchar.h) and `std::numeric_limits` (paf/std/vector) already being declared.
VitaSDK does not preconfigure that, so we inject both up front.
*/

#ifndef PAF_PRELUDE_H
#define PAF_PRELUDE_H

#ifdef __cplusplus

#include <cstdarg>
#include <limits>

#endif  // __cplusplus

#endif  // PAF_PRELUDE_H
