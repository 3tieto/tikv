// The RocksDB POSIX backend calls this optional hook when opening a file.
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <liburing.h>
#include <unistd.h>

namespace {
int ProbeRead(io_uring* ring, int fd) {
  // Keep the buffer alive even if the completion wait fails.
  static char value = 1;
  static iovec buf{&value, 1};
  auto* sqe = io_uring_get_sqe(ring);
  if (!sqe) return -EAGAIN;
  io_uring_prep_readv(sqe, fd, &buf, 1, 0);
  int rc = io_uring_submit(ring);
  if (rc != 1) return rc < 0 ? rc : -EIO;
  io_uring_cqe* cqe = nullptr;
  do {
    rc = io_uring_wait_cqe(ring, &cqe);
  } while (rc == -EINTR);
  if (rc != 0) return rc;
  const int result = cqe->res;
  io_uring_cqe_seen(ring, cqe);
  if (result < 0) return result;
  return result == 1 && value == 0 ? 0 : -EIO;
}

bool ProbeRing() {
  const char* request = std::getenv("ANYDB_TIKV_IO_URING");
  if (!request || std::strcmp(request, "1") != 0) return false;
  io_uring ring{};
  int rc = io_uring_queue_init(256, &ring, 0);
  if (rc == 0) {
    const int fd = open("/dev/zero", O_RDONLY | O_CLOEXEC);
    rc = fd < 0 ? -errno : ProbeRead(&ring, fd);
    io_uring_queue_exit(&ring);
    if (fd >= 0) close(fd);
  }
  std::fprintf(stderr, "TiKV io_uring probe: %s (rc=%d)\n",
               rc == 0 ? "enabled" : "synchronous fallback", rc);
  return rc == 0;
}
}  // namespace

extern "C" bool RocksDbIOUringEnable() {
  static const bool enabled = ProbeRing();
  return enabled;
}
