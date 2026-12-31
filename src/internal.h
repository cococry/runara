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

#include "runara/runara.h"
#ifdef RN_HAS_OPENGL
#include "runara/opengl.h"
#endif
#include "src/backend.h"
#include "src/damage.h"
#include "src/log.h"
#include "src/renderer.h"

struct rn_state_t {
  struct rn_allocator_t  allocator;
  struct rn_log_t        log;
  bool                   owns_log_stream;
  struct rn_gl_importer *gl_importer;

  struct rn_backend_impl_t  backend;
  bool                      backend_init;
  struct rn_damage_state_t *damage;

  enum rn_backend_type_t backend_type;

  struct rn_renderer_t renderer;
  bool                 renderer_init;
};

#ifdef RN_HAS_OPENGL
bool rn_gl_import_backend(struct rn_state_t                   *state,
                          const struct rn_gl_import_options_t *options);
bool rn_gl_init_import_backend(struct rn_state_t *state, rn_gl_load_proc load);
bool rn_gl_is_shm(struct rn_state_t *state, const struct rn_image_t *image);
bool rn_gl_is_dmabuf(struct rn_state_t *state, const struct rn_image_t *image);
void rn_gl_adopt_texture(struct rn_state_t       *state,
                         const struct rn_image_t *image, bool shm);
#endif
#ifdef RN_HAS_VULKAN
bool rn_vk_import_backend(struct rn_state_t                   *state,
                          const struct rn_vk_import_options_t *options);
#endif
