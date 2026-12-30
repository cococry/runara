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

#include "../include/runara/runara.h"
#include "src/backend.h"
#include "src/internal.h"
#include "src/log.h"
#include "src/profiling.h"
#include <assert.h>
#include <stdlib.h>

#define RN_SUBSYS_NAME "CORE"

static void       *_default_alloc(size_t size, void *ctx);
static void       *_default_realloc(void *ptr, size_t size, void *ctx);
static void        _default_free(void *ptr, void *ctx);
static void        _log_init(struct rn_state_t             *state,
                             const struct rn_log_options_t *log_opts);
static const char *_backend_type_to_str(enum rn_backend_type_t type);

static void *_default_alloc(size_t size, void *ctx) {
  RN_PROFILE_SCOPE();
  (void)ctx;
  return malloc(size);
}

static void *_default_realloc(void *ptr, size_t size, void *ctx) {
  RN_PROFILE_SCOPE();
  (void)ctx;
  return realloc(ptr, size);
}

static void _default_free(void *ptr, void *ctx) {
  RN_PROFILE_SCOPE();
  (void)ctx;
  free(ptr);
}

static void _log_init(struct rn_state_t             *state,
                      const struct rn_log_options_t *log_opts) {
  RN_PROFILE_SCOPE();
  assert(state && log_opts);

  state->log =
      (struct rn_log_t){.stream = stdout,
                        .verbose = log_opts->verbose,
                        .quiet = log_opts->quiet,
                        .write_cb = log_opts->log_cb ? log_opts->log_cb
                                                     : rn_log_write_cb_default};

  if (log_opts->logfile && !log_opts->log_stream) {
    const char *path = rn_log_get_filepath();
    FILE       *stream = path ? fopen(path, "a") : NULL;

    if (stream) {
      RN_INFO(state->log, "Logging to logfile '%s'", path);
      setvbuf(stream, NULL, _IONBF, 0);

      state->log.stream = stream;
      state->owns_log_stream = true;

    } else {
      /* Fall back to stdout. */
      RN_ERROR_HEADLESS("failed to open Runara logfile");
    }

  } else if (log_opts->log_stream) {
    RN_INFO(state->log, "Logging to host-specified log stream.");
    setvbuf(log_opts->log_stream, NULL, _IONBF, 0);

    state->log.stream = log_opts->log_stream;
    state->owns_log_stream = false;
  }
}

static const char *_backend_type_to_str(enum rn_backend_type_t type) {
  RN_PROFILE_SCOPE();

  switch (type) {
  case RN_RENDER_BACKEND_OPENGL:
    return "OpenGL";
  case RN_RENDER_BACKEND_VULKAN:
    return "Vulkan";
  }

  return "Unknown";
}

const char *rn_result_to_str(rn_result_t result) {
  RN_PROFILE_SCOPE();

  switch (result) {
  case RN_OK:
    return "Success";
  case RN_ERROR_INVALID_ARGUMENT:
    return "Invalid argument";
  case RN_ERROR_OUT_OF_MEMORY:
    return "Out of memory";
  case RN_ERROR_BACKEND:
    return "Rendering backend error";
  case RN_ERROR_BAD_STATE:
    return "Invalid renderer state";
  case RN_ERROR_OVERFLOW:
    return "Buffer or integer overflow";
  case RN_ERROR_ATLAS_FULL:
    return "Texture atlas is full";
  default:
    return "Unknown Runara error";
  }
}

static struct rn_state_t *
_allocate_state(const struct rn_init_options_t *options) {
  struct rn_allocator_t allocator = options->allocator;

  if (!allocator.alloc && !allocator.realloc && !allocator.free) {
    allocator.alloc = _default_alloc;
    allocator.realloc = _default_realloc;
    allocator.free = _default_free;

  } else if (!allocator.alloc || !allocator.realloc || !allocator.free) {
    RN_ERROR_HEADLESS("custom allocator requires alloc, realloc and free");
    return NULL;
  }

  struct rn_state_t *state = allocator.alloc(sizeof(*state), allocator.ctx);

  if (!state) {
    RN_ERROR_HEADLESS("failed to allocate Runara state");
    return NULL;
  }

  *state = (struct rn_state_t){0};

  state->allocator = allocator;

  RN_TRACE(state->log, "State allocated");

  _log_init(state, &options->log);
  RN_TRACE(state->log, "Log initialized");

  return state;
}

bool rn_state_frame_active(const struct rn_state_t *state) {
  return state && state->renderer.frame_active;
}

enum rn_backend_type_t rn_state_get_backend(const struct rn_state_t *state) {
  return state->backend_type;
}

struct rn_state_t *
rn_state_init_for_importing(const struct rn_import_options_t *options) {
  if (!options || !!options->opengl == !!options->vulkan)
    return NULL;

  struct rn_state_t *state = _allocate_state(&(struct rn_init_options_t){0});
  if (!state)
    return NULL;

#ifdef RN_HAS_EGL_IMPORT
  if (options->opengl) {
    state->backend_type = RN_RENDER_BACKEND_OPENGL;
    state->backend_init = rn_gl_import_backend(state, options->opengl);
  }
#endif
#ifdef RN_HAS_VULKAN
  if (options->vulkan) {
    state->backend_type = RN_RENDER_BACKEND_VULKAN;
    state->backend_init = rn_vk_import_backend(state, options->vulkan);
  }
#endif
  if (!state->backend_init) {
    rn_state_fini(state);
    return NULL;
  }
  return state;
}

struct rn_state_t *rn_state_init(const struct rn_init_options_t *options) {
  RN_PROFILE_SCOPE();

  if (!options) {
    RN_ERROR_HEADLESS("NULL rn_init_options_t supplied, cannot initialize");
    return NULL;
  }

  struct rn_state_t *state = _allocate_state(options);
  if (!state)
    return NULL;
  struct rn_allocator_t allocator = state->allocator;

  if (options->enable_damage) {
    state->damage = allocator.alloc(sizeof(*state->damage), allocator.ctx);
    if (!state->damage) {
      RN_ERROR(state->log, "failed to allocate damage state");
      rn_state_fini(state);
      return NULL;
    }

    *state->damage = (struct rn_damage_state_t){
        .scissor = !options->stencil_only_damage,
    };
  }

  if (!rn_backend_implement(&state->backend, options->render_backend,
                            &state->allocator, &state->log,
                            options->render_backend == RN_RENDER_BACKEND_VULKAN
                                ? (const void *)options->vk_options
                                : (const void *)&options->gl_load_proc,
                            state->damage,
                            options->shader_fragment_dedicated_src,
                            options->shader_fragment_atlas_src)) {
    RN_FATAL(state->log, "Failed to implement rendering backend (Backend: %s)",
             _backend_type_to_str(options->render_backend));
    rn_state_fini(state);

    return NULL;
  }

  state->backend_init = true;
  state->backend_type = options->render_backend;

  if (options->render_backend == RN_RENDER_BACKEND_OPENGL) {
    state->backend.prepare_frame = options->gl_prepare_frame;
    state->backend.prepare_user = options->gl_prepare_user;
  }

  RN_TRACE(state->log, "Render backend initialized (Backend: %s)",
           _backend_type_to_str(options->render_backend));

  int renderer_res = rn_renderer_init(state);

  if (renderer_res != RN_OK) {
    RN_FATAL(state->log, "Failed to initialize renderer: %s",
             rn_result_to_str(renderer_res));

    rn_state_fini(state);

    return NULL;
  }

  state->renderer.custom_atlas = options->shader_fragment_atlas_src != NULL;
  state->renderer_init = true;

  RN_INFO(state->log, "Runara initialized successfully");

  return state;
}

void rn_state_fini(struct rn_state_t *state) {
  RN_PROFILE_SCOPE();

  if (!state) {
    RN_ERROR_HEADLESS("Trying to destroy NULL Runara state (tf?)");
    return;
  }

  RN_TRACE(state->log, "destroying Runara state");

  if (state->renderer_init) {
    assert(state->backend_init);
    rn_renderer_fini(state);
  }

  if (state->backend_init)
    rn_backend_fini(&state->backend, state->backend_type, &state->allocator);

  if (state->gl_importer)
    state->allocator.free(state->gl_importer, state->allocator.ctx);
  rn_damage_state_fini(state);
  if (state->owns_log_stream)
    fclose(state->log.stream);

  state->allocator.free(state, state->allocator.ctx);
}
