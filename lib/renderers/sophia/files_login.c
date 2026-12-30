/* Role and launch streams. The launcher owns both until disposal. */
#include "files_internal.h"
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <unistd.h>

/* Each executable offers one exact revision. */
static const struct sophia_ss_config session_config = {
#ifdef SOPHIA_LAUNCHER_PULL
    {19, 19, SOPHIA_LAUNCHER_PULL_MASK},
#elif defined(BM_SOPHIA_PRIVATE_TEST_R7)
    /* Separate headless probe. The renderer never retries with this offer. */
    {7, 7, 0x9a0},
#else
    {SOPHIA_SF_REVISION_OWNED_RING, SOPHIA_SF_REVISION_OWNED_RING, 0x89a0},
#endif
    SOPHIA_SF_LAUNCHER, 8192, 8, 65536, NULL, 0,
};

int
bm_sophia_files_fail(struct bm_sophia_files *f, enum bm_sophia_files_stage stage, int code)
{
    if (!f->terminal) {
        f->terminal = code < 0 ? code : SOPHIA_9P_INVALID;
        f->failed = stage;
    }
    return f->terminal;
}

size_t
bm_sophia_files_storage_bytes(void)
{
    return sophia_ss_storage_bytes(session_config.msize, session_config.queue_bytes);
}

static int
open_role(struct bm_sophia_files *f)
{
    struct sophia_ss_config config = session_config;
    config.object_storage = f->objects;
    config.object_capacity = SOPHIA_SF_MAX_RECORD;
    int r = f->relay_fd >= 0 ?
        sophia_ss_open_attached(&f->ss, &f->role, sophia_la_root(&f->auth),
                                &config, f->storage, f->storage_bytes) :
        sophia_ss_open_fd(&f->ss, f->fd, &config, f->storage, f->storage_bytes);
    if (r)
        return r;
    f->session = true;
    return 0;
}

int
bm_sophia_files_start(struct bm_sophia_files *f, int role_fd)
{
    f->fd = role_fd;
    if (f->fd < 0)
        return SOPHIA_9P_IO;
    f->connecting = false;
#ifdef SOPHIA_LAUNCHER_PULL
    if (!sophia_launcher_peers(f->fd, f->relay_fd))
        return SOPHIA_9P_INVALID;
#else
    if (f->relay_fd < 0)
        return open_role(f);
#endif
    size_t bytes = sophia_9p_storage_bytes(session_config.msize, 8);
    f->role_storage = malloc(bytes);
    f->relay_storage = malloc(bytes);
    if (!f->role_storage || !f->relay_storage)
        return SOPHIA_9P_BUSY;
    int r = sophia_9p_init(&f->role, f->fd, session_config.msize, 8, 32, f->role_storage, bytes);
    if (!r)
        r = sophia_9p_init(&f->relay, f->relay_fd, session_config.msize, 8, 32, f->relay_storage, bytes);
    if (!r)
        r = sophia_la_init(&f->auth, &f->role, &f->relay, "shell", "launcher", f->now);
    f->authenticating = !r;
    return r;
}

/* Adopt before any connection can reuse an invalid inherited descriptor. */
int
bm_sophia_files_inherit(const char *name, int *role_fd)
{
    if (!role_fd)
        return SOPHIA_9P_ARGUMENT;
    *role_fd = -1;
    const char *value = getenv(name);
    if (!value)
        return 0;
    if (!*value)
        return SOPHIA_9P_ARGUMENT;
    unsigned fd = 0;
    for (; *value; ++value) {
        if (*value < '0' || *value > '9' || fd > (INT_MAX - (unsigned)(*value - '0')) / 10)
            return SOPHIA_9P_ARGUMENT;
        fd = fd * 10 + (unsigned)(*value - '0');
    }
    if (fd < 3)
        return SOPHIA_9P_ARGUMENT;
    int flags = fcntl((int)fd, F_GETFD);
    if (flags < 0)
        return SOPHIA_9P_IO;
    if (fcntl((int)fd, F_SETFD, flags | FD_CLOEXEC) < 0)
        return SOPHIA_9P_IO;
    *role_fd = (int)fd;
    return 0;
}

int
bm_sophia_files_prepare_launch(int *relay_fd)
{
    int r = bm_sophia_files_inherit("SOPHIA_LAUNCH_AUTH_FD", relay_fd);
#ifdef SOPHIA_LAUNCHER_PULL
    if (!r && sophia_launcher_source(getenv("SOPHIA_PIXEL_SOURCE_FD"), *relay_fd) < 0)
        return SOPHIA_9P_ARGUMENT;
#endif
    return r;
}

int
bm_sophia_files_authenticate(struct bm_sophia_files *f)
{
    int r = sophia_la_service(&f->auth, f->now, BM_SOPHIA_FILES_BYTES);
    if (!r && sophia_la_ready(&f->auth)) {
        r = open_role(f);
        f->authenticating = false;
    }
    return r;
}

void
bm_sophia_files_disconnect(struct bm_sophia_files *f)
{
    /* Local end first: queued records become DROPPED_UNSENT; no replay. */
    if (f->session)
        sophia_ss_close(&f->ss);
    if (f->authenticating)
        sophia_la_cancel(&f->auth);
    if (f->relay_fd >= 0)
        close(f->relay_fd);
    free(f->role_storage);
    free(f->relay_storage);
    if (f->fd >= 0)
        close(f->fd);
}
