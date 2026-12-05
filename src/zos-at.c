///////////////////////////////////////////////////////////////////////////////
// ZOSLIB
// (C) Copyright IBM Corp. 2026. All Rights Reserved.
// US Government Users Restricted Rights - Use, duplication
// or disclosure restricted by GSA ADP Schedule Contract with IBM Corp.
///////////////////////////////////////////////////////////////////////////////

// Non-at2 *at() overrides, enabled only for V2R5 + POSIX.1-2008 builds.
//
// LE's renameat()/linkat() hold a reference on the source directory fd when
// both sides are real dirfds, so close() on that fd later fails with EAGAIN.
// LE's openat() also mis-reports O_CREAT on TFS (/tmp): it creates the file
// but returns -1/ENOENT.
//
// There is no *at() support before V2R5, and these overrides are only emitted
// when POSIX.1-2008 (__SUSV4_POSIX) is available.  openat2()/renameat2() are
// intentionally not overridden.

#if defined(__TARGET_LIB__) && __TARGET_LIB__ >= 0x42050000
/* This translation unit must be built with POSIX.1-2008 so the native
 * renameat()/linkat() declarations are available, regardless of the flags
 * used to build the rest of zoslib. */
#undef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#ifndef _XPLATFORM_SOURCE
#define _XPLATFORM_SOURCE 1
#endif
#endif

#define _AE_BIMODAL 1
#define _OPEN_SYS 1
#define _XOPEN_SOURCE 600
#define _OPEN_SYS_FILE_EXT 1

#include "zos-char-util.h"
#include "zos-io.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <termios.h>
#include <unistd.h>

#if defined(__SUSV4_POSIX)

#ifndef PATH_MAX
#define PATH_MAX 1024
#endif

// Get the pathname of the directory open on FD.  w_ioctl returns an EBCDIC
// pathname; __e2a_s converts it to ASCII in place.
static int __at_getfdpath(int fd, char *out, size_t outlen) {
  char buf[PATH_MAX];

  if (outlen == 0) {
    errno = EINVAL;
    return -1;
  }

  memset(buf, 0, sizeof(buf));
  if (w_ioctl(fd, _IOCC_GPN, sizeof(buf), buf) < 0)
    return -1;

  __e2a_s(buf);

  size_t len = strlen(buf);
  if (len + 1 > outlen) {
    errno = ENAMETOOLONG;
    return -1;
  }

  memcpy(out, buf, len + 1);
  return 0;
}

// Whether /proc/self/fd is usable.  On V3.1+ the kernel resolves
// /proc/self/fd/N/... through the open directory, preserving its identity.
static int __at_proc_state = -1;
static pthread_once_t __at_proc_once = PTHREAD_ONCE_INIT;

static void __at_proc_init(void) {
  int fd = open("/proc/self/fd", O_RDONLY);
  if (fd >= 0) {
    close(fd);
    __at_proc_state = 1;
  } else {
    __at_proc_state = 0;
  }
}

static int __at_proc_available(void) {
  pthread_once(&__at_proc_once, __at_proc_init);
  return __at_proc_state;
}

// Build a pathname for PATH relative to the directory open on FD.  Returns
// allocated memory that the caller must free().
static char *__at_path(int fd, const char *path) {
  if (path == NULL || path[0] == '\0') {
    errno = ENOENT;
    return NULL;
  }

  if (fd == AT_FDCWD || path[0] == '/')
    return strdup(path);

  if (__at_proc_available()) {
    struct stat st;
    if (fstat(fd, &st) < 0)
      return NULL;
    if (!S_ISDIR(st.st_mode)) {
      errno = ENOTDIR;
      return NULL;
    }

    char proc[PATH_MAX];
    int n = snprintf(proc, sizeof(proc), "/proc/self/fd/%d/%s", fd, path);
    if (n > 0 && (size_t)n < sizeof(proc))
      return strdup(proc);
    errno = ENAMETOOLONG;
    return NULL;
  }

  char dir[PATH_MAX];
  if (__at_getfdpath(fd, dir, sizeof(dir)) < 0)
    return NULL;

  size_t len = strlen(dir) + strlen(path) + 2;
  char *result = (char *)malloc(len);
  if (result == NULL) {
    errno = ENOMEM;
    return NULL;
  }

  snprintf(result, len, "%s/%s", dir, path);
  return result;
}

/* TFS (temporary file system, e.g. /tmp) mis-reports O_CREAT on LE.  ZFS
 * is fine: native openat() creates the file and returns a valid fd. */
#define __ZOSLIB_FS_TFS 0x544653L

/* Determine the destination filesystem, following the path (and symlinks)
 * as far as possible.  Returns 1 for TFS, 0 for non-TFS, -1 on error. */
static int __at_dest_is_tfs(int dirfd, const char *path) {
  char *full = __at_path(dirfd, path);
  if (full == NULL)
    return -1;

  struct statfs sfs;
  int rc = statfs(full, &sfs);   /* follows symlinks/mount points */
  if (rc == 0) {
    free(full);
    return sfs.f_type == __ZOSLIB_FS_TFS;
  }

  /* If the final component is a symlink whose target cannot be stat'ed
   * (dangling or a symlink chain to a missing file), the target filesystem
   * may differ from the dirfd's.  Conservatively use the TFS-safe path. */
  struct stat lst;
  if (lstat(full, &lst) == 0 && S_ISLNK(lst.st_mode)) {
    free(full);
    return 1;
  }

  /* New file: use the parent directory. */
  char *slash = strrchr(full, '/');
  if (slash != NULL) {
    if (slash == full)
      full[1] = '\0';
    else
      *slash = '\0';
  }

  int saved_errno = errno;
  rc = statfs(full, &sfs);
  int err = errno;
  free(full);
  if (rc < 0) {
    errno = err ? err : saved_errno;
    return -1;
  }
  return sfs.f_type == __ZOSLIB_FS_TFS;
}

/* Resolve a symlink target relative to the symlink's containing directory,
 * not to dirfd.  PATH is the symlink path relative to dirfd. */
static int __at_symlink_target_path(const char *path, const char *target,
                                    char *out, size_t outlen) {
  if (target[0] == '/') {
    size_t len = strlen(target);
    if (len + 1 > outlen) {
      errno = ENAMETOOLONG;
      return -1;
    }
    memcpy(out, target, len + 1);
    return 0;
  }

  const char *slash = strrchr(path, '/');
  if (slash == NULL) {
    size_t len = strlen(target);
    if (len + 1 > outlen) {
      errno = ENAMETOOLONG;
      return -1;
    }
    memcpy(out, target, len + 1);
    return 0;
  }

  size_t dirlen = (size_t)(slash - path);
  int n = snprintf(out, outlen, "%.*s/%s", (int)dirlen, path, target);
  if (n < 0 || (size_t)n >= outlen) {
    errno = ENAMETOOLONG;
    return -1;
  }
  return 0;
}

/* Native openat() plus the same ASCII tagging/auto-conversion behaviour as
 * __open_ascii().  Used on pre-V3.1 releases for non-TFS directories so the
 * dirfd keeps its descriptor-relative identity. */
static int __openat_native(int dirfd, const char *path, int flags,
                           mode_t mode) {
  int fd = -1;
  int new_file = 0;

  int reopened_existing = 0;

  if (flags & O_CREAT) {
    if (flags & O_EXCL) {
      /* Caller requested exclusive create: success means a new file. */
      fd = openat(dirfd, path, flags, mode);
      if (fd >= 0)
        new_file = 1;
    } else {
      /* Determine "new file" atomically instead of racing fstatat()
       * against a concurrent creator.  Try O_EXCL first; if the file
       * already exists, reopen it without O_CREAT.  A dangling symlink
       * makes O_EXCL return EEXIST while the non-creating reopen returns
       * ENOENT forever, so handle symlinks separately. */
      for (;;) {
        fd = openat(dirfd, path, flags | O_EXCL, mode);
        if (fd >= 0) {
          new_file = 1;
          break;
        }
        if (errno != EEXIST)
          return -1;

        struct stat lst;
        if (fstatat(dirfd, path, &lst, AT_SYMLINK_NOFOLLOW) < 0) {
          if (errno == ENOENT)
            continue;  /* removed by a concurrent unlink; retry */
          return -1;
        }

        if (S_ISLNK(lst.st_mode)) {
          if (flags & O_NOFOLLOW) {
            /* Let native openat report ELOOP. */
            fd = openat(dirfd, path, flags, mode);
            break;
          }

          /* Normal O_CREAT follows the symlink.  Establish ownership of
           * the target atomically via O_EXCL on the symlink target. */
          char target[PATH_MAX];
          ssize_t n = readlinkat(dirfd, path, target, sizeof(target) - 1);
          if (n < 0) {
            if (errno == ENOENT || errno == EINVAL)
              continue;   /* path changed; retry the probe */
            return -1;
          }
          target[n] = '\0';

          char target_path[PATH_MAX];
          if (__at_symlink_target_path(path, target, target_path,
                                       sizeof(target_path)) < 0)
            return -1;

          fd = openat(dirfd, target_path, flags | O_EXCL, mode);
          if (fd >= 0) {
            new_file = 1;
            break;
          }
          if (errno == EEXIST) {
            fd = openat(dirfd, path, flags, mode);
            break;
          }

          /* Unexpected target error: let the normal open report it. */
          fd = openat(dirfd, path, flags, mode);
          break;
        }

        reopened_existing = 1;
        fd = openat(dirfd, path, flags & ~O_CREAT, mode);
        if (fd >= 0)
          break;
        if (errno != ENOENT)
          return -1;
        /* File disappeared between EEXIST and reopen; retry creation. */
      }
    }
  } else {
    fd = openat(dirfd, path, flags, mode);
  }

  int saved_errno = errno;
  if (fd < 0)
    return -1;

  if (new_file) {
    __tag_new_file(fd);
    errno = saved_errno;
    return fd;
  }

  struct stat sb;
  if (fstat(fd, &sb) < 0) {
    int err = errno;
    close(fd);
    errno = err;
    return -1;
  }

  if (reopened_existing && S_ISDIR(sb.st_mode)) {
    close(fd);
    errno = EISDIR;
    return -1;
  }

  if (S_ISREG(sb.st_mode)) {
    struct file_tag *t = &sb.st_tag;
    if (t->ft_txtflag == 0 && (t->ft_ccsid == 0 || t->ft_ccsid == 1047) &&
        (flags & O_RDONLY) != 0) {
      if (__file_needs_conversion_init(path, fd)) {
        struct f_cnvrt cvtreq = {SETCVTON, 0, 1047};
        fcntl(fd, F_CONTROL_CVT, &cvtreq);
        errno = saved_errno;
      }
    }
  } else if (isatty(fd)) {
    struct file_tag *t = &sb.st_tag;
    if (t->ft_txtflag == 0 && (t->ft_ccsid == 0 || t->ft_ccsid == 1047)) {
      struct f_cnvrt cvtreq = {SETCVTON, 0, 1047};
      fcntl(fd, F_CONTROL_CVT, &cvtreq);
      errno = saved_errno;
    }
  }

  return fd;
}

__Z_EXPORT int __openat_ascii(int dirfd, const char *path, int flags, ...) {
  mode_t mode = 0;

  if (flags & O_CREAT) {
    va_list ap;
    va_start(ap, flags);
    mode = (mode_t)va_arg(ap, int);
    va_end(ap);
  }

  /* AT_FDCWD and absolute paths are path-based by definition. */
  if (dirfd == AT_FDCWD || (path && path[0] == '/')) {
    char *p = __at_path(dirfd, path);
    if (p == NULL)
      return -1;

    int fd = __open_ascii(p, flags, mode);
    int saved_errno = errno;

    free(p);
    errno = saved_errno;
    return fd;
  }

  /* Native openat() preserves the dirfd identity and is the happy path on
   * ZFS (and for all reads).  Only TFS O_CREAT needs the LE workaround,
   * because LE creates the file but reports ENOENT and leaks a descriptor. */
  if (flags & O_CREAT) {
    int is_tfs = __at_dest_is_tfs(dirfd, path);
    if (is_tfs < 0) {
      /* Fall back to the dirfd filesystem if the path cannot be stat'ed. */
      struct statfs sfs;
      if (fstatfs(dirfd, &sfs) < 0)
        return -1;
      is_tfs = (sfs.f_type == __ZOSLIB_FS_TFS);
    }

    if (is_tfs) {
      /* V3.1+ uses /proc/self/fd to retain directory identity; pre-V3.1
       * falls back to the w_ioctl pathname snapshot. */
      char *p = __at_path(dirfd, path);
      if (p == NULL)
        return -1;

      int fd = __open_ascii(p, flags, mode);
      int saved_errno = errno;

      free(p);
      errno = saved_errno;
      return fd;
    }
  }

  return __openat_native(dirfd, path, flags, mode);
}

__Z_EXPORT int __renameat_ascii(int fd1, const char *src, int fd2,
                                const char *dst) {
  /* Native renameat() is safe as long as at least one side is AT_FDCWD;
   * the LE source-dirfd leak only happens when both are real dirfds. */
  if (fd1 == AT_FDCWD || fd2 == AT_FDCWD ||
      (src && src[0] == '/') || (dst && dst[0] == '/'))
    return renameat(fd1, src, fd2, dst);

  /* Keep the source dirfd native and use /proc/self/fd/... for the
   * destination when available.  The source keeps its descriptor-relative
   * no-follow semantics, and the destination still resolves through its
   * dirfd. */
  char *dst_path = __at_path(fd2, dst);
  if (dst_path == NULL)
    return -1;

  int rc = renameat(fd1, src, AT_FDCWD, dst_path);
  int saved_errno = errno;
  free(dst_path);
  errno = saved_errno;
  return rc;
}

__Z_EXPORT int __linkat_ascii(int fd1, const char *src, int fd2,
                              const char *dst, int flags) {
  if (flags & ~AT_SYMLINK_FOLLOW) {
    errno = EINVAL;
    return -1;
  }

  /* Native linkat() has correct no-follow semantics for flags == 0.
   * Avoid the LE source-dirfd leak by ensuring at least one side is
   * AT_FDCWD or absolute. */
  if (fd1 == AT_FDCWD || fd2 == AT_FDCWD ||
      (src && src[0] == '/') || (dst && dst[0] == '/'))
    return linkat(fd1, src, fd2, dst, flags);

  /* Keep the source dirfd native so linkat(..., 0) retains its atomic
   * no-follow behaviour.  Resolve the destination through its dirfd via
   * /proc/self/fd when available, or the w_ioctl pathname snapshot on
   * pre-V3.1 releases. */
  char *dst_path = __at_path(fd2, dst);
  if (dst_path == NULL)
    return -1;

  int rc = linkat(fd1, src, AT_FDCWD, dst_path, flags);
  int saved_errno = errno;
  free(dst_path);
  errno = saved_errno;
  return rc;
}

#endif /* __SUSV4_POSIX */
