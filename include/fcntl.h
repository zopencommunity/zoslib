///////////////////////////////////////////////////////////////////////////////
// Licensed Materials - Property of IBM
// ZOSLIB
// (C) Copyright IBM Corp. 2021. All Rights Reserved.
// US Government Users Restricted Rights - Use, duplication
// or disclosure restricted by GSA ADP Schedule Contract with IBM Corp.
///////////////////////////////////////////////////////////////////////////////

#ifndef ZOS_FCNTL_H_
#define ZOS_FCNTL_H_

#include "zos-macros.h"
#include <features.h>
#include <sys/types.h>

#if defined(__cplusplus)
extern "C" {
#endif
/**
 * Same as C open but tags new files as ASCII (819)
 */
__Z_EXPORT extern int __open_ascii(const char *filename, int opts, ...);
#if defined(__SUSV4_POSIX)
__Z_EXPORT extern int __openat_ascii(int dirfd, const char *path, int opts, ...);
#endif
__Z_EXPORT extern int __creat_ascii(const char *filename, mode_t mode);
#if defined(__cplusplus)
}
#endif

#if defined(ZOSLIB_OVERRIDE_CLIB)

#undef open
#undef creat
#define open __open_replaced
#define creat __creat_replaced
#if defined(__SUSV4_POSIX)
#undef openat
#define openat __openat_replaced
#endif
#include_next <fcntl.h>
#undef open
#undef creat
#if defined(__SUSV4_POSIX)
#undef openat
#endif

#if defined(__cplusplus)
extern "C" {
#endif

__Z_EXPORT extern int open(const char *filename, int opts, ...) __asm("__open_ascii");
__Z_EXPORT extern int creat(const char *filename, mode_t mode) __asm("__creat_ascii");
#if defined(__SUSV4_POSIX)
__Z_EXPORT extern int openat(int dirfd, const char *path, int opts, ...) __asm("__openat_ascii");
#endif

#if defined(__cplusplus)
}
#endif

#else // #if !(defined(ZOSLIB_OVERRIDE_CLIB)

#include_next <fcntl.h>

#endif

#if defined(ZOSLIB_ENABLE_V2R5_FEATURES)
#ifndef O_CLOEXEC
#define O_CLOEXEC 0x00001000
#endif
#endif

#endif
