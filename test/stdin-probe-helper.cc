/*
 * Helper for the subprocess stdin-probe integration tests.
 *
 * This program links zoslib, so its process initialization (including
 * the untagged-stdin content probe) runs before main(). The test
 * harness forks, redirects a file onto fd 0 (optionally at a nonzero
 * offset and with environment overrides), and execs this helper; the
 * helper reports the stdin fd ccsid chosen by the probe and the first
 * bytes it reads.
 *
 * Usage: stdin_probe_helper [direct]
 *   (no argument)  query the fd tag, then read
 *   direct         read first, query the tag afterwards -- this is
 *                  what reveals whether startup initialization alone
 *                  produces correct bytes for a consumer whose first
 *                  stdin operation is read(2)
 */
#include <unistd.h>
#include <cstdio>
#include <cstring>
#include "zos.h" /* __getfdccsid: also forces the zoslib import */

#ifdef ZOSLIB_HELPER_SELF_INIT
/*
 * Default zoslib builds (ENABLE_STATIC_INIT off) compile out the
 * library's own initializer, so linking zoslib alone does not run
 * the startup probe. Instantiate the initializer here so the probe
 * executes exactly once in this process; when the library
 * self-initializes, this object is not compiled and the library's
 * own constructor does the work.
 */
#include "zos-base.h"
static __init_zoslib helper_zoslib_init;
#endif

int main(int argc, char **argv) {
  char out[512];
  unsigned char buf[64];
  int direct = (argc > 1 && strcmp(argv[1], "direct") == 0);
  int ccsid_before = -1;

  /*
   * Non-direct mode queries the fd tag before reading. LE materializes
   * the tag-driven conversion armed during process initialization on
   * the descriptor's first access from the running program, so this
   * query can mask a failure of startup initialization.
   *
   * Direct mode performs the read first, proving that the startup
   * initialization alone yields correctly converted bytes for a
   * consumer whose first stdin operation is read(2).
   */
  if (!direct)
    ccsid_before = __getfdccsid(0);

  ssize_t n = read(0, buf, sizeof(buf));

  /* Report the ccsid afterwards too, for diagnostics in both modes. */
  int ccsid_after = __getfdccsid(0);

  int len = snprintf(out, sizeof(out),
                     "MODE=%s CCSID_BEFORE=%d CCSID_AFTER=%d N=%zd BYTES=",
                     direct ? "direct" : "query", ccsid_before, ccsid_after,
                     n);
  for (ssize_t i = 0; i < n && i < 16; i++)
    len += snprintf(out + len, sizeof(out) - len, "%02x ", buf[i]);
  snprintf(out + len, sizeof(out) - len, "\n");
  write(1, out, strlen(out));
  return 0;
}
