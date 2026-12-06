#include <errno.h>
#include <stddef.h>
#include <sys/types.h>

int posix_madvise(void *addr, size_t len, int advice) {
    (void)addr; (void)len; (void)advice;
    return 0;
}

long pathconf(const char *path, int name) {
    (void)path; (void)name;
    return 1024;
}

int fchmodat(int fd, const char *path, mode_t mode, int flag) {
    (void)fd; (void)path; (void)mode; (void)flag;
    errno = ENOSYS;
    return -1;
}

int openat(int fd, const char *path, int oflag, ...) {
    (void)fd; (void)path; (void)oflag;
    errno = ENOSYS;
    return -1;
}

int unlinkat(int fd, const char *path, int flag) {
    (void)fd; (void)path; (void)flag;
    errno = ENOSYS;
    return -1;
}

int execlp(const char *file, const char *arg, ...) {
    (void)file; (void)arg;
    errno = ENOSYS;
    return -1;
}
