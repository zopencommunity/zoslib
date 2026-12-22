///////////////////////////////////////////////////////////////////////////////
// Licensed Materials - Property of IBM
// ZOSLIB
// (C) Copyright IBM Corp. 2021. All Rights Reserved.
// US Government Users Restricted Rights - Use, duplication
// or disclosure restricted by GSA ADP Schedule Contract with IBM Corp.
///////////////////////////////////////////////////////////////////////////////

#ifndef ZOS_STDIO_H_
#define ZOS_STDIO_H_

#include "zos-macros.h"
#include <features.h>
#include <sys/types.h>

typedef struct __ffile FILE;

#if defined(__cplusplus)
extern "C" {
#endif
/**
 * Same as C open but tags new files as ASCII (819)
 */
__Z_EXPORT extern FILE *__fopen_ascii(const char *filename, const char *mode);
#if defined(__SUSV4_POSIX)
__Z_EXPORT extern int __renameat_ascii(int olddirfd, const char *oldpath,
                                       int newdirfd, const char *newpath);
#endif

#if defined(__cplusplus)
}
#endif

#if defined(ZOSLIB_OVERRIDE_CLIB)

#undef fopen
#define fopen __fopen_replaced
#if defined(__SUSV4_POSIX)
#undef renameat
#define renameat __renameat_replaced
#endif
#include_next <stdio.h>
#undef fopen
#if defined(__SUSV4_POSIX)
#undef renameat
#endif

#if defined(__cplusplus)
extern "C" {
#endif

__Z_EXPORT extern FILE *fopen(const char *filename, const char *mode) __asm("__fopen_ascii");
#if defined(__SUSV4_POSIX)
__Z_EXPORT extern int renameat(int olddirfd, const char *oldpath,
                              int newdirfd, const char *newpath)
    __asm("__renameat_ascii");
#endif
#if !defined(__SUSV4_POSIX)
__Z_EXPORT ssize_t getline(char **lineptr, size_t *n, FILE *stream);
__Z_EXPORT int dprintf(int fd, const char *, ...);
#endif
/* The z/OS headers provide getline() and dprintf() for __SUSV4_POSIX,
 * but not getdelim(), so zoslib always supplies getdelim(). */
__Z_EXPORT ssize_t getdelim(char **lineptr, size_t *n, int delimiter, FILE *stream);
#if !defined(__XPLAT)
__Z_EXPORT int vasprintf(char **strp, const char *fmt, va_list ap);
__Z_EXPORT int asprintf(char **strp, const char *fmt, ...);
#endif

#if defined(__cplusplus)
}
#endif

#else // #if !(defined(ZOSLIB_OVERRIDE_CLIB)

#include_next <stdio.h>

#endif

#endif
