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

#include "runara/opengl.h"
#include "src/backend.h"
#include "src/log.h"
#include <glad/glad.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "src/internal.h"

#define RN_GL_MAX_BINDINGS 8

#define RN_SUBSYS_NAME "OPENGL"

#define _RN_GL_LOG_ERROR(log, ...)                                             \
  do {                                                                         \
    if ((log) != NULL)                                                         \
      RN_ERROR(*(log), __VA_ARGS__);                                           \
    else                                                                       \
      RN_ERROR_HEADLESS(__VA_ARGS__);                                          \
  } while (0)

#define _RN_GL_LOG_TRACE(log, ...)                                             \
  do {                                                                         \
    if ((log) != NULL)                                                         \
      RN_TRACE(*(log), __VA_ARGS__);                                           \
  } while (0)

struct rn_gl_buffer {
  GLuint gl_id;
  GLenum target;
  size_t size;
  bool   alive;
  /* Small instance streams often repeat while only texture contents change.
   * we bound the comparison cost at 512 bytes. */
  unsigned char last_write[512];
  size_t        last_offset, last_size;
};

struct rn_gl_texture {
  GLuint   gl_id;
  GLenum   target;
  uint32_t width, height, layers;
  bool     alive;
  bool     borrowed, imported, shm;
};

struct rn_gl_pipeline {
  GLuint                           gl_id;
  GLint                            screen_location;
  float                            screen_width, screen_height;
  bool                             screen_valid;
  struct rn_vertex_buffer_layout_t layouts[RN_GL_MAX_BINDINGS];
  struct rn_vertex_attribute_t    *attributes[RN_GL_MAX_BINDINGS];
  size_t                           layout_count;
  enum rn_blend_mode_t             blend;
  bool                             depth_test;
  bool                             alive;
};

struct rn_gl_binding {
  rn_buffer_handle_t handle;
  size_t             instance_base;
};

struct rn_gl_context {
  struct rn_damage_state_t *damage;
  bool                      damage_active;
  bool                      blend_enabled;
  GLuint                    vertex_array;
  bool                      state_preserved, vao_bound, viewport_valid;
  bool                      cache_buffer_writes;
  uint32_t                  viewport[4];
  GLint                     max_texture_units;
  struct rn_gl_buffer      *buffers;
  size_t                    buffer_count;
  struct rn_gl_texture     *textures;
  size_t                    texture_count;
  struct rn_gl_pipeline    *pipelines;
  size_t                    pipeline_count;
  rn_pipeline_handle_t      pipeline;
  struct rn_gl_binding      bindings[RN_GL_MAX_BINDINGS];
  rn_buffer_handle_t        index_buffer;

  const struct rn_allocator_t *alloc;
  const struct rn_log_t       *log;

  const char *frag_dedicated;
  const char *frag_atlas;
};

#ifdef RN_GL_NO_ERROR_CHECKS
#define _gl_check(log, operation) RN_OK
#else
static const char *_gl_error_name(GLenum error);
static rn_result_t _gl_check(const struct rn_log_t *log, const char *operation);
#endif
static bool        _handle_count_fits(size_t count);
static bool        _gl_size_fits(size_t size);
static struct rn_gl_buffer   *_buffer(struct rn_gl_context *ctx,
                                      rn_buffer_handle_t    handle);
static struct rn_gl_texture  *_texture(struct rn_gl_context *ctx,
                                       rn_texture_handle_t   handle);
static struct rn_gl_pipeline *_pipeline(struct rn_gl_context *ctx,
                                        rn_pipeline_handle_t  handle);
static rn_result_t            _ensure_buffers(struct rn_gl_context *ctx);
static rn_result_t            _ensure_textures(struct rn_gl_context *ctx);
static rn_result_t            _ensure_pipelines(struct rn_gl_context *ctx);
static void _damage_scissor(const struct rn_damage_box_t *box, uint32_t height);
static void _begin_damage(struct rn_damage_state_t *damage, uint32_t x,
                          uint32_t y, uint32_t width, uint32_t height);
static void _clear_damage(const struct rn_damage_state_t *damage);
static rn_result_t _end_damage(struct rn_damage_state_t *damage, bool valid);
static rn_result_t _begin_frame(struct rn_backend_impl_t *backend, uint32_t x,
                                uint32_t y, uint32_t width, uint32_t height);
static rn_result_t _clear_color(void *backend_ctx, rn_color_t color);
static rn_result_t _clear_color_buffer(void *backend_ctx);
static rn_result_t _end_frame(void *backend_ctx, bool valid);
static rn_result_t _create_buffer(void                          *backend_ctx,
                                  const struct rn_buffer_desc_t *desc,
                                  rn_buffer_handle_t            *out_handle);
static void _destroy_buffer(void *backend_ctx, rn_buffer_handle_t handle);
static rn_result_t _write_buffer(void *backend_ctx, rn_buffer_handle_t handle,
                                 uint32_t binding, size_t offset,
                                 const void *data, size_t size);
static GLuint _compile_shader(struct rn_gl_context *ctx, GLenum shader_type,
                              const char *source);
static GLuint _create_shader_program(struct rn_gl_context     *ctx,
                                     enum rn_shader_pipeline_t shader_pipeline);
static rn_result_t _create_pipeline(void *backend_ctx,
                                    const struct rn_pipeline_desc_t *desc,
                                    rn_pipeline_handle_t *out_handle);
static void _destroy_pipeline(void *backend_ctx, rn_pipeline_handle_t handle);
static rn_result_t _set_pipeline(void                *backend_ctx,
                                 rn_pipeline_handle_t handle);
static rn_result_t _apply_binding(struct rn_gl_context *ctx, uint32_t binding,
                                  size_t first_instance);
static rn_result_t _set_vertex_buffer(void              *backend_ctx,
                                      rn_buffer_handle_t handle,
                                      uint32_t           binding);
static rn_result_t _set_index_buffer(void              *backend_ctx,
                                     rn_buffer_handle_t handle);
static rn_result_t _set_uniform_2f(void                *backend_ctx,
                                   rn_pipeline_handle_t handle,
                                   const char *name, float value_x,
                                   float value_y);
static rn_result_t
                   _draw_indexed_instanced(void                                     *backend_ctx,
                                           const struct rn_draw_indexed_instanced_t *draw);
static rn_result_t _create_texture_internal(void *backend_ctx, GLenum target,
                                            uint32_t width, uint32_t height,
                                            uint32_t             layers,
                                            const void          *rgba_pixels,
                                            size_t               data_size,
                                            rn_texture_handle_t *out_handle);
static rn_result_t _create_texture(void                           *backend_ctx,
                                   const struct rn_texture_desc_t *desc,
                                   const void *rgba_pixels, size_t size,
                                   rn_texture_handle_t *out_handle);
static rn_result_t
_create_texture_array(void                                 *backend_ctx,
                      const struct rn_texture_array_desc_t *desc,
                      rn_texture_handle_t                  *out_handle);
static rn_result_t
            _write_texture_array_layer(void                                  *backend_ctx,
                                       const struct rn_texture_array_write_t *write,
                                       const void *rgba_pixels, size_t size);
static void _destroy_texture(void *backend_ctx, rn_texture_handle_t handle);
static rn_result_t _write_texture(void *backend_ctx,
                                  const struct rn_texture_array_write_t *write,
                                  const void *rgba_pixels, size_t size);

static rn_result_t _set_texture(void *backend_ctx, uint32_t slot,
                                rn_texture_handle_t handle);

static const struct rn_backend_impl_t _rn_gl_dispatch = {
    .begin_frame = _begin_frame,
    .clear_color = _clear_color,
    .clear_color_buffer = _clear_color_buffer,
    .end_frame = _end_frame,
    .create_buffer = _create_buffer,
    .destroy_buffer = _destroy_buffer,
    .write_buffer = _write_buffer,
    .create_pipeline = _create_pipeline,
    .destroy_pipeline = _destroy_pipeline,
    .set_pipeline = _set_pipeline,
    .set_vertex_buffer = _set_vertex_buffer,
    .set_index_buffer = _set_index_buffer,
    .set_uniform_2f = _set_uniform_2f,
    .draw_indexed_instanced = _draw_indexed_instanced,
    .create_texture = _create_texture,
    .create_texture_array = _create_texture_array,
    .write_texture_array_layer = _write_texture_array_layer,
    .write_texture = _write_texture,
    .destroy_texture = _destroy_texture,
    .set_texture = _set_texture,
};

/* Shaders shared by the atlas and dedicated-texture pipelines. */
static const char *_vertex_src =
    "#version 330 core\n"
    "\n"
    "layout(location = 0) in vec2 a_local_pos;\n"
    "layout(location = 1) in vec2 a_local_uv;\n"
    "layout(location = 2) in vec4 i_rect;\n"
    "layout(location = 3) in vec4 i_color;\n"
    "layout(location = 4) in vec4 i_uv;\n"
    "layout(location = 5) in vec4 i_params;\n"
    "\n"
    "uniform vec2 u_screen_size;\n"
    "\n"
    "out vec2 v_uv;\n"
    "out vec4 v_color;\n"
    "flat out vec4 v_rect;\n"
    "flat out float v_radius;\n"
    "flat out int v_layer;\n"
    "flat out int v_kind;\n"
    "flat out int v_texture_slot;\n"
    "\n"
    "void main() {\n"
    "  vec2 pixel_pos = i_rect.xy + a_local_pos * i_rect.zw;\n"
    "  vec2 ndc = vec2(\n"
    "      pixel_pos.x / u_screen_size.x * 2.0 - 1.0,\n"
    "      1.0 - pixel_pos.y / u_screen_size.y * 2.0);\n"
    "  gl_Position = vec4(ndc, 0.0, 1.0);\n"
    "  vec2 uv = mix(a_local_uv, a_local_uv.yx, i_params.y);\n"
    "  v_uv = mix(i_uv.xy, i_uv.zw, uv);\n"
    "  v_color = i_color;\n"
    "  v_layer = int(i_params.z + 0.5);\n"
    "  v_kind = int(i_params.w + 0.5);\n"
    "  v_texture_slot = int(i_params.x + 0.5);\n"
    "  v_rect = i_rect;\n"
    "  v_radius = i_params.x;\n"
    "}\n";

static const char *_frag_atlas =
    "#version 330 core\n"
    "\n"
    "in vec2 v_uv;\n"
    "in vec4 v_color;\n"
    "flat in int v_layer;\n"
    "flat in int v_kind;\n"
    "flat in vec4 v_rect;\n"
    "flat in float v_radius;\n"
    "uniform sampler2DArray u_texture_array;\n"
    "out vec4 out_color;\n"
    "\n"
    "void main() {\n"
    "  if (v_kind == 0) {\n"
    "    out_color = v_color;\n"
    "    return;\n"
    "  }\n"
    "  if (v_kind == 3) {\n"
    "    vec2 q = abs(v_uv) - 0.5 * v_rect.zw + v_radius;\n"
    "    float d = length(max(q, vec2(0.0))) + min(max(q.x, q.y), 0.0);\n"
    "    float coverage = clamp(v_radius + 0.5 - d, 0.0, 1.0);\n"
    "    out_color = vec4(v_color.rgb, v_color.a * coverage);\n"
    "    return;\n"
    "  }\n"
    "  vec4 texel = texture(u_texture_array,\n"
    "                       vec3(v_uv, float(v_layer)));\n"
    "  if (v_kind == 1) {\n"
    "    out_color = vec4(v_color.rgb, v_color.a * texel.a);\n"
    "  } else {\n"
    "    out_color = texel * v_color;\n"
    "  }\n"
    "}\n";

static const char *_frag_dedicated =
    "#version 330 core\n"
    "\n"
    "in vec2 v_uv;\n"
    "in vec4 v_color;\n"
    "flat in int v_texture_slot;\n"
    "\n"
    "uniform sampler2D u_textures[16];\n"
    "\n"
    "out vec4 out_color;\n"
    "\n"
    "void main() {\n"
    "  vec4 texel;\n"
    "\n"
    "  switch (v_texture_slot) {\n"
    "    case 0:  texel = texture(u_textures[0], v_uv); break;\n"
    "    case 1:  texel = texture(u_textures[1], v_uv); break;\n"
    "    case 2:  texel = texture(u_textures[2], v_uv); break;\n"
    "    case 3:  texel = texture(u_textures[3], v_uv); break;\n"
    "    case 4:  texel = texture(u_textures[4], v_uv); break;\n"
    "    case 5:  texel = texture(u_textures[5], v_uv); break;\n"
    "    case 6:  texel = texture(u_textures[6], v_uv); break;\n"
    "    case 7:  texel = texture(u_textures[7], v_uv); break;\n"
    "    case 8:  texel = texture(u_textures[8], v_uv); break;\n"
    "    case 9:  texel = texture(u_textures[9], v_uv); break;\n"
    "    case 10: texel = texture(u_textures[10], v_uv); break;\n"
    "    case 11: texel = texture(u_textures[11], v_uv); break;\n"
    "    case 12: texel = texture(u_textures[12], v_uv); break;\n"
    "    case 13: texel = texture(u_textures[13], v_uv); break;\n"
    "    case 14: texel = texture(u_textures[14], v_uv); break;\n"
    "    case 15: texel = texture(u_textures[15], v_uv); break;\n"
    "    default: texel = vec4(1.0, 0.0, 1.0, 1.0); break;\n"
    "  }\n"
    "\n"
    "  out_color = texel * v_color;\n"
    "}\n";

static const char *_frag_single_texture =
    "#version 330 core\n"
    "in vec2 v_uv;\n"
    "in vec4 v_color;\n"
    "uniform sampler2D u_textures[1];\n"
    "out vec4 out_color;\n"
    "void main() { out_color = texture(u_textures[0], v_uv) * v_color; }\n";

static bool glad_loaded = false;

#ifndef RN_GL_NO_ERROR_CHECKS
static const char *_gl_error_name(GLenum error) {

  switch (error) {
  case GL_INVALID_ENUM:
    return "GL_INVALID_ENUM";
  case GL_INVALID_VALUE:
    return "GL_INVALID_VALUE";
  case GL_INVALID_OPERATION:
    return "GL_INVALID_OPERATION";
  case GL_OUT_OF_MEMORY:
    return "GL_OUT_OF_MEMORY";
  case GL_INVALID_FRAMEBUFFER_OPERATION:
    return "GL_INVALID_FRAMEBUFFER_OPERATION";
  default:
    return "UNKNOWN_GL_ERROR";
  }
}

static rn_result_t _gl_check(const struct rn_log_t *log,
                             const char            *operation) {
  RN_PROFILE_SCOPE();
  rn_result_t result = RN_OK;
  GLenum      error = GL_NO_ERROR;

  while ((error = glGetError()) != GL_NO_ERROR) {
    _RN_GL_LOG_ERROR(log, "OpenGL %s: %s (0x%04x)", operation,
                     _gl_error_name(error), (unsigned int)error);

    result = RN_ERROR_BACKEND;
  }

  return result;
}
#endif

static bool _handle_count_fits(size_t count) { return count < UINT32_MAX; }

static bool _gl_size_fits(size_t size) { return size <= (size_t)PTRDIFF_MAX; }

static struct rn_gl_buffer *_buffer(struct rn_gl_context *ctx,
                                    rn_buffer_handle_t    handle) {
  return handle < ctx->buffer_count && ctx->buffers[handle].alive
             ? &ctx->buffers[handle]
             : NULL;
}

static struct rn_gl_texture *_texture(struct rn_gl_context *ctx,
                                      rn_texture_handle_t   handle) {
  return handle < ctx->texture_count && ctx->textures[handle].alive
             ? &ctx->textures[handle]
             : NULL;
}

static struct rn_gl_pipeline *_pipeline(struct rn_gl_context *ctx,
                                        rn_pipeline_handle_t  handle) {
  return handle < ctx->pipeline_count && ctx->pipelines[handle].alive
             ? &ctx->pipelines[handle]
             : NULL;
}

static rn_result_t _ensure_buffers(struct rn_gl_context *ctx) {

  if (!_handle_count_fits(ctx->buffer_count) ||
      ctx->buffer_count == SIZE_MAX / sizeof(*ctx->buffers))
    return RN_ERROR_OVERFLOW;

  void *new_buffers = ctx->alloc->realloc(
      ctx->buffers, (ctx->buffer_count + 1) * sizeof(*ctx->buffers),
      ctx->alloc->ctx);

  if (!new_buffers)
    return RN_ERROR_OUT_OF_MEMORY;

  ctx->buffers = new_buffers;
  return RN_OK;
}

static rn_result_t _ensure_textures(struct rn_gl_context *ctx) {

  if (!_handle_count_fits(ctx->texture_count) ||
      ctx->texture_count == SIZE_MAX / sizeof(*ctx->textures))
    return RN_ERROR_OVERFLOW;

  void *new_textures = ctx->alloc->realloc(
      ctx->textures, (ctx->texture_count + 1) * sizeof(*ctx->textures),
      ctx->alloc->ctx);

  if (!new_textures)
    return RN_ERROR_OUT_OF_MEMORY;

  ctx->textures = new_textures;
  return RN_OK;
}

static rn_result_t _ensure_pipelines(struct rn_gl_context *ctx) {

  if (!_handle_count_fits(ctx->pipeline_count) ||
      ctx->pipeline_count == SIZE_MAX / sizeof(*ctx->pipelines))
    return RN_ERROR_OVERFLOW;

  void *new_pipelines = ctx->alloc->realloc(
      ctx->pipelines, (ctx->pipeline_count + 1) * sizeof(*ctx->pipelines),
      ctx->alloc->ctx);

  if (!new_pipelines)
    return RN_ERROR_OUT_OF_MEMORY;

  ctx->pipelines = new_pipelines;
  return RN_OK;
}

static void _damage_scissor(const struct rn_damage_box_t *box,
                            uint32_t                      height) {
  glScissor(box->x1, (GLint)height - box->y2, box->x2 - box->x1,
            box->y2 - box->y1);
}

static void _begin_damage(struct rn_damage_state_t *damage, uint32_t x,
                          uint32_t y, uint32_t width, uint32_t height) {
  damage->replay_scissors = false;
  rn_damage_prepare(damage, width, height, false);
  struct rn_damage_target_t *target = damage->frame_target;
  if (x || y) {
    target->history.count = 0;
    rn_damage_region_full(&damage->scene, width, height);
    damage->repair = damage->scene;
  }

  if (!damage->scene.count) {
    damage->skipped = true;
    return;
  }

  struct rn_damage_region_t *repair = &damage->repair;
  if (!rn_damage_region_is_full(repair, width, height)) {
    unsigned age = target->present.buffer_age
                       ? target->present.buffer_age(target->present.user)
                       : 0;
    if (!rn_damage_history_repair_age(&target->history, repair, age))
      rn_damage_region_full(repair, width, height);
  }

  rn_damage_set_repair_kind(damage);
  glDisable(GL_STENCIL_TEST);
  glDisable(GL_SCISSOR_TEST);
  if (!damage->partial)
    return;

  if (damage->scissor && repair->count > 1 &&
      repair->count <= RN_STENCIL_DAMAGE_THRESHOLD) {
    damage->replay_scissors = true;
    return;
  }

  if (repair->count > 1) {
    GLint framebuffer, type = GL_NONE;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &framebuffer);
    glGetFramebufferAttachmentParameteriv(
        GL_DRAW_FRAMEBUFFER, framebuffer ? GL_STENCIL_ATTACHMENT : GL_STENCIL,
        GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &type);
    if (type == GL_NONE) {
      repair->boxes[0] = repair->bounds;
      repair->count = 1;
    }
  }

  if (repair->count == 1) {
    glEnable(GL_SCISSOR_TEST);
    _damage_scissor(&repair->boxes[0], height);
    return;
  }

  /* mark the disjoint repair areas before any real color writes */
  glStencilMask(1);
  glClearStencil(0);
  glClear(GL_STENCIL_BUFFER_BIT);
  glClearStencil(1);
  glEnable(GL_SCISSOR_TEST);
  for (unsigned i = 0; i < repair->count; i++) {
    _damage_scissor(&repair->boxes[i], height);
    glClear(GL_STENCIL_BUFFER_BIT);
  }

  glDisable(GL_SCISSOR_TEST);
  glStencilMask(0);
  glStencilFunc(GL_EQUAL, 1, 1);
  glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
  glEnable(GL_STENCIL_TEST);
}

static void _clear_damage(const struct rn_damage_state_t *damage) {
  if (!damage || !damage->partial || damage->repair.count == 1) {
    glClear(GL_COLOR_BUFFER_BIT);
    return;
  }

  glEnable(GL_SCISSOR_TEST);
  for (unsigned i = 0; i < damage->repair.count; i++) {
    _damage_scissor(&damage->repair.boxes[i], damage->frame_target->height);
    glClear(GL_COLOR_BUFFER_BIT);
  }

  glDisable(GL_SCISSOR_TEST);
}

static rn_result_t _end_damage(struct rn_damage_state_t *damage, bool valid) {
  struct rn_damage_target_t *target = damage->frame_target;
  if (damage->partial) {
    RN_PROFILE_SCOPE_NAMED("Runara GL: damage cleanup");
    glDisable(GL_SCISSOR_TEST);
    if (damage->repair.count > 1 && !damage->replay_scissors) {
      glDisable(GL_STENCIL_TEST);
      glStencilMask(~0u);
      glClearStencil(0);
    }
  }

  rn_result_t result = RN_OK;
  if (valid && target->present.present) {
    RN_PROFILE_SCOPE_NAMED("Runara GL: present");
    uint32_t width = target->width, height = target->height;
    if (rn_damage_region_is_full(&damage->scene, width, height)) {
      result =
          target->present.present(target->present.user, width, height, NULL);
    } else {
      struct rn_damage_rect_t rects[RN_DAMAGE_RECTS];
      for (unsigned i = 0; i < damage->scene.count; i++) {
        const struct rn_damage_box_t *box = &damage->scene.boxes[i];
        rects[i] = (struct rn_damage_rect_t){box->x1, box->y1,
                                             (uint32_t)(box->x2 - box->x1),
                                             (uint32_t)(box->y2 - box->y1)};
      }

      const struct rn_damage_t scene = {rects, damage->scene.count};
      result =
          target->present.present(target->present.user, width, height, &scene);
    }
  }

  {
    RN_PROFILE_SCOPE_NAMED("Runara GL: update damage history");
    if (valid && result == RN_OK)
      rn_damage_history_save(&target->history, &damage->scene, 0);
    else
      target->history.count = 0;
  }

  return result;
}

static rn_result_t _begin_frame(struct rn_backend_impl_t *backend, uint32_t x,
                                uint32_t y, uint32_t width, uint32_t height) {
  struct rn_gl_context *ctx = backend->ctx;

  if (!ctx || width > INT_MAX || height > INT_MAX)
    return RN_ERROR_INVALID_ARGUMENT;

  bool damaged_target = ctx->damage && ctx->damage->frame_target;
  if (damaged_target) {
    _begin_damage(ctx->damage, x, y, width, height);
    if (ctx->damage->skipped)
      return RN_OK;
  }

  if (backend->prepare_frame) {
    rn_result_t result = rn_backend_prepare_frame(backend);
    if (result != RN_OK) {
      if (damaged_target)
        _end_damage(ctx->damage, false);
      return result;
    }
  }

  bool changed = false;
  if (!ctx->state_preserved || !ctx->viewport_valid || ctx->viewport[0] != x ||
      ctx->viewport[1] != y || ctx->viewport[2] != width ||
      ctx->viewport[3] != height) {
    changed = true;
    glViewport((GLint)x, (GLint)y, (GLsizei)width, (GLsizei)height);
    ctx->viewport[0] = x;
    ctx->viewport[1] = y;
    ctx->viewport[2] = width;
    ctx->viewport[3] = height;
    ctx->viewport_valid = true;
  }
  if (!ctx->state_preserved || !ctx->vao_bound) {
    changed = true;
    glBindVertexArray(ctx->vertex_array);
    ctx->vao_bound = true;
  }
  if (!changed && !damaged_target)
    return RN_OK;

  rn_result_t result = _gl_check(ctx->log, __func__);
  if (damaged_target) {
    ctx->damage_active = result == RN_OK;
    if (!ctx->damage_active)
      _end_damage(ctx->damage, false);
  }

  return result;
}

static rn_result_t _clear_color(void *backend_ctx, rn_color_t color) {
  struct rn_gl_context *ctx = backend_ctx;

  if (!ctx)
    return RN_ERROR_INVALID_ARGUMENT;

  glClearColor(color.r, color.g, color.b, color.a);
  _clear_damage(ctx->damage_active ? ctx->damage : NULL);

  return _gl_check(ctx->log, __func__);
}

static rn_result_t _clear_color_buffer(void *backend_ctx) {
  struct rn_gl_context *ctx = backend_ctx;

  if (!ctx)
    return RN_ERROR_INVALID_ARGUMENT;

  _clear_damage(ctx->damage_active ? ctx->damage : NULL);

  return _gl_check(ctx->log, __func__);
}

static rn_result_t _end_frame(void *backend_ctx, bool valid) {
  struct rn_gl_context *ctx = backend_ctx;
  if (!ctx)
    return RN_ERROR_INVALID_ARGUMENT;

  rn_result_t result = _gl_check(ctx->log, __func__);
  if (!ctx->damage_active)
    return result;

  ctx->damage_active = false;
  rn_result_t present = _end_damage(ctx->damage, valid && result == RN_OK);
  return result == RN_OK ? present : result;
}

static rn_result_t _create_buffer(void                          *backend_ctx,
                                  const struct rn_buffer_desc_t *desc,
                                  rn_buffer_handle_t            *out_handle) {
  struct rn_gl_context *ctx = backend_ctx;

  if (!ctx || !desc || !out_handle || !_gl_size_fits(desc->size))
    return RN_ERROR_INVALID_ARGUMENT;

  if (desc->target != RN_BUFFER_VERTEX && desc->target != RN_BUFFER_INDEX)
    return RN_ERROR_INVALID_ARGUMENT;

  GLenum usage =
      desc->usage == RN_BUFFER_STATIC ? GL_STATIC_DRAW
      : desc->usage == RN_BUFFER_DYNAMIC || desc->usage == RN_BUFFER_STAGING
          ? GL_DYNAMIC_DRAW
          : 0;

  if (!usage)
    return RN_ERROR_INVALID_ARGUMENT;

  rn_result_t result = _ensure_buffers(ctx);

  if (result)
    return result;
  GLuint gl_id = 0;
  GLenum target = desc->target == RN_BUFFER_INDEX ? GL_ELEMENT_ARRAY_BUFFER
                                                  : GL_ARRAY_BUFFER;
  glGenBuffers(1, &gl_id);

  if (!gl_id) {
    _RN_GL_LOG_ERROR(ctx->log, "glGenBuffers failed");
    (void)_gl_check(ctx->log, __func__);
    return RN_ERROR_BACKEND;
  }

  glBindBuffer(target, gl_id);
  glBufferData(target, (GLsizeiptr)desc->size, desc->data, usage);

  if (_gl_check(ctx->log, __func__)) {
    glDeleteBuffers(1, &gl_id);
    return RN_ERROR_BACKEND;
  }

  *out_handle = (rn_buffer_handle_t)ctx->buffer_count;

  ctx->buffers[ctx->buffer_count++] = (struct rn_gl_buffer){
      .gl_id = gl_id, .target = target, .size = desc->size, .alive = true};

  _RN_GL_LOG_TRACE(ctx->log, "created buffer %u (GL=%u, size=%zu bytes)",
                   (unsigned int)*out_handle, (unsigned int)gl_id, desc->size);

  return RN_OK;
}

static void _destroy_buffer(void *backend_ctx, rn_buffer_handle_t handle) {
  struct rn_gl_context *ctx = backend_ctx;

  if (!ctx)
    return;

  struct rn_gl_buffer *gpu_buffer = _buffer(ctx, handle);

  if (!gpu_buffer)
    return;

  _RN_GL_LOG_TRACE(ctx->log, "destroying buffer %u (GL=%u)",
                   (unsigned int)handle, (unsigned int)gpu_buffer->gl_id);

  glDeleteBuffers(1, &gpu_buffer->gl_id);
  gpu_buffer->alive = false;

  for (size_t binding_index = 0; binding_index < RN_GL_MAX_BINDINGS;
       binding_index++)

    if (ctx->bindings[binding_index].handle == handle)
      ctx->bindings[binding_index].handle = RN_INVALID_HANDLE;

  if (ctx->index_buffer == handle)
    ctx->index_buffer = RN_INVALID_HANDLE;
}

static rn_result_t _write_buffer(void *backend_ctx, rn_buffer_handle_t handle,
                                 uint32_t binding, size_t offset,
                                 const void *data, size_t size) {
  RN_PROFILE_SCOPE();
  struct rn_gl_context *ctx = backend_ctx;

  if (!ctx || (!data && size))
    return RN_ERROR_INVALID_ARGUMENT;

  struct rn_gl_buffer *gpu_buffer = _buffer(ctx, handle);

  if (!gpu_buffer || offset > gpu_buffer->size ||
      size > gpu_buffer->size - offset || !_gl_size_fits(offset) ||
      !_gl_size_fits(size))
    return RN_ERROR_INVALID_ARGUMENT;

  bool cacheable = ctx->state_preserved && ctx->cache_buffer_writes &&
                   binding == 1 && gpu_buffer->target == GL_ARRAY_BUFFER &&
                   size > 0 && size <= sizeof(gpu_buffer->last_write);
  if (cacheable && gpu_buffer->last_offset == offset &&
      gpu_buffer->last_size == size &&
      memcmp(gpu_buffer->last_write, data, size) == 0)
    return RN_OK;

  gpu_buffer->last_size = 0;
  glBindBuffer(gpu_buffer->target, gpu_buffer->gl_id);
  glBufferSubData(gpu_buffer->target, (GLintptr)offset, (GLsizeiptr)size, data);
  rn_result_t result = _gl_check(ctx->log, __func__);
  if (result == RN_OK && cacheable) {
    memcpy(gpu_buffer->last_write, data, size);
    gpu_buffer->last_offset = offset;
    gpu_buffer->last_size = size;
  }
  return result;
}

static GLuint _compile_shader(struct rn_gl_context *ctx, GLenum shader_type,
                              const char *source) {
  GLuint shader = glCreateShader(shader_type);

  if (!shader) {
    _RN_GL_LOG_ERROR(ctx->log, "glCreateShader failed (%s)",
                     shader_type == GL_VERTEX_SHADER ? "vertex" : "fragment");
    (void)_gl_check(ctx->log, __func__);
    return 0;
  }

  glShaderSource(shader, 1, &source, NULL);
  glCompileShader(shader);
  GLint compiled = 0;

  glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);

  if (!compiled) {
    GLchar  info_log[2048];
    GLsizei log_length = 0;

    glGetShaderInfoLog(shader, (GLsizei)sizeof(info_log), &log_length,
                       info_log);
    _RN_GL_LOG_ERROR(ctx->log, "OpenGL %s shader compilation failed: %.*s",
                     shader_type == GL_VERTEX_SHADER ? "vertex" : "fragment",
                     (int)log_length, info_log);
    glDeleteShader(shader);
    return 0;
  }

  return shader;
}

static GLuint
_create_shader_program(struct rn_gl_context     *ctx,
                       enum rn_shader_pipeline_t shader_pipeline) {
  GLuint vertex_shader = _compile_shader(ctx, GL_VERTEX_SHADER, _vertex_src);

  if (!vertex_shader)
    return 0;

  GLuint fragment_shader = _compile_shader(
      ctx, GL_FRAGMENT_SHADER,
      shader_pipeline == RN_PIPELINE_UI_QUAD_ATLAS ? ctx->frag_atlas
      : shader_pipeline == RN_PIPELINE_UI_QUAD_DEDICATED_SINGLE
          ? _frag_single_texture
          : ctx->frag_dedicated);

  if (!fragment_shader) {
    glDeleteShader(vertex_shader);
    return 0;
  }

  GLuint program = glCreateProgram();

  if (!program) {
    _RN_GL_LOG_ERROR(ctx->log, "glCreateProgram failed");
    (void)_gl_check(ctx->log, __func__);
    glDeleteShader(vertex_shader);
    glDeleteShader(fragment_shader);
    return 0;
  }

  glAttachShader(program, vertex_shader);
  glAttachShader(program, fragment_shader);
  glLinkProgram(program);
  glDetachShader(program, vertex_shader);
  glDetachShader(program, fragment_shader);
  glDeleteShader(vertex_shader);
  glDeleteShader(fragment_shader);
  GLint linked = 0;

  glGetProgramiv(program, GL_LINK_STATUS, &linked);

  if (!linked) {
    GLchar  info_log[2048];
    GLsizei log_length = 0;

    glGetProgramInfoLog(program, (GLsizei)sizeof(info_log), &log_length,
                        info_log);
    _RN_GL_LOG_ERROR(ctx->log, "OpenGL shader program linking failed: %.*s",
                     (int)log_length, info_log);
    glDeleteProgram(program);
    return 0;
  }

  return program;
}

static rn_result_t _create_pipeline(void *backend_ctx,
                                    const struct rn_pipeline_desc_t *desc,
                                    rn_pipeline_handle_t *out_handle) {
  struct rn_gl_context *ctx = backend_ctx;

  if (!ctx || !desc || !out_handle ||
      desc->vertex_binding_count > RN_GL_MAX_BINDINGS ||
      (desc->vertex_binding_count && !desc->vertex_bindings) ||
      (desc->uniform_binding_count && !desc->uniform_bindings) ||
      (desc->shader != RN_PIPELINE_UI_QUAD_ATLAS &&
       desc->shader != RN_PIPELINE_UI_QUAD_DEDICATED &&
       desc->shader != RN_PIPELINE_UI_QUAD_DEDICATED_SINGLE) ||
      desc->blend > RN_BLEND_PREMULTIPLIED_ALPHA)
    return RN_ERROR_INVALID_ARGUMENT;

  for (size_t binding_index = 0; binding_index < desc->vertex_binding_count;
       binding_index++) {
    const struct rn_vertex_buffer_layout_t *layout =
        &desc->vertex_bindings[binding_index];

    if (layout->binding >= RN_GL_MAX_BINDINGS ||
        (layout->stride == 0 || layout->stride > INT_MAX) ||
        (layout->attribute_count && !layout->attributes) ||
        layout->attribute_count >
            SIZE_MAX / sizeof(struct rn_vertex_attribute_t))
      return RN_ERROR_INVALID_ARGUMENT;

    for (size_t attribute_index = 0; attribute_index < layout->attribute_count;
         attribute_index++)

      if (layout->attributes[attribute_index].location >= 16 ||
          layout->attributes[attribute_index].format > RN_VERTEX_FLOAT32X4)
        return RN_ERROR_INVALID_ARGUMENT;
  }

  rn_result_t result = _ensure_pipelines(ctx);

  if (result)
    return result;

  struct rn_gl_pipeline gpu_pipeline = {.screen_location = -1};

  gpu_pipeline.gl_id = _create_shader_program(ctx, desc->shader);

  if (!gpu_pipeline.gl_id)
    return RN_ERROR_BACKEND;

  gpu_pipeline.blend = desc->blend;
  gpu_pipeline.depth_test = desc->depth_test;
  gpu_pipeline.layout_count = desc->vertex_binding_count;
  gpu_pipeline.alive = true;

  for (size_t binding_index = 0; binding_index < gpu_pipeline.layout_count;
       binding_index++) {
    const struct rn_vertex_buffer_layout_t *layout =
        &desc->vertex_bindings[binding_index];
    gpu_pipeline.layouts[binding_index] = *layout;

    if (layout->attribute_count) {
      gpu_pipeline.attributes[binding_index] =
          ctx->alloc->alloc(layout->attribute_count *
                                sizeof(*gpu_pipeline.attributes[binding_index]),
                            ctx->alloc->ctx);

      if (!gpu_pipeline.attributes[binding_index]) {
        result = RN_ERROR_OUT_OF_MEMORY;
        goto fail;
      }

      memcpy(gpu_pipeline.attributes[binding_index], layout->attributes,
             layout->attribute_count *
                 sizeof(*gpu_pipeline.attributes[binding_index]));
      gpu_pipeline.layouts[binding_index].attributes =
          gpu_pipeline.attributes[binding_index];
    }
  }

  glUseProgram(gpu_pipeline.gl_id);

  for (size_t binding_index = 0; binding_index < desc->uniform_binding_count;
       binding_index++) {
    const struct rn_uniform_binding_t *uniform =
        &desc->uniform_bindings[binding_index];

    if (!uniform->name) {
      result = RN_ERROR_INVALID_ARGUMENT;
      goto fail;
    }

    GLint location = glGetUniformLocation(gpu_pipeline.gl_id, uniform->name);

    if (location < 0)
      continue;

    if (uniform->type == RN_UNIFORM_VEC2) {
      glUniform2f(location, uniform->f_data[0], uniform->f_data[1]);
      if (strcmp(uniform->name, "u_screen_size") == 0) {
        gpu_pipeline.screen_location = location;
        gpu_pipeline.screen_width = uniform->f_data[0];
        gpu_pipeline.screen_height = uniform->f_data[1];
        gpu_pipeline.screen_valid = true;
      }
    } else if (uniform->type == RN_UNIFORM_SAMPLER_2D ||
               uniform->type == RN_UNIFORM_SAMPLER_2D_ARRAY)
      glUniform1i(location, (GLint)uniform->binding);

    else {
      result = RN_ERROR_INVALID_ARGUMENT;
      goto fail;
    }
  }

  if (_gl_check(ctx->log, __func__)) {
    result = RN_ERROR_BACKEND;
    goto fail;
  }

  *out_handle = (rn_pipeline_handle_t)ctx->pipeline_count;
  ctx->pipelines[ctx->pipeline_count++] = gpu_pipeline;

  _RN_GL_LOG_TRACE(ctx->log, "created pipeline %u (GL program=%u)",
                   (unsigned int)*out_handle, (unsigned int)gpu_pipeline.gl_id);

  return RN_OK;

fail:

  for (size_t binding_index = 0; binding_index < gpu_pipeline.layout_count;
       binding_index++)
    ctx->alloc->free(gpu_pipeline.attributes[binding_index], ctx->alloc->ctx);
  glDeleteProgram(gpu_pipeline.gl_id);
  return result;
}

static void _destroy_pipeline(void *backend_ctx, rn_pipeline_handle_t handle) {
  struct rn_gl_context *ctx = backend_ctx;

  if (!ctx)
    return;

  struct rn_gl_pipeline *gpu_pipeline = _pipeline(ctx, handle);

  if (!gpu_pipeline)
    return;

  _RN_GL_LOG_TRACE(ctx->log, "destroying pipeline %u (GL program=%u)",
                   (unsigned int)handle, (unsigned int)gpu_pipeline->gl_id);

  if (ctx->pipeline == handle)
    ctx->pipeline = RN_INVALID_HANDLE;

  glDeleteProgram(gpu_pipeline->gl_id);

  for (size_t binding_index = 0; binding_index < gpu_pipeline->layout_count;
       binding_index++)
    ctx->alloc->free(gpu_pipeline->attributes[binding_index], ctx->alloc->ctx);
  gpu_pipeline->alive = false;
}

static rn_result_t _set_pipeline(void                *backend_ctx,
                                 rn_pipeline_handle_t handle) {
  RN_PROFILE_SCOPE();
  struct rn_gl_context *ctx = backend_ctx;

  if (!ctx)
    return RN_ERROR_INVALID_ARGUMENT;

  struct rn_gl_pipeline *gpu_pipeline = _pipeline(ctx, handle);

  if (!gpu_pipeline)
    return RN_ERROR_INVALID_ARGUMENT;

  if (ctx->state_preserved && ctx->pipeline == handle)
    return RN_OK;

  glUseProgram(gpu_pipeline->gl_id);
  glBindVertexArray(ctx->vertex_array);

  if (gpu_pipeline->depth_test)
    glEnable(GL_DEPTH_TEST);
  else
    glDisable(GL_DEPTH_TEST);

  ctx->blend_enabled = gpu_pipeline->blend != RN_BLEND_OPAQUE;
  if (!ctx->blend_enabled)
    glDisable(GL_BLEND);

  else {
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(gpu_pipeline->blend == RN_BLEND_PREMULTIPLIED_ALPHA
                    ? GL_ONE
                    : GL_SRC_ALPHA,
                GL_ONE_MINUS_SRC_ALPHA);
  }

  glDisable(GL_CULL_FACE);
  ctx->pipeline = handle;

  for (size_t binding_index = 0; binding_index < RN_GL_MAX_BINDINGS;
       binding_index++)
    ctx->bindings[binding_index].handle = RN_INVALID_HANDLE;
  ctx->index_buffer = RN_INVALID_HANDLE;
  return _gl_check(ctx->log, __func__);
}

static rn_result_t _apply_binding(struct rn_gl_context *ctx, uint32_t binding,
                                  size_t first_instance) {
  RN_PROFILE_SCOPE();
  struct rn_gl_pipeline *gpu_pipeline = _pipeline(ctx, ctx->pipeline);

  if (!gpu_pipeline || binding >= RN_GL_MAX_BINDINGS)
    return RN_ERROR_BAD_STATE;

  struct rn_gl_buffer *gpu_buffer = _buffer(ctx, ctx->bindings[binding].handle);

  if (!gpu_buffer || gpu_buffer->target != GL_ARRAY_BUFFER)
    return RN_ERROR_BAD_STATE;

  const struct rn_vertex_buffer_layout_t *layout = NULL;

  for (size_t binding_index = 0; binding_index < gpu_pipeline->layout_count;
       binding_index++)

    if (gpu_pipeline->layouts[binding_index].binding == binding) {
      layout = &gpu_pipeline->layouts[binding_index];
      break;
    }

  if (!layout)
    return RN_ERROR_INVALID_ARGUMENT;

  glBindBuffer(GL_ARRAY_BUFFER, gpu_buffer->gl_id);

  for (size_t binding_index = 0; binding_index < layout->attribute_count;
       binding_index++) {
    const struct rn_vertex_attribute_t *attribute =
        &layout->attributes[binding_index];
    size_t attribute_size = attribute->format == RN_VERTEX_FLOAT32X2 ? 8 : 16;

    if (attribute->offset > layout->stride ||
        attribute_size > layout->stride - attribute->offset ||
        first_instance > (SIZE_MAX - attribute->offset) / layout->stride)
      return RN_ERROR_OVERFLOW;

    size_t byte_offset = first_instance * layout->stride + attribute->offset;

    if (byte_offset > (size_t)PTRDIFF_MAX)
      return RN_ERROR_OVERFLOW;

    glEnableVertexAttribArray(attribute->location);
    glVertexAttribPointer(attribute->location,
                          attribute->format == RN_VERTEX_FLOAT32X2 ? 2 : 4,
                          GL_FLOAT, GL_FALSE, (GLsizei)layout->stride,
                          (const void *)(uintptr_t)byte_offset);
    glVertexAttribDivisor(attribute->location,
                          layout->step_mode == RN_STEP_INSTANCE ? 1 : 0);
  }

  ctx->bindings[binding].instance_base = first_instance;
  return _gl_check(ctx->log, __func__);
}

static rn_result_t _set_vertex_buffer(void              *backend_ctx,
                                      rn_buffer_handle_t handle,
                                      uint32_t           binding) {
  RN_PROFILE_SCOPE();
  struct rn_gl_context *ctx = backend_ctx;

  if (!ctx || binding >= RN_GL_MAX_BINDINGS)
    return RN_ERROR_INVALID_ARGUMENT;

  struct rn_gl_buffer *gpu_buffer = _buffer(ctx, handle);

  if (!gpu_buffer || gpu_buffer->target != GL_ARRAY_BUFFER)
    return RN_ERROR_INVALID_ARGUMENT;

  if (ctx->state_preserved && ctx->bindings[binding].handle == handle &&
      ctx->bindings[binding].instance_base == 0)
    return RN_OK;

  ctx->bindings[binding].handle = handle;
  return _apply_binding(ctx, binding, 0);
}

static rn_result_t _set_index_buffer(void              *backend_ctx,
                                     rn_buffer_handle_t handle) {
  RN_PROFILE_SCOPE();
  struct rn_gl_context *ctx = backend_ctx;

  if (!ctx)
    return RN_ERROR_INVALID_ARGUMENT;

  struct rn_gl_buffer *gpu_buffer = _buffer(ctx, handle);

  if (!gpu_buffer || gpu_buffer->target != GL_ELEMENT_ARRAY_BUFFER)
    return RN_ERROR_INVALID_ARGUMENT;

  if (ctx->state_preserved && ctx->index_buffer == handle)
    return RN_OK;

  glBindVertexArray(ctx->vertex_array);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gpu_buffer->gl_id);
  ctx->index_buffer = handle;
  return _gl_check(ctx->log, __func__);
}

static rn_result_t _set_uniform_2f(void                *backend_ctx,
                                   rn_pipeline_handle_t handle,
                                   const char *name, float value_x,
                                   float value_y) {
  RN_PROFILE_SCOPE();
  struct rn_gl_context *ctx = backend_ctx;

  if (!ctx || !name)
    return RN_ERROR_INVALID_ARGUMENT;

  struct rn_gl_pipeline *gpu_pipeline = _pipeline(ctx, handle);

  if (!gpu_pipeline)
    return RN_ERROR_INVALID_ARGUMENT;

  if (ctx->state_preserved && ctx->pipeline == handle &&
      gpu_pipeline->screen_location >= 0 && gpu_pipeline->screen_valid &&
      strcmp(name, "u_screen_size") == 0 &&
      gpu_pipeline->screen_width == value_x &&
      gpu_pipeline->screen_height == value_y)
    return RN_OK;

  if (ctx->pipeline != handle)
    glUseProgram(gpu_pipeline->gl_id);
  if (gpu_pipeline->screen_location >= 0 &&
      strcmp(name, "u_screen_size") == 0) {
    if (!ctx->state_preserved || !gpu_pipeline->screen_valid ||
        gpu_pipeline->screen_width != value_x ||
        gpu_pipeline->screen_height != value_y) {
      glUniform2f(gpu_pipeline->screen_location, value_x, value_y);
      gpu_pipeline->screen_width = value_x;
      gpu_pipeline->screen_height = value_y;
      gpu_pipeline->screen_valid = true;
    }
  } else {
    GLint location = glGetUniformLocation(gpu_pipeline->gl_id, name);
    if (location >= 0)
      glUniform2f(location, value_x, value_y);
  }

  /* Uniform updates must not make GL state tracking silently incorrect. */

  if (ctx->pipeline != handle)
    ctx->pipeline = RN_INVALID_HANDLE;
  return _gl_check(ctx->log, __func__);
}

static rn_result_t
_draw_indexed_instanced(void                                     *backend_ctx,
                        const struct rn_draw_indexed_instanced_t *draw) {
  RN_PROFILE_SCOPE();
  struct rn_gl_context *ctx = backend_ctx;

  if (!ctx || !draw)
    return RN_ERROR_INVALID_ARGUMENT;

  struct rn_gl_buffer   *index_buffer = _buffer(ctx, ctx->index_buffer);
  struct rn_gl_pipeline *gpu_pipeline = _pipeline(ctx, ctx->pipeline);

  if (!index_buffer || !gpu_pipeline || draw->index_count > INT_MAX ||
      draw->instance_count > INT_MAX ||
      (uint64_t)draw->index_offset * 4u + (uint64_t)draw->index_count * 4u >
          index_buffer->size)
    return RN_ERROR_INVALID_ARGUMENT;

  for (size_t binding_index = 0; binding_index < gpu_pipeline->layout_count;
       binding_index++) {
    const struct rn_vertex_buffer_layout_t *layout =
        &gpu_pipeline->layouts[binding_index];

    /* Skip any vertex-data buffers (RN_STEP_VERTEX) */

    if (layout->step_mode != RN_STEP_INSTANCE)
      continue;

    /* draw->instance_offset makes GL read from instance at
     * draw->instance_offset (simulates glDrawElementsInstancedBaseInstance)*/
    if (ctx->bindings[layout->binding].instance_base != draw->instance_offset) {
      rn_result_t result =
          _apply_binding(ctx, layout->binding, draw->instance_offset);
      if (result)
        return result;
    }
  }

  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, index_buffer->gl_id);
  bool blend = !draw->opaque && gpu_pipeline->blend != RN_BLEND_OPAQUE;
  if (ctx->blend_enabled != blend) {
    if (blend)
      glEnable(GL_BLEND);
    else
      glDisable(GL_BLEND);

    ctx->blend_enabled = blend;
  }

  const struct rn_damage_state_t *damage = ctx->damage;
  bool replay = ctx->damage_active && damage->replay_scissors;
  unsigned count = replay ? damage->repair.count : 1;
  if (replay)
    glEnable(GL_SCISSOR_TEST);

  for (unsigned i = 0; i < count; i++) {
    if (replay)
      _damage_scissor(&damage->repair.boxes[i], damage->frame_target->height);

    glDrawElementsInstancedBaseVertex(
        GL_TRIANGLES, (GLsizei)draw->index_count, GL_UNSIGNED_INT,
        (const void *)(uintptr_t)((size_t)draw->index_offset * 4u),
        (GLsizei)draw->instance_count, (GLint)draw->vertex_offset);
  }

  if (replay)
    glDisable(GL_SCISSOR_TEST);

  return _gl_check(ctx->log, __func__);
}

static rn_result_t _create_texture_internal(void *backend_ctx, GLenum target,
                                            uint32_t width, uint32_t height,
                                            uint32_t             layers,
                                            const void          *rgba_pixels,
                                            size_t               data_size,
                                            rn_texture_handle_t *out_handle) {
  struct rn_gl_context *ctx = backend_ctx;

  if (!ctx || !out_handle || !width || !height || !layers || width > INT_MAX ||
      height > INT_MAX || layers > INT_MAX)
    return RN_ERROR_INVALID_ARGUMENT;

  uint64_t required_bytes = (uint64_t)width * height;

  if (required_bytes > SIZE_MAX / 4u)
    return RN_ERROR_OVERFLOW;

  required_bytes *= 4u;

  if (rgba_pixels && data_size < (size_t)required_bytes)
    return RN_ERROR_INVALID_ARGUMENT;

  if (!rgba_pixels && data_size)
    return RN_ERROR_INVALID_ARGUMENT;

  rn_result_t result = _ensure_textures(ctx);

  if (result)
    return result;
  GLuint gl_id = 0;

  glGenTextures(1, &gl_id);

  if (!gl_id) {
    _RN_GL_LOG_ERROR(ctx->log, "glGenTextures failed");
    (void)_gl_check(ctx->log, __func__);
    return RN_ERROR_BACKEND;
  }

  glBindTexture(target, gl_id);
  glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

  if (target == GL_TEXTURE_2D)
    glTexImage2D(target, 0, GL_RGBA8, (GLsizei)width, (GLsizei)height, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, rgba_pixels);
  else
    glTexImage3D(target, 0, GL_RGBA8, (GLsizei)width, (GLsizei)height,
                 (GLsizei)layers, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);

  if (_gl_check(ctx->log, __func__)) {
    glDeleteTextures(1, &gl_id);
    return RN_ERROR_BACKEND;
  }

  *out_handle = (rn_texture_handle_t)ctx->texture_count;

  ctx->textures[ctx->texture_count++] = (struct rn_gl_texture){
      .gl_id = gl_id,
      .target = target,
      .width = width,
      .height = height,
      .layers = layers,
      .alive = true,
      .borrowed = false,
  };

  _RN_GL_LOG_TRACE(ctx->log, "created texture %u (GL=%u, %ux%u, layers=%u)",
                   (unsigned int)*out_handle, (unsigned int)gl_id, width,
                   height, layers);

  return RN_OK;
}

static rn_result_t _create_texture(void                           *backend_ctx,
                                   const struct rn_texture_desc_t *desc,
                                   const void *rgba_pixels, size_t size,
                                   rn_texture_handle_t *out_handle) {

  if (!desc || desc->format != RN_TEXTURE_RGBA8)
    return RN_ERROR_INVALID_ARGUMENT;

  return _create_texture_internal(backend_ctx, GL_TEXTURE_2D, desc->width,
                                  desc->height, 1, rgba_pixels, size,
                                  out_handle);
}

static rn_result_t
_create_texture_array(void                                 *backend_ctx,
                      const struct rn_texture_array_desc_t *desc,
                      rn_texture_handle_t                  *out_handle) {

  if (!desc || desc->format != RN_TEXTURE_RGBA8)
    return RN_ERROR_INVALID_ARGUMENT;

  return _create_texture_internal(backend_ctx, GL_TEXTURE_2D_ARRAY, desc->width,
                                  desc->height, desc->layers, NULL, 0,
                                  out_handle);
}

static rn_result_t
_write_texture_array_layer(void                                  *backend_ctx,
                           const struct rn_texture_array_write_t *write,
                           const void *rgba_pixels, size_t size) {
  struct rn_gl_context *ctx = backend_ctx;

  if (!ctx || !write || !rgba_pixels)
    return RN_ERROR_INVALID_ARGUMENT;

  struct rn_gl_texture *gpu_texture = _texture(ctx, write->texture);

  if (!gpu_texture || gpu_texture->target != GL_TEXTURE_2D_ARRAY ||
      !write->width || !write->height || write->x > gpu_texture->width ||
      write->y > gpu_texture->height ||
      write->width > gpu_texture->width - write->x ||
      write->height > gpu_texture->height - write->y ||
      write->layer >= gpu_texture->layers)
    return RN_ERROR_INVALID_ARGUMENT;

  uint64_t required_bytes = (uint64_t)write->width * write->height;

  if (required_bytes > SIZE_MAX / 4u)
    return RN_ERROR_OVERFLOW;

  required_bytes *= 4u;

  if (size < (size_t)required_bytes)
    return RN_ERROR_INVALID_ARGUMENT;

  GLint binding, alignment, row_length;
  glGetIntegerv(GL_TEXTURE_BINDING_2D_ARRAY, &binding);
  glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
  glGetIntegerv(GL_UNPACK_ROW_LENGTH, &row_length);
  glBindTexture(GL_TEXTURE_2D_ARRAY, gpu_texture->gl_id);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
  glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, (GLint)write->x, (GLint)write->y,
                  (GLint)write->layer, (GLsizei)write->width,
                  (GLsizei)write->height, 1, GL_RGBA, GL_UNSIGNED_BYTE,
                  rgba_pixels);
  rn_result_t result = _gl_check(ctx->log, __func__);
  glPixelStorei(GL_UNPACK_ALIGNMENT, alignment);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, row_length);
  glBindTexture(GL_TEXTURE_2D_ARRAY, binding);
  return result;
}

static rn_result_t _write_texture(void *backend_ctx,
                                  const struct rn_texture_array_write_t *write,
                                  const void *rgba_pixels, size_t size) {
  struct rn_gl_context *ctx = backend_ctx;

  if (!ctx || !write || !rgba_pixels)
    return RN_ERROR_INVALID_ARGUMENT;

  struct rn_gl_texture *texture = _texture(ctx, write->texture);

  if (!texture || texture->borrowed || texture->imported ||
      texture->target != GL_TEXTURE_2D || !write->width || !write->height ||
      write->layer || write->x > texture->width || write->y > texture->height ||
      write->width > texture->width - write->x ||
      write->height > texture->height - write->y ||
      (uint64_t)write->width * write->height > SIZE_MAX / 4u ||
      size < (size_t)write->width * write->height * 4u)
    return RN_ERROR_INVALID_ARGUMENT;

  GLint binding, alignment, row_length;
  glGetIntegerv(GL_TEXTURE_BINDING_2D, &binding);
  glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
  glGetIntegerv(GL_UNPACK_ROW_LENGTH, &row_length);
  glBindTexture(GL_TEXTURE_2D, texture->gl_id);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
  glTexSubImage2D(GL_TEXTURE_2D, 0, write->x, write->y, write->width,
                  write->height, GL_RGBA, GL_UNSIGNED_BYTE, rgba_pixels);
  rn_result_t result = _gl_check(ctx->log, __func__);
  glPixelStorei(GL_UNPACK_ALIGNMENT, alignment);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, row_length);
  glBindTexture(GL_TEXTURE_2D, binding);
  return result;
}

static void _destroy_texture(void *backend_ctx, rn_texture_handle_t handle) {
  struct rn_gl_context *ctx = backend_ctx;

  if (!ctx)
    return;

  struct rn_gl_texture *gpu_texture = _texture(ctx, handle);

  if (!gpu_texture)
    return;

  _RN_GL_LOG_TRACE(ctx->log, "destroying texture %u (GL=%u)",
                   (unsigned int)handle, (unsigned int)gpu_texture->gl_id);

  if (!gpu_texture->borrowed)
    glDeleteTextures(1, &gpu_texture->gl_id);

  gpu_texture->alive = false;
}

static rn_result_t _set_texture(void *backend_ctx, uint32_t slot,
                                rn_texture_handle_t handle) {
  struct rn_gl_context *ctx = backend_ctx;

  if (!ctx)
    return RN_ERROR_INVALID_ARGUMENT;

  struct rn_gl_texture *gpu_texture = _texture(ctx, handle);
  if (!gpu_texture || slot >= (uint32_t)ctx->max_texture_units)
    return RN_ERROR_INVALID_ARGUMENT;

  glActiveTexture(GL_TEXTURE0 + slot);
  glBindTexture(gpu_texture->target, gpu_texture->gl_id);
  return _gl_check(ctx->log, __func__);
}

static bool _init_backend(bool imports_only, struct rn_backend_impl_t *impl,
                          const struct rn_allocator_t *alloc,
                          const struct rn_log_t *log, const void *backend_info,
                          struct rn_damage_state_t *damage,
                          const char *frag_dedicated, const char *frag_atlas) {

  if (!impl || !alloc || !alloc->alloc || !alloc->realloc || !alloc->free)
    return false;

  _RN_GL_LOG_TRACE(log, "initializing OpenGL backend");

  if (!glad_loaded) {
    _RN_GL_LOG_TRACE(log, "loading OpenGL function pointers through GLAD");

    if (!backend_info) {
      _RN_GL_LOG_ERROR(log, "OpenGL loader was not provided");
      return false;
    }

    rn_gl_load_proc load_proc = *(const rn_gl_load_proc *)backend_info;

    if (!load_proc || !gladLoadGLLoader((GLADloadproc)load_proc)) {
      _RN_GL_LOG_ERROR(log, "failed to initialize GLAD, did you provide "
                            "rn_init_options_t.gl_load_proc?");
      return false;
    }

    glad_loaded = true;
    _RN_GL_LOG_TRACE(log, "GLAD function loading succeeded");

  } else {
    _RN_GL_LOG_TRACE(log, "reusing previously loaded GLAD functions");
  }

  if (!GLAD_GL_VERSION_3_3) {
    _RN_GL_LOG_ERROR(log,
                     "OpenGL 3.3 is unavailable or GLAD is not initialized");
    return false;
  }

  _RN_GL_LOG_TRACE(log, "OpenGL 3.3 support confirmed");
  _RN_GL_LOG_TRACE(log, "allocating OpenGL backend state");

  struct rn_gl_context *ctx = alloc->alloc(sizeof(*ctx), alloc->ctx);

  if (!ctx) {
    _RN_GL_LOG_ERROR(log, "failed to allocate OpenGL backend context");
    return false;
  }

  memset(ctx, 0, sizeof(*ctx));
  ctx->damage = damage;
  ctx->cache_buffer_writes = !getenv("RN_GL_FORCE_BUFFER_UPLOAD");

  ctx->alloc = alloc;
  ctx->log = log;
  if (imports_only) {
    *impl = _rn_gl_dispatch;
    impl->ctx = ctx;
    return true;
  }

  _RN_GL_LOG_TRACE(log, "creating backend vertex array");

  glGenVertexArrays(1, &ctx->vertex_array);

  if (!ctx->vertex_array) {
    _RN_GL_LOG_ERROR(log, "glGenVertexArrays failed");
    (void)_gl_check(log, __func__);
    alloc->free(ctx, alloc->ctx);
    return false;
  }

  ctx->frag_atlas = frag_atlas ? frag_atlas : _frag_atlas;
  bool single_texture = !frag_dedicated && getenv("RN_GL_SINGLE_TEXTURE");
  ctx->frag_dedicated = frag_dedicated   ? frag_dedicated
                        : single_texture ? _frag_single_texture
                                         : _frag_dedicated;

  ctx->pipeline = RN_INVALID_HANDLE;
  ctx->index_buffer = RN_INVALID_HANDLE;

  for (size_t binding_index = 0; binding_index < RN_GL_MAX_BINDINGS;
       binding_index++)
    ctx->bindings[binding_index].handle = RN_INVALID_HANDLE;

  glGetIntegerv(GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, &ctx->max_texture_units);

  GLint viewport[4] = {0};

  glGetIntegerv(GL_VIEWPORT, viewport);

  *impl = _rn_gl_dispatch;
  impl->single_texture_batches =
      !frag_dedicated && !getenv("RN_GL_FORCE_MULTI_TEXTURE");
  if (single_texture)
    impl->texture_slots = 1;
  impl->ctx = ctx;
  impl->initial_canvas = (struct rn_box_u32_t){
      .x = viewport[0] > 0 ? (uint32_t)viewport[0] : 0,
      .y = viewport[1] > 0 ? (uint32_t)viewport[1] : 0,
      .width = (uint32_t)viewport[2],
      .height = (uint32_t)viewport[3],
  };

  _RN_GL_LOG_TRACE(log, "OpenGL backend initialized (VAO=%u)",
                   (unsigned int)ctx->vertex_array);

  return true;
}

bool rn_gl_backend_implement(struct rn_backend_impl_t    *impl,
                             const struct rn_allocator_t *alloc,
                             const struct rn_log_t       *log,
                             const void                  *backend_info,
                             struct rn_damage_state_t    *damage,
                             const char                  *frag_dedicated,
                             const char                  *frag_atlas) {
  return _init_backend(false, impl, alloc, log, backend_info, damage,
                       frag_dedicated, frag_atlas);
}

bool rn_gl_init_import_backend(struct rn_state_t *state, rn_gl_load_proc load) {
  return _init_backend(true, &state->backend, &state->allocator, &state->log,
                       &load, NULL, NULL, NULL);
}

void rn_gl_backend_fini(struct rn_backend_impl_t    *backend,
                        const struct rn_allocator_t *alloc) {

  if (!backend || !alloc || backend->create_buffer != _create_buffer)
    return;

  struct rn_gl_context *ctx = backend->ctx;

  if (!ctx)
    return;

  _RN_GL_LOG_TRACE(ctx->log,
                   "tearing down OpenGL backend (%zu buffer slots, %zu texture "
                   "slots, %zu pipeline slots)",
                   ctx->buffer_count, ctx->texture_count, ctx->pipeline_count);

  for (size_t resource_index = 0; resource_index < ctx->buffer_count;
       resource_index++)

    if (ctx->buffers[resource_index].alive)
      glDeleteBuffers(1, &ctx->buffers[resource_index].gl_id);

  for (size_t resource_index = 0; resource_index < ctx->texture_count;
       resource_index++)

    if (ctx->textures[resource_index].alive &&
        !ctx->textures[resource_index].borrowed)
      glDeleteTextures(1, &ctx->textures[resource_index].gl_id);

  for (size_t resource_index = 0; resource_index < ctx->pipeline_count;
       resource_index++)

    if (ctx->pipelines[resource_index].alive) {
      glDeleteProgram(ctx->pipelines[resource_index].gl_id);

      for (size_t binding_index = 0;
           binding_index < ctx->pipelines[resource_index].layout_count;
           binding_index++)
        ctx->alloc->free(
            ctx->pipelines[resource_index].attributes[binding_index],
            ctx->alloc->ctx);
    }

  _RN_GL_LOG_TRACE(ctx->log, "destroying backend vertex array (VAO=%u)",
                   (unsigned int)ctx->vertex_array);

  if (ctx->vertex_array)
    glDeleteVertexArrays(1, &ctx->vertex_array);

  _RN_GL_LOG_TRACE(ctx->log, "releasing OpenGL backend CPU resources");

  ctx->alloc->free(ctx->buffers, ctx->alloc->ctx);
  ctx->alloc->free(ctx->textures, ctx->alloc->ctx);
  ctx->alloc->free(ctx->pipelines, ctx->alloc->ctx);

  _RN_GL_LOG_TRACE(ctx->log, "OpenGL backend teardown complete");
  ctx->alloc->free(ctx, ctx->alloc->ctx);

  memset(backend, 0, sizeof(*backend));
}

rn_result_t rn_image_from_gl_texture(struct rn_state_t *state, uint32_t texture,
                                     uint32_t width, uint32_t height,
                                     struct rn_image_t *out_image) {

  if (!state || !out_image || !texture || !width || !height ||
      width > INT_MAX || height > INT_MAX)
    return RN_ERROR_INVALID_ARGUMENT;

  /* make sure this state uses the gl backend. */

  if (state->backend.create_texture != _create_texture)
    return RN_ERROR_BACKEND;

  struct rn_gl_context *ctx = state->backend.ctx;

  if (!ctx)
    return RN_ERROR_BAD_STATE;

  /* the texture must already exist in the current gl context
   * (or a gl context sharing its objects) */

  if (glIsTexture((GLuint)texture) != GL_TRUE)
    return RN_ERROR_INVALID_ARGUMENT;

  /* confirm the info */
  GLint prev_tex = 0;
  GLint actual_width = 0;
  GLint actual_height = 0;

  glGetIntegerv(GL_TEXTURE_BINDING_2D, &prev_tex);
  /* the borrowed texture must be a GL_TEXTURE_2D for this to work btw. but we
   * have no way of getting the actual target of the texture */
  glBindTexture(GL_TEXTURE_2D, (GLuint)texture);

  glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &actual_width);
  glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &actual_height);

  glBindTexture(GL_TEXTURE_2D, (GLuint)prev_tex);

  if (_gl_check(ctx->log, __func__) != RN_OK)
    return RN_ERROR_BACKEND;

  /* confirm the info */

  if (actual_width != (GLint)width || actual_height != (GLint)height)
    return RN_ERROR_INVALID_ARGUMENT;

  /* Recycle released slots for streams of short-lived imported buffers. */
  rn_texture_handle_t handle = 0;
  while (handle < ctx->texture_count && ctx->textures[handle].alive)
    handle++;
  if (handle == ctx->texture_count) {
    rn_result_t result = _ensure_textures(ctx);
    if (result != RN_OK)
      return result;
    ctx->texture_count++;
  }

  ctx->textures[handle] = (struct rn_gl_texture){
      .gl_id = (GLuint)texture,
      .target = GL_TEXTURE_2D,
      .width = width,
      .height = height,
      .layers = 1,
      .alive = true,
      .borrowed = true,
  };

  *out_image = (struct rn_image_t){
      .storage = RN_IMAGE_DEDICATED,
      .texture = handle,
      .width = width,
      .height = height,
      .layer = 0,
      .uv = {0.0f, 0.0f, 1.0f, 1.0f},
  };

  _RN_GL_LOG_TRACE(ctx->log,
                   "registered borrowed OpenGL texture %u "
                   "(GL=%u, %ux%u)",
                   (unsigned int)handle, (unsigned int)texture,
                   (unsigned int)width, (unsigned int)height);

  return RN_OK;
}

/*
 * Calling this invalidates every cached binding, because we assume there
 * was external GL work.
 */
rn_result_t rn_gl_set_state_preserved(struct rn_state_t *state,
                                      bool               preserved) {
  if (!state || state->backend.create_texture != _create_texture)
    return RN_ERROR_INVALID_ARGUMENT;

  struct rn_gl_context *ctx = state->backend.ctx;
  ctx->state_preserved = preserved;

  for (size_t i = 0; i < ctx->buffer_count; i++)
    ctx->buffers[i].last_size = 0;

  for (size_t i = 0; i < ctx->pipeline_count; i++)
    ctx->pipelines[i].screen_valid = false;

  ctx->viewport_valid = ctx->vao_bound = false;

  ctx->pipeline = RN_INVALID_HANDLE;
  ctx->index_buffer = RN_INVALID_HANDLE;
  for (unsigned i = 0; i < RN_GL_MAX_BINDINGS; i++)
    ctx->bindings[i].handle = RN_INVALID_HANDLE;
  return RN_OK;
}

uint32_t rn_gl_image_texture(const struct rn_state_t *state,
                             const struct rn_image_t *image) {
  if (!state || !image || state->backend.create_texture != _create_texture ||
      image->storage != RN_IMAGE_DEDICATED)
    return 0;
  struct rn_gl_texture *texture = _texture(state->backend.ctx, image->texture);
  return texture ? texture->gl_id : 0;
}

void rn_gl_adopt_texture(struct rn_state_t       *state,
                         const struct rn_image_t *image, bool shm) {
  struct rn_gl_texture *texture = _texture(state->backend.ctx, image->texture);
  texture->borrowed = false;
  texture->imported = true;
  texture->shm = shm;
}

bool rn_gl_is_shm(struct rn_state_t *state, const struct rn_image_t *image) {
  if (!rn_gl_image_texture(state, image))
    return false;
  return _texture(state->backend.ctx, image->texture)->shm;
}

bool rn_gl_is_dmabuf(struct rn_state_t *state, const struct rn_image_t *image) {
  if (!rn_gl_image_texture(state, image))
    return false;
  const struct rn_gl_texture *texture = _texture(state->backend.ctx, image->texture);
  return texture->imported && !texture->shm;
}
