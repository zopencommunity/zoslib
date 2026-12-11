#include "test-args.h"
#include "zos.h"
#include "gtest/gtest.h"
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

TEST(MkdtempTest, MkdtempCC) {
  char templ[] = "/tmp/dirXXXXXX";
  char * dirname = mkdtemp(templ);
  EXPECT_NE(dirname, nullptr);

  struct stat stats;
  int rc = stat(dirname, &stats);
  rmdir(dirname);
  EXPECT_EQ(rc, 0);
  EXPECT_TRUE(S_ISDIR(stats.st_mode));
}

// Every name must use all six characters from the valid set.  Picking the
// terminating NUL of the character table used to cut the name short or, in
// the first position, make mkdtemp() loop for hours.
TEST(MkdtempTest, MkdtempFullNames) {
  const char *valid = "0123456789abcdefghijklmnopqrstuvwxyz"
                      "ABCDEFGHIJKLMNOPQRSTUVWXYZ_.,-";
  for (int i = 0; i < 500; ++i) {
    char templ[] = "/tmp/dirXXXXXX";
    char *dirname = mkdtemp(templ);
    ASSERT_NE(dirname, nullptr);
    rmdir(dirname);
    ASSERT_EQ(strlen(dirname), sizeof("/tmp/dirXXXXXX") - 1);
    EXPECT_EQ(strspn(dirname + 8, valid), 6u) << dirname;
  }
}

TEST(MkdtempTest, MkdtempBadTemplate) {
  char templ[] = "/tmp/dirXXXX";
  errno = 0;
  EXPECT_EQ(mkdtemp(templ), nullptr);
  EXPECT_EQ(errno, EINVAL);
  errno = 0;  // Do not leak EINVAL into later tests.
}

}
