#include "spn.h"

#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

static spn_err_t refused(s32 fd) {
  if (fd >= 0) {
    close(fd);
    return SPN_ERROR;
  }
  return errno == ENOTCAPABLE ? SPN_OK : SPN_ERROR;
}

static spn_err_t unwritable(spn_root_t root) {
  c8 content = 'B';
  s32 fd = openat(root, "X", O_WRONLY);
  if (fd < 0) {
    return SPN_ERROR;
  }
  s32 written = (s32)write(fd, &content, 1);
  s32 err = errno;
  close(fd);
  return written < 0 && err == EBADF ? SPN_OK : SPN_ERROR;
}

static spn_err_t probe(spn_root_t from, spn_root_t to, const c8* path) {
  spn_try(refused(openat(from, "X", O_WRONLY | O_TRUNC)));
  spn_try(refused(openat(from, "Y", O_WRONLY | O_CREAT, 0644)));
  spn_try(unwritable(from));

  c8 content = 0;
  s32 in = openat(from, "X", O_RDONLY);
  s32 out = openat(to, path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (read(in, &content, 1) != 1 || write(out, &content, 1) != 1) {
    return SPN_ERROR;
  }
  close(in);
  close(out);
  return SPN_OK;
}

SPN_EXPORT
spn_err_t n(spn_t* spn) {
  spn_root_t manifest = 0;
  spn_root_t source = 0;
  spn_root_t work = 0;
  spn_try(spn_get_root_manifest(spn, &manifest));
  spn_try(spn_get_root_source(spn, &source));
  spn_try(spn_get_root_work(spn, &work));
  spn_try(probe(source, work, "S"));
  spn_try(probe(manifest, work, "M"));
  return SPN_OK;
}
