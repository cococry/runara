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

/* Borrow native resources of a dedicated image until rn_image_release(). */
rn_result_t rn_vk_image_get_handles(const struct rn_state_t      *state,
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
  /* Transfer ownership to VK_QUEUE_FAMILY_FOREIGN_EXT instead of EXTERNAL. */
  bool foreign;
};

/* Create and select one surface per output. In managed mode Runara owns
 * the VkSurfaceKHR and swapchain. Keep callback data alive until destruction.
 * A zero-sized window gets a swapchain when its size becomes nonzero.
 *
 * In external mode pass NULL for impl and use rn_vk_target_set() to rotate
 * images on the selected surface. They share its damage history. A surface
 * is optional for external rendering without damage tracking. */
rn_result_t rn_vk_surface_create(struct rn_state_t                 *state,
                                 const struct rn_vk_surface_impl_t *impl,
                                 struct rn_surface_t              **out);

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

/* Select an external image for the current surface. Pass RN_VK_INVALID_TARGET
 * to deselect the image. Call between frames in RN_VK_TARGET_EXTERNAL mode. */
rn_result_t rn_vk_target_set(struct rn_state_t    *state,
                             rn_vk_target_handle_t target);

/* Unregisters an external render target for Runara. Vulkan must have been
 * initialized with .mode = RN_VK_TARGET_EXTERNAL for this. */
rn_result_t rn_vk_target_unregister(struct rn_state_t    *state,
                                    rn_vk_target_handle_t target);

/* Wait for the most recent Runara rendering submission to finish.
 * This is a correct but blocking synchronization path. */
rn_result_t rn_vk_wait_for_render(struct rn_state_t *state);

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
 * rn_image_release() releases the Runara wrapper, not the borrowed image.
 */
rn_result_t rn_vk_image_from_native(struct rn_state_t *state, VkImage image,
                                    VkFormat format, uint32_t width,
                                    uint32_t           height,
                                    struct rn_image_t *out_image);

struct rn_vk_dmabuf_format_t {
  uint32_t format;
  uint64_t modifier;
  uint32_t plane_count;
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
rn_result_t rn_vk_target_from_dmabuf(struct rn_state_t             *state,
                                     const struct rn_dmabuf_desc_t *desc,
                                     rn_vk_target_handle_t         *out_target);

/* Return a borrowed DMABUF format table, valid until rn_state_fini.
 * An empty table means that DMA-BUF import is unavailable. */
rn_result_t rn_vk_dmabuf_formats(struct rn_state_t                   *state,
                                 const struct rn_vk_dmabuf_format_t **formats,
                                 size_t                              *count);
