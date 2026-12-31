#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#define GLFW_INCLUDE_NONE
#include "runara/opengl.h"
#include <GLFW/glfw3.h>

#define RECT_COUNT 20000

static void *_gl_load_proc(const char *name);
static float _random_unit(void);

static void *_gl_load_proc(const char *name) {
  union {
    GLFWglproc function;
    void      *pointer;
  } proc = {.function = glfwGetProcAddress(name)};

  return proc.pointer;
}

static float _random_unit(void) {
  return (float)((double)rand() / ((double)RAND_MAX + 1.0));
}

int main(void) {
  int                exit_code = EXIT_FAILURE;
  struct rn_state_t *state = NULL;
  GLFWwindow        *window = NULL;

  if (!glfwInit()) {
    fprintf(stderr, "Failed to initialize GLFW\n");
    return EXIT_FAILURE;
  }

  glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
  glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
  glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);

  window = glfwCreateWindow(800, 600, "Runara rect", NULL, NULL);

  if (!window) {
    fprintf(stderr, "Failed to create GLFW window\n");
    goto cleanup;
  }

  glfwMakeContextCurrent(window);
  glfwSwapInterval(0);

  const struct rn_gl_init_options_t gl = {.load_proc = _gl_load_proc};
  const struct rn_init_options_t options = {
      .render_backend = RN_RENDER_BACKEND_OPENGL,
      .gl_options = &gl,
  };

  state = rn_state_init(&options);

  if (!state) {
    fprintf(stderr, "Failed to initialize Runara\n");
    goto cleanup;
  }

  /* generate normalized geometry once to keep random generation out of the
   * benchmark */
  static struct rn_rect_t rectangles[RECT_COUNT];
  static rn_color_t       colors[RECT_COUNT];
  srand((unsigned int)time(NULL));

  for (int i = 0; i < RECT_COUNT; i++) {
    float width = 0.01f + _random_unit() * 0.04f;
    float height = 0.01f + _random_unit() * 0.04f;

    rectangles[i] = (struct rn_rect_t){
        _random_unit() * (1.0f - width),
        _random_unit() * (1.0f - height),
        width,
        height,
    };

    colors[i] = (rn_color_t){_random_unit(), _random_unit(), _random_unit(), 1};
  }

  unsigned int frames = 0;
  double       report_start = glfwGetTime();
  char         title[128];

  while (!glfwWindowShouldClose(window)) {
    glfwPollEvents();

    if (glfwWindowShouldClose(window))
      break;

    int width, height;
    glfwGetFramebufferSize(window, &width, &height);

    if (width <= 0 || height <= 0) {
      glfwWaitEvents();
      report_start = glfwGetTime();
      frames = 0;
      continue;
    }

    const struct rn_box_u32_t bounds = {
        .width = (uint32_t)width,
        .height = (uint32_t)height,
    };

    rn_canvas_set_bounds(state, &bounds);
    rn_result_t end_result;
    rn_result_t result = rn_begin(state);
    if (result != RN_OK) {
      fprintf(stderr, "rn_begin failed: %s\n", rn_result_to_str(result));
      goto cleanup;
    }

    result = rn_clear_color(state, (rn_color_t){0.06f, 0.06f, 0.06f, 1});
    if (result != RN_OK) {
      fprintf(stderr, "rn_clear_color failed: %s\n", rn_result_to_str(result));
      goto end_frame;
    }

    for (int i = 0; i < RECT_COUNT; i++) {
      const struct rn_rect_t rect = {
          rectangles[i].x * width,
          rectangles[i].y * height,
          rectangles[i].width * width,
          rectangles[i].height * height,
      };

      result = rn_draw_rect(state, rect, colors[i]);
      if (result != RN_OK) {
        fprintf(stderr, "rn_draw_rect failed at rectangle %i: %s\n", i + 1,
                rn_result_to_str(result));
        goto end_frame;
      }
    }

  end_frame:
    end_result = rn_end(state);
    if (end_result != RN_OK) {
      fprintf(stderr, "rn_end failed: %s\n", rn_result_to_str(end_result));
      goto cleanup;
    }

    if (result != RN_OK)
      goto cleanup;

    glfwSwapBuffers(window);

    frames++;
    double now = glfwGetTime();
    double elapsed = now - report_start;

    if (elapsed >= 1.0) {
      double fps = frames / elapsed;
      snprintf(title, sizeof(title),
               "Runara: %i rectangles | %.1f FPS", RECT_COUNT, fps);
      glfwSetWindowTitle(window, title);
      printf("%i rectangles | %.1f FPS | %.3f ms/frame\n", RECT_COUNT, fps,
             1000.0 / fps);
      fflush(stdout);
      report_start = now;
      frames = 0;
    }
  }

  exit_code = EXIT_SUCCESS;

cleanup:
  if (state)
    rn_state_fini(state);

  if (window)
    glfwDestroyWindow(window);

  glfwTerminate();
  return exit_code;
}
