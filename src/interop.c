#include "internal.h"

rn_result_t rn_image_from_dmabuf(struct rn_state_t             *state,
                                 const struct rn_dmabuf_desc_t *desc,
                                 struct rn_image_t             *image) {
  if (!state || !desc || !image || image->width || image->height ||
      !desc->width || !desc->height || !desc->plane_count ||
      desc->plane_count > RN_DMABUF_MAX_PLANES || desc->acquire_fence_fd < -1)
    return RN_ERROR_INVALID_ARGUMENT;

  for (uint32_t i = 0; i < desc->plane_count; i++) {
    if (desc->planes[i].fd < 0 || !desc->planes[i].stride)
      return RN_ERROR_INVALID_ARGUMENT;
  }

  if (state->renderer.frame_active)
    return RN_ERROR_BAD_STATE;

  if (!state->backend.from_dmabuf)
    return RN_ERROR_BACKEND;

  return state->backend.from_dmabuf(state, desc, image);
}

rn_result_t rn_image_acquire_dmabuf(struct rn_state_t       *state,
                                    const struct rn_image_t *image,
                                    int                      acquire_fence_fd) {
  if (!state || !image || !image->width || !image->height ||
      image->storage != RN_IMAGE_DEDICATED || acquire_fence_fd < -1)
    return RN_ERROR_INVALID_ARGUMENT;

  if (state->renderer.frame_active)
    return RN_ERROR_BAD_STATE;

  if (!state->backend.acquire_dmabuf)
    return RN_ERROR_BACKEND;

  return state->backend.acquire_dmabuf(state, image, acquire_fence_fd);
}

rn_result_t rn_image_upload_shm(struct rn_state_t          *state,
                                const struct rn_shm_desc_t *desc,
                                const struct rn_box_u32_t  *regions,
                                size_t count, struct rn_image_t *image) {
  if (!state || !desc || !image || !desc->data || !desc->width ||
      !desc->height || (uint64_t)desc->width * 4 > desc->stride ||
      (uint64_t)(desc->height - 1) * desc->stride + (uint64_t)desc->width * 4 >
          desc->size)
    return RN_ERROR_INVALID_ARGUMENT;

  if (state->renderer.frame_active)
    return RN_ERROR_BAD_STATE;

  if (!state->backend.upload_shm)
    return RN_ERROR_BACKEND;

  const struct rn_box_u32_t full = {0, 0, desc->width, desc->height};
  if (!regions) {
    regions = &full;
    count = 1;
  }

  if (!image->width && !image->height) {
    if (count != 1 || regions[0].x || regions[0].y ||
        regions[0].width != desc->width || regions[0].height != desc->height)
      return RN_ERROR_INVALID_ARGUMENT;
  } else if (image->storage != RN_IMAGE_DEDICATED ||
             image->width != desc->width || image->height != desc->height ||
             image->opaque != desc->opaque) {
    return RN_ERROR_INVALID_ARGUMENT;
  }

  /* check every region before we change any pixels */
  for (size_t i = 0; i < count; i++) {
    const struct rn_box_u32_t *box = &regions[i];
    if (!box->width || !box->height || box->x >= desc->width ||
        box->y >= desc->height || box->width > desc->width - box->x ||
        box->height > desc->height - box->y)
      return RN_ERROR_INVALID_ARGUMENT;
  }

  return state->backend.upload_shm(state, desc, regions, count, image);
}

rn_result_t rn_export_render_fence(struct rn_state_t *state, int *fd) {
  if (!fd)
    return RN_ERROR_INVALID_ARGUMENT;

  *fd = -1;
  if (!state)
    return RN_ERROR_INVALID_ARGUMENT;

  if (state->renderer.frame_active)
    return RN_ERROR_BAD_STATE;

  if (!state->backend.export_fence)
    return RN_ERROR_BACKEND;

  int         exported = -1;
  rn_result_t result = state->backend.export_fence(state, &exported);
  if (result == RN_OK)
    *fd = exported;

  return result;
}
