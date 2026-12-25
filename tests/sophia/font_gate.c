#define _GNU_SOURCE
#include "../../lib/renderers/sophia/fonts.h"
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <unistd.h>

int __real_ppoll(struct pollfd *, nfds_t, const struct timespec *, const sigset_t *);

/* A stop request in the gap between the loop's check and its unlimited wait,
 * once the peer is silent: nothing else would end that wait. */
int __wrap_ppoll(struct pollfd *fds, nfds_t count, const struct timespec *limit, const sigset_t *mask)
{
    if (!limit && getenv("BM_TEST_STOP_BEFORE_WAIT") && !poll(fds,count,500)) kill(getpid(),SIGTERM);
    return __real_ppoll(fds,count,limit,mask);
}

struct bm_sophia_fonts *__real_bm_sophia_fonts_new(const char *const *, size_t);

/* The peer decides when discovery can finish, independently of the 9P socket. */
struct bm_sophia_fonts *__wrap_bm_sophia_fonts_new(const char *const *dirs, size_t count)
{
    char byte;
    if (write(STDOUT_FILENO, "F", 1) != 1 ||
        read(STDIN_FILENO, &byte, 1) != 1 || byte != 'G') return NULL;
    return __real_bm_sophia_fonts_new(dirs, count);
}
