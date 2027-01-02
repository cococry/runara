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

#pragma once

#include "src/log.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <runara/runara.h>

#define RN_INVALID_HANDLE UINT32_MAX

typedef enum rn_buffer_target_t {
  RN_BUFFER_VERTEX,
  RN_BUFFER_INDEX
} rn_buffer_target_t;

typedef enum rn_buffer_usage_t {
  RN_BUFFER_STATIC,
  RN_BUFFER_DYNAMIC,
  RN_BUFFER_STAGING
} rn_buffer_usage_t;

struct rn_buffer_desc_t {
  rn_buffer_target_t target;
  rn_buffer_usage_t  usage;
  size_t             size;
  const void        *data;
};

typedef enum rn_texture_format_t { RN_TEXTURE_RGBA8 } rn_texture_format_t;

struct rn_texture_desc_t {
  uint32_t            width;
  uint32_t            height;
  rn_texture_format_t format;
};

struct rn_texture_array_desc_t {
  uint32_t            width;
  uint32_t            height;
  uint32_t            layers;
  rn_texture_format_t format;
};

struct rn_texture_array_write_t {
  rn_texture_handle_t texture;
  uint32_t            x;
  uint32_t            y;
  uint32_t            layer;
  uint32_t            width;
  uint32_t            height;
};

enum rn_shader_pipeline_t {
  RN_PIPELINE_UI_QUAD_ATLAS,
  RN_PIPELINE_UI_QUAD_DEDICATED,
  RN_PIPELINE_UI_QUAD_DEDICATED_SINGLE
};

enum rn_vertex_format_t { RN_VERTEX_FLOAT32X2, RN_VERTEX_FLOAT32X4 };

enum rn_vertex_step_mode_t { RN_STEP_VERTEX, RN_STEP_INSTANCE };

struct rn_vertex_attribute_t {
  uint32_t                location;
  uint32_t                offset;
  enum rn_vertex_format_t format;
};

struct rn_vertex_buffer_layout_t {
  uint32_t                            binding;
  uint32_t                            stride;
  enum rn_vertex_step_mode_t          step_mode;
  const struct rn_vertex_attribute_t *attributes;
  size_t                              attribute_count;
};

enum rn_uniform_type_t {
  RN_UNIFORM_VEC2,
  RN_UNIFORM_SAMPLER_2D_ARRAY,
  RN_UNIFORM_SAMPLERS_2D
};

enum rn_shader_stage_t { RN_SHADER_VERTEX, RN_SHADER_FRAGMENT };

struct rn_uniform_binding_t {
  const char            *name;
  enum rn_uniform_type_t type;
  enum rn_shader_stage_t stage;
  uint32_t               binding;
  float                  f_data[4];
};

enum rn_blend_mode_t {
  RN_BLEND_OPAQUE,
  RN_BLEND_STRAIGHT_ALPHA,
  RN_BLEND_PREMULTIPLIED_ALPHA
};

struct rn_pipeline_desc_t {
  enum rn_shader_pipeline_t shader;
  enum rn_blend_mode_t      blend;
  bool                      depth_test;

  const struct rn_vertex_buffer_layout_t *vertex_bindings;
  size_t                                  vertex_binding_count;

  const struct rn_uniform_binding_t *uniform_bindings;
  size_t                             uniform_binding_count;
};

struct rn_draw_indexed_instanced_t {
  bool     clipped;
  bool     opaque;
  uint32_t index_count;
  uint32_t index_offset;
  int32_t  vertex_offset;
  uint32_t instance_count;
  uint32_t instance_offset;
};

struct rn_damage_state_t;

struct rn_backend_impl_t {
  /* Dedicated textures per batch, set by the rendering backend. */
  uint32_t            texture_slots;
  bool                single_texture_batches;
  bool                batch_partial_clear;
  bool                busy;
  void               *ctx;
  struct rn_box_u32_t initial_canvas;

  struct rn_surface_t *surfaces, *surface;
  rn_result_t (*destroy_surface)(void *ctx, struct rn_surface_t *surface,
                                 bool shutdown);

  rn_result_t (*from_dmabuf)(struct rn_state_t             *state,
                             const struct rn_dmabuf_desc_t *desc,
                             struct rn_image_t             *image);
  rn_result_t (*acquire_dmabuf)(struct rn_state_t       *state,
                                const struct rn_image_t *image, int fd);
  rn_result_t (*upload_shm)(struct rn_state_t          *state,
                            const struct rn_shm_desc_t *desc,
                            const struct rn_box_u32_t *regions, size_t count,
                            struct rn_image_t *image);
  rn_result_t (*export_fence)(struct rn_state_t *state, int *fd);

  /* Frame lifecycle */
  rn_prepare_frame_fn_t prepare_frame;
  void                 *prepare_user;
  rn_result_t (*begin_frame)(struct rn_backend_impl_t *backend, uint32_t x,
                             uint32_t y, uint32_t width, uint32_t height);

  rn_result_t (*clear_color)(void *ctx, rn_color_t color);

  rn_result_t (*clear_color_buffer)(void *ctx);

  rn_result_t (*end_frame)(void *ctx, bool valid);

  /* Buffers */
  rn_result_t (*create_buffer)(void *ctx, const struct rn_buffer_desc_t *desc,
                               rn_buffer_handle_t *out);

  void (*destroy_buffer)(void *ctx, rn_buffer_handle_t buffer);

  rn_result_t (*write_buffer)(void *ctx, rn_buffer_handle_t buffer,
                              uint32_t binding, size_t offset, const void *data,
                              size_t size);

  /* Pipelines */
  rn_result_t (*create_pipeline)(void                            *ctx,
                                 const struct rn_pipeline_desc_t *desc,
                                 rn_pipeline_handle_t            *out);

  void (*destroy_pipeline)(void *ctx, rn_pipeline_handle_t pipeline);

  rn_result_t (*set_pipeline)(void *ctx, rn_pipeline_handle_t pipeline);

  rn_result_t (*set_vertex_buffer)(void *ctx, rn_buffer_handle_t buffer,
                                   uint32_t binding);

  rn_result_t (*set_index_buffer)(void *ctx, rn_buffer_handle_t buffer);

  rn_result_t (*set_uniform_2f)(void *ctx, rn_pipeline_handle_t pipeline,
                                const char *name, float x, float y);

  rn_result_t (*draw_indexed_instanced)(
      void *ctx, const struct rn_draw_indexed_instanced_t *draw);

  /* Textures */
  rn_result_t (*create_texture)(void *ctx, const struct rn_texture_desc_t *desc,
                                const void *rgba_pixels, size_t size,
                                rn_texture_handle_t *out);

  rn_result_t (*create_texture_array)(
      void *ctx, const struct rn_texture_array_desc_t *desc,
      rn_texture_handle_t *out);

  rn_result_t (*write_texture_array_layer)(
      void *ctx, const struct rn_texture_array_write_t *write,
      const void *rgba_pixels, size_t size);

  rn_result_t (*write_texture)(void                                  *ctx,
                               const struct rn_texture_array_write_t *write,
                               const void *rgba_pixels, size_t size);

  rn_result_t (*destroy_texture)(struct rn_state_t  *state,
                                 rn_texture_handle_t texture);

  rn_result_t (*set_texture)(void *ctx, uint32_t slot,
                             rn_texture_handle_t texture);

  /* Optional restriction on sharing a descriptor binding. */
  bool (*textures_compatible)(void *ctx, rn_texture_handle_t first,
                              rn_texture_handle_t next);
};

bool rn_backend_implement(struct rn_backend_impl_t      *impl,
                          const struct rn_init_options_t *options,
                          const struct rn_allocator_t    *alloc,
                          const struct rn_log_t          *log,
                          struct rn_damage_state_t       *damage);

#if defined(RN_HAS_OPENGL) && RN_HAS_OPENGL
bool rn_gl_backend_implement(struct rn_backend_impl_t         *impl,
                             const struct rn_allocator_t       *alloc,
                             const struct rn_log_t             *log,
                             const struct rn_gl_init_options_t *options,
                             struct rn_damage_state_t          *damage,
                             const char                        *frag_dedicated,
                             const char                        *frag_atlas);
#endif

#if defined(RN_HAS_VULKAN) && RN_HAS_VULKAN
bool rn_vk_backend_implement(struct rn_backend_impl_t         *impl,
                             const struct rn_allocator_t       *alloc,
                             const struct rn_log_t             *log,
                             const struct rn_vk_init_options_t *options,
                             struct rn_damage_state_t          *damage,
                             const char                        *frag_dedicated,
                             const char                        *frag_atlas);
#endif

void rn_backend_fini(struct rn_backend_impl_t    *impl,
                     enum rn_backend_type_t       type,
                     const struct rn_allocator_t *alloc);

#if defined(RN_HAS_OPENGL) && RN_HAS_OPENGL
void rn_gl_backend_fini(struct rn_backend_impl_t    *impl,
                        const struct rn_allocator_t *alloc);
#endif

#if defined(RN_HAS_VULKAN) && RN_HAS_VULKAN
void rn_vk_backend_fini(struct rn_backend_impl_t    *impl,
                        const struct rn_allocator_t *alloc);
#endif
