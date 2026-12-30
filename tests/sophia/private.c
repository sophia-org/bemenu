/* Headless launcher. Only the parent can verify the acknowledgement
 * or the refusal and withdraw custody before retiring this launch. */
#include "internal.h"
#include "renderers/sophia/files_internal.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static uint64_t now(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC,&t)) _exit(1);
    return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000;
}

/* Use the launcher's object, menu and sizing code without loading a display
 * backend. No allocation request is sent until the catalog has been checked. */
static bool surface(struct bm_sophia_files *f)
{
    if (!f->native) {
        const struct sophia_ns_config config = {1, BM_SOPHIA_FILES_MARGIN_MS};
        if (sophia_ns_init(&f->ns, &f->ss, &config)) return false;
        f->native = true;
    }
    if (sophia_ns_service(&f->ns, f->now)) return false;
    for (unsigned i = 0; i < BM_SOPHIA_FILES_EVENTS; ++i) {
        struct sophia_ns_event e;
        int r = sophia_ns_next(&f->ns, f->now, &e);
        if (r == SOPHIA_9P_AGAIN) break;
        if (r) return false;
        if (e.kind == SOPHIA_NS_EV_OTHER) {
            bm_sophia_files_announce(f, e.record);
        } else if (e.kind == SOPHIA_NS_EV_ALLOCATION) {
            const struct sophia_sf_allocation_result *a = sophia_ns_allocation(&f->ns);
            if (!e.current || !a || !bm_sophia_files_geometry(f, a) ||
                a->pixel_width != f->allocation_fact.local_width ||
                a->pixel_height != f->allocation_fact.local_height / 2)
                return false;
        } else if (e.kind != SOPHIA_NS_EV_OPENING || !e.current) {
            return false;
        }
        if (sophia_ns_done(&f->ns)) return false;
    }
    if (bm_sophia_files_objects(f)) return false;
    const struct sophia_sf_native_opening *opening = sophia_ns_opening(&f->ns);
    if (!opening || !f->model.generation || !f->outputs.facts_generation) return true;
    const struct bm_item *selected = bm_menu_get_highlighted_item(f->menu);
    uint64_t epoch, generation;
    uint16_t slot;
    if (f->model.count != 1 ||
        !bm_sophia_catalog_identity(&f->model, selected, &epoch, &generation, &slot) ||
        epoch != sophia_ss_epoch(&f->ss) || generation != opening->catalog_generation ||
        slot != epoch || strcmp(bm_item_get_text(selected), epoch == 1 ? "Editor" : "Viewer"))
        return false;
    struct sophia_ns_obligations o;
    return !sophia_ns_obligations(&f->ns, &o) && !bm_sophia_files_allocate(f, &o);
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
                limits->grant_connection_epoch != sophia_ss_epoch(&f->ss) || !surface(f))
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
    static struct bm_renderer renderer;
    f->menu = calloc(1, sizeof(*f->menu));
    if (f->menu) {
        f->menu->renderer = &renderer;
        f->menu->filter_item = bm_item_new(NULL);
        if (f->menu->filter_item) login(f,role);
        bm_sophia_catalog_clear(&f->model);
        bm_menu_free(f->menu);
    }
    bm_sophia_files_disconnect(f);
    free(f->storage);
    free(f->objects);
    free(f);
    return 1; /* Only the parent's authenticated observation can pass. */
}
