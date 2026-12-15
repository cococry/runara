#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define GLFW_INCLUDE_NONE
#define GLFW_INCLUDE_VULKAN
#include "runara/vulkan.h"
#include <GLFW/glfw3.h>

static const char *const *_extensions(void *user, uint32_t *count);
static VkResult           _create_vk_surface(void *user, VkInstance instance,
                                             VkSurfaceKHR *surface);
static void               _get_framebuffer_size(void *user, uint32_t *width,
                                                uint32_t *height);
static double _bounce(double position, double *velocity, double edge,
                      double elapsed);

static const char *const *_extensions(void *user, uint32_t *count) {
  (void)user;
  return glfwGetRequiredInstanceExtensions(count);
}

static VkResult _create_vk_surface(void *user, VkInstance instance,
                                   VkSurfaceKHR *surface) {
  return glfwCreateWindowSurface(instance, (GLFWwindow *)user, NULL, surface);
}

static void _get_framebuffer_size(void *user, uint32_t *width,
                                  uint32_t *height) {
  int w, h;
  glfwGetFramebufferSize((GLFWwindow *)user, &w, &h);
  *width = w > 0 ? (uint32_t)w : 0;
  *height = h > 0 ? (uint32_t)h : 0;
}

static double _bounce(double position, double *velocity, double edge,
                      double elapsed) {
  if (edge == 0.0)
    return 0.0;

  position += *velocity * elapsed;
  if (position <= 0.0) {
    *velocity = fabs(*velocity);
    return 0.0;
  }

  if (position >= edge) {
    *velocity = -fabs(*velocity);
    return edge;
  }

  return position;
}

int main(void) {
  if (!glfwInit())
    return EXIT_FAILURE;

  if (!glfwVulkanSupported()) {
    glfwTerminate();
    return EXIT_FAILURE;
  }

  glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
  GLFWwindow *window =
      glfwCreateWindow(800, 600, "Runara Vulkan damage", NULL, NULL);
  if (!window) {
    glfwTerminate();
    return EXIT_FAILURE;
  }

  const struct rn_vk_init_options_t vk = {
      .mode = RN_VK_TARGET_MANAGED,
      .instance_extensions = _extensions,
  };

  const struct rn_vk_surface_impl_t surface_impl = {
      .user = window,
      .create_vk_surface = _create_vk_surface,
      .framebuffer_size = _get_framebuffer_size,
  };

  const struct rn_init_options_t options = {
      .render_backend = RN_RENDER_BACKEND_VULKAN,
      .enable_damage = true,
      .vk_options = &vk,
  };

  struct rn_state_t *state = rn_state_init(&options);
  rn_result_t        result = state ? RN_OK : RN_ERROR_BACKEND;
  if (!state)
    goto done;

  struct rn_vk_managed_surface_t *surface = NULL;
  result = rn_vk_surface_create(state, &surface_impl, &surface);
  if (result != RN_OK)
    goto done;

  rn_vk_surface_set_current(state, surface);

  struct rn_damage_target_t *target;
  result = rn_damage_target_create(state, NULL, &target);
  if (result == RN_OK)
    result = rn_damage_target_set(state, target);

  if (result != RN_OK)
    goto done;

  bool report_present_damage = rn_vk_incremental_present_enabled(state);
  if (report_present_damage) {
    printf("[example]: Drawing and presentation will be done partially, only "
           "the moving rectangle will be rendered and presented each frame.\n");
  } else {
    printf("[example]: Only drawing will be done partially (only the moving "
           "rectangle "
           "renders pixels), partial presentation "
           "is not supported and the entire buffer will be presented each "
           "frame.\n");
  }

  struct rn_box_u32_t     canvas = {0};
  struct rn_damage_rect_t previous = {0};
  double                  x = 70.0, y = 50.0, vx = 300.0, vy = 220.0;
  double                  last_time = glfwGetTime();

  while (!glfwWindowShouldClose(window)) {
    glfwPollEvents();

    double now = glfwGetTime();
    double elapsed = fmin(now - last_time, 0.05);
    last_time = now;

    int width, height;
    glfwGetFramebufferSize(window, &width, &height);
    if (width <= 0 || height <= 0 ||
        glfwGetWindowAttrib(window, GLFW_ICONIFIED)) {
      canvas = (struct rn_box_u32_t){0};
      continue;
    }

    int size = (int)fmin(48, fmin(width, height));
    x = _bounce(x, &vx, width - size, elapsed);
    y = _bounce(y, &vy, height - size, elapsed);

    const struct rn_damage_rect_t next = {(int32_t)x, (int32_t)y, size, size};
    bool moved = next.x != previous.x || next.y != previous.y;
    bool resized =
        canvas.width != (uint32_t)width || canvas.height != (uint32_t)height;
    if (resized) {
      canvas = (struct rn_box_u32_t){.width = width, .height = height};
      rn_canvas_set_bounds(state, &canvas);
    }

    /* we damage the old spot to erase the ball and the new spot to draw it. we
     * submit empty damage if nothing moved. */
    const struct rn_damage_rect_t rects[] = {previous, next};
    const struct rn_damage_t damage = {.rects = rects, .count = moved ? 2 : 0};
    result = rn_set_frame_damage(state, resized ? NULL : &damage);
    if (result == RN_OK)
      result = rn_begin(state);

    if (result != RN_OK)
      break;

    const struct rn_rect_t ball = {next.x, next.y, next.width, next.height};
    result = rn_clear_color(state, (rn_color_t){0.25f, 0.25f, 0.25f, 1.0f});
    if (result == RN_OK)
      result = rn_draw_rect(state, ball, (rn_color_t){0.2f, 0.9f, 0.35f, 1.0f});

    rn_result_t end_result = rn_end(state);
    if (result == RN_OK)
      result = end_result;

    if (result != RN_OK)
      break;

    if (report_present_damage && rn_vk_frame_presented_with_damage(state)) {
      printf(
          "[example]: Vulkan accepted a presentation with damage regions.\n");
      report_present_damage = false;
    }

    previous = next;
  }

done:
  if (state)
    rn_state_fini(state);

  glfwDestroyWindow(window);
  glfwTerminate();
  if (result != RN_OK)
    fprintf(stderr, "Vulkan damage demo failed: %s\n",
            rn_result_to_str(result));

  return result == RN_OK ? EXIT_SUCCESS : EXIT_FAILURE;
}
