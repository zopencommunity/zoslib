//////////////////////////////////////////////////////////////////////////////
//// Licensed Materials - Property of IBM
//// ZOSLIB
//// (C) Copyright IBM Corp. 2020. All Rights Reserved.
//// US Government Users Restricted Rights - Use, duplication
//// or disclosure restricted by GSA ADP Schedule Contract with IBM Corp.
/////////////////////////////////////////////////////////////////////////////////

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <stdint.h>
#include <sys/time.h>
#include <unistd.h>

typedef enum {
  cp_ebcdic,
  cp_ascii
} CodePage;

#define XXXXXX "XXXXXX"
#define ValidChars "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_.,-"
typedef struct CodePage {
  char xes[sizeof(XXXXXX)];
  char validChars[sizeof(ValidChars)];
}  CodePage_t;

#pragma convert("IBM-1047")
static const CodePage_t CharTraitsEbcdic = {
   XXXXXX,
   ValidChars
};
#pragma convert(pop)

#pragma convert("ISO8859-1")
static const CodePage_t CharTraitsAscii = {
   XXXXXX,
   ValidChars
};
#pragma convert(pop)

enum {
  TempLen = sizeof(XXXXXX)-1
};

// z/OS only defines O_CLOEXEC when __XPLAT is defined; the value is
// stable (see zos-acl.c).
#ifndef O_CLOEXEC
#define O_CLOEXEC 0x00001000
#endif

// Random bytes for the name: /dev/urandom, or a local xorshift generator if
// it cannot be read.  The generator state belongs to one mkdtemp() call, so
// concurrent calls share nothing; it is seeded from the time, the pid and
// the address of the state (which differs between threads).  Never touch
// the program's rand() state.
static void random_bytes(int fd, unsigned char *buf, size_t len,
                         unsigned long long *state) {
  if (fd >= 0 && read(fd, buf, len) == (ssize_t)len)
    return;
  if (*state == 0) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    *state = ((unsigned long long)tv.tv_sec << 32) ^
             ((unsigned long long)tv.tv_usec << 12) ^
             ((unsigned long long)getpid() << 40) ^
             (unsigned long long)(uintptr_t)state ^ 0x9e3779b97f4a7c15ULL;
  }
  for (size_t i = 0; i < len; ++i) {
    *state ^= *state << 13;
    *state ^= *state >> 7;
    *state ^= *state << 17;
    buf[i] = (unsigned char)(*state >> 24);
  }
}

static char *real_mkdtemp(const CodePage_t *cp, char *templ) {
  if (!templ) {
    errno = EINVAL;
    return NULL;
  }
  size_t len = strlen(templ);

  if (len < TempLen || strncmp(templ + len - TempLen, cp->xes, TempLen) != 0) {
    errno = EINVAL;
    return NULL;
  }

  // Number of usable characters: sizeof includes the terminating NUL, which
  // must never be picked (it would cut the name short, see below).
  const size_t nchars = sizeof(cp->validChars) - 1;
  char *x = templ + len - TempLen;

  // Try random names until mkdir() succeeds.  A NUL picked from validChars
  // used to truncate the path to its parent directory, so mkdir() kept
  // failing with EEXIST and the nested loops ran ~1.35e9 times (a hang).
  int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
  unsigned long long state = 0;
  for (int tries = 0; tries < 10000; ++tries) {
    unsigned char rnd[TempLen];
    random_bytes(fd, rnd, sizeof(rnd), &state);
    for (int i = 0; i < TempLen; ++i)
      x[i] = cp->validChars[rnd[i] % nchars];
    if (mkdir(templ, 0700) == 0) {
      if (fd >= 0)
        close(fd);
      return templ;
    }
    if (errno != EEXIST)
      break;
  }

  // restore the X's in the template
  int saved_errno = errno;
  if (fd >= 0)
    close(fd);
  memcpy(x, cp->xes, TempLen);
  errno = saved_errno;
  return NULL;
}

__Z_EXPORT char *__mkdtemp_a(char *templ) {
  return real_mkdtemp(&CharTraitsAscii, templ);
}

__Z_EXPORT char *__mkdtemp_e(char *templ) {
  return real_mkdtemp(&CharTraitsEbcdic, templ);
}
