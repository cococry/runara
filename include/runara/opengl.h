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

#define RN_GL_DMABUF_MAX_PLANES 4

struct rn_gl_dmabuf_plane_t {
  int      fd;
  uint32_t offset, stride;
};

struct rn_gl_dmabuf_desc_t {
  uint32_t                    width, height, format;
  uint64_t                    modifier;
  uint32_t                    plane_count;
  struct rn_gl_dmabuf_plane_t planes[RN_GL_DMABUF_MAX_PLANES];
  int                         acquire_fence_fd;
  bool                        premultiplied;
};

struct rn_gl_shm_desc_t {
  uint32_t    width, height, stride;
  const void *data;
  size_t      size;
  bool        opaque;
};

/* Prepare imports on a regular Runara state using the current EGL context.
 * Import-only states do this during initialization. Keep the same context
 * current for all imports, reads and releases. */
rn_result_t rn_gl_prepare_imports(struct rn_state_t *state);

/* Check that the EGL context used for imports is current. */
bool rn_gl_import_context_current(const struct rn_state_t *state);

/* Import a DMA-BUF into a zero-initialized image. Plane FDs and the acquire
 * fence are borrowed. Use -1 for implicit synchronization. The texture
 * samples the original storage. Release it with rn_texture_release(). */
rn_result_t rn_gl_image_from_dmabuf(struct rn_state_t                *state,
                                    const struct rn_gl_dmabuf_desc_t *desc,
                                    struct rn_image_t                *image);

/* Wait for the next use of an imported DMA-BUF without recreating its texture.
 * The fence is borrowed. Pass -1 for implicit synchronization. */
rn_result_t rn_gl_image_acquire_dmabuf(struct rn_state_t       *state,
                                       const struct rn_image_t *image,
                                       int acquire_fence_fd);

/* Upload native-endian ARGB8888 or opaque XRGB8888 pixels. Pass NULL regions
 * for a full upload. A zero-initialized image requires a full upload.
 * For an existing SHM image of the same size and opacity, pass damage in
 * buffer pixels. A non-NULL array with zero regions leaves the image intact. */
rn_result_t rn_gl_image_upload_shm(struct rn_state_t             *state,
                                   const struct rn_gl_shm_desc_t *desc,
                                   const struct rn_box_u32_t     *regions,
                                   size_t                         region_count,
                                   struct rn_image_t             *image);

/* Borrow the native texture name until rn_texture_release(). */
uint32_t rn_gl_image_texture(const struct rn_state_t *state,
                             const struct rn_image_t *image);

/* Export a sync file for preceding GL reads. The caller closes the FD.
 * If native fences are unavailable, finish the reads and return -1. */
int rn_gl_export_release_fence(struct rn_state_t *state);

/* Borrow an existing OpenGL 2D texture.
 * Runara registers the texture for rendering but does not own it.
 * The caller must ensure the texture belongs to the current OpenGL context
 * or a compatible shared context.
 *
 * The texture must remain valid until rn_texture_release() is called.
 * rn_texture_release() destroys the Runara wrapper, not the GL texture.
 */
rn_result_t rn_image_from_gl_texture(struct rn_state_t *state, uint32_t texture,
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

/* Creates a damage target for a borrowed EGL display and surface. Both
 * handles remain valid while the target is registered.
 */
rn_result_t rn_gl_egl_damage_target_create(struct rn_state_t *state,
                                           void *display, void *surface,
                                           struct rn_damage_target_t **out);
