#if defined(__TARGET_LIB__) && __TARGET_LIB__ >= 0x42050000
#define _XPLATFORM_SOURCE 1
#define _POSIX_C_SOURCE 200809L
#endif

#include <gtest/gtest.h>

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>

#if defined(__SUSV4_POSIX)

extern "C" int __openat_ascii(int dirfd, const char *path, int flags, ...);
extern "C" int __renameat_ascii(int fd1, const char *src, int fd2,
                                const char *dst);
extern "C" int __linkat_ascii(int fd1, const char *src, int fd2,
                              const char *dst, int flags);

namespace {

class AtTest : public ::testing::Test {
protected:
  void SetUp() override {
    char tmpl[] = "/tmp/zoslib-at-XXXXXX";
    char *created = mkdtemp(tmpl);
    ASSERT_NE(created, nullptr);
    dir = created;
  }

  void TearDown() override {
    if (dir.empty())
      return;

    const char *files[] = {
        "target", "link", "first", "second", "missing", "src",
        "dst/dstlink", "dst/dstfile", "child/new", nullptr};
    for (const char **name = files; *name != nullptr; ++name)
      unlink(path(*name).c_str());

    const char *dirs[] = {"dst", "child", nullptr};
    for (const char **name = dirs; *name != nullptr; ++name)
      rmdir(path(*name).c_str());

    rmdir(dir.c_str());
  }

  std::string path(const char *name) const { return dir + "/" + name; }

  std::string dir;
};

TEST_F(AtTest, TfsMountCrossingFromRootDirfd) {
  int root = open("/", O_RDONLY | O_DIRECTORY);
  ASSERT_GE(root, 0);

  std::string base = dir.substr(dir.rfind('/') + 1);
  std::string rel = "tmp/" + base + "-cross";
  std::string full = "/" + rel;
  unlink(full.c_str());

  int fd = __openat_ascii(root, rel.c_str(),
                          O_CREAT | O_WRONLY | O_EXCL, 0600);
  EXPECT_GE(fd, 0) << strerror(errno);
  if (fd >= 0) {
    EXPECT_EQ(write(fd, "x", 1), 1);
    close(fd);
  }

  struct stat st;
  EXPECT_EQ(stat(full.c_str(), &st), 0);
  EXPECT_EQ(unlink(full.c_str()), 0);
  close(root);
}

TEST_F(AtTest, DanglingSymlinkTargetIsCreated) {
  ASSERT_EQ(symlink("target", path("link").c_str()), 0);

  int dirfd = open(dir.c_str(), O_RDONLY | O_DIRECTORY);
  ASSERT_GE(dirfd, 0);

  int fd = __openat_ascii(dirfd, "link", O_CREAT | O_WRONLY, 0600);
  EXPECT_GE(fd, 0) << strerror(errno);
  if (fd >= 0) {
    EXPECT_EQ(write(fd, "symlink", 7), 7);
    close(fd);
  }

  fd = open(path("target").c_str(), O_RDONLY);
  ASSERT_GE(fd, 0);
  char buf[8] = {0};
  EXPECT_EQ(read(fd, buf, sizeof(buf)), 7);
  EXPECT_STREQ(buf, "symlink");
  close(fd);
  close(dirfd);
}

TEST_F(AtTest, DanglingSymlinkChainIsCreated) {
  ASSERT_EQ(symlink("second", path("first").c_str()), 0);
  ASSERT_EQ(symlink("target", path("second").c_str()), 0);

  int dirfd = open(dir.c_str(), O_RDONLY | O_DIRECTORY);
  ASSERT_GE(dirfd, 0);

  int fd = __openat_ascii(dirfd, "first", O_CREAT | O_WRONLY, 0600);
  EXPECT_GE(fd, 0) << strerror(errno);
  if (fd >= 0) {
    EXPECT_EQ(write(fd, "chain", 5), 5);
    close(fd);
  }

  struct stat st;
  EXPECT_EQ(stat(path("target").c_str(), &st), 0);
  close(dirfd);
}

TEST_F(AtTest, NoFollowFinalSymlinkIsRejected) {
  ASSERT_EQ(symlink("target", path("link").c_str()), 0);

  int dirfd = open(dir.c_str(), O_RDONLY | O_DIRECTORY);
  ASSERT_GE(dirfd, 0);

  errno = 0;
  int fd = __openat_ascii(dirfd, "link",
                          O_CREAT | O_WRONLY | O_NOFOLLOW, 0600);
  EXPECT_EQ(fd, -1);
  EXPECT_EQ(errno, ELOOP);
  EXPECT_NE(access(path("target").c_str(), F_OK), 0);
  close(dirfd);
}

TEST_F(AtTest, NoFollowDanglingSymlinkWithMissingParent) {
  ASSERT_EQ(symlink("missing/target", path("link").c_str()), 0);

  int dirfd = open(dir.c_str(), O_RDONLY | O_DIRECTORY);
  ASSERT_GE(dirfd, 0);

  errno = 0;
  int fd = __openat_ascii(dirfd, "link",
                          O_CREAT | O_WRONLY | O_NOFOLLOW, 0600);
  EXPECT_EQ(fd, -1);
  EXPECT_EQ(errno, ELOOP);
  close(dirfd);
}

TEST_F(AtTest, SymbolicSubstitutionTargetIsResolved) {
  ASSERT_EQ(symlink("$VERSION/", path("link").c_str()), 0);

  int dirfd = open(dir.c_str(), O_RDONLY | O_DIRECTORY);
  ASSERT_GE(dirfd, 0);

  errno = 0;
  int fd = __openat_ascii(dirfd, "link",
                          O_CREAT | O_WRONLY | O_EXCL, 0600);
  EXPECT_EQ(fd, -1);
  EXPECT_EQ(errno, EEXIST);
  close(dirfd);
}

TEST_F(AtTest, ExclusiveCreateDanglingSymlinkWithMissingParent) {
  ASSERT_EQ(symlink("missing/target", path("link").c_str()), 0);

  int dirfd = open(dir.c_str(), O_RDONLY | O_DIRECTORY);
  ASSERT_GE(dirfd, 0);

  errno = 0;
  int fd = __openat_ascii(dirfd, "link",
                          O_CREAT | O_WRONLY | O_EXCL, 0600);
  EXPECT_EQ(fd, -1);
  EXPECT_EQ(errno, EEXIST);
  close(dirfd);
}

TEST_F(AtTest, SymlinkChainLimitIsEight) {
  int dirfd = open(dir.c_str(), O_RDONLY | O_DIRECTORY);
  ASSERT_GE(dirfd, 0);

  /* Eight links are allowed. */
  ASSERT_EQ(symlink("c2", path("c1").c_str()), 0);
  ASSERT_EQ(symlink("c3", path("c2").c_str()), 0);
  ASSERT_EQ(symlink("c4", path("c3").c_str()), 0);
  ASSERT_EQ(symlink("c5", path("c4").c_str()), 0);
  ASSERT_EQ(symlink("c6", path("c5").c_str()), 0);
  ASSERT_EQ(symlink("c7", path("c6").c_str()), 0);
  ASSERT_EQ(symlink("c8", path("c7").c_str()), 0);
  ASSERT_EQ(symlink("ctarget", path("c8").c_str()), 0);

  int fd = __openat_ascii(dirfd, "c1", O_CREAT | O_WRONLY, 0600);
  EXPECT_GE(fd, 0) << strerror(errno);
  if (fd >= 0)
    close(fd);

  const char *chain[] = {"c1", "c2", "c3", "c4", "c5", "c6", "c7", "c8",
                         nullptr};
  for (const char **name = chain; *name != nullptr; ++name)
    unlink(path(*name).c_str());
  unlink(path("ctarget").c_str());

  /* Nine links exceed z/OS's pathname traversal limit. */
  ASSERT_EQ(symlink("c2", path("c1").c_str()), 0);
  ASSERT_EQ(symlink("c3", path("c2").c_str()), 0);
  ASSERT_EQ(symlink("c4", path("c3").c_str()), 0);
  ASSERT_EQ(symlink("c5", path("c4").c_str()), 0);
  ASSERT_EQ(symlink("c6", path("c5").c_str()), 0);
  ASSERT_EQ(symlink("c7", path("c6").c_str()), 0);
  ASSERT_EQ(symlink("c8", path("c7").c_str()), 0);
  ASSERT_EQ(symlink("c9", path("c8").c_str()), 0);
  ASSERT_EQ(symlink("ctarget", path("c9").c_str()), 0);

  errno = 0;
  fd = __openat_ascii(dirfd, "c1", O_CREAT | O_WRONLY, 0600);
  EXPECT_EQ(fd, -1);
  EXPECT_EQ(errno, ELOOP);
  close(dirfd);
}

TEST_F(AtTest, TrailingSlashOnMissingPathDoesNotCreate) {
  int dirfd = open(dir.c_str(), O_RDONLY | O_DIRECTORY);
  ASSERT_GE(dirfd, 0);

  errno = 0;
  int fd = __openat_ascii(dirfd, "missing/", O_CREAT | O_WRONLY, 0600);
  EXPECT_EQ(fd, -1);
  EXPECT_TRUE(errno == ENOENT || errno == ENOTDIR) << errno;
  close(dirfd);
}

TEST_F(AtTest, CreateInWriteSearchOnlyChildDirectory) {
  ASSERT_EQ(mkdir(path("child").c_str(), 0700), 0);
  ASSERT_EQ(chmod(path("child").c_str(), 0300), 0);

  int dirfd = open(dir.c_str(), O_RDONLY | O_DIRECTORY);
  ASSERT_GE(dirfd, 0);

  int fd = __openat_ascii(dirfd, "child/new",
                          O_CREAT | O_WRONLY | O_EXCL, 0600);
  EXPECT_GE(fd, 0) << strerror(errno);
  if (fd >= 0)
    close(fd);

  close(dirfd);
  chmod(path("child").c_str(), 0700);
}

TEST_F(AtTest, RenameatWithTwoDirfdsDoesNotPinSourceDirfd) {
  int src = open(path("src").c_str(), O_CREAT | O_WRONLY | O_EXCL, 0600);
  ASSERT_GE(src, 0);
  close(src);
  ASSERT_EQ(mkdir(path("dst").c_str(), 0700), 0);

  int srcfd = open(dir.c_str(), O_RDONLY | O_DIRECTORY);
  ASSERT_GE(srcfd, 0);
  int dstfd = open(path("dst").c_str(), O_RDONLY | O_DIRECTORY);
  ASSERT_GE(dstfd, 0);

  EXPECT_EQ(__renameat_ascii(srcfd, "src", dstfd, "dstfile"), 0);
  EXPECT_EQ(close(srcfd), 0);
  EXPECT_EQ(close(dstfd), 0);

  struct stat st;
  EXPECT_EQ(stat(path("dst/dstfile").c_str(), &st), 0);
}

TEST_F(AtTest, LinkatWithTwoDirfdsDoesNotPinSourceDirfd) {
  int src = open(path("src").c_str(), O_CREAT | O_WRONLY | O_EXCL, 0600);
  ASSERT_GE(src, 0);
  close(src);
  ASSERT_EQ(mkdir(path("dst").c_str(), 0700), 0);

  int srcfd = open(dir.c_str(), O_RDONLY | O_DIRECTORY);
  ASSERT_GE(srcfd, 0);
  int dstfd = open(path("dst").c_str(), O_RDONLY | O_DIRECTORY);
  ASSERT_GE(dstfd, 0);

  EXPECT_EQ(__linkat_ascii(srcfd, "src", dstfd, "dstlink", 0), 0);
  EXPECT_EQ(close(srcfd), 0);
  EXPECT_EQ(close(dstfd), 0);

  struct stat srcst, dstst;
  ASSERT_EQ(stat(path("src").c_str(), &srcst), 0);
  ASSERT_EQ(stat(path("dst/dstlink").c_str(), &dstst), 0);
  EXPECT_EQ(srcst.st_ino, dstst.st_ino);
}

} // namespace

#endif // __SUSV4_POSIX
