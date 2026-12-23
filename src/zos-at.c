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
// Use stat() rather than open() so a descriptor-limit failure is not cached
// as "no /proc support", and so transient failures can be retried.
static int __at_proc_available(void) {
  struct stat st;
  return stat("/proc/self/fd", &st) == 0 && S_ISDIR(st.st_mode);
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

/* Open PATH relative to DIRFD, or as a pathname when PATH_BASED is set. */
static int __at_do_open(int path_based, int dirfd, const char *path,
                        int flags, mode_t mode) {
  if (path_based)
    return open(path, flags, mode);
  return openat(dirfd, path, flags, mode);
}

/* lstat() relative to DIRFD, or as a pathname when PATH_BASED is set. */
static int __at_lstat(int path_based, int dirfd, const char *path,
                      struct stat *st) {
  if (path_based)
    return lstat(path, st);
  return fstatat(dirfd, path, st, AT_SYMLINK_NOFOLLOW);
}

/* Return an allocated pathname for the target of the symlink at PATH.
 * Relative targets are resolved against PATH's parent directory so the
 * result has the same meaning when passed back to __at_do_open(). */
static char *__at_symlink_target(int path_based, int dirfd,
                                 const char *path) {
  char target[PATH_MAX];
  ssize_t n = path_based
                  ? readlink(path, target, sizeof(target) - 1)
                  : readlinkat(dirfd, path, target, sizeof(target) - 1);

  if (n < 0)
    return NULL;

  target[n] = '\0';

  /* Build the pathname the target denotes, relative to the link's parent. */
  char *candidate;
  if (target[0] == '/') {
    candidate = strdup(target);
  } else {
    const char *slash = strrchr(path, '/');
    if (slash == NULL) {
      candidate = strdup(target);
    } else {
      size_t dirlen = (size_t)(slash - path) + 1;
      size_t targetlen = (size_t)n;
      candidate = (char *)malloc(dirlen + targetlen + 1);
      if (candidate != NULL) {
        memcpy(candidate, path, dirlen);
        memcpy(candidate + dirlen, target, targetlen + 1);
      }
    }
  }

  if (candidate == NULL)
    return NULL;

  /* z/OS kernel symbolic substitution ($SYSNAME, $VERSION, $SYSSYMA, ...)
   * is not performed by readlink().  Resolve the link through the kernel
   * first; if only the final component is missing, resolve its parent and
   * append the basename so O_CREAT does not look under a literal $ path. */
  if (target[0] == '$' || (target[0] == '/' && target[1] == '$')) {
    char *full = __at_path(dirfd, candidate);
    if (full != NULL) {
      char resolved[PATH_MAX];
      if (realpath(full, resolved) != NULL && strchr(resolved, '$') == NULL) {
        free(full);
        free(candidate);
        return strdup(resolved);
      }

      char *parent = strdup(full);
      if (parent != NULL) {
        char *slash = strrchr(parent, '/');
        if (slash != NULL && slash[1] != '\0') {
          const char *base = slash + 1;
          if (slash == parent)
            parent[1] = '\0';
          else
            *slash = '\0';

          if (realpath(parent, resolved) != NULL &&
              strchr(resolved, '$') == NULL) {
            size_t rlen = strlen(resolved);
            size_t blen = strlen(base);
            int need_slash = rlen > 0 && resolved[rlen - 1] != '/';
            char *result = (char *)malloc(rlen + (size_t)need_slash + blen + 1);
            if (result != NULL) {
              memcpy(result, resolved, rlen);
              if (need_slash)
                result[rlen++] = '/';
              memcpy(result + rlen, base, blen + 1);
              free(parent);
              free(full);
              free(candidate);
              return result;
            }
          }
        }
        free(parent);
      }
      free(full);
    }
  }

  return candidate;
}

/* lstat relative to DIRFD, or as a pathname for AT_FDCWD/absolute paths. */
static int __at_lstat_path(int dirfd, const char *path, struct stat *st) {
  if (dirfd == AT_FDCWD || (path != NULL && path[0] == '/'))
    return lstat(path, st);
  return fstatat(dirfd, path, st, AT_SYMLINK_NOFOLLOW);
}

/* Determine the filesystem of PATH's parent using DIRFD-relative opens.
 * This keeps working when an ancestor is no longer reachable by absolute
 * pathname but the already-open directory descriptor still is. */
static int __at_fs_from_parent(int dirfd, const char *path,
                               struct statfs *sfs) {
  char *parent = strdup(path);
  if (parent == NULL) {
    errno = ENOMEM;
    return -1;
  }

  size_t plen = strlen(parent);
  while (plen > 1 && parent[plen - 1] == '/')
    parent[--plen] = '\0';

  char *slash = strrchr(parent, '/');
  if (slash == NULL) {
    free(parent);
    return fstatfs(dirfd, sfs);
  }

  if (slash == parent)
    parent[1] = '\0';
  else
    *slash = '\0';

#ifdef O_PATH
  int pfd = openat(dirfd, parent, O_PATH | O_DIRECTORY);
#else
  int pfd = openat(dirfd, parent, O_RDONLY | O_DIRECTORY);
#endif
  int err = errno;
  if (pfd >= 0) {
    int rc = fstatfs(pfd, sfs);
    err = errno;
    close(pfd);
    free(parent);
    errno = err;
    return rc;
  }

  if (err != EINVAL && err != ENOTSUP && err != EOPNOTSUPP && err != EACCES) {
    free(parent);
    errno = err;
    return -1;
  }

  char *full_parent = __at_path(dirfd, parent);
  err = errno;
  free(parent);
  if (full_parent == NULL) {
    errno = err;
    return -1;
  }

  int rc = statfs(full_parent, sfs);
  err = errno;
  free(full_parent);
  errno = err;
  return rc;
}

static int __at_fs_type_depth(int dirfd, const char *path, long *type,
                              int depth);

/* Determine the filesystem of the resolved target (or of its parent when the
 * target does not exist yet).  This follows mount crossings and symlinks,
 * unlike fstatfs(dirfd), which only identifies the starting directory. */
static int __at_fs_type_depth(int dirfd, const char *path, long *type,
                              int depth) {
  struct statfs sfs;

  if (path == NULL || path[0] == '\0') {
    errno = ENOENT;
    return -1;
  }

  if (dirfd != AT_FDCWD && path[0] != '/') {
#ifdef O_PATH
    int tfd = openat(dirfd, path, O_PATH);
#else
    int tfd = openat(dirfd, path, O_RDONLY | O_NONBLOCK | O_NOCTTY);
#endif
    if (tfd >= 0) {
      int rc = fstatfs(tfd, &sfs);
      int err = errno;
      close(tfd);
      errno = err;
      if (rc < 0)
        return -1;
      *type = sfs.f_type;
      return 0;
    }

    int terr = errno;
    if (terr == ENOENT || terr == ENOTDIR) {
      /* A dangling final symlink: resolve it before falling back to the
       * parent's filesystem. */
      if (depth > 0) {
        struct stat lst;
        if (fstatat(dirfd, path, &lst, AT_SYMLINK_NOFOLLOW) == 0 &&
            S_ISLNK(lst.st_mode)) {
          char *target = __at_symlink_target(0, dirfd, path);
          if (target == NULL)
            return -1;
          int rc = __at_fs_type_depth(dirfd, target, type, depth - 1);
          int err = errno;
          free(target);
          errno = err;
          return rc;
        }
      }

      if (__at_fs_from_parent(dirfd, path, &sfs) == 0) {
        *type = sfs.f_type;
        return 0;
      }
    }
  }

  char *full = __at_path(dirfd, path);
  if (full != NULL) {
    if (statfs(full, &sfs) == 0) {
      free(full);
      *type = sfs.f_type;
      return 0;
    }

    int err = errno;
    free(full);
    if (err != ENOENT && err != ENOTDIR) {
      errno = err;
      return -1;
    }
  } else if (errno != ENOENT) {
    return -1;
  }

  /* A dangling final symlink: resolve it and inspect the target instead. */
  if (depth > 0) {
    struct stat lst;
    if (fstatat(dirfd, path, &lst, AT_SYMLINK_NOFOLLOW) == 0 &&
        S_ISLNK(lst.st_mode)) {
      char *target = __at_symlink_target(0, dirfd, path);
      if (target == NULL)
        return -1;

      int rc = __at_fs_type_depth(dirfd, target, type, depth - 1);
      int err = errno;
      free(target);
      errno = err;
      return rc;
    }
  }

  if (__at_fs_from_parent(dirfd, path, &sfs) < 0)
    return -1;
  *type = sfs.f_type;
  return 0;
}

static int __at_fs_type(int dirfd, const char *path, long *type) {
  return __at_fs_type_depth(dirfd, path, type, 8);
}

/* Common open path for either a dirfd-relative or pathname-based operation.
 * Creation is determined atomically with O_EXCL, including when the final
 * component is a symlink whose target does not exist yet. */
static int __at_open_common(int path_based, int dirfd, const char *path,
                            int flags, mode_t mode) {
  int fd = -1;
  int new_file = 0;

  if (flags & O_CREAT) {
    if (flags & O_EXCL) {
      /* Caller requested exclusive create: success means a new file. */
      fd = __at_do_open(path_based, dirfd, path, flags, mode);
      if (fd >= 0)
        new_file = 1;
    } else {
      /* Determine "new file" atomically instead of racing stat() against a
       * concurrent creator.  Try O_EXCL first; if the file already exists,
       * reopen it without O_CREAT.  A dangling symlink makes O_EXCL return
       * EEXIST while the non-creating reopen returns ENOENT forever, so
       * resolve the symlink target and create/open that atomically. */
      for (;;) {
        fd = __at_do_open(path_based, dirfd, path, flags | O_EXCL, mode);
        if (fd >= 0) {
          new_file = 1;
          break;
        }
        if (errno != EEXIST)
          return -1;

        struct stat lst;
        if (__at_lstat(path_based, dirfd, path, &lst) < 0) {
          if (errno == ENOENT)
            continue;  /* removed by a concurrent unlink; retry */
          return -1;
        }

        if (S_ISLNK(lst.st_mode)) {
#ifdef O_NOFOLLOW
          if (flags & O_NOFOLLOW) {
            errno = ELOOP;
            return -1;
          }
#endif

          char *target = __at_symlink_target(path_based, dirfd, path);
          if (target == NULL)
            return -1;

          int opened = 0;
          int depth = 1; /* the link at PATH was the first resolution */
          for (;;) {
            fd = __at_do_open(path_based, dirfd, target, flags | O_EXCL,
                              mode);
            if (fd >= 0) {
              new_file = 1;
              opened = 1;
              break;
            }
            if (errno != EEXIST)
              break;

            /* The target may itself be a symlink.  Resolve the chain with a
             * bound instead of retrying the same dangling link forever. */
            struct stat tst;
            if (__at_lstat(path_based, dirfd, target, &tst) == 0 &&
                S_ISLNK(tst.st_mode)) {
              if (++depth > 8) {
                errno = ELOOP;
                break;
              }

              char *next = __at_symlink_target(path_based, dirfd, target);
              if (next == NULL)
                break;

              free(target);
              target = next;
              continue;
            }

            fd = __at_do_open(path_based, dirfd, target, flags & ~O_CREAT,
                              mode);
            if (fd >= 0) {
              opened = 1;
              break;
            }
            if (errno != ENOENT)
              break;
            /* Target disappeared between EEXIST and reopen; retry. */
          }

          int err = errno;
          free(target);
          errno = err;
          if (!opened)
            return -1;
          break;
        }

        fd = __at_do_open(path_based, dirfd, path, flags & ~O_CREAT, mode);
        if (fd >= 0)
          break;
        if (errno != ENOENT)
          return -1;
        /* File disappeared between EEXIST and reopen; retry creation. */
      }
    }
  } else {
    fd = __at_do_open(path_based, dirfd, path, flags, mode);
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

/* Native openat() plus the same ASCII tagging/auto-conversion behaviour as
 * __open_ascii().  Used on pre-V3.1 releases for non-TFS directories so the
 * dirfd keeps its descriptor-relative identity. */
static int __openat_native(int dirfd, const char *path, int flags,
                           mode_t mode) {
  return __at_open_common(0, dirfd, path, flags, mode);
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

    int fd = __at_open_common(1, AT_FDCWD, p, flags, mode);
    int saved_errno = errno;

    free(p);
    errno = saved_errno;
    return fd;
  }

  /* O_NOFOLLOW and O_EXCL must reject a final symlink before any
   * filesystem probe tries to resolve it. */
  if ((flags & O_CREAT) && (flags & (O_EXCL | O_NOFOLLOW)) && path != NULL) {
    struct stat lst;
    if (__at_lstat_path(dirfd, path, &lst) == 0) {
      if ((flags & O_EXCL) || S_ISLNK(lst.st_mode)) {
        errno = (flags & O_EXCL) ? EEXIST : ELOOP;
        return -1;
      }
    } else if (errno != ENOENT) {
      return -1;
    }
  }

  /* Native openat() preserves the dirfd identity and is the happy path on
   * ZFS (and for all reads).  Only TFS O_CREAT needs the LE workaround,
   * because LE creates the file but reports ENOENT and leaks a descriptor.
   * Check the resolved target/parent filesystem: DIRFD itself may be on ZFS
   * while PATH crosses into a TFS mount (for example /tmp). */
  if (flags & O_CREAT) {
    long fstype;
    if (__at_fs_type(dirfd, path, &fstype) < 0)
      return -1;

    if (fstype == __ZOSLIB_FS_TFS) {
      /* V3.1+ uses /proc/self/fd to retain directory identity; pre-V3.1
       * falls back to the w_ioctl pathname snapshot. */
      char *p = __at_path(dirfd, path);
      if (p == NULL)
        return -1;

      int fd = __at_open_common(1, AT_FDCWD, p, flags, mode);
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
