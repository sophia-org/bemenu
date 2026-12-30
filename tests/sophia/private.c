/* Headless launcher. Only the parent can verify the acknowledgement
 * or the refusal and withdraw custody before retiring this launch. */
#include "renderers/sophia/files_internal.h"
#include <errno.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

static uint64_t now(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC,&t)) _exit(1);
    return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000;
}

static void login(struct bm_sophia_files *f, int role)
{
    uint64_t started = now();
    f->now = started;
    f->storage_bytes = bm_sophia_files_storage_bytes();
    f->storage = malloc(f->storage_bytes);
    f->objects = malloc(SOPHIA_SF_MAX_RECORD);
    if (!f->storage || !f->objects || bm_sophia_files_start(f,role)) return;

    short events = 0;
    while ((f->now = now()) - started < BM_SOPHIA_FILES_GUARD_MS) {
        if (f->authenticating) {
            if (bm_sophia_files_authenticate(f)) return;
        } else if (sophia_ss_dispatch(&f->ss,events,BM_SOPHIA_FILES_BYTES,f->now)) {
            return;
        } else if (sophia_ss_state(&f->ss) == SOPHIA_SS_READY) {
            const struct sophia_sf_negotiated *welcome = sophia_ss_welcome(&f->ss);
            const struct sophia_sf_limits *limits = sophia_ss_limits(&f->ss);
            if (!welcome || welcome->selected_revision != 7 || welcome->capabilities != 0x9a0 ||
                !limits || !limits->grant_content_epoch || !limits->max_resource_bytes ||
                limits->grant_connection_epoch != sophia_ss_epoch(&f->ss))
                return;
            int ack = sophia_ss_ack(&f->ss);
            if (ack && ack != SOPHIA_9P_BUSY)
                return;
        }
        struct pollfd wait[2] = {{f->fd,POLLIN,0},{f->relay_fd,POLLIN,0}};
        if (sophia_9p_wants_write(&f->role)) wait[0].events |= POLLOUT;
        if (sophia_9p_wants_write(&f->relay)) wait[1].events |= POLLOUT;
        int ready = poll(wait,2,10);
        if (ready < 0 && errno != EINTR) return;
        events = ready > 0 ? wait[0].revents : 0;
    }
}

int main(void)
{
    int role, relay;
    if (getenv("SOPHIA_SHELL_9P_SOCKET") || getenv("SOPHIA_SHELL_SOCKET") ||
        bm_sophia_files_prepare_launch(&relay) || relay < 0 ||
        bm_sophia_files_inherit("PROBE_ROLE_FD",&role) || role < 0 || role == relay)
        return 2;
    struct bm_sophia_files *f = calloc(1,sizeof(*f));
    if (!f) return 1;
    f->fd = -1;
    f->relay_fd = relay;
    login(f,role);
    bm_sophia_files_disconnect(f);
    free(f->storage);
    free(f->objects);
    free(f);
    return 1; /* Only the parent's authenticated observation can pass. */
}
