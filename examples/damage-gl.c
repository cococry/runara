#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define GLFW_INCLUDE_NONE
#include "runara/opengl.h"
#include <GLFW/glfw3.h>

#ifdef RN_EXAMPLE_EGL
#define GLFW_EXPOSE_NATIVE_EGL
#include <GLFW/glfw3native.h>
#endif

static void  *_gl_load_proc(const char *name);
static double _bounce(double position, double *velocity, double edge,
                      double elapsed);

static void *_gl_load_proc(const char *name) {
  union {
    GLFWglproc function;
    void      *pointer;
  } proc = {.function = glfwGetProcAddress(name)};

  return proc.pointer;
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

  glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
  glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
  glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
  glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GLFW_TRUE);
  glfwWindowHint(GLFW_STENCIL_BITS, 8);

#ifdef RN_EXAMPLE_EGL
  glfwWindowHint(GLFW_CONTEXT_CREATION_API, GLFW_EGL_CONTEXT_API);
#endif

  const char *title = "Runara OpenGL damage";
  GLFWwindow *window = glfwCreateWindow(800, 600, title, NULL, NULL);
#ifdef RN_EXAMPLE_EGL
  if (!window) {
    glfwWindowHint(GLFW_CONTEXT_CREATION_API, GLFW_NATIVE_CONTEXT_API);
    window = glfwCreateWindow(800, 600, title, NULL, NULL);
  }
#endif

  if (!window) {
    glfwTerminate();
    return EXIT_FAILURE;
  }

  glfwMakeContextCurrent(window);
  glfwSwapInterval(1);

  const struct rn_gl_init_options_t gl = {.load_proc = _gl_load_proc};
  const struct rn_init_options_t options = {
      .render_backend = RN_RENDER_BACKEND_OPENGL,
      .enable_damage = true,
      .gl_options = &gl,
  };

  struct rn_state_t *state = rn_state_init(&options);
  rn_result_t        result = state ? RN_OK : RN_ERROR_BACKEND;
  if (!state)
    goto done;

  struct rn_damage_target_t *target = NULL;
  bool                       egl_presents = false;
#ifdef RN_EXAMPLE_EGL
  if (glfwGetWindowAttrib(window, GLFW_CONTEXT_CREATION_API) ==
      GLFW_EGL_CONTEXT_API) {
    egl_presents = rn_gl_egl_damage_target_create(state, glfwGetEGLDisplay(),
                                                  glfwGetEGLSurface(window),
                                                  &target) == RN_OK;
  }
#endif

  if (!egl_presents) {
    result = rn_damage_target_create(state, NULL, &target);
    printf("[example]: Only drawing will be done partially (only the moving "
           "rectangle "
           "renders pixels), partial presentation "
           "is not supported and the entire buffer will be presented each "
           "frame.\n");
  } else {
    printf("[example]: Drawing and presentation will be done partially, only "
           "the moving rectangle will be rendered and presented each frame.\n");
  }

  if (result == RN_OK)
    result = rn_damage_target_set(state, target);

  if (result != RN_OK)
    goto done;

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
      /* invalid window size received */
      canvas = (struct rn_box_u32_t){0};
      continue;
    }

    int size = (int)fmin(48, fmin(width, height));
    x = _bounce(x, &vx, width - size, elapsed);
    y = _bounce(y, &vy, height - size, elapsed);

    const struct rn_damage_rect_t next = {(int32_t)x, (int32_t)y, size, size};
    bool ball_moved = next.x != previous.x || next.y != previous.y;
    bool window_resized =
        canvas.width != (uint32_t)width || canvas.height != (uint32_t)height;

    if (window_resized) {
      /* new window size received */
      canvas = (struct rn_box_u32_t){.width = width, .height = height};
      rn_canvas_set_bounds(state, &canvas);
    }

    /* we damage the old spot to erase the ball and the new spot to draw it. we
     * submit empty damage if nothing moved. */
    const struct rn_damage_rect_t rects[] = {previous, next};
    const struct rn_damage_t      damage = {.rects = rects,
                                            .count = ball_moved ? 2 : 0};

    /* NULL */
    result = rn_set_frame_damage(state, window_resized ? NULL : &damage);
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

    previous = next;

    /* we swap here when runara has no egl presenter. */
    if (!egl_presents && !rn_frame_skipped(state))
      glfwSwapBuffers(window);
  }

done:
  if (state)
    rn_state_fini(state);

  glfwDestroyWindow(window);
  glfwTerminate();
  if (result != RN_OK)
    fprintf(stderr, "OpenGL damage demo failed: %s\n",
            rn_result_to_str(result));

  return result == RN_OK ? EXIT_SUCCESS : EXIT_FAILURE;
}
