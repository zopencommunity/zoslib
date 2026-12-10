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

// getentropy() is provided by zoslib (zos-getentropy.cc).
int __getentropy(void *buffer, size_t length);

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
  for (int tries = 0; tries < 10000; ++tries) {
    unsigned char rnd[TempLen];
    if (__getentropy(rnd, sizeof(rnd)) != 0)
      break;
    for (int i = 0; i < TempLen; ++i)
      x[i] = cp->validChars[rnd[i] % nchars];
    if (mkdir(templ, 0700) == 0)
      return templ;
    if (errno != EEXIST)
      break;
  }

  // restore the X's in the template
  int saved_errno = errno;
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
