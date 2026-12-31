#pragma once

#include "runara/runara.h"

typedef void *(*rn_gl_load_proc)(const char *name);

/* Make the OpenGL context current before initializing Runara. */
struct rn_gl_init_options_t {
  /* Required. Resolves OpenGL functions for the current context. */
  rn_gl_load_proc load_proc;
};

/* Borrow a current desktop OpenGL context and its EGL display. */
struct rn_gl_import_options_t {
  void *display;
  void *context;
};

/* The host binds the OpenGL context and framebuffer. If present is set,
 * rn_end() calls it with the scene damage or NULL for a full swap.
 * buffer_age returns zero if unknown. destroy releases user data when
 * Runara destroys a successfully created surface. */
struct rn_gl_surface_impl_t {
  void *user;
  unsigned (*buffer_age)(void *user);
  rn_result_t (*present)(void *user, uint32_t width, uint32_t height,
                         const struct rn_damage_t *damage);
  void (*destroy)(void *user);
};

/* Create and select a surface. Pass NULL for host-managed presentation.
 * Damage tracking is optional in either case. */
rn_result_t rn_gl_surface_create(struct rn_state_t                 *state,
                                 const struct rn_gl_surface_impl_t *impl,
                                 struct rn_surface_t              **out);

/* Borrow an EGL display and surface. Keep them valid until destruction.
 * Runara swaps buffers at rn_end(), using damage hints when available. */
rn_result_t rn_gl_egl_surface_create(struct rn_state_t *state, void *display,
                                     void *surface, struct rn_surface_t **out);

/* Prepare imports on a regular Runara state using the current EGL context.
 * Import-only states do this during initialization. Keep the same context
 * current for all imports, reads and releases. Builds without EGL import
 * support return RN_ERROR_BACKEND. */
rn_result_t rn_gl_prepare_imports(struct rn_state_t *state);

/* Check that the EGL context used for imports is current. */
bool rn_gl_import_context_current(const struct rn_state_t *state);

struct rn_gl_image_handles_t {
  uint32_t texture;
};

/* Borrow the native texture name until rn_image_release(). */
rn_result_t rn_gl_image_get_handles(const struct rn_state_t      *state,
                                    const struct rn_image_t      *image,
                                    struct rn_gl_image_handles_t *handles);

/* Borrow an existing OpenGL 2D texture.
 * Runara registers the texture for rendering but does not own it.
 * The caller must ensure the texture belongs to the current OpenGL context
 * or a compatible shared context.
 *
 * The texture must remain valid until rn_image_release() is called.
 * rn_image_release() destroys the Runara wrapper, not the GL texture.
 */
rn_result_t rn_gl_image_from_texture(struct rn_state_t *state, uint32_t texture,
                                     uint32_t width, uint32_t height,
                                     struct rn_image_t *out_image);

/* Tells Runara that it owns the following GL state between frames:
 *   - VAO/buffer bindings
 *   - Current shader program binding
 *   - Shader uniform bindings
 *   - Viewport position and dimension
 *   - Vertex attributes
 *   - Blending
 *   - Depth testing
 *   - Face culling
 *
 * You may NOT change any of this state if you set preserved to true.
 *
 * When this is enabled, Runara will skip redundant program/VAO/buffer bindings,
 * viewport setup and uniform updates and it will skip unchanged instance buffer
 * uploads. This improves performance.
 *
 * Calling this function invalidates every already cached render state once.
 */
rn_result_t rn_gl_set_state_preserved(struct rn_state_t *state, bool preserved);
