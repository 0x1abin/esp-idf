// SPDX-License-Identifier: Apache-2.0
#include <unistd.h>
#include <stdarg.h>
#include <fcntl.h>
#include <lwip/sockets.h>
ssize_t __real_read(int, void *, size_t);
ssize_t __real_write(int, const void *, size_t);
int __real_close(int);
int __real_fcntl(int, int, ...);
ssize_t __wrap_read(int fd, void *buf, size_t n)
{
    return fd >= LWIP_SOCKET_OFFSET ? lwip_read(fd, buf, n) : __real_read(fd, buf, n);
}
ssize_t __wrap_write(int fd, const void *buf, size_t n)
{
    return fd >= LWIP_SOCKET_OFFSET ? lwip_write(fd, buf, n) : __real_write(fd, buf, n);
}
int __wrap_close(int fd) { return fd >= LWIP_SOCKET_OFFSET ? lwip_close(fd) : __real_close(fd); }
int __wrap_fcntl(int fd, int op, ...)
{
    int arg = 0;
    if (op != F_GETFL && op != F_GETFD) {
        va_list args;
        va_start(args, op);
        arg = va_arg(args, int);
        va_end(args);
    }
    return fd >= LWIP_SOCKET_OFFSET ? lwip_fcntl(fd, op, arg) : __real_fcntl(fd, op, arg);
}
