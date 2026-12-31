#include "internal.h"

#include <string.h>

void *rn_surface_alloc(struct rn_state_t *state, size_t size) {
  /* keep the history right after the backend's surface when we need one */
  size_t align = _Alignof(struct rn_damage_history_t);
  size = (size + align - 1) & ~(align - 1);
  size_t total =
      size + (state->damage ? sizeof(struct rn_damage_history_t) : 0);
  struct rn_surface_t *surface =
      state->allocator.alloc(total, state->allocator.ctx);

  if (!surface)
    return NULL;

  memset(surface, 0, total);
  surface->owner = state;
  if (state->damage)
    surface->history = (void *)((char *)surface + size);

  return surface;
}

void rn_surface_register(struct rn_state_t   *state,
                         struct rn_surface_t *surface) {
  surface->next = state->backend.surfaces;
  state->backend.surfaces = surface;
  rn_surface_set_current(state, surface);
}

void rn_surfaces_fini(struct rn_backend_impl_t    *backend,
                      const struct rn_allocator_t *alloc) {
  while (backend->surfaces) {
    struct rn_surface_t *surface = backend->surfaces;
    backend->surfaces = surface->next;
    backend->destroy_surface(backend->ctx, surface, true);
    alloc->free(surface, alloc->ctx);
  }

  backend->surface = NULL;
}

rn_result_t rn_surface_set_current(struct rn_state_t   *state,
                                   struct rn_surface_t *surface) {
  if (!state || (surface && surface->owner != state))
    return RN_ERROR_INVALID_ARGUMENT;

  if (!state->renderer_init || rn_frame_busy(state))
    return RN_ERROR_BAD_STATE;

  if (state->backend.surface == surface)
    return RN_OK;

  state->backend.surface = surface;
  if (state->damage) {
    /* pending rectangles belong to the previous output */
    state->damage->input_set = false;
    state->damage->partial = false;
    state->damage->repair.count = 0;
  }

  return RN_OK;
}

rn_result_t rn_surface_destroy(struct rn_state_t   *state,
                               struct rn_surface_t *surface) {
  if (!state || !surface || surface->owner != state)
    return RN_ERROR_INVALID_ARGUMENT;

  if (!state->renderer_init || rn_frame_busy(state))
    return RN_ERROR_BAD_STATE;

  struct rn_backend_impl_t *backend = &state->backend;
  struct rn_surface_t     **link = &backend->surfaces;
  while (*link && *link != surface)
    link = &(*link)->next;

  if (!*link)
    return RN_ERROR_INVALID_ARGUMENT;

  backend->busy = true;
  rn_result_t result = backend->destroy_surface(backend->ctx, surface, false);
  backend->busy = false;

  if (result != RN_OK)
    return result;

  *link = surface->next;
  if (backend->surface == surface)
    rn_surface_set_current(state, NULL);

  state->allocator.free(surface, state->allocator.ctx);
  return RN_OK;
}

bool rn_surface_supports_partial_present(const struct rn_surface_t *surface) {
  return surface && surface->history && surface->partial_present;
}

bool rn_frame_presented_with_damage(const struct rn_state_t *state) {
  return state && state->damage && state->damage->presented_with_damage;
}
