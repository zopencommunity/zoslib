#include "zos.h"
#include <sys/socket.h>
#include <sys/epoll.h>
#include <sys/inotify.h>
#include <sys/eventfd.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#include "gtest/gtest.h"

#ifdef _OE_SOCKETS
#include <netinet/in.h>
#include <arpa/inet.h>
#endif

namespace {

TEST(DynamicV2R5, clock_gettime) {
  struct timespec start, stop;
  double accum;
  EXPECT_EQ(clock_gettime( CLOCK_REALTIME, &start), 0);
  system("sleep 1");
  EXPECT_EQ(clock_gettime( CLOCK_REALTIME, &stop), 0);
  EXPECT_GT(stop.tv_sec, start.tv_sec);
}

class DynamicV2R5Temp : public ::testing::Test {
    virtual void SetUp() {
      temp_path = tmpnam(NULL);
      temp_fp = fopen(temp_path, "w");
    }

    virtual void TearDown() {
      fclose(temp_fp);
      remove(temp_path);
    }

protected:
    char* temp_path;
    FILE *temp_fp;
};


TEST_F(DynamicV2R5Temp, lutimes) {
  struct timeval t[]= { { 0, 0 } , { 0, 0 } };
  EXPECT_EQ(lutimes(temp_path, t), 0);
  struct stat buff;
  lstat(temp_path, &buff);
  EXPECT_EQ(buff.st_atime, 0);
  EXPECT_EQ(buff.st_mtime, 0);
}

#if defined(ZOSLIB_ENABLE_V2R5_FEATURES)
TEST_F(DynamicV2R5Temp, pipe2) {
  int fd[2];
  int ret = pipe2(fd, O_CLOEXEC | O_NONBLOCK);
  EXPECT_EQ(ret, 0);
  EXPECT_GT(fd[0], 2);
  EXPECT_GT(fd[1], 2);
  close(fd[0]);
  close(fd[1]);
}

#ifdef _OE_SOCKETS
static int accept4_with_flags(int flags) {
  int s = socket(AF_INET, SOCK_STREAM, 0);
  if (s < 0)
    return -1;

  struct sockaddr_in a;
  memset(&a, 0, sizeof(a));
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  a.sin_port = 0;

  if (bind(s, (struct sockaddr *)&a, sizeof(a)) < 0 ||
      listen(s, 5) < 0) {
    close(s);
    return -1;
  }

  socklen_t alen = sizeof(a);
  if (getsockname(s, (struct sockaddr *)&a, &alen) < 0) {
    close(s);
    return -1;
  }

  int c = socket(AF_INET, SOCK_STREAM, 0);
  if (c < 0 || connect(c, (struct sockaddr *)&a, sizeof(a)) < 0) {
    if (c >= 0)
      close(c);
    close(s);
    return -1;
  }

  int fd = accept4(s, NULL, NULL, flags);
  close(c);
  close(s);
  return fd;
}

#if !defined(__XPLAT)
TEST_F(DynamicV2R5Temp, accept4_legacy_nonblock) {
  ASSERT_NE(accept4, nullptr);
  int fd = accept4_with_flags(16);   /* legacy zoslib SOCK_NONBLOCK */
  ASSERT_GE(fd, 0);
  int fl = fcntl(fd, F_GETFL);
  ASSERT_GE(fl, 0);
  EXPECT_NE(fl & O_NONBLOCK, 0);
  close(fd);
}
#endif

TEST_F(DynamicV2R5Temp, accept4_le_nonblock) {
  ASSERT_NE(accept4, nullptr);
  int fd = accept4_with_flags(0x00000800);   /* LE SOCK_NONBLOCK */
  ASSERT_GE(fd, 0);
  int fl = fcntl(fd, F_GETFL);
  ASSERT_GE(fl, 0);
  EXPECT_NE(fl & O_NONBLOCK, 0);
  close(fd);
}

TEST_F(DynamicV2R5Temp, accept4_cloexec) {
  ASSERT_NE(accept4, nullptr);
  int fd = accept4_with_flags(SOCK_CLOEXEC);
  ASSERT_GE(fd, 0);
  int fdfl = fcntl(fd, F_GETFD);
  ASSERT_GE(fdfl, 0);
  EXPECT_NE(fdfl & FD_CLOEXEC, 0);
  close(fd);
}
#endif
#endif

TEST_F(DynamicV2R5Temp, futimes) {
  struct timeval t[]= { { 0, 0 } , { 0, 0 } };
  EXPECT_EQ(futimes(fileno(temp_fp), t), 0);
  struct stat buff;
  fstat(fileno(temp_fp), &buff);
  EXPECT_EQ(buff.st_atime, 0);
  EXPECT_EQ(buff.st_mtime, 0);
}

#if defined(ZOSLIB_ENABLE_V2R5_FEATURES)
TEST_F(DynamicV2R5Temp, inotify) {
  if (inotify_init) {
    inotify_init(); // Should not abort
  }
}

TEST_F(DynamicV2R5Temp, epoll) {
  if (epoll_create) {
    epoll_create(1); // Should not abort
  }
}

TEST_F(DynamicV2R5Temp, eventfd) {
  if (eventfd) {
    eventfd(0, 0); // Should not abort
  }
}
#endif

} // namespace
