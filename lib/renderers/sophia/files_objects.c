/* Pinned output and catalog objects for the native launcher. */
#include "files_internal.h"

void
bm_sophia_files_announce(struct bm_sophia_files *f, const struct sophia_sf_record *record)
{
    if (record->header.kind != SOPHIA_SF_OBJECT_PUBLISHED)
        return;
    const struct sophia_sf_object_published *v = &record->value.object_published;
    if (v->object_kind >= SOPHIA_SF_LIMITS && v->object_kind <= SOPHIA_SF_INDICATORS)
        f->announced[v->object_kind - 1] = (struct bm_sophia_files_announcement){true, v->generation, v->qid};
}

/* A catalog is adopted between openings, or as the current opening's own
 * generation. A newer one is still fetched at once (clearing its ack hold),
 * then refetched and installed after that opening closes. */
static int
catalog(struct bm_sophia_files *f, const struct sophia_sf_catalog *v)
{
    const struct sophia_sf_native_opening *open = sophia_ns_opening(&f->ns);
    if (v->generation < f->model.generation)
        return 0;
    if (open && open->catalog_generation != v->generation) {
        if (v->generation > f->model.generation)
            f->deferred = (struct bm_sophia_files_announcement){true, v->generation, f->fetch_qid};
        return 0;
    }
    if (v->generation != f->model.generation &&
        !bm_sophia_catalog_install_files(&f->model, f->menu, v))
        return bm_sophia_files_fail(f, BM_SOPHIA_FILES_STAGE_CATALOG, SOPHIA_9P_INVALID);
    if (f->deferred.owed && f->deferred.generation <= v->generation)
        f->deferred.owed = false;
    return sophia_ns_catalog(&f->ns, v->generation);
}

static int
install(struct bm_sophia_files *f, const struct sophia_sf_record *object)
{
    switch (object->header.kind) {
    case SOPHIA_SF_OUTPUTS:
        if (object->value.outputs.facts_generation < f->outputs.facts_generation ||
            object->value.outputs.output_count > 16)
            return 0;
        f->outputs = object->value.outputs;
        return sophia_ns_facts(&f->ns, f->outputs.facts_generation);
    case SOPHIA_SF_CATALOG:
        return catalog(f, &object->value.catalog);
    default:
        /* Limits stay the ones the lifecycle was initialized with; a
         * launcher has no indicator feed. Fetched only to clear ack holds. */
        return 0;
    }
}

static bool
choose(struct bm_sophia_files *f)
{
    for (unsigned i = 0; i < 4; ++i) {
        if (!f->announced[i].owed)
            continue;
        f->fetch_kind = (uint16_t)(i + 1);
        f->fetch_generation = f->announced[i].generation;
        f->fetch_qid = f->announced[i].qid;
        f->refetch = false;
        return true;
    }
    const struct sophia_sf_native_opening *open = sophia_ns_opening(&f->ns);
    if (!f->deferred.owed || (open && open->catalog_generation != f->deferred.generation))
        return false;
    f->fetch_kind = SOPHIA_SF_CATALOG;
    f->fetch_generation = f->deferred.generation;
    f->fetch_qid = f->deferred.qid;
    f->refetch = true;
    return true;
}

int
bm_sophia_files_objects(struct bm_sophia_files *f)
{
    const struct sophia_sf_record *object;
    if (!f->fetching) {
        if (!choose(f))
            return 0;
        int r = sophia_ss_object(&f->ss, f->fetch_kind, f->fetch_generation, f->fetch_qid);
        if (r == SOPHIA_9P_BUSY)
            return 0;
        if (r)
            return bm_sophia_files_fail(f, BM_SOPHIA_FILES_STAGE_OBJECT, r);
        f->fetching = true;
        if (f->refetch)
            f->deferred.owed = false;
        else if (f->announced[f->fetch_kind - 1].generation == f->fetch_generation)
            f->announced[f->fetch_kind - 1].owed = false;
    }
    int r = sophia_ss_object_result(&f->ss, &object);
    if (r == SOPHIA_9P_BUSY)
        return 0;
    f->fetching = false;
    if (r == SOPHIA_9P_AGAIN)
        return 0; /* Superseded: its newer announcement is fetched instead. */
    if (r || object->header.kind != f->fetch_kind)
        return bm_sophia_files_fail(f, BM_SOPHIA_FILES_STAGE_OBJECT, r ? r : SOPHIA_9P_INVALID);
    r = install(f, object);
    return r ? bm_sophia_files_fail(f, BM_SOPHIA_FILES_STAGE_CATALOG, r) : 0;
}
