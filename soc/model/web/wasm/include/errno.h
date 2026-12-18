#ifndef ROCO_WASM_ERRNO_H
#define ROCO_WASM_ERRNO_H

extern int errno;

#define ENOENT 2
#define EINTR 4
#define EIO 5
#define EAGAIN 11
#define ENOMEM 12
#define EINVAL 22
#define ENOSYS 38
#define ENOTSUP 95

#endif
