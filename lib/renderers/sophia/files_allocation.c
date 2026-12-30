/* Choose the menu extent and validate the returned surface before painting. */
#include "files_internal.h"

static const struct sophia_sf_content_output_facts_entry *
output_fact(const struct bm_sophia_files *f, uint64_t id, uint64_t generation)
{
    for (unsigned i = 0; i < f->outputs.output_count && i < 16; ++i)
        if (f->outputs.outputs[i].output_id == id && f->outputs.outputs[i].output_generation == generation)
            return &f->outputs.outputs[i];
    return NULL;
}

static uint32_t smaller(uint32_t a, uint32_t b) {return a < b ? a : b;}

/* Bemenu's existing popout policy: at most 640x320 logical, within the output,
 * content coverage, the resource byte budget and fractional endpoint slack. */
static int
allocation_size(const struct sophia_sf_limits *l, const struct sophia_sf_content_output_facts_entry *fact,
                struct sophia_ns_allocation_params *out)
{
    if (!fact->scale_denominator || fact->scale_numerator < fact->scale_denominator ||
        fact->scale_numerator > 4 * fact->scale_denominator)
        return SOPHIA_9P_INVALID;
    uint32_t max_width = smaller(l->max_width_px, l->max_popout_extent_px);
    uint32_t max_height = smaller(l->max_height_px, l->max_popout_extent_px);
    unsigned slack = fact->scale_denominator > 1;
    if (max_width <= slack || max_height <= slack)
        return SOPHIA_9P_INVALID;
    max_width -= slack;
    max_height -= slack;
    uint32_t width = smaller(640, smaller(fact->local_width, (uint64_t)max_width * fact->scale_denominator / fact->scale_numerator));
    uint32_t height = smaller(320, smaller(fact->local_height, (uint64_t)max_height * fact->scale_denominator / fact->scale_numerator));
    if (!width)
        return SOPHIA_9P_INVALID;
    uint64_t pixel_width = ((uint64_t)width * fact->scale_numerator + fact->scale_denominator - 1) / fact->scale_denominator + slack;
    uint64_t byte_height = l->max_resource_bytes / (4 * pixel_width);
    if (byte_height <= slack)
        return SOPHIA_9P_INVALID;
    byte_height -= slack;
    if (height > byte_height * fact->scale_denominator / fact->scale_numerator)
        height = byte_height * fact->scale_denominator / fact->scale_numerator;
    uint64_t area = (uint64_t)fact->local_width * fact->local_height;
    area = (area / 100) * l->max_content_coverage_percent + (area % 100) * l->max_content_coverage_percent / 100;
    if (height > area / width)
        height = area / width;
    if (height < 64)
        return SOPHIA_9P_INVALID;
    *out = (struct sophia_ns_allocation_params){1, width, height, 0, 0, 0, 0};
    return 0;
}

int
bm_sophia_files_allocate(struct bm_sophia_files *f, const struct sophia_ns_obligations *o)
{
#ifdef SOPHIA_LAUNCHER_PULL
    /* Retain the old site until discovery and the exact loan have settled. */
    if (f->discovering || f->upload >= 0)
        return 0;
#endif
    const struct sophia_sf_native_opening *open = sophia_ns_opening(&f->ns);
    if (!open || sophia_ns_allocation(&f->ns) || o->allocation_due_ms || o->awaiting_invalidation ||
        o->needs_facts || !f->outputs.facts_generation ||
        (f->allocation_opening == open->opening && f->allocation_facts == f->outputs.facts_generation))
        return 0;
    const struct sophia_sf_content_output_facts_entry *fact = output_fact(f, open->output_id, open->output_generation);
    if (!fact)
        return 0; /* Awaiting facts that name the opening's output. */
    struct sophia_ns_allocation_params params;
    uint64_t ticket;
    int r = allocation_size(sophia_ss_limits(&f->ss), fact, &params);
    if (!r)
        r = sophia_ns_allocate(&f->ns, &params, f->now, &ticket);
    if (r == SOPHIA_9P_BUSY)
        return 0;
    if (r)
        return bm_sophia_files_fail(f, BM_SOPHIA_FILES_STAGE_ALLOCATION, r);
    /* One request per (opening, facts): a rejection is not retried blindly. */
    f->allocation_opening = open->opening;
    f->allocation_facts = f->outputs.facts_generation;
    f->allocation_ticket = ticket;
    f->allocation_fact = *fact;
    return 0;
}

bool
bm_sophia_files_geometry(const struct bm_sophia_files *f, const struct sophia_sf_allocation_result *a)
{
    const struct sophia_sf_content_output_facts_entry *fact = &f->allocation_fact;
    const struct sophia_sf_limits *l = sophia_ss_limits(&f->ss);
    if (!l || a->output_id != fact->output_id || a->output_generation != fact->output_generation ||
        a->parent_id || a->parent_generation || a->allowed_reservation_extent ||
        a->scale_generation != fact->scale_generation || a->scale_numerator != fact->scale_numerator ||
        a->scale_denominator != fact->scale_denominator || a->logical_x < 0 || a->logical_y < 0 ||
        (uint64_t)a->logical_x + a->logical_width > fact->local_width ||
        (uint64_t)a->logical_y + a->logical_height > fact->local_height || a->logical_height < 64 ||
        a->pixel_width > l->max_width_px || a->pixel_height > l->max_height_px ||
        a->pixel_width > l->max_popout_extent_px || a->pixel_height > l->max_popout_extent_px ||
        (uint64_t)a->pixel_width * a->pixel_height * 4 > l->max_resource_bytes)
        return false;
    if (a->acknowledged_anchor_x || a->acknowledged_anchor_y || a->acknowledged_anchor_width ||
        a->acknowledged_anchor_height || a->margin_top || a->margin_right || a->margin_bottom || a->margin_left)
        return false;
    uint64_t n = fact->scale_numerator, d = fact->scale_denominator;
    uint64_t x = (uint64_t)a->logical_x * n / d, y = (uint64_t)a->logical_y * n / d;
    uint64_t right = (((uint64_t)a->logical_x + a->logical_width) * n + d - 1) / d;
    uint64_t bottom = (((uint64_t)a->logical_y + a->logical_height) * n + d - 1) / d;
    return a->pixel_x >= 0 && a->pixel_y >= 0 && (uint64_t)a->pixel_x == x && (uint64_t)a->pixel_y == y &&
        a->pixel_width == right - x && a->pixel_height == bottom - y;
}
