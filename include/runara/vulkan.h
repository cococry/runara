#pragma once

#include "runara/runara.h"

#include <stdbool.h>
#include <stdint.h>
#include <vulkan/vulkan.h>

enum rn_vk_target_mode_t {
  /* Managed: Runara creates a WSI surface, swapchain and presents each frame. */
  RN_VK_TARGET_MANAGED = 0,
  /* External: the host owns images and Runara records and submits rendering. */
  RN_VK_TARGET_EXTERNAL
};

typedef uint32_t rn_vk_target_handle_t;

#define RN_VK_INVALID_TARGET   UINT32_MAX
#define RN_VK_FRAMES_IN_FLIGHT 3u

/* Window callbacks for creating and sizing a native VkSurfaceKHR. */
struct rn_vk_surface_impl_t {
  /* Per-window user data passed to both callbacks. */
  void *user;

  /* Creates a native VkSurfaceKHR. Runara owns and destroys this handle. */
  VkResult (*create_vk_surface)(void *user, VkInstance instance,
                                VkSurfaceKHR *out_vk_surface);

  /* Returns the window framebuffer dimensions in physical pixels. */
  void (*framebuffer_size)(void *user, uint32_t *width, uint32_t *height);

  /* Requests immediate presentation without vsync. Creation fails if
   * unsupported. False preserves the default FIFO presentation mode.
   */
  bool disable_vsync;
  /* Fall back to FIFO when immediate presentation is unavailable. */
  bool allow_vsync_fallback;
};

/* Borrowed, native-endian SPIR-V words. size is in bytes, not words.
 * Zero-initialize to leave an override unset. Code must be uint32_t-aligned,
 * target Vulkan 1.0, use entry point "main", and match Runara's fixed vertex
 * interface, descriptors and push constants. Keep code alive until
 * rn_state_fini(), including any pipelines created after initialization.
 */
struct rn_vk_spirv_t {
  const uint32_t *code;
  size_t          size;
};

/* Dedicated shaders have one sampler per texture slot. Compile variants with
 * RN_TEXTURE_SLOTS=4, 8 and 16. Runara selects one from the device limits.
 * When any variant is supplied, the selected variant must be present.
 */
struct rn_vk_dedicated_spirv_t {
  struct rn_vk_spirv_t slots_4, slots_8, slots_16;
};

enum rn_vk_feature_t {
  RN_VK_FEATURE_DEFAULT = 0,
  RN_VK_FEATURE_ENABLED,
  RN_VK_FEATURE_DISABLED,
};

/* Zero-initialize to leave Linux interop disabled. */
struct rn_vk_interop_features_t {
  /* Request DMA-BUF import if supported on a Runara-created device.
   * A borrowed device must already support the requested imports. */
  bool enable_dmabuf_import;

  /* Require sync-file export for rendering or import-only submissions.
   * Independent of DMA-BUF import. Initialization fails if unavailable. */
  bool enable_render_fence_export;

  /* For DMA-BUF sampling, DEFAULT and ENABLED use supported features on a
   * Runara-created device. DISABLED opts out. On a borrowed device only
   * ENABLED permits use and the host must have enabled the Vulkan feature.
   * Two-plane 4:4:4 sampling also requires sampler YCbCr conversion. */
  enum rn_vk_feature_t sampler_ycbcr_conversion;
  enum rn_vk_feature_t ycbcr_2plane_444;
};

/* Specifies options for Vulkan initialization. */
struct rn_vk_init_options_t {
  /* Selects managed window presentation or host-owned external images. */
  enum rn_vk_target_mode_t mode;

  /* User data passed to instance_extensions and accept_device. */
  void *user;

  /* Optional in external mode. Return required instance extensions.
   * The returned names must remain valid for vkCreateInstance().
   */
  const char *const *(*instance_extensions)(void *user, uint32_t *count);

  /* Optional in all modes. */
  bool (*accept_device)(void *user, VkInstance instance,
                        VkPhysicalDevice physical_device);

  /* Optional additional device extensions provided by the user. */
  const char *const *device_extensions;
  uint32_t           device_extension_count;

  /* External mode uses this format for its compatible render pass.
   * VK_FORMAT_UNDEFINED selects VK_FORMAT_B8G8R8A8_UNORM.
   * All registered external targets must use the selected format.
   */
  VkFormat external_format;

  struct rn_vk_interop_features_t interop_features;

  /* Optional callback after selecting the image and computing its repair
   * region. Texture uploads and acquisitions for the frame can be queued here.
   */
  void (*prepare_frame)(void *user);

  /* Optional precompiled fragment overrides. These take precedence over the
   * corresponding GLSL source in rn_init_options_t and skip shaderc entirely.
   * Unset overrides preserve the GLSL/built-in shader behavior. The atlas
   * variant uses one sampler2DArray. See shaders/ for the fixed interfaces.
   */
  struct rn_vk_spirv_t           shader_fragment_atlas_spirv;
  struct rn_vk_dedicated_spirv_t shader_fragment_dedicated_spirv;
};

/* Describes all Vulkan native handles managed by Runara. */
struct rn_vk_native_handles_t {
  VkInstance       instance;
  VkPhysicalDevice physical_device;
  VkDevice         device;
  VkQueue          graphics_queue;
  uint32_t         graphics_queue_family;
};

/* Borrow an existing device and graphics queue. DMA-BUF import requires
 * external memory, DRM modifier, foreign queue and sync-file semaphore
 * support. For fence export, enable VK_KHR_external_semaphore_fd with
 * exportable SYNC_FD semaphores. */
struct rn_vk_import_options_t {
  struct rn_vk_native_handles_t   handles;
  struct rn_vk_interop_features_t interop_features;
};

struct rn_vk_image_handles_t {
  VkImage                  image;
  VkImageView              view;
  VkSampler                sampler;
  VkFormat                 format;
  VkSamplerYcbcrConversion conversion;
  uint32_t                 packed_yuv;
};

/* Borrow native resources of a dedicated image until rn_texture_release(). */
rn_result_t rn_vk_image_get_handles(struct rn_state_t            *state,
                                    const struct rn_image_t      *image,
                                    struct rn_vk_image_handles_t *handles);

/* Submit pending uploads and DMA-BUF acquisitions on the borrowed queue.
 * Import or reacquire each sampled DMA-BUF before this call. Submit your
 * sampling work on that same queue between begin and end. The caller must
 * externally synchronize queue access. Imported images are shader-readable
 * during the interval. These calls are for import-only states. */
rn_result_t rn_vk_import_begin(struct rn_state_t *state);

/* Submit ownership releases after the application's work. Completion is
 * tracked by rn_vk_submission_status() and rn_vk_wait_for_render(). */
rn_result_t rn_vk_import_end(struct rn_state_t *state);

/* Borrow a host-created VkImage.
 * The image and its VkDeviceMemory remain owned by the host.
 * Runara owns only its image view and framebuffer.
 *
 * Images must have VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT and be compatible
 * with the selected format. The host must not destroy an image while it is
 * registered. The host must ensure any external uses have finished before
 * selecting it for another frame.
 */
struct rn_vk_external_target_desc_t {
  VkImage  image;
  VkFormat format;
  uint32_t width;
  uint32_t height;
  /* Specifies whether or not to create a VK_QUEUE_FAMILY_FOREIGN_EXT queue for
   * the external render target. */
  bool foreign;
};

struct rn_state_t;

/* Opaque Runara object owning a native VkSurfaceKHR and its swapchain. */
struct rn_vk_managed_surface_t;

/* Creates a managed window target and selects it for rendering.
 * Targets share VK_FORMAT_B8G8R8A8_UNORM. Runara destroys remaining targets
 * at shutdown. Callback user data must remain valid until target destruction.
 * A zero-sized window gets its swapchain when its framebuffer becomes nonzero.
 */
rn_result_t
rn_vk_surface_create(struct rn_state_t                 *state,
                     const struct rn_vk_surface_impl_t *impl,
                     struct rn_vk_managed_surface_t   **out_managed_surface);

/* Requires a Vulkan state in managed mode. Selects a Runara managed target (a
 * rn_vk_managed_surface_t) to render to. Call this before rn_begin().
 * This only assigns a pointer. NULL deselects the target.
 */
void rn_vk_surface_set_current(struct rn_state_t              *state,
                               struct rn_vk_managed_surface_t *managed_surface);

/* Destroys the Runara target, its swapchain and its native VkSurfaceKHR.
 * Call between frames, before destroying the native window.
 */
rn_result_t
rn_vk_surface_destroy(struct rn_state_t              *state,
                      struct rn_vk_managed_surface_t *managed_surface);

/* Reports whether managed Vulkan presentation can include damage regions
 * when damage tracking is enabled.
 */
bool rn_vk_incremental_present_enabled(struct rn_state_t *state);

/* Reports after rn_end whether Vulkan accepted a presentation with damage
 * regions for that frame. Note that the presentation engine can ignore these
 * hints.
 */
bool rn_vk_frame_presented_with_damage(struct rn_state_t *state);

/* Returns all Vulkan native handles managed by Runara. */
rn_result_t
rn_vk_get_native_handles(struct rn_state_t             *state,
                         struct rn_vk_native_handles_t *out_handles);

/* Registers an external render target for Runara. Vulkan must have been
 * initialized with .mode = RN_VK_TARGET_EXTERNAL for this. */
rn_result_t
rn_vk_target_register(struct rn_state_t                         *state,
                      const struct rn_vk_external_target_desc_t *desc,
                      rn_vk_target_handle_t                     *out_target);

/* Sets the current external Vulkan render target. Vulkan must have been
 * initialized with .mode = RN_VK_TARGET_EXTERNAL for this. */
rn_result_t rn_vk_target_set(struct rn_state_t    *state,
                             rn_vk_target_handle_t target);

/* Unregisters an external render target for Runara. Vulkan must have been
 * initialized with .mode = RN_VK_TARGET_EXTERNAL for this. */
rn_result_t rn_vk_target_unregister(struct rn_state_t    *state,
                                    rn_vk_target_handle_t target);

/* Wait for the most recent Runara rendering submission to finish.
 * This is a correct but blocking synchronization path. */
rn_result_t rn_vk_wait_for_render(struct rn_state_t *state);

/* Export the completion fence of the latest submission from rn_end() or
 * rn_vk_import_end() without waiting. Set
 * interop_features.enable_render_fence_export at initialization.
 * Export at most once per submission. The caller owns
 * the returned sync-file fd and must close it. -1 on RN_OK means rendering
 * has already completed. */
rn_result_t rn_vk_export_render_fence(struct rn_state_t *state,
                                      int               *out_sync_file_fd);

/* Nonblocking rendering completion query, called between frames. Submission
 * IDs start at 1; 0 means no submissions. Every ID <= last_completed has
 * finished GPU execution. */
rn_result_t rn_vk_submission_status(struct rn_state_t *state,
                                    uint64_t          *o_last_submitted,
                                    uint64_t          *o_last_completed);

/* Borrow a previously imported sampled VkImage.
 * Runara creates/destroys its view and sampler, but not the VkImage/memory.
 * The caller must make the image SHADER_READ_ONLY_OPTIMAL and provide the
 * required acquire synchronization before drawing it.
 * rn_texture_release() releases the Runara wrapper, not the borrowed image.
 */
rn_result_t rn_image_from_vk_image(struct rn_state_t *state, VkImage image,
                                   VkFormat format, uint32_t width,
                                   uint32_t           height,
                                   struct rn_image_t *out_image);

#define RN_VK_DMABUF_MAX_PLANES 4

struct rn_vk_dmabuf_format_t {
  uint32_t format;
  uint64_t modifier;
  uint32_t plane_count;
};

struct rn_vk_dmabuf_plane_t {
  int      fd;
  uint32_t offset, stride;
};

/* Zero-initialized YUV metadata selects BT.601, narrow range and a
 * driver-supported chroma location. RGB imports ignore these fields. */
enum rn_vk_ycbcr_model_t {
  RN_VK_YCBCR_BT601,
  RN_VK_YCBCR_BT709,
  RN_VK_YCBCR_BT2020
};
enum rn_vk_ycbcr_range_t { RN_VK_YCBCR_NARROW, RN_VK_YCBCR_FULL };
enum rn_vk_chroma_location_t {
  RN_VK_CHROMA_AUTO,
  RN_VK_CHROMA_COSITED,
  RN_VK_CHROMA_MIDPOINT
};

struct rn_vk_dmabuf_desc_t {
  uint32_t                    width, height, format;
  uint64_t                    modifier;
  uint32_t                    plane_count;
  struct rn_vk_dmabuf_plane_t planes[RN_VK_DMABUF_MAX_PLANES];
  /* Borrowed sync-file fd, or -1 to wait on implicit DMA-BUF fences. */
  int                          acquire_fence_fd;
  bool                         premultiplied;
  enum rn_vk_ycbcr_model_t     ycbcr_model;
  enum rn_vk_ycbcr_range_t     ycbcr_range;
  enum rn_vk_chroma_location_t chroma_x, chroma_y;
};

/* Import a writable DMA-BUF as an external Vulkan render target.
 * Set mode to RN_VK_TARGET_EXTERNAL, external_format to
 * VK_FORMAT_B8G8R8A8_UNORM and interop_features.enable_dmabuf_import to true.
 * All planes must share one DMA-BUF. Set desc->acquire_fence_fd to -1.
 *
 * Call between frames. Wait for the previous user of the buffer before
 * selecting it with rn_vk_target_set(). 
 *
 * Runara owns the imported image and memory until rn_vk_target_unregister()
 * or rn_state_fini(). Sampling options are ignored.
 */
rn_result_t rn_vk_target_from_dmabuf(struct rn_state_t                *state,
                                     const struct rn_vk_dmabuf_desc_t *desc,
                                     rn_vk_target_handle_t *out_target);

/* Return a borrowed DMABUF format table, valid until rn_state_fini.
 * An empty table means that DMA-BUF import is unavailable. */
rn_result_t rn_vk_dmabuf_formats(struct rn_state_t                   *state,
                                 const struct rn_vk_dmabuf_format_t **formats,
                                 size_t                              *count);

/* Import a DMABUF image (call this only before rn_begin), borrowing all input
 * fds. Initialize image to zero for a new import, or pass an existing imported
 * image to acquire it for another frame without reallocating its GPU storage.
 */
rn_result_t rn_vk_image_from_dmabuf(struct rn_state_t                *state,
                                    const struct rn_vk_dmabuf_desc_t *desc,
                                    struct rn_image_t                *image);

/* Reacquire a previously imported image without revalidating its descriptor.
 * This is the fastest way to update a DMABUF that changed only its data. */
rn_result_t rn_vk_image_acquire_dmabuf(struct rn_state_t       *state,
                                       const struct rn_image_t *image,
                                       int acquire_fence_fd);

/* Native-endian ARGB8888/XRGB8888 SHM data. The caller retains data ownership.
 * Damaged pixels are copied into frame-owned staging memory in
 * rn_vk_image_upload_shm().
 */
struct rn_vk_shm_desc_t {
  uint32_t    width, height, stride;
  const void *data;
  size_t      size;
  bool        opaque;
};

/* Create a dedicated SHM image (if the image param is zero inited), or update
 * its damaged regions. NULL regions upload the whole image. A new image
 * requires a full upload. Call before rn_begin(); copies and rendering share
 * one submission. Staging storage is recycled only after that submission
 * finishes. Format, opacity and dimensions must remain unchanged for an
 * existing image.
 */
rn_result_t rn_vk_image_upload_shm(struct rn_state_t             *state,
                                   const struct rn_vk_shm_desc_t *desc,
                                   const struct rn_box_u32_t     *regions,
                                   size_t                         region_count,
                                   struct rn_image_t             *image);
