#include "spn.h"

#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

static spn_err_t put(const c8* path, c8 content) {
  s32 fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd < 0) {
    return SPN_ERROR;
  }
  s32 written = (s32)write(fd, &content, 1);
  close(fd);
  return written == 1 ? SPN_OK : SPN_ERROR;
}

static spn_err_t refused(s32 fd) {
  if (fd >= 0) {
    close(fd);
    return SPN_ERROR;
  }
  return errno == ENOTCAPABLE ? SPN_OK : SPN_ERROR;
}

SPN_EXPORT
spn_err_t a(spn_t* spn) {
  return put("/work/X", 'A');
}

SPN_EXPORT
spn_err_t linked(spn_t* spn) {
  spn_try(refused(open("/link/A/X", O_WRONLY | O_TRUNC)));
  spn_try(refused(open("/link/A/Y", O_WRONLY | O_CREAT, 0644)));
  if (!access("/work/X", F_OK)) {
    return SPN_ERROR;
  }

  c8 content = 0;
  s32 fd = open("/link/A/X", O_RDONLY);
  if (fd < 0) {
    return SPN_ERROR;
  }
  s32 got = (s32)read(fd, &content, 1);
  close(fd);
  return got == 1 ? put("/work/X", content) : SPN_ERROR;
}

SPN_EXPORT
spn_err_t unlinked(spn_t* spn) {
  s32 fd = open("/link/A/X", O_RDONLY);
  if (fd >= 0) {
    close(fd);
    return SPN_ERROR;
  }
  return errno == ENOENT ? put("/work/X", 'U') : SPN_ERROR;
}
