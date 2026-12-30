#include "damage.h"
#include "internal.h"

#include <limits.h>

static struct rn_damage_box_t _box_intersect(struct rn_damage_box_t a,
                                             struct rn_damage_box_t b);
static struct rn_damage_box_t _box_bounds(struct rn_damage_box_t a,
                                          struct rn_damage_box_t b);
static bool                   _box_nonempty(struct rn_damage_box_t box);
static bool _box_merge(struct rn_damage_box_t *a, struct rn_damage_box_t b);
static bool _box_append(struct rn_damage_box_t *boxes, unsigned *n,
                        struct rn_damage_box_t box);
static bool _box_subtract(struct rn_damage_box_t  box,
                          struct rn_damage_box_t  cut,
                          struct rn_damage_box_t *boxes, unsigned *n);
static void _region_add(struct rn_damage_region_t *region,
                        struct rn_damage_box_t     box);
static uint64_t _box_area(struct rn_damage_box_t box);
static uint64_t _region_area(const struct rn_damage_region_t *region);
static void _region_coalesce(struct rn_damage_region_t *region);
static void _combine_repairs(struct rn_damage_region_t *region, uint64_t budget);
static void _history_repair(const struct rn_damage_history_t *history,
                            struct rn_damage_region_t *repair, unsigned missed);

static struct rn_damage_box_t _box_intersect(struct rn_damage_box_t a,
                                             struct rn_damage_box_t b) {
  return (struct rn_damage_box_t){
      a.x1 > b.x1 ? a.x1 : b.x1, a.y1 > b.y1 ? a.y1 : b.y1,
      a.x2 < b.x2 ? a.x2 : b.x2, a.y2 < b.y2 ? a.y2 : b.y2};
}

static struct rn_damage_box_t _box_bounds(struct rn_damage_box_t a,
                                          struct rn_damage_box_t b) {
  return (struct rn_damage_box_t){
      a.x1 < b.x1 ? a.x1 : b.x1, a.y1 < b.y1 ? a.y1 : b.y1,
      a.x2 > b.x2 ? a.x2 : b.x2, a.y2 > b.y2 ? a.y2 : b.y2};
}

static bool _box_nonempty(struct rn_damage_box_t box) {
  return box.x1 < box.x2 && box.y1 < box.y2;
}

static bool _box_merge(struct rn_damage_box_t *a, struct rn_damage_box_t b) {
  bool horizontal =
      a->y1 == b.y1 && a->y2 == b.y2 && (a->x2 == b.x1 || a->x1 == b.x2);
  bool vertical =
      a->x1 == b.x1 && a->x2 == b.x2 && (a->y2 == b.y1 || a->y1 == b.y2);
  if (!horizontal && !vertical)
    return false;

  *a = _box_bounds(*a, b);
  return true;
}

static bool _box_append(struct rn_damage_box_t *boxes, unsigned *n,
                        struct rn_damage_box_t box) {
  if (!_box_nonempty(box))
    return true;

  if (*n == RN_DAMAGE_RECTS)
    return false;

  boxes[(*n)++] = box;
  return true;
}

static bool _box_subtract(struct rn_damage_box_t  box,
                          struct rn_damage_box_t  cut,
                          struct rn_damage_box_t *boxes, unsigned *n) {
  struct rn_damage_box_t common = _box_intersect(box, cut);
  if (!_box_nonempty(common))
    return _box_append(boxes, n, box);

  return _box_append(
             boxes, n,
             (struct rn_damage_box_t){box.x1, box.y1, box.x2, common.y1}) &&
         _box_append(
             boxes, n,
             (struct rn_damage_box_t){box.x1, common.y2, box.x2, box.y2}) &&
         _box_append(boxes, n,
                     (struct rn_damage_box_t){box.x1, common.y1, common.x1,
                                              common.y2}) &&
         _box_append(
             boxes, n,
             (struct rn_damage_box_t){common.x2, common.y1, box.x2, common.y2});
}

static void _region_add(struct rn_damage_region_t *region,
                        struct rn_damage_box_t     box) {
  if (!_box_nonempty(box))
    return;

  region->bounds = region->count ? _box_bounds(region->bounds, box) : box;
  if (region->collapsed) {
    region->boxes[0] = region->bounds;
    return;
  }

  struct rn_damage_box_t scratch[2][RN_DAMAGE_RECTS];
  scratch[0][0] = box;
  unsigned n = 1, index = 0;
  for (unsigned i = 0; i < region->count && n; i++) {
    unsigned next = index ^ 1, count = 0;
    for (unsigned j = 0; j < n; j++) {
      if (!_box_subtract(scratch[index][j], region->boxes[i], scratch[next],
                         &count))
        goto collapse;
    }

    index = next;
    n = count;
  }

  for (unsigned i = 0; i < n; i++) {
    struct rn_damage_box_t piece = scratch[index][i];
    /* adjacent pieces with the same span can share one scissor */
    for (unsigned j = 0; j < region->count;) {
      if (_box_merge(&piece, region->boxes[j])) {
        region->boxes[j] = region->boxes[--region->count];
        j = 0;
      } else {
        j++;
      }
    }

    if (!_box_append(region->boxes, &region->count, piece))
      goto collapse;
  }

  return;

collapse:
  region->boxes[0] = region->bounds;
  region->count = 1;
  region->collapsed = true;
}

static uint64_t _box_area(struct rn_damage_box_t box) {
  return (uint64_t)(box.x2 - box.x1) * (box.y2 - box.y1);
}

static uint64_t _region_area(const struct rn_damage_region_t *region) {
  uint64_t area = 0;
  for (unsigned i = 0; i < region->count; i++)
    area += _box_area(region->boxes[i]);

  return area;
}

static void _region_coalesce(struct rn_damage_region_t *region) {
  if (region->count > 1 && _region_area(region) == _box_area(region->bounds)) {
    region->boxes[0] = region->bounds;
    region->count = 1;
  }
}

/* a few extra pixels across a gap can save replaying a whole batch. the
 * boxes must stay disjoint, or scissor replay would blend some pixels twice. */
static void _combine_repairs(struct rn_damage_region_t *region, uint64_t budget) {
  struct rn_damage_box_t *boxes = region->boxes;
  for (unsigned i = 0; i < region->count; i++) {
    for (unsigned j = i + 1; j < region->count;) {
      struct rn_damage_box_t bounds = _box_bounds(boxes[i], boxes[j]);
      uint64_t area = _box_area(boxes[i]) + _box_area(boxes[j]);
      uint64_t gap = _box_area(bounds) - area;
      if (gap > budget || gap > area / 8) {
        j++;
        continue;
      }

      unsigned k = 0;
      for (; k < region->count; k++) {
        if (k != i && k != j && _box_nonempty(_box_intersect(bounds, boxes[k])))
          break;
      }

      if (k < region->count) {
        j++;
        continue;
      }

      budget -= gap;
      boxes[i] = bounds;
      boxes[j] = boxes[--region->count];
      j = i + 1;
    }
  }
}

static void _history_repair(const struct rn_damage_history_t *history,
                            struct rn_damage_region_t        *repair,
                            unsigned                          missed) {
  for (unsigned i = 0; i < missed; i++) {
    unsigned index =
        (history->next + RN_DAMAGE_HISTORY - 1 - i) % RN_DAMAGE_HISTORY;
    const struct rn_damage_region_t *older = &history->entries[index].region;
    for (unsigned j = 0; j < older->count; j++) {
      _region_add(repair, older->boxes[j]);
    }
  }

  _region_coalesce(repair);
}

void rn_damage_region_full(struct rn_damage_region_t *region, uint32_t width,
                           uint32_t height) {
  region->bounds =
      (struct rn_damage_box_t){0, 0, (int32_t)width, (int32_t)height};
  region->boxes[0] = region->bounds;
  region->count = _box_nonempty(region->bounds);
  region->collapsed = false;
}

bool rn_damage_region_is_full(const struct rn_damage_region_t *region,
                              uint32_t width, uint32_t height) {
  return region->count == 1 && region->bounds.x1 == 0 &&
         region->bounds.y1 == 0 && region->bounds.x2 == (int32_t)width &&
         region->bounds.y2 == (int32_t)height;
}

void rn_damage_region_from_damage(struct rn_damage_region_t *region,
                                  const struct rn_damage_t  *damage,
                                  uint32_t width, uint32_t height) {
  if (!damage) {
    rn_damage_region_full(region, width, height);
    return;
  }

  region->count = 0;
  region->collapsed = false;
  region->bounds = (struct rn_damage_box_t){0};
  const struct rn_damage_box_t canvas = {0, 0, (int32_t)width, (int32_t)height};
  for (size_t i = 0; i < damage->count; i++) {
    const struct rn_damage_rect_t *rect = &damage->rects[i];
    int64_t                        right = (int64_t)rect->x + rect->width;
    int64_t                        bottom = (int64_t)rect->y + rect->height;
    struct rn_damage_box_t         box = {
        rect->x, rect->y, right > INT32_MAX ? INT32_MAX : (int32_t)right,
        bottom > INT32_MAX ? INT32_MAX : (int32_t)bottom};
    _region_add(region, _box_intersect(box, canvas));
    if (rn_damage_region_is_full(region, width, height))
      break;
  }

  _region_coalesce(region);
}

void rn_damage_history_save(struct rn_damage_history_t      *history,
                            const struct rn_damage_region_t *region,
                            uint64_t                         submission) {
  unsigned index = history->next;
  history->entries[index].region = *region;
  history->entries[index].submission = submission;
  history->next = (index + 1) % RN_DAMAGE_HISTORY;
  if (history->count < RN_DAMAGE_HISTORY)
    history->count++;
}

bool rn_damage_history_repair_age(const struct rn_damage_history_t *history,
                                  struct rn_damage_region_t        *repair,
                                  unsigned                          age) {
  if (!age || age - 1 > history->count)
    return false;

  _history_repair(history, repair, age - 1);
  return true;
}

bool rn_damage_history_repair_submission(
    const struct rn_damage_history_t *history,
    struct rn_damage_region_t *repair, uint64_t submission) {
  if (!submission)
    return false;

  for (unsigned i = 0; i < history->count; i++) {
    unsigned index =
        (history->next + RN_DAMAGE_HISTORY - 1 - i) % RN_DAMAGE_HISTORY;
    if (history->entries[index].submission == submission) {
      _history_repair(history, repair, i);
      return true;
    }
  }

  return false;
}

void rn_damage_prepare(struct rn_damage_state_t *damage, uint32_t width,
                       uint32_t height, bool invalidate) {
  struct rn_damage_target_t *target = damage->frame_target;
  if (invalidate || target->width != width || target->height != height) {
    target->width = width;
    target->height = height;
    target->history.count = 0;
  }

  const struct rn_damage_t *input =
      target->history.count && damage->input_set ? &damage->input : NULL;
  rn_damage_region_from_damage(&damage->scene, input, width, height);
  damage->repair = damage->scene;
}

void rn_damage_set_repair_kind(struct rn_damage_state_t *damage) {
  const struct rn_damage_target_t *target = damage->frame_target;
  struct rn_damage_region_t       *repair = &damage->repair;

  /* only widen the repair after merging history. keep the scene exact for
   * future frames and incremental presentation. at 75% coverage a full pass
   * avoids loading and masking the old image for at most a third more pixels. */
  if (repair->count > 1) {
    uint64_t area = _region_area(repair);
    uint64_t pixels = (uint64_t)target->width * target->height;
    if (area >= pixels - pixels / 4)
      rn_damage_region_full(repair, target->width, target->height);
    else if (repair->count <= 16)
      _combine_repairs(repair, area / 8);
  }

  damage->partial =
      !rn_damage_region_is_full(&damage->repair, target->width, target->height);
}

void rn_damage_state_fini(struct rn_state_t *state) {
  struct rn_damage_state_t *damage = state->damage;
  if (!damage)
    return;

  while (damage->targets) {
    struct rn_damage_target_t *target = damage->targets;
    damage->targets = target->next;
    if (target->present.destroy)
      target->present.destroy(target->present.user);

    state->allocator.free(target, state->allocator.ctx);
  }

  state->allocator.free(damage, state->allocator.ctx);
}

rn_result_t rn_set_frame_damage(struct rn_state_t        *state,
                                const struct rn_damage_t *damage) {
  if (!state || (damage && damage->count && !damage->rects))
    return RN_ERROR_INVALID_ARGUMENT;

  if (state->renderer.frame_active ||
      (state->damage && state->damage->frame_target) ||
      (damage && (!state->damage || !state->damage->selected)))
    return RN_ERROR_BAD_STATE;

  if (state->damage) {
    state->damage->input_set = damage != NULL;
    if (damage)
      state->damage->input = *damage;
  }

  return RN_OK;
}

void rn_invalidate_damage(struct rn_state_t *state) {
  if (state && state->damage && state->damage->selected)
    state->damage->selected->history.count = 0;
}

rn_result_t rn_damage_target_create(struct rn_state_t              *state,
                                    const struct rn_present_impl_t *present,
                                    struct rn_damage_target_t     **out) {
  if (!state || !out)
    return RN_ERROR_INVALID_ARGUMENT;

  *out = NULL;
  if (!state->damage || state->renderer.frame_active ||
      (present && state->backend_type != RN_RENDER_BACKEND_OPENGL))
    return RN_ERROR_BAD_STATE;

  struct rn_damage_target_t *target =
      state->allocator.alloc(sizeof(*target), state->allocator.ctx);
  if (!target)
    return RN_ERROR_OUT_OF_MEMORY;

  *target = (struct rn_damage_target_t){.owner = state->damage,
                                        .next = state->damage->targets};
  if (present)
    target->present = *present;

  state->damage->targets = target;
  *out = target;
  return RN_OK;
}

rn_result_t rn_damage_target_set(struct rn_state_t         *state,
                                 struct rn_damage_target_t *target) {
  if (!state || (target && target->owner != state->damage))
    return RN_ERROR_INVALID_ARGUMENT;

  if (!state->damage || state->renderer.frame_active ||
      state->damage->frame_target)
    return RN_ERROR_BAD_STATE;

  if (state->damage->selected != target) {
    if (!target)
      state->damage->selected->history.count = 0;

    state->damage->selected = target;
    state->damage->input_set = false;
  }

  return RN_OK;
}

void rn_damage_target_destroy(struct rn_state_t         *state,
                              struct rn_damage_target_t *target) {
  if (!state || !state->damage || !target || state->renderer.frame_active ||
      state->damage->frame_target || target->owner != state->damage)
    return;

  struct rn_damage_state_t   *damage = state->damage;
  struct rn_damage_target_t **link = &damage->targets;
  while (*link && *link != target) {
    link = &(*link)->next;
  }

  if (!*link)
    return;

  *link = target->next;
  if (damage->selected == target) {
    damage->selected = NULL;
    damage->input_set = false;
  }

  if (target->present.destroy)
    target->present.destroy(target->present.user);

  state->allocator.free(target, state->allocator.ctx);
}

bool rn_frame_skipped(const struct rn_state_t *state) {
  return state && state->damage && state->damage->skipped;
}

bool rn_get_frame_damage_rect(const struct rn_state_t *state, size_t index,
                              struct rn_damage_rect_t *rect) {
  if (!state || !rect || rn_frame_skipped(state))
    return false;

  const struct rn_damage_state_t *damage = state->damage;
  if (damage &&
      (damage->partial || (damage->selected && damage->repair.count))) {
    if (index >= damage->repair.count)
      return false;

    const struct rn_damage_box_t *box = &damage->repair.boxes[index];
    *rect = (struct rn_damage_rect_t){
        box->x1,
        box->y1,
        (uint32_t)((int64_t)box->x2 - box->x1),
        (uint32_t)((int64_t)box->y2 - box->y1),
    };
  } else {
    if (index)
      return false;

    const struct rn_box_u32_t *canvas = &state->renderer.canvas;
    *rect = (struct rn_damage_rect_t){(int32_t)canvas->x, (int32_t)canvas->y,
                                      canvas->width, canvas->height};
  }

  return true;
}

bool rn_damage_intersects(const struct rn_state_t *state,
                          struct rn_rect_t         rect) {
  const struct rn_damage_state_t *damage = state ? state->damage : NULL;
  if (!damage)
    return true;

  if (damage->skipped)
    return false;

  if (!damage->partial)
    return true;

  return rn_damage_first_box(&damage->repair, rect) != NULL;
}

const struct rn_damage_box_t *
rn_damage_first_box(const struct rn_damage_region_t *repair,
                    struct rn_rect_t rect) {
  float right = rect.x + rect.width, bottom = rect.y + rect.height;
  const struct rn_damage_box_t *bounds = &repair->bounds;
  if (!repair->count || rect.x >= bounds->x2 || rect.y >= bounds->y2 ||
      right <= bounds->x1 || bottom <= bounds->y1)
    return NULL;

  if (repair->count == 1)
    return bounds;

  for (unsigned i = 0; i < repair->count; i++) {
    const struct rn_damage_box_t *box = &repair->boxes[i];
    if (rect.x < box->x2 && rect.y < box->y2 && right > box->x1 &&
        bottom > box->y1)
      return box;
  }

  return NULL;
}
