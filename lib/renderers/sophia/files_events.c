#include "internal.h"
#include "files_internal.h"
#include <string.h>

static int
done(struct bm_sophia_files *f)
{
    return sophia_ns_done(&f->ns);
}

/* The existing Bemenu semantic edit, run by the SDK after it reserved the ack. */
static int
edit(void *user, const struct sophia_sf_native_input *input)
{
    struct bm_sophia_files *f = user;
    int applied = bm_sophia_view_edit(f->menu, input->kind, input->text.data, input->text.size);
    f->edits += applied != 0;
    return applied;
}

static int
input(struct bm_sophia_files *f, const struct sophia_ns_event *e)
{
    /* Keyboard activation goes with its own Accept only when the SDK armed it. */
    int activate = e->record->value.native_input.kind == 17 && e->can_activate;
    uint64_t first;
    int r = sophia_ns_input_apply(&f->ns, activate, edit, f, &first);
    if (r)
        return r;
    if (activate) {
        f->activation = true;
        f->activation_ticket = first;
    }
    return 0;
}

/* Kind 3 is a cancellation and owes nothing. Kinds 1-2 keep old Bemenu
 * semantics: a row invocation activates when armed; dismissal is consumed. */
static int
action(struct bm_sophia_files *f, const struct sophia_ns_event *e)
{
    if (!e->ack_owed)
        return done(f);
    uint16_t kind = e->record->value.action.kind;
    uint16_t disposition = e->can_activate || kind == 2 ? 1 : 2;
    uint64_t first;
    int r = sophia_ns_action_ack(&f->ns, disposition, e->can_activate, &first);
    if (r)
        return r;
    if (e->can_activate) {
        f->activation = true;
        f->activation_ticket = first;
    }
    return 0;
}

static int
allocation(struct bm_sophia_files *f, const struct sophia_ns_event *e)
{
    const struct sophia_sf_allocation_result *a = &e->record->value.allocation_result;
    if (e->current && a->status == 1) {
        int r = bm_sophia_files_granted(f, a);
        if (r)
            return r;
    }
    if (e->current && a->status == 4 && a->allocation_id == f->raster_id &&
        a->allocation_generation == f->raster_generation) {
        bm_sophia_raster_free(f->raster);
        f->raster = NULL;
        f->raster_id = f->raster_generation = 0;
    }
    return done(f);
}

static int
resource(struct bm_sophia_files *f, const struct sophia_ns_event *e)
{
    (void)e;
    /* The image producer has verified the status, but only SourceReleased
     * settles custody. Consume this head so that later release can arrive. */
    return done(f);
}

static int
released(struct bm_sophia_files *f, const struct sophia_ns_event *e)
{
    const struct sophia_sf_resource_released *v = &e->record->value.resource_released;
    struct bm_sophia_files_view *view = bm_sophia_files_view_find(f, v->resource_id);
    if (e->current && view && v->resource_generation == view->generation) {
        if (f->pending == view - f->views || f->upload == view - f->views)
            return bm_sophia_files_fail(f, BM_SOPHIA_FILES_STAGE_UPLOAD, SOPHIA_9P_INVALID);
        if (f->shown == view - f->views)
            f->shown = -1;
        view->state = BM_SOPHIA_FILES_VIEW_FREE;
    }
    return done(f);
}

static int
permit(struct bm_sophia_files *f, const struct sophia_ns_event *e)
{
    if (e->current) {
        /* Grant: usable until consumed or its advisory bound. Any other
         * state is the server's end of this demand. */
        f->permit = e->record->value.frame_permit.state == 1;
        f->demand = f->permit;
    }
    return done(f);
}

static int
candidate(struct bm_sophia_files *f, const struct sophia_ns_event *e)
{
    uint16_t kind = e->record->value.candidate_outcome.kind;
    if (f->pending < 0)
        return bm_sophia_files_fail(f, BM_SOPHIA_FILES_STAGE_FRAME, SOPHIA_9P_INVALID);
    if (kind != 1) {
        if (kind == 2 && e->current && sophia_ns_presented(&f->ns))
            f->shown = f->pending;
        f->pending = -1;
        f->present_ticket = 0;
    }
    return done(f);
}

static int
opening(struct bm_sophia_files *f, const struct sophia_ns_event *e)
{
    if (e->current) {
        /* A fresh validated opening starts a fresh query. These empty-filter
         * operations allocate nothing; retained immutable uploads stay owned. */
        bm_menu_set_filter(f->menu, NULL);
        bm_menu_filter(f->menu);
        bm_menu_set_highlighted_index(f->menu, 0);
    }
    return done(f);
}

static int
dispatch(struct bm_sophia_files *f, const struct sophia_ns_event *e)
{
    switch (e->kind) {
    case SOPHIA_NS_EV_OTHER:
        bm_sophia_files_announce(f, e->record);
        return done(f);
    case SOPHIA_NS_EV_OPENING:
        return opening(f, e);
    case SOPHIA_NS_EV_ALLOCATION:
        return allocation(f, e);
    case SOPHIA_NS_EV_RESOURCE:
        return resource(f, e);
    case SOPHIA_NS_EV_RESOURCE_RELEASED:
        return released(f, e);
    case SOPHIA_NS_EV_PERMIT:
        return permit(f, e);
    case SOPHIA_NS_EV_CANDIDATE:
        return candidate(f, e);
    case SOPHIA_NS_EV_INPUT:
        return input(f, e);
    case SOPHIA_NS_EV_ACTION:
        return action(f, e);
    case SOPHIA_NS_EV_ACTIVATION:
        f->activation = false;
        f->activation_ticket = 0;
        return done(f);
    default:
        /* Closed, focus and revocation live in the SDK's state. */
        return done(f);
    }
}

int
bm_sophia_files_events(struct bm_sophia_files *f)
{
    f->held = f->drained = false;
    for (unsigned i = 0; i < BM_SOPHIA_FILES_EVENTS && !f->terminal; ++i) {
        struct sophia_ns_event e;
        int r = sophia_ns_next(&f->ns, f->now, &e);
        if (r == SOPHIA_9P_AGAIN) {
            f->drained = true;
            return 0;
        }
        if (r)
            return r;
        r = dispatch(f, &e);
        /* BUSY keeps the head: no edit happened and nothing was sent. */
        if (r == SOPHIA_9P_BUSY) {
            f->held = e.kind == SOPHIA_NS_EV_INPUT;
            return 0;
        }
        if (r)
            return bm_sophia_files_fail(f, e.kind == SOPHIA_NS_EV_INPUT ? BM_SOPHIA_FILES_STAGE_INPUT :
                                        e.kind == SOPHIA_NS_EV_ACTION ? BM_SOPHIA_FILES_STAGE_ACTION :
                                        BM_SOPHIA_FILES_STAGE_NATIVE, r);
    }
    return f->terminal;
}
