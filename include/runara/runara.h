#pragma once

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/* A color specified by 0.0-1.0 RGBA channels. */
typedef struct rn_color_t {
  float r, g, b, a;
} rn_color_t;

/* A box specified by 32-bit unsigned integer bounds. */
struct rn_box_u32_t {
  uint32_t x, y, width, height;
};

/* Opaque Runara state object. */
struct rn_state_t;
struct rn_surface_t;

/* Above this count, Runara uses stencil masks for damage regions when a stencil
 * attachment is available. */
#define RN_STENCIL_DAMAGE_THRESHOLD 8u

/* The rectangles are in framebuffer pixels with a top-left origin. */
struct rn_damage_rect_t {
  int32_t  x, y;
  uint32_t width, height;
};

struct rn_damage_t {
  const struct rn_damage_rect_t *rects;
  size_t                         count;
};

typedef void *(*rn_alloc_fn_t)(size_t size, void *ctx);
typedef void *(*rn_realloc_fn_t)(void *ptr, size_t size, void *ctx);
typedef void (*rn_free_fn_t)(void *ptr, void *ctx);

/* Specifies a custom allocator for Runara. All three callbacks must be
 * specified for a valid custom allocator. The ctx pointer can be used as
 * user data and is passed to all allocation functions. */
struct rn_allocator_t {
  rn_alloc_fn_t   alloc;
  rn_realloc_fn_t realloc;
  rn_free_fn_t    free;
  void           *ctx;
};

/* Specifies a logging level. */
enum rn_log_level_t {
  RN_LL_TRACE = 0,
  RN_LL_INFO,
  RN_LL_WARN,
  RN_LL_ERR,
  RN_LL_FATAL,
  RN_LL_COUNT
};

/* Specifies the callback to use for emitting an individual log entry. */
typedef void (*rn_log_write_fn_t)(FILE *stream, enum rn_log_level_t level,
                                  const char *subsystem, const char *function,
                                  const char *file, int line, const char *fmt,
                                  va_list args);

/* Specifies the logging options for Runara. */
struct rn_log_options_t {
  /* If Runara should emit RN_TRACE (verbose) logs. */
  bool verbose;
  /* If Runara should not log to the console (still logs to the logfile if
   * logfile is true). */
  bool quiet;
  /* If Runara should log to a logfile (default is at
   * ~/.local/state/runara/logs/runara-[date-and-time]). If .log_stream is supplied,
   * Runara logs to the supplied file stream. */
  bool logfile;
  /* The file stream Runara logs to; optional.
   * The FILE* is borrowed and not owned by Runara.
   * If not supplied and log_to_file is enabled,
   * logging goes to ~/.local/state/runara/logs/runara-[date-and-time]. */
  FILE *log_stream;

  /* The callback to use for emitting an individual log entry; optional.
   * If not supplied, the default, internal write callback is used. */
  rn_log_write_fn_t log_cb;
};

/* Specifies a render backend to use with Runara. */
enum rn_backend_type_t {
  /* Uses OpenGL 3.3 internally. */
  RN_RENDER_BACKEND_OPENGL = 0,
  /* Uses Vulkan 1.0 internally. */
  RN_RENDER_BACKEND_VULKAN
};

typedef enum rn_result_t {
  RN_OK = 0,
  RN_ERROR_INVALID_ARGUMENT,
  RN_ERROR_OUT_OF_MEMORY,
  RN_ERROR_BACKEND,
  RN_ERROR_BAD_STATE,
  RN_ERROR_OVERFLOW,
  RN_ERROR_ATLAS_FULL
} rn_result_t;

typedef rn_result_t (*rn_prepare_frame_fn_t)(void *user);

struct rn_gl_init_options_t;
struct rn_vk_init_options_t;

struct rn_init_options_t {
  /* Optional, when not supplied, libc allocator functions are used (malloc(),
   * free(), realloc()). */
  struct rn_allocator_t allocator;

  /* Options for logging. */
  struct rn_log_options_t log;

  /* The render backend to use for this Runara state. */
  enum rn_backend_type_t render_backend;

  /* Optional. Enables partial rendering and presentation. If enabled, use
   * rn_set_frame_damage() to tell Runara to only present/redraw in the
   * specified regions. */
  bool enable_damage;

  /* Supply the options for the selected backend from <runara/opengl.h>
   * or <runara/vulkan.h>. */
  const struct rn_gl_init_options_t *gl_options;
  const struct rn_vk_init_options_t *vk_options;

  /* Optional. The GLSL shader source for the dedicated-texture fragment shader.
   * If you intend to use this option, look at src/[opengl or vulkan]/backend.c
   * for the internal vertex source (_vertex_src) and dedicated fragment source
   * (_frag_dedicated). The specified fragment shader needs to be compatible
   * with the internal vertex shader, as it is fixed.
   * */
  const char *shader_fragment_dedicated_src;
  /* Optional. The GLSL shader source for the atlas-subtexture fragment shader.
   * If you intend to use this option, look at src/[opengl or vulkan]/backend.c
   * for the internal vertex source (_vertex_src) and atlas fragment source
   * (_frag_atlas). The specified fragment shader needs to be compatible
   * with the internal vertex shader, as it is fixed.
   * */
  const char *shader_fragment_atlas_src;

  /* Optional. By default, Runara uses scissoring instead of stencil masks for
   * damage if the number of per-frame damage regions is between 2 and
   * RN_STENCIL_DAMAGE_THRESHOLD. Setting this to true will use stencil masks
   * for every number of damage regions except n=1.
   *
   * Note that by default, this will issue one draw call per
   * batch **per damage region** (given the number of damage
   * regions is no more than RN_STENCIL_DAMAGE_THRESHOLD). Profiling has
   * consistently shown 20-30% better GPU times when this was enabled.
   *
   * If you want to minimize draw calls, enable this. */
  bool stencil_only_damage;

  /* Optional. rn_begin() calls prepare_frame(prepare_user) after computing
   * the repair region, before drawing starts. Use this to import textures
   * or queue uploads. Return RN_OK to continue or an error to cancel the
   * frame without presenting it. */
  rn_prepare_frame_fn_t prepare_frame;
  void                 *prepare_user;
};

struct rn_rect_t {
  float x, y, width, height;
};

/* Image storage. */
enum rn_image_storage_t {
  /* Dedicated storage. Allocates a dedicated render texture for the image. */
  RN_IMAGE_DEDICATED,
  /* Atlas storage. Allocates place in the internal 3D image atlas and stores
     the image in the atlas. */
  RN_IMAGE_ATLAS
};

/* An opaque handle for a render buffer. */
typedef uint32_t rn_buffer_handle_t;
/* An opaque handle for a render texture. */
typedef uint32_t rn_texture_handle_t;
/* An opaque handle for a render pipeline. */
typedef uint32_t rn_pipeline_handle_t;

/* Specifies data for an image. */
struct rn_image_t {
  enum rn_image_storage_t storage;
  rn_texture_handle_t     texture;
  /* The width in pixels of the image. */
  uint32_t width;
  /* The height in pixels of the image. */
  uint32_t height;
  /* The layer (depth) in the 3D image atlas. Only used if storage is
   * RN_IMAGE_ATLAS. */
  uint32_t layer;
  /* The UV coordinates of the image. */
  float uv[4];
  /* Map destination x to v and destination y to u. */
  bool swap_uv_axes;
  /* Use premultiplied alpha blending for this image. */
  bool premultiplied;
  /* Used to skip blending when the sampled region is fully opaque. Specify this
   * for GPU time performance improvements if you already know the texture is going
   * to be opaque. */
  bool opaque;
};

/* Get the human-readable string from an rn_result_t. */
const char *rn_result_to_str(rn_result_t result);

/* Upload tightly packed RGBA8 pixels to the atlas. If the image is too large
 * or the atlas is full, it will use a dedicated texture instead. Check
 * image->storage for the selected storage and release the image with
 * rn_image_release(). */
rn_result_t rn_image(struct rn_state_t *state, uint32_t width, uint32_t height,
                     const void *rgba, size_t byte_count,
                     struct rn_image_t *image);

/* Upload a dedicated texture to the renderer. Runara returns the created
 * rn_image_t image. Both the image wrapper AND the underlying GPU texture are
 * owned by the renderer. rn_image_release() deallocates the underlying GPU
 * texture.
 */
rn_result_t rn_image_dedicated(struct rn_state_t *state, uint32_t width,
                               uint32_t height, const void *rgba,
                               size_t byte_count, struct rn_image_t *image);

/* Update a dedicated image or atlas region in place, outside rn_begin/rn_end.
 * region is relative to the image, or NULL for the entire image.
 * Pixels are tightly packed RGBA8 rows covering region.
 * Borrowed images and DMA-BUF imports cannot be updated this way. */
rn_result_t rn_image_update(struct rn_state_t         *state,
                            const struct rn_image_t   *image,
                            const struct rn_box_u32_t *region, const void *rgba,
                            size_t byte_count);

/* Upload texture data to the renderer-managed texture atlas. Use this for
 * texture data you need packed, e.g. glyphs. Runara returns the created
 * rn_image_t image. The returned image is a subsection of the renderer-managed
 * 3D atlas texture with ready UVs. */
rn_result_t rn_image_atlas(struct rn_state_t *state, uint32_t width,
                           uint32_t height, const void *rgba, size_t byte_count,
                           struct rn_image_t *image);
/* Release and clear the original image. Discard any copies or cropped views.
 * Release dedicated images between frames or in prepare_frame. Atlas regions
 * released during a frame become available for reuse when the frame ends. */
rn_result_t rn_image_release(struct rn_state_t *state,
                             struct rn_image_t *image);

/* Begin drawing. If prepare_frame fails, rn_begin() returns its error.
 * Call rn_end() only when rn_begin() returns RN_OK. */
rn_result_t rn_begin(struct rn_state_t *state);

/* Supplies changes since the last presentation for the selected surface. The
 * rectangle storage remains valid through rn_begin. NULL requests a full
 * redraw, and an empty region means the scene did not change. A new or
 * invalidated output needs a full redraw before it can reuse pixels.
 */
rn_result_t rn_set_frame_damage(struct rn_state_t        *state,
                                const struct rn_damage_t *damage);
/* Clears the selected surface's history after its contents become unknown. */
void rn_invalidate_damage(struct rn_state_t *state);
/* Select a surface between frames. Creation selects the new surface.
 * Pass NULL to deselect. Each surface keeps its own damage history.
 * For OpenGL the caller binds the matching context and framebuffer. */
rn_result_t rn_surface_set_current(struct rn_state_t   *state,
                                   struct rn_surface_t *surface);

/* Destroy a surface between frames. This deselects it if current.
 * rn_state_fini() destroys any remaining surfaces. */
rn_result_t rn_surface_destroy(struct rn_state_t   *state,
                               struct rn_surface_t *surface);

/* True if damage tracking is enabled and this surface can pass damage to
 * its presenter. Partial redraw can still work without partial present. */
bool rn_surface_supports_partial_present(const struct rn_surface_t *surface);

/* True after a successful presentation with damage hints. The presenter
 * may still decide to update the whole window. Reset by rn_begin(). */
bool rn_frame_presented_with_damage(const struct rn_state_t *state);

/* Reports whether the last frame was skipped or its swapchain was out of date.
 */
bool rn_frame_skipped(const struct rn_state_t *state);
/* Copies one rectangle at a given index from the regions actually redrawn by
 * Runara. Note that this is different from submitted per-frame damage regions
 * as it is concerned with the buffer repair regions that were redrawn.
 */
bool rn_get_frame_damage_rect(const struct rn_state_t *state, size_t index,
                              struct rn_damage_rect_t *rect);
/* Tests framebuffer coordinates against the current frame's repair region and
 * checks if they are inside. */
bool rn_damage_intersects(const struct rn_state_t *state,
                          struct rn_rect_t         rect);

/* Clear color buffer with a specified color. */
rn_result_t rn_clear_color(struct rn_state_t *state, struct rn_color_t color);
/* Clear color buffer. */
rn_result_t rn_clear_color_buffer(struct rn_state_t *state);

/* Draw a rectangle. */
rn_result_t rn_draw_rect(struct rn_state_t *state, struct rn_rect_t rect,
                         struct rn_color_t color);

/* Draw a rectangle with uniformly rounded corners. The radius is clamped
 * to half the shorter side. Custom atlas shaders must handle kind 3 with
 * center-relative UVs and the flat radius at location 6 (v_radius on GL). */
rn_result_t rn_draw_rect_rounded(struct rn_state_t *state, struct rn_rect_t rect,
                                 float radius, struct rn_color_t color);

/* Draw a texture from an rn_image_t with a tint at a given rect. */
rn_result_t rn_draw_texture(struct rn_state_t       *state,
                            const struct rn_image_t *image,
                            struct rn_rect_t rect, struct rn_color_t tint);

/* End drawing with Runara. */
rn_result_t rn_end(struct rn_state_t *state);

#define RN_DMABUF_MAX_PLANES 4

struct rn_dmabuf_plane_t {
  int      fd;
  uint32_t offset, stride;
};

/* Vulkan uses BT.601, narrow range and a supported chroma location by
 * default. EGL uses the driver defaults. RGB imports ignore these fields. */
enum rn_ycbcr_model_t { RN_YCBCR_BT601, RN_YCBCR_BT709, RN_YCBCR_BT2020 };
enum rn_ycbcr_range_t { RN_YCBCR_NARROW, RN_YCBCR_FULL };
enum rn_chroma_location_t {
  RN_CHROMA_AUTO,
  RN_CHROMA_COSITED,
  RN_CHROMA_MIDPOINT
};

struct rn_dmabuf_desc_t {
  uint32_t                 width, height, format;
  uint64_t                 modifier;
  uint32_t                 plane_count;
  struct rn_dmabuf_plane_t planes[RN_DMABUF_MAX_PLANES];
  /* Borrowed sync-file fd, or -1 to wait on implicit DMA-BUF fences. */
  int                       acquire_fence_fd;
  bool                      premultiplied;
  enum rn_ycbcr_model_t     ycbcr_model;
  enum rn_ycbcr_range_t     ycbcr_range;
  enum rn_chroma_location_t chroma_x, chroma_y;
};

/* Native-endian ARGB8888 or opaque XRGB8888. Stride and size are bytes.
 * Runara copies the supplied pixels before returning. */
struct rn_shm_desc_t {
  uint32_t    width, height, stride;
  const void *data;
  size_t      size;
  bool        opaque;
};

/* Import into a zero-initialized image between frames or in prepare_frame.
 * Plane and fence FDs are borrowed. Release the image with rn_image_release().
 * OpenGL DMA-BUF imports require a current EGL context. */
rn_result_t rn_image_from_dmabuf(struct rn_state_t             *state,
                                 const struct rn_dmabuf_desc_t *desc,
                                 struct rn_image_t             *image);

/* Reuse an imported image without recreating it. Pass a borrowed sync-file
 * fd or -1 for implicit synchronization. Reacquire before each Vulkan
 * submission that samples the image. */
rn_result_t rn_image_acquire_dmabuf(struct rn_state_t       *state,
                                    const struct rn_image_t *image,
                                    int                      acquire_fence_fd);

/* Upload between frames or in prepare_frame. A new, zero-initialized image
 * needs a full upload. Updates must keep size and opacity unchanged.
 * Pass NULL for a full upload. A non-NULL array with zero regions
 * leaves an existing image untouched. */
rn_result_t rn_image_upload_shm(struct rn_state_t          *state,
                                const struct rn_shm_desc_t *desc,
                                const struct rn_box_u32_t  *regions,
                                size_t region_count, struct rn_image_t *image);

/* Export a sync file between frames. On RN_OK close the returned fd when
 * done. A negative fd on success means the work has already finished.
 *
 * Vulkan exports the latest rn_end() or rn_vk_import_end() submission
 * once. Enable interop_features.enable_render_fence_export at setup.
 * OpenGL uses the current EGL context on first use. Keep it current for
 * later exports. If native fences are unavailable, OpenGL waits for reads
 * to finish before returning. */
rn_result_t rn_export_render_fence(struct rn_state_t *state,
                                   int               *out_sync_file_fd);

struct rn_gl_import_options_t;
struct rn_vk_import_options_t;

/* Supply exactly one backend. The native handles remain owned by the caller. */
struct rn_import_options_t {
  const struct rn_gl_import_options_t *gl_options;
  const struct rn_vk_import_options_t *vk_options;
};

/* Create a state for image imports only, without drawing or presentation.
 * Use rn_image_release() for images and rn_state_fini() for the state.
 * Keep any native handles you pass to the external options valid until
 * teardown. Returns NULL on failure.
 */
struct rn_state_t *
rn_state_init_for_importing(const struct rn_import_options_t *options);

/* Return whether a drawing frame or external Vulkan access is active. */
bool rn_state_frame_active(const struct rn_state_t *state);

/* Return the backend of an initialized state. */
enum rn_backend_type_t rn_state_get_backend(const struct rn_state_t *state);

/* Init Runara state. */
struct rn_state_t *rn_state_init(const struct rn_init_options_t *options);

/* Destroy Runara state. */
void rn_state_fini(struct rn_state_t *state);

/* Set canvas bounds. */
void rn_canvas_set_bounds(struct rn_state_t         *state,
                          const struct rn_box_u32_t *canvas);
