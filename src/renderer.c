#include "src/profiling.h"
/*
 * Copyright (c) 2026 Luca Machiedo
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#include "src/internal.h"
#include "src/log.h"
#include <math.h>
#include <stdlib.h>

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define RN_SUBSYS_NAME "RENDERER"

#define RN_RENDERER_CHECK(result)                                              \
  do {                                                                         \
    rn_result_t check_result = (result);                                       \
    if (check_result != RN_OK)                                                 \
      return check_result;                                                     \
  } while (0)

struct rn_instance_queue_t {
  /* leave room before the first draw for a batched clear */
  struct rn_quad_instance_t
      instances[RN_RENDERER_MAX_INSTANCES + RN_STENCIL_DAMAGE_THRESHOLD];
  /* we only need room for one new texture per instance, so each batch
   * can start storing its textures at its first instance */
  rn_texture_handle_t       textures[RN_RENDERER_MAX_INSTANCES];
  rn_buffer_handle_t       *buffers;
  size_t                    count;
  size_t                    used;
};

static rn_result_t _submit_instance(struct rn_state_t               *state,
                                    const struct rn_quad_instance_t *instance,
                                    rn_pipeline_handle_t             pipeline,
                                    rn_texture_handle_t              texture,
                                    bool                             opaque);
static rn_result_t _flush(struct rn_state_t *state);
static rn_result_t _configure_draw(struct rn_state_t   *state,
                                   rn_pipeline_handle_t pipeline,
                                   rn_buffer_handle_t   instances);
static bool _valid_pixels(uint32_t width, uint32_t height, size_t byte_count);

static bool _atlas_find(struct rn_renderer_t *renderer,
                        struct rn_atlas_rect_t *rect, uint32_t *layer,
                        size_t *index);
static rn_result_t _atlas_reserve(struct rn_allocator_t *allocator,
                                  struct rn_atlas_layer_t *atlas);
static void _atlas_commit(struct rn_atlas_layer_t *atlas, size_t index,
                          struct rn_atlas_rect_t rect);
static void _atlas_free(struct rn_atlas_layer_t *atlas, size_t index);
static void _atlas_collect(struct rn_renderer_t *renderer);

static const struct rn_buffer_desc_t _instance_desc = {
    .target = RN_BUFFER_VERTEX,
    .usage = RN_BUFFER_DYNAMIC,
    .size = sizeof(struct rn_quad_instance_t) * RN_RENDERER_MAX_INSTANCES,
};

static const struct rn_quad_vertex_t _quad_vertices[4] = {
    {{0.0f, 0.0f}, {0.0f, 0.0f}},
    {{1.0f, 0.0f}, {1.0f, 0.0f}},
    {{1.0f, 1.0f}, {1.0f, 1.0f}},
    {{0.0f, 1.0f}, {0.0f, 1.0f}},
};

static const uint32_t _quad_indices[6] = {0, 1, 2, 0, 2, 3};

static const struct rn_vertex_attribute_t _vertex_attributes[] = {
    {.location = 0, .offset = 0, .format = RN_VERTEX_FLOAT32X2},
    {.location = 1, .offset = 8, .format = RN_VERTEX_FLOAT32X2},
};

static const struct rn_vertex_attribute_t _instance_attributes[] = {
    {.location = 2, .offset = 0, .format = RN_VERTEX_FLOAT32X4},
    {.location = 3, .offset = 16, .format = RN_VERTEX_FLOAT32X4},
    {.location = 4, .offset = 32, .format = RN_VERTEX_FLOAT32X4},
    {.location = 5, .offset = 48, .format = RN_VERTEX_FLOAT32X4},
};

static const struct rn_vertex_buffer_layout_t _layouts[] = {
    {.binding = 0,
     .stride = sizeof(struct rn_quad_vertex_t),
     .step_mode = RN_STEP_VERTEX,
     .attributes = _vertex_attributes,
     .attribute_count =
         sizeof(_vertex_attributes) / sizeof(_vertex_attributes[0])},
    {.binding = 1,
     .stride = sizeof(struct rn_quad_instance_t),
     .step_mode = RN_STEP_INSTANCE,
     .attributes = _instance_attributes,
     .attribute_count =
         sizeof(_instance_attributes) / sizeof(_instance_attributes[0])},
};

static rn_result_t _submit_instance(struct rn_state_t               *state,
                                    const struct rn_quad_instance_t *instance,
                                    rn_pipeline_handle_t             pipeline,
                                    rn_texture_handle_t              texture,
                                    bool                             opaque) {
  RN_PROFILE_SCOPE();
  struct rn_renderer_t *renderer = &state->renderer;

  if (!renderer->frame_active)
    return RN_ERROR_BAD_STATE;

  if (state->damage && state->damage->skipped)
    return RN_OK;

  if (state->damage && state->damage->partial) {
    const float *r = instance->rect;
    const struct rn_damage_box_t *box = rn_damage_first_box(
        &state->damage->repair, (struct rn_rect_t){r[0], r[1], r[2], r[3]});
    if (!box)
      return RN_OK;

    /* remember whether any quad crosses a repair edge while we have the
     * box handy. that saves walking the instances again at flush time. */
    if (!renderer->needs_scissor &&
        !(r[0] >= box->x1 && r[1] >= box->y1 && r[2] >= 0 && r[3] >= 0 &&
          r[0] + r[2] <= box->x2 && r[1] + r[3] <= box->y2))
      renderer->needs_scissor = true;
  }

  if (renderer->instance_count >= RN_RENDERER_MAX_INSTANCES)
    RN_RENDERER_CHECK(_flush(state));

  struct rn_draw_batch_t *batch = NULL;
  uint32_t                texture_slot = 0;

  if (renderer->batch_count) {
    struct rn_draw_batch_t *last =
        &renderer->batches[renderer->batch_count - 1];

    if (last->pipeline == pipeline && last->opaque == opaque) {
      /* merge batches by pipeline */

      if ((pipeline == renderer->atlas_pipeline ||
           pipeline == renderer->atlas_premultiplied_pipeline)) {
        /* atlas instances all share the same texture, so we can just merge */
        batch = last;

      } else {
        /* find if we already have the texture in the last batch */

        for (uint32_t slot = 0; slot < last->texture_count; slot++) {

          if (last->textures[slot] == texture) {
            batch = last;
            texture_slot = slot;
            break;
          }
        }

        /* insert the texture into the last batch if we have space */

        struct rn_backend_impl_t *backend = &state->backend;

        if (!batch && last->texture_count < backend->texture_slots &&
            (!backend->textures_compatible ||
             backend->textures_compatible(backend->ctx, last->textures[0],
                                          texture))) {
          texture_slot = last->texture_count;
          last->textures[last->texture_count++] = texture;
          batch = last;
        }
      }
    }
  }

  if (!batch) {

    /* make new batch */
    batch = &renderer->batches[renderer->batch_count++];

    struct rn_instance_queue_t *queue = (void *)renderer->instances;

    *batch = (struct rn_draw_batch_t){
        .pipeline = pipeline,
        .textures = &queue->textures[renderer->instance_count],
        .first_instance = renderer->instance_count,
        .opaque = opaque,
    };

    if ((pipeline == renderer->dedicated_pipeline ||
         pipeline == renderer->dedicated_premultiplied_pipeline)) {
      batch->textures[0] = texture;
      batch->texture_count = 1;

    } else {
      batch->textures[0] = renderer->atlas_texture;
      batch->texture_count = 1;
    }
  }

  struct rn_quad_instance_t queued = *instance;

  /* params.x selects the sampler2D slot for dedicated images. */

  if ((pipeline == renderer->dedicated_pipeline ||
       pipeline == renderer->dedicated_premultiplied_pipeline))
    queued.params[0] = (float)texture_slot;

  renderer->instances[RN_STENCIL_DAMAGE_THRESHOLD + renderer->instance_count++] =
      queued;
  batch->instance_count++;

  return RN_OK;
}

static rn_result_t _flush(struct rn_state_t *state) {
  RN_PROFILE_SCOPE_NAMED("Runara: submit draws");
  struct rn_renderer_t     *renderer = &state->renderer;
  struct rn_backend_impl_t *backend = &state->backend;

  struct rn_quad_instance_t *data =
      renderer->instances + RN_STENCIL_DAMAGE_THRESHOLD;
  bool clipped = false;
  if (renderer->clear_pending) {
    /* the atlas draw already clips to the repair region. let it paint
     * the background too, without moving any of the queued instances. */
    struct rn_draw_batch_t *batch = renderer->batches;
    if (renderer->batch_count == 1 && !batch->opaque &&
        batch->pipeline == renderer->atlas_pipeline &&
        renderer->canvas.width == state->damage->frame_target->width &&
        renderer->canvas.height == state->damage->frame_target->height &&
        renderer->instance_count < RN_RENDERER_MAX_INSTANCES) {
      const struct rn_damage_region_t *repair = &state->damage->repair;
      /* if every quad already fits a single repair box, just split the
       * clear and submit the batch once for all the boxes. */
      clipped = !renderer->needs_scissor &&
                repair->count <= RN_RENDERER_MAX_INSTANCES -
                                     renderer->instance_count;

      struct rn_color_t color = renderer->clear;
      unsigned          clears = clipped ? repair->count : 1;
      data -= clears;
      for (unsigned i = 0; i < clears; i++) {
        struct rn_damage_box_t box = clipped ? repair->boxes[i] : repair->bounds;
        data[i] = (struct rn_quad_instance_t){
            .rect = {box.x1, box.y1, box.x2 - box.x1, box.y2 - box.y1},
            .color = {color.r, color.g, color.b, color.a},
        };
      }

      renderer->instance_count += clears;
      batch->instance_count += clears;
    } else {
      RN_RENDERER_CHECK(backend->clear_color(backend->ctx, renderer->clear));
    }

    renderer->clear_pending = false;
  }

  if (!renderer->instance_count)
    return RN_OK;

  struct rn_instance_queue_t *queue = (void *)renderer->instances;
  rn_buffer_handle_t          instances = renderer->instance_buffer;

  /* Vulkan reads the buffers when the frame runs, so each chunk needs its own */
  if (state->backend_type == RN_RENDER_BACKEND_VULKAN && queue->used) {
    size_t index = queue->used - 1;
    if (index == queue->count) {
      struct rn_allocator_t *allocator = &state->allocator;
      rn_buffer_handle_t *buffers = allocator->realloc(
          queue->buffers, (index + 1) * sizeof(*buffers), allocator->ctx);

      if (!buffers)
        return RN_ERROR_OUT_OF_MEMORY;

      queue->buffers = buffers;
      RN_RENDERER_CHECK(backend->create_buffer(backend->ctx, &_instance_desc,
                                               &buffers[index]));
      queue->count++;
    }

    instances = queue->buffers[index];
  }

  RN_RENDERER_CHECK(backend->write_buffer(
      backend->ctx, instances, 1, 0, data,
      sizeof(*renderer->instances) * renderer->instance_count));

  rn_pipeline_handle_t active_pipeline = RN_INVALID_HANDLE;

  for (uint32_t i = 0; i < renderer->batch_count; i++) {
    const struct rn_draw_batch_t *batch = &renderer->batches[i];
    rn_pipeline_handle_t pipeline = batch->pipeline;

    /* keep the multi-texture pipeline if it's already bound for this batch */
    if (pipeline != active_pipeline && backend->single_texture_batches &&
        batch->texture_count == 1) {
      if (pipeline == renderer->dedicated_pipeline)
        pipeline = renderer->dedicated_single_pipeline;
      else if (pipeline == renderer->dedicated_premultiplied_pipeline)
        pipeline = renderer->dedicated_single_premultiplied_pipeline;
    }

    if (pipeline != active_pipeline) {
      RN_RENDERER_CHECK(_configure_draw(state, pipeline, instances));
      active_pipeline = pipeline;
    }

    for (uint32_t slot = 0; slot < batch->texture_count; slot++)
      RN_RENDERER_CHECK(
          backend->set_texture(backend->ctx, slot, batch->textures[slot]));

    const struct rn_draw_indexed_instanced_t draw = {
        .clipped = clipped,
        .index_count = 6,
        .opaque = batch->opaque,
        .index_offset = 0,
        .vertex_offset = 0,
        .instance_count = batch->instance_count,
        .instance_offset = batch->first_instance,
    };

    RN_RENDERER_CHECK(backend->draw_indexed_instanced(backend->ctx, &draw));
  }

  queue->used++;
  renderer->clear.a = 0;
  renderer->instance_count = 0;
  renderer->batch_count = 0;
  return RN_OK;
}

static rn_result_t _configure_draw(struct rn_state_t   *state,
                                   rn_pipeline_handle_t pipeline,
                                   rn_buffer_handle_t   instances) {
  RN_PROFILE_SCOPE();
  struct rn_backend_impl_t *backend = &state->backend;
  struct rn_renderer_t     *renderer = &state->renderer;

  RN_RENDERER_CHECK(backend->set_pipeline(backend->ctx, pipeline));

  /* The GL backend clears its tracked buffer bindings on set_pipeline(). */
  RN_RENDERER_CHECK(
      backend->set_vertex_buffer(backend->ctx, renderer->vertex_buffer, 0));
  RN_RENDERER_CHECK(
      backend->set_vertex_buffer(backend->ctx, instances, 1));
  RN_RENDERER_CHECK(
      backend->set_index_buffer(backend->ctx, renderer->index_buffer));

  RN_RENDERER_CHECK(backend->set_uniform_2f(
      backend->ctx, pipeline, "u_screen_size", (float)renderer->canvas.width,
      (float)renderer->canvas.height));

  return RN_OK;
}

static bool _valid_pixels(uint32_t width, uint32_t height, size_t byte_count) {
  RN_PROFILE_SCOPE();

  if (!width || !height || (size_t)width > SIZE_MAX / 4u / height)
    return false;

  return byte_count >= (size_t)width * height * 4u;
}

static bool _atlas_find(struct rn_renderer_t *renderer,
                        struct rn_atlas_rect_t *rect, uint32_t *layer,
                        size_t *index) {
  uint32_t best = UINT32_MAX;
  *layer = RN_RENDERER_ATLAS_LAYERS;
  rect->x = 0;
  rect->y = 0;

  for (uint32_t i = 0; i < RN_RENDERER_ATLAS_LAYERS; i++) {
    const struct rn_atlas_layer_t *atlas = &renderer->atlas_layers[i];

    /* only open a fresh layer if none of the others has room */
    if (!atlas->live_count) {
      if (*layer == RN_RENDERER_ATLAS_LAYERS) {
        *layer = i;
        *index = 0;
      }

      continue;
    }

    for (size_t j = 0; j < atlas->free_count; j++) {
      const struct rn_atlas_rect_t gap = atlas->rects[j];
      if (gap.width < rect->width || gap.height < rect->height)
        continue;

      /* keep the tightest fit along one edge, then the other */
      uint32_t dx = gap.width - rect->width;
      uint32_t dy = gap.height - rect->height;
      uint32_t score = dx < dy ? (dx << 16) | dy : (dy << 16) | dx;
      if (score >= best)
        continue;

      best = score;
      *layer = i;
      *index = j;
      rect->x = gap.x;
      rect->y = gap.y;
      if (!score)
        return true;
    }
  }

  return *layer < RN_RENDERER_ATLAS_LAYERS;
}

static rn_result_t _atlas_reserve(struct rn_allocator_t *allocator,
                                  struct rn_atlas_layer_t *atlas) {
  /* one gap can turn into two gaps and a live image */
  if (atlas->capacity >= atlas->free_count + atlas->live_count + 2)
    return RN_OK;

  size_t capacity = atlas->capacity ? atlas->capacity * 2 : 32;
  struct rn_atlas_rect_t *rects = allocator->realloc(
      atlas->rects, capacity * sizeof(*rects), allocator->ctx);
  if (!rects)
    return RN_ERROR_OUT_OF_MEMORY;

  /* free rectangles grow from the front and live ones from the back.
   * this way releasing an image never needs an allocation */
  if (atlas->live_count)
    memmove(rects + capacity - atlas->live_count,
            rects + atlas->capacity - atlas->live_count,
            atlas->live_count * sizeof(*rects));

  atlas->rects = rects;
  atlas->capacity = capacity;
  return RN_OK;
}

static void _atlas_commit(struct rn_atlas_layer_t *atlas, size_t index,
                          struct rn_atlas_rect_t rect) {
  struct rn_atlas_rect_t gap = {
      .width = RN_RENDERER_ATLAS_WIDTH,
      .height = RN_RENDERER_ATLAS_HEIGHT,
  };

  if (atlas->live_count) {
    gap = atlas->rects[index];
    atlas->rects[index] = atlas->rects[--atlas->free_count];
  }

  uint16_t dx = gap.width - rect.width;
  uint16_t dy = gap.height - rect.height;

  /* keep the longer leftover edge intact for the next image */
  if (dx)
    atlas->rects[atlas->free_count++] = (struct rn_atlas_rect_t){
        .x = rect.x + rect.width,
        .y = rect.y,
        .width = dx,
        .height = dx > dy ? gap.height : rect.height,
    };

  if (dy)
    atlas->rects[atlas->free_count++] = (struct rn_atlas_rect_t){
        .x = rect.x,
        .y = rect.y + rect.height,
        .width = dx > dy ? rect.width : gap.width,
        .height = dy,
    };

  atlas->rects[atlas->capacity - ++atlas->live_count] = rect;
}

static void _atlas_free(struct rn_atlas_layer_t *atlas, size_t index) {
  struct rn_atlas_rect_t rect = atlas->rects[index];
  atlas->rects[index] = atlas->rects[atlas->capacity - atlas->live_count];
  atlas->live_count--;

  if (!atlas->live_count) {
    atlas->free_count = 0;
    return;
  }

  /* joining one pair can line up another edge */
  for (size_t i = 0; i < atlas->free_count;) {
    struct rn_atlas_rect_t gap = atlas->rects[i];
    if (gap.y == rect.y && gap.height == rect.height &&
        (gap.x + gap.width == rect.x || rect.x + rect.width == gap.x)) {
      if (gap.x < rect.x)
        rect.x = gap.x;

      rect.width += gap.width;
    } else if (gap.x == rect.x && gap.width == rect.width &&
               (gap.y + gap.height == rect.y || rect.y + rect.height == gap.y)) {
      if (gap.y < rect.y)
        rect.y = gap.y;

      rect.height += gap.height;
    } else {
      i++;
      continue;
    }

    atlas->rects[i] = atlas->rects[--atlas->free_count];
    i = 0;
  }

  rect.pending = false;
  atlas->rects[atlas->free_count++] = rect;
}

static void _atlas_collect(struct rn_renderer_t *renderer) {
  for (uint32_t i = 0; i < RN_RENDERER_ATLAS_LAYERS; i++) {
    struct rn_atlas_layer_t *atlas = &renderer->atlas_layers[i];
    if (!atlas->pending)
      continue;

    for (size_t j = atlas->capacity - atlas->live_count; j < atlas->capacity;
         j++) {
      if (atlas->rects[j].pending)
        _atlas_free(atlas, j);
    }

    atlas->pending = false;
  }

  renderer->atlas_pending = false;
}

rn_result_t rn_renderer_init(struct rn_state_t *state) {
  RN_PROFILE_SCOPE();

  if (!state)
    return RN_ERROR_INVALID_ARGUMENT;

  struct rn_renderer_t     *renderer = &state->renderer;
  struct rn_backend_impl_t *backend = &state->backend;
  struct rn_allocator_t    *allocator = &state->allocator;

  if (renderer->initialized)
    return RN_ERROR_BAD_STATE;

  if (!backend->create_buffer || !backend->create_pipeline ||
      !backend->create_texture_array || !backend->texture_slots ||
      !allocator->alloc || !allocator->free)
    return RN_ERROR_BAD_STATE;

  RN_TRACE(state->log, "initializing 2D renderer (instances per chunk=%u)",
           (unsigned)RN_RENDERER_MAX_INSTANCES);

  memset(renderer, 0, sizeof(*renderer));
  renderer->canvas = backend->initial_canvas;
  renderer->vertex_buffer = RN_INVALID_HANDLE;
  renderer->index_buffer = RN_INVALID_HANDLE;
  renderer->instance_buffer = RN_INVALID_HANDLE;
  renderer->atlas_pipeline = RN_INVALID_HANDLE;
  renderer->dedicated_pipeline = RN_INVALID_HANDLE;
  renderer->atlas_premultiplied_pipeline = RN_INVALID_HANDLE;
  renderer->dedicated_premultiplied_pipeline = RN_INVALID_HANDLE;
  renderer->dedicated_single_pipeline = RN_INVALID_HANDLE;
  renderer->dedicated_single_premultiplied_pipeline = RN_INVALID_HANDLE;
  renderer->atlas_texture = RN_INVALID_HANDLE;

  struct rn_instance_queue_t *queue =
      allocator->alloc(sizeof(*queue), allocator->ctx);
  if (queue) {
    queue->buffers = NULL;
    queue->count = 0;
    renderer->instances = queue->instances;
  }


  renderer->batches = allocator->alloc(
      sizeof(*renderer->batches) * RN_RENDERER_MAX_INSTANCES, allocator->ctx);

  if (!renderer->instances || !renderer->batches)
    goto allocation_failed;

  RN_TRACE(state->log, "allocated instance and draw batch storage");

  const struct rn_buffer_desc_t vertex_desc = {.target = RN_BUFFER_VERTEX,
                                               .usage = RN_BUFFER_STATIC,
                                               .size = sizeof(_quad_vertices),
                                               .data = _quad_vertices};

  const struct rn_buffer_desc_t index_desc = {.target = RN_BUFFER_INDEX,
                                              .usage = RN_BUFFER_STATIC,
                                              .size = sizeof(_quad_indices),
                                              .data = _quad_indices};

  rn_result_t result = backend->create_buffer(backend->ctx, &vertex_desc,
                                              &renderer->vertex_buffer);

  if (result != RN_OK)
    goto failed;

  result = backend->create_buffer(backend->ctx, &index_desc,
                                  &renderer->index_buffer);

  if (result != RN_OK)
    goto failed;

  result = backend->create_buffer(backend->ctx, &_instance_desc,
                                  &renderer->instance_buffer);

  if (result != RN_OK)
    goto failed;

  RN_TRACE(state->log,
           "created shared quad buffers (vertex=%u, index=%u, instances=%u)",
           (unsigned)renderer->vertex_buffer, (unsigned)renderer->index_buffer,
           (unsigned)renderer->instance_buffer);

  const struct rn_uniform_binding_t atlas_uniforms[] = {
      {.name = "u_texture_array",
       .type = RN_UNIFORM_SAMPLER_2D_ARRAY,
       .stage = RN_SHADER_FRAGMENT,
       .binding = 0},
      {.name = "u_screen_size",
       .type = RN_UNIFORM_VEC2,
       .stage = RN_SHADER_VERTEX},
  };

  const struct rn_uniform_binding_t dedicated_uniforms[] = {
      {.name = "u_textures[0]",
       .type = RN_UNIFORM_SAMPLERS_2D,
       .stage = RN_SHADER_FRAGMENT},
      {.name = "u_screen_size",
       .type = RN_UNIFORM_VEC2,
       .stage = RN_SHADER_VERTEX},
  };

  const struct rn_pipeline_desc_t atlas_desc = {
      .shader = RN_PIPELINE_UI_QUAD_ATLAS,
      .blend = RN_BLEND_STRAIGHT_ALPHA,
      .depth_test = false,
      .vertex_bindings = _layouts,
      .vertex_binding_count = sizeof(_layouts) / sizeof(_layouts[0]),
      .uniform_bindings = atlas_uniforms,
      .uniform_binding_count =
          sizeof(atlas_uniforms) / sizeof(atlas_uniforms[0]),
  };

  const struct rn_pipeline_desc_t dedicated_desc = {
      .shader = RN_PIPELINE_UI_QUAD_DEDICATED,
      .blend = RN_BLEND_STRAIGHT_ALPHA,
      .depth_test = false,
      .vertex_bindings = _layouts,
      .vertex_binding_count = sizeof(_layouts) / sizeof(_layouts[0]),
      .uniform_bindings = dedicated_uniforms,
      .uniform_binding_count =
          sizeof(dedicated_uniforms) / sizeof(dedicated_uniforms[0]),
  };

  result = backend->create_pipeline(backend->ctx, &atlas_desc,
                                    &renderer->atlas_pipeline);

  if (result != RN_OK)
    goto failed;

  result = backend->create_pipeline(backend->ctx, &dedicated_desc,
                                    &renderer->dedicated_pipeline);

  if (result != RN_OK)
    goto failed;

  struct rn_pipeline_desc_t premultiplied = atlas_desc;
  premultiplied.blend = RN_BLEND_PREMULTIPLIED_ALPHA;
  result = backend->create_pipeline(backend->ctx, &premultiplied,
                                    &renderer->atlas_premultiplied_pipeline);

  if (result != RN_OK)
    goto failed;

  premultiplied = dedicated_desc;
  premultiplied.blend = RN_BLEND_PREMULTIPLIED_ALPHA;
  result =
      backend->create_pipeline(backend->ctx, &premultiplied,
                               &renderer->dedicated_premultiplied_pipeline);

  if (result != RN_OK)
    goto failed;

  RN_TRACE(
      state->log,
      "created atlas and dedicated-texture pipelines (atlas=%u, dedicated=%u)",
      (unsigned)renderer->atlas_pipeline,
      (unsigned)renderer->dedicated_pipeline);

  if (backend->single_texture_batches) {
    struct rn_pipeline_desc_t single = dedicated_desc;
    single.shader = RN_PIPELINE_UI_QUAD_DEDICATED_SINGLE;
    result = backend->create_pipeline(backend->ctx, &single,
                                      &renderer->dedicated_single_pipeline);
    if (result != RN_OK)
      goto failed;
    single.blend = RN_BLEND_PREMULTIPLIED_ALPHA;
    result = backend->create_pipeline(
        backend->ctx, &single,
        &renderer->dedicated_single_premultiplied_pipeline);
    if (result != RN_OK)
      goto failed;
  }

  const struct rn_texture_array_desc_t texture_desc = {
      .width = RN_RENDERER_ATLAS_WIDTH,
      .height = RN_RENDERER_ATLAS_HEIGHT,
      .layers = RN_RENDERER_ATLAS_LAYERS,
      .format = RN_TEXTURE_RGBA8,
  };

  result = backend->create_texture_array(backend->ctx, &texture_desc,
                                         &renderer->atlas_texture);

  if (result != RN_OK)
    goto failed;

  renderer->initialized = true;

  RN_TRACE(state->log, "created RGBA8 atlas texture %u (%ux%u, %u layers)",
           (unsigned)renderer->atlas_texture, (unsigned)RN_RENDERER_ATLAS_WIDTH,
           (unsigned)RN_RENDERER_ATLAS_HEIGHT,
           (unsigned)RN_RENDERER_ATLAS_LAYERS);

  RN_TRACE(state->log, "2D renderer ready (dedicated texture slots=%u)",
           (unsigned)backend->texture_slots);

  return RN_OK;

allocation_failed:
  result = RN_ERROR_OUT_OF_MEMORY;
failed:
  RN_TRACE(state->log,
           "renderer initialization failed (result=%d); cleaning up",
           (int)result);
  rn_renderer_fini(state);
  return result;
}

void rn_renderer_fini(struct rn_state_t *state) {
  RN_PROFILE_SCOPE();

  if (!state)
    return;

  struct rn_renderer_t     *renderer = &state->renderer;
  struct rn_backend_impl_t *backend = &state->backend;
  struct rn_allocator_t    *allocator = &state->allocator;

  if (renderer->initialized || renderer->instances || renderer->batches)
    RN_TRACE(state->log, "tearing down 2D renderer and owned GPU resources");

  if (backend->destroy_texture && renderer->atlas_texture != RN_INVALID_HANDLE)
    backend->destroy_texture(state, renderer->atlas_texture);

  if (backend->destroy_pipeline) {
    if (renderer->dedicated_single_pipeline != RN_INVALID_HANDLE)
      backend->destroy_pipeline(backend->ctx,
                                renderer->dedicated_single_pipeline);
    if (renderer->dedicated_single_premultiplied_pipeline != RN_INVALID_HANDLE)
      backend->destroy_pipeline(
          backend->ctx, renderer->dedicated_single_premultiplied_pipeline);

    if (renderer->atlas_premultiplied_pipeline != RN_INVALID_HANDLE)
      backend->destroy_pipeline(backend->ctx,
                                renderer->atlas_premultiplied_pipeline);

    if (renderer->dedicated_premultiplied_pipeline != RN_INVALID_HANDLE)
      backend->destroy_pipeline(backend->ctx,
                                renderer->dedicated_premultiplied_pipeline);

    if (renderer->atlas_pipeline != RN_INVALID_HANDLE)
      backend->destroy_pipeline(backend->ctx, renderer->atlas_pipeline);

    if (renderer->dedicated_pipeline != RN_INVALID_HANDLE)
      backend->destroy_pipeline(backend->ctx, renderer->dedicated_pipeline);
  }

  if (backend->destroy_buffer) {

    if (renderer->vertex_buffer != RN_INVALID_HANDLE)
      backend->destroy_buffer(backend->ctx, renderer->vertex_buffer);

    if (renderer->index_buffer != RN_INVALID_HANDLE)
      backend->destroy_buffer(backend->ctx, renderer->index_buffer);

    if (renderer->instance_buffer != RN_INVALID_HANDLE)
      backend->destroy_buffer(backend->ctx, renderer->instance_buffer);
  }

  if (allocator->free) {

    if (renderer->instances) {
      struct rn_instance_queue_t *queue = (void *)renderer->instances;

      for (size_t i = 0; i < queue->count; i++)
        backend->destroy_buffer(backend->ctx, queue->buffers[i]);

      if (queue->buffers)
        allocator->free(queue->buffers, allocator->ctx);

      allocator->free(queue, allocator->ctx);
    }

    if (renderer->batches)
      allocator->free(renderer->batches, allocator->ctx);
  }

  for (struct rn_atlas_client_t *client = renderer->atlas_clients; client;
       client = client->next)
    client->state = NULL;

  for (uint32_t i = 0; i < RN_RENDERER_ATLAS_LAYERS; i++) {
    if (renderer->atlas_layers[i].rects)
      allocator->free(renderer->atlas_layers[i].rects, allocator->ctx);
  }

  memset(renderer, 0, sizeof(*renderer));

  RN_TRACE(state->log, "2D renderer teardown complete");
}

rn_result_t rn_begin(struct rn_state_t *state) {
  RN_PROFILE_SCOPE();

  if (!state)
    return RN_ERROR_INVALID_ARGUMENT;

  struct rn_renderer_t     *renderer = &state->renderer;
  struct rn_backend_impl_t *backend = &state->backend;

  if (!renderer->initialized || rn_frame_busy(state))
    return RN_ERROR_BAD_STATE;

  if (state->damage) {
    state->damage->partial = false;
    state->damage->skipped = false;
    state->damage->presented_with_damage = false;
    state->damage->frame_target = backend->surface;
  }

  backend->busy = true;
  rn_result_t result =
      backend->begin_frame(backend, renderer->canvas.x, renderer->canvas.y,
                           renderer->canvas.width, renderer->canvas.height);
  backend->busy = false;

  if (state->damage) {
    state->damage->input_set = false;
    if (result != RN_OK)
      state->damage->frame_target = NULL;
  }

  RN_RENDERER_CHECK(result);

  struct rn_instance_queue_t *queue = (void *)renderer->instances;
  queue->used = 0;
  renderer->clear.a = 0;
  renderer->clear_pending = false;
  renderer->needs_scissor =
      !backend->batch_partial_clear || !state->damage || !state->damage->scissor ||
      state->damage->repair.count < 2 ||
      state->damage->repair.count > RN_STENCIL_DAMAGE_THRESHOLD;
  renderer->instance_count = 0;
  renderer->batch_count = 0;
  renderer->frame_number++;
  renderer->frame_active = true;
  return RN_OK;
}

rn_result_t rn_clear_color(struct rn_state_t *state, struct rn_color_t color) {
  RN_PROFILE_SCOPE();

  if (!state)
    return RN_ERROR_INVALID_ARGUMENT;

  struct rn_renderer_t     *renderer = &state->renderer;
  struct rn_backend_impl_t *backend = &state->backend;

  if (!renderer->initialized)
    return RN_ERROR_BAD_STATE;

  if (renderer->frame_active && rn_frame_skipped(state))
    return RN_OK;

  renderer->clear_pending = backend->batch_partial_clear && color.a == 1 &&
                            renderer->frame_active && state->damage &&
                            state->damage->partial;
  if (!renderer->clear_pending)
    RN_RENDERER_CHECK(backend->clear_color(backend->ctx, color));

  if (!renderer->custom_atlas)
    renderer->clear = color;

  return RN_OK;
}

rn_result_t rn_clear_color_buffer(struct rn_state_t *state) {
  RN_PROFILE_SCOPE();

  if (!state)
    return RN_ERROR_INVALID_ARGUMENT;

  struct rn_renderer_t     *renderer = &state->renderer;
  struct rn_backend_impl_t *backend = &state->backend;

  if (!renderer->initialized)
    return RN_ERROR_BAD_STATE;

  if (renderer->frame_active && rn_frame_skipped(state))
    return RN_OK;

  RN_RENDERER_CHECK(backend->clear_color_buffer(backend->ctx));
  renderer->clear.a = 0;
  renderer->clear_pending = false;

  return RN_OK;
}

rn_result_t rn_draw_rect(struct rn_state_t *state, struct rn_rect_t rect,
                         struct rn_color_t color) {
  RN_PROFILE_SCOPE();

  if (!state)
    return RN_ERROR_INVALID_ARGUMENT;

  struct rn_renderer_t *renderer = &state->renderer;

  /* skip opaque backgrounds already painted by the clear */
  if (!renderer->instance_count && renderer->frame_active &&
      renderer->clear.a == 1 && color.a == 1 && color.r == renderer->clear.r &&
      color.g == renderer->clear.g && color.b == renderer->clear.b)
    return RN_OK;

  struct rn_quad_instance_t instance = {
      .rect = {rect.x, rect.y, rect.width, rect.height},
      .color = {color.r, color.g, color.b, color.a},
      .uv = {0.0f, 0.0f, 1.0f, 1.0f},
      .params = {0.0f, 0.0f, 0.0f, 0.0f},
  };

  return _submit_instance(state, &instance, renderer->atlas_pipeline,
                          renderer->atlas_texture, false);
}

rn_result_t rn_draw_rect_rounded(struct rn_state_t *state, struct rn_rect_t rect,
                                 float radius, struct rn_color_t color) {
  RN_PROFILE_SCOPE();

  if (!state)
    return RN_ERROR_INVALID_ARGUMENT;

  float x = 0.5f * rect.width, y = 0.5f * rect.height;
  radius = fminf(radius, fminf(x, y));
  if (radius <= 0)
    return rn_draw_rect(state, rect, color);

  /* use the atlas pipeline so labels and backgrounds stay in painter order
   * without switching pipelines or binding a placeholder texture. */
  struct rn_renderer_t *renderer = &state->renderer;
  struct rn_quad_instance_t instance = {
      .rect = {rect.x, rect.y, rect.width, rect.height},
      .color = {color.r, color.g, color.b, color.a},
      .uv = {-x, -y, x, y},
      .params = {radius, 0.0f, 0.0f, 3.0f},
  };

  return _submit_instance(state, &instance, renderer->atlas_pipeline,
                          renderer->atlas_texture, false);
}

rn_result_t rn_draw_texture(struct rn_state_t       *state,
                            const struct rn_image_t *image,
                            struct rn_rect_t rect, struct rn_color_t tint) {
  RN_PROFILE_SCOPE();

  if (!state || !image || image->texture == RN_INVALID_HANDLE)
    return RN_ERROR_INVALID_ARGUMENT;

  struct rn_renderer_t *renderer = &state->renderer;

  if (image->storage != RN_IMAGE_ATLAS && image->storage != RN_IMAGE_DEDICATED)
    return RN_ERROR_INVALID_ARGUMENT;

  if (image->storage == RN_IMAGE_ATLAS &&
      image->texture != renderer->atlas_texture)
    return RN_ERROR_INVALID_ARGUMENT;

  struct rn_quad_instance_t instance = {
      .rect = {rect.x, rect.y, rect.width, rect.height},
      .color = {tint.r, tint.g, tint.b, tint.a},
      .uv = {image->uv[0], image->uv[1], image->uv[2], image->uv[3]},
      .params = {0.0f, image->swap_uv_axes ? 1.0f : 0.0f, (float)image->layer,
                 2.0f},
  };

  if (image->premultiplied) {
    instance.color[0] *= tint.a;
    instance.color[1] *= tint.a;
    instance.color[2] *= tint.a;
  }

  rn_pipeline_handle_t pipeline = image->storage == RN_IMAGE_ATLAS
                                      ? renderer->atlas_pipeline
                                      : renderer->dedicated_pipeline;

  if (image->premultiplied)
    pipeline = image->storage == RN_IMAGE_ATLAS
                   ? renderer->atlas_premultiplied_pipeline
                   : renderer->dedicated_premultiplied_pipeline;

  bool opaque = image->opaque && tint.a == 1.0f;
  return _submit_instance(state, &instance, pipeline, image->texture, opaque);
}

rn_result_t rn_end(struct rn_state_t *state) {
  RN_PROFILE_SCOPE();

  if (!state)
    return RN_ERROR_INVALID_ARGUMENT;

  struct rn_renderer_t     *renderer = &state->renderer;
  struct rn_backend_impl_t *backend = &state->backend;

  if (!renderer->initialized || !renderer->frame_active || backend->busy)
    return RN_ERROR_BAD_STATE;

  if (rn_frame_skipped(state)) {
    state->damage->frame_target = NULL;
    renderer->frame_active = false;
    if (renderer->atlas_pending)
      _atlas_collect(renderer);

    return RN_OK;
  }

  rn_result_t result = _flush(state);
  backend->busy = true;
  rn_result_t end_result = backend->end_frame(backend->ctx, result == RN_OK);
  backend->busy = false;

  if (state->damage)
    state->damage->frame_target = NULL;

  renderer->frame_active = false;

  if (renderer->atlas_pending)
    _atlas_collect(renderer);

  return result == RN_OK ? end_result : result;
}

rn_result_t rn_image(struct rn_state_t *state, uint32_t width, uint32_t height,
                     const void *rgba, size_t byte_count,
                     struct rn_image_t *image) {
  RN_PROFILE_SCOPE();

  rn_result_t result =
      rn_image_atlas(state, width, height, rgba, byte_count, image);
  if (result != RN_ERROR_ATLAS_FULL)
    return result;

  return rn_image_dedicated(state, width, height, rgba, byte_count, image);
}

rn_result_t rn_image_dedicated(struct rn_state_t *state, uint32_t width,
                               uint32_t height, const void *rgba,
                               size_t byte_count, struct rn_image_t *image) {
  RN_PROFILE_SCOPE();

  if (!state || !image || !rgba || !_valid_pixels(width, height, byte_count))
    return RN_ERROR_INVALID_ARGUMENT;

  struct rn_backend_impl_t *backend = &state->backend;

  if (!state->renderer.initialized)
    return RN_ERROR_BAD_STATE;

  const struct rn_texture_desc_t desc = {
      .width = width,
      .height = height,
      .format = RN_TEXTURE_RGBA8,
  };

  rn_texture_handle_t texture = RN_INVALID_HANDLE;

  RN_RENDERER_CHECK(
      backend->create_texture(backend->ctx, &desc, rgba, byte_count, &texture));

  RN_TRACE(state->log, "uploaded dedicated RGBA8 texture %u (%ux%u, %zu bytes)",
           (unsigned)texture, (unsigned)width, (unsigned)height,
           (size_t)width * height * 4u);

  *image = (struct rn_image_t){
      .storage = RN_IMAGE_DEDICATED,
      .texture = texture,
      .width = width,
      .height = height,
      .uv = {0.0f, 0.0f, 1.0f, 1.0f},
  };

  return RN_OK;
}

rn_result_t rn_image_update(struct rn_state_t         *state,
                            const struct rn_image_t   *image,
                            const struct rn_box_u32_t *region, const void *rgba,
                            size_t byte_count) {
  RN_PROFILE_SCOPE();
  if (!state || !image || !rgba || !image->width || !image->height)
    return RN_ERROR_INVALID_ARGUMENT;

  if (!state->renderer.initialized || state->renderer.frame_active)
    return RN_ERROR_BAD_STATE;

  struct rn_box_u32_t box =
      region ? *region
             : (struct rn_box_u32_t){0, 0, image->width, image->height};

  if (!box.width || !box.height || box.x > image->width ||
      box.y > image->height || box.width > image->width - box.x ||
      box.height > image->height - box.y ||
      !_valid_pixels(box.width, box.height, byte_count))
    return RN_ERROR_INVALID_ARGUMENT;

  struct rn_texture_array_write_t write = {
      .texture = image->texture,
      .x = box.x,
      .y = box.y,
      .width = box.width,
      .height = box.height,
      .layer = image->layer,
  };
  struct rn_backend_impl_t *backend = &state->backend;

  if (image->storage == RN_IMAGE_ATLAS) {
    write.x += (uint32_t)(image->uv[0] * RN_RENDERER_ATLAS_WIDTH + 0.5f);
    write.y += (uint32_t)(image->uv[1] * RN_RENDERER_ATLAS_HEIGHT + 0.5f);
    return backend->write_texture_array_layer(backend->ctx, &write, rgba,
                                              byte_count);
  }

  if (image->storage != RN_IMAGE_DEDICATED || !backend->write_texture)
    return RN_ERROR_INVALID_ARGUMENT;

  write.layer = 0;
  return backend->write_texture(backend->ctx, &write, rgba, byte_count);
}

rn_result_t rn_image_atlas(struct rn_state_t *state, uint32_t width,
                           uint32_t height, const void *rgba, size_t byte_count,
                           struct rn_image_t *image) {
  RN_PROFILE_SCOPE();

  if (!state || !image || !rgba || !_valid_pixels(width, height, byte_count))
    return RN_ERROR_INVALID_ARGUMENT;

  struct rn_renderer_t     *renderer = &state->renderer;
  struct rn_backend_impl_t *backend = &state->backend;

  if (!renderer->initialized)
    return RN_ERROR_BAD_STATE;

  if (width > RN_RENDERER_ATLAS_WIDTH - RN_RENDERER_ATLAS_PADDING ||
      height > RN_RENDERER_ATLAS_HEIGHT - RN_RENDERER_ATLAS_PADDING)
    return RN_ERROR_ATLAS_FULL;

  struct rn_atlas_rect_t rect = {
      .width = width + RN_RENDERER_ATLAS_PADDING,
      .height = height + RN_RENDERER_ATLAS_PADDING,
  };
  uint32_t layer;
  size_t   index;
  if (!_atlas_find(renderer, &rect, &layer, &index)) {
    /* cached glyphs from older frames can make room for regular images too */
    for (struct rn_atlas_client_t *client = renderer->atlas_clients; client;
         client = client->next)
      client->reclaim(client);

    if (!renderer->atlas_clients || !_atlas_find(renderer, &rect, &layer, &index))
      return RN_ERROR_ATLAS_FULL;
  }

  struct rn_atlas_layer_t *atlas = &renderer->atlas_layers[layer];
  RN_RENDERER_CHECK(_atlas_reserve(&state->allocator, atlas));

  const uint32_t atlas_x = rect.x;
  const uint32_t atlas_y = rect.y;
  const struct rn_texture_array_write_t write = {
      .texture = renderer->atlas_texture,
      .x = atlas_x,
      .y = atlas_y,
      .layer = layer,
      .width = width,
      .height = height,
  };

  RN_RENDERER_CHECK(backend->write_texture_array_layer(backend->ctx, &write,
                                                       rgba, byte_count));

  _atlas_commit(atlas, index, rect);

  *image = (struct rn_image_t){
      .storage = RN_IMAGE_ATLAS,
      .texture = renderer->atlas_texture,
      .width = width,
      .height = height,
      .layer = layer,
      .uv =
          {
              (float)atlas_x / RN_RENDERER_ATLAS_WIDTH,
              (float)atlas_y / RN_RENDERER_ATLAS_HEIGHT,
              (float)(atlas_x + width) / RN_RENDERER_ATLAS_WIDTH,
              (float)(atlas_y + height) / RN_RENDERER_ATLAS_HEIGHT,
          },
  };

  RN_TRACE(state->log,
           "uploaded %ux%u RGBA8 image to atlas layer %u at (%u, %u)",
           (unsigned)width, (unsigned)height, (unsigned)layer,
           (unsigned)atlas_x, (unsigned)atlas_y);

  return RN_OK;
}

void rn_atlas_release(struct rn_state_t *state, const struct rn_image_t *image,
                      bool defer) {
  struct rn_renderer_t *renderer = &state->renderer;
  if (image->texture != renderer->atlas_texture ||
      image->layer >= RN_RENDERER_ATLAS_LAYERS)
    return;

  struct rn_atlas_layer_t *atlas = &renderer->atlas_layers[image->layer];
  for (size_t i = atlas->capacity - atlas->live_count; i < atlas->capacity;
       i++) {
    struct rn_atlas_rect_t *rect = &atlas->rects[i];
    if (rect->pending ||
        rect->width != image->width + RN_RENDERER_ATLAS_PADDING ||
        rect->height != image->height + RN_RENDERER_ATLAS_PADDING ||
        rect->x != image->uv[0] * RN_RENDERER_ATLAS_WIDTH ||
        rect->y != image->uv[1] * RN_RENDERER_ATLAS_HEIGHT)
      continue;

    /* queued draws still need the old pixels until the frame is submitted */
    if (defer) {
      rect->pending = true;
      atlas->pending = true;
      renderer->atlas_pending = true;
    } else {
      _atlas_free(atlas, i);
    }

    return;
  }
}

rn_result_t rn_image_release(struct rn_state_t *state,
                             struct rn_image_t *image) {
  RN_PROFILE_SCOPE();

  if (!state || !image)
    return RN_ERROR_INVALID_ARGUMENT;

  if (!image->width && !image->height)
    return RN_OK;

  if (image->storage == RN_IMAGE_DEDICATED) {
    if (state->renderer.frame_active)
      return RN_ERROR_BAD_STATE;

    rn_result_t result = state->backend.destroy_texture(state, image->texture);
    if (result != RN_OK)
      return result;
  } else if (image->storage == RN_IMAGE_ATLAS && state->renderer_init) {
    rn_atlas_release(state, image, state->renderer.frame_active);
  } else {
    return RN_ERROR_INVALID_ARGUMENT;
  }

  *image = (struct rn_image_t){0};
  return RN_OK;
}

void rn_canvas_set_bounds(struct rn_state_t         *state,
                          const struct rn_box_u32_t *canvas) {
  RN_PROFILE_SCOPE();

  if (!state || !canvas)
    return;
  struct rn_renderer_t *renderer = &state->renderer;

  renderer->canvas = *canvas;
}
