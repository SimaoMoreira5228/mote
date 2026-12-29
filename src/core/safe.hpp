#pragma once

#ifndef __SAFE_CXX__
#ifndef __unsafe
#define __unsafe
#endif
#endif

#if defined(__clang__)
#define MOTE_LIFETIMEBOUND [[clang::lifetimebound]]
#else
#define MOTE_LIFETIMEBOUND
#endif

#if defined(__GNUC__) && !defined(__clang__)
#ifndef _Nullable
#define _Nullable
#endif
#endif
