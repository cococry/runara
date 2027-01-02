#include <stdio.h>
#include <stdlib.h>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include "runara/opengl.h"
#include "runara/text.h"

static void *_text_gl_load_proc(const char *name);

static void *_text_gl_load_proc(const char *name) {
  union {
    GLFWglproc function;
    void      *pointer;
  } proc = {.function = glfwGetProcAddress(name)};

  return proc.pointer;
}

int main(void) {
  GLFWwindow        *window = NULL;
  struct rn_state_t *state = NULL;
  struct rn_text_t  *text = NULL;
  int                exit_code = EXIT_FAILURE;
  rn_result_t        result = RN_OK;

  if (!glfwInit()) {
    fprintf(stderr, "Failed to initialize GLFW\n");
    return EXIT_FAILURE;
  }

  glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
  glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
  glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);

  window = glfwCreateWindow(1000, 700, "Runara text - Iosevka Nerd Font", NULL,
                            NULL);
  if (!window) {
    fprintf(stderr, "Failed to create GLFW window\n");
    goto cleanup;
  }

  glfwMakeContextCurrent(window);
  glfwSwapInterval(1);

  const struct rn_gl_init_options_t gl = {.load_proc = _text_gl_load_proc};
  struct rn_init_options_t options = {
      .render_backend = RN_RENDER_BACKEND_OPENGL,
      .gl_options = &gl,
  };
  state = rn_state_init(&options);
  if (!state) {
    fprintf(stderr, "Failed to initialize Runara\n");
    goto cleanup;
  }

  result = rn_text_init(&text);
  if (result != RN_OK)
    goto cleanup;

  /* the font path comes from meson, so the example also runs outside its folder
   */
  rn_text_font_handle_t font;
  result = rn_text_load_primary_font(text, RN_TEXT_EXAMPLE_FONT, 24, 0, &font);
  if (result != RN_OK)
    goto cleanup;

  rn_text_set_color(text, (rn_color_t){0.88f, 0.9f, 0.94f, 1.0f});

  rn_text_font_handle_t title;
  result = rn_text_font_at_size(rn_text_font_manager(text), font, 32, &title);
  if (result != RN_OK)
    goto cleanup;

  const struct rn_text_styled_span_t spans[] = {
      {.value = "Runara ", .font = title, .color = {1, 0.8f, 0.4f, 1}},
      {.value = "wraps these words as ",
       .font = font,
       .color = rn_text_color(text)},
      {.value = "separate lines",
       .font = font,
       .color = {1, 0.5f, 0.5f, 1},
       .strikethrough = true},
      {.value = " one paragraph, even when the window gets narrower.",
       .font = font,
       .color = {0.4f, 0.8f, 1, 1},
       .underline = true},
  };
  const size_t count = sizeof(spans) / sizeof(spans[0]);
  const char *wrapped =
      "Lorem ipsum dolor sit amet, consectetur adipiscing elit, sed do eiusmod "
      "tempor incididunt ut labore et dolore magna aliqua. Ut enim ad minim "
      "veniam, quis nostrud exercitation ullamco laboris nisi ut aliquip ex ea "
      "commodo consequat.\n"
      "\n"
      "Duis aute irure dolor in reprehenderit in voluptate velit esse cillum "
      "dolore eu fugiat nulla pariatur. Excepteur sint occaecat cupidatat non "
      "proident, sunt in culpa qui officia deserunt mollit anim id est "
      "laborum.";

  while (!glfwWindowShouldClose(window)) {
    int width, height;
    glfwGetFramebufferSize(window, &width, &height);
    if (width <= 0 || height <= 0) {
      glfwWaitEvents();
      continue;
    }

    struct rn_box_u32_t bounds = {
        .width = (uint32_t)width,
        .height = (uint32_t)height,
    };
    rn_canvas_set_bounds(state, &bounds);

    result = rn_begin(state);
    if (result != RN_OK)
      goto cleanup;

    result = rn_clear_color(state, (rn_color_t){0.07f, 0.08f, 0.1f, 1.0f});
    if (result != RN_OK)
      goto cleanup;

    float                           wrap_width = width > 72 ? width - 72 : 1;
    struct rn_text_layout_metrics_t metrics;
    result = rn_text_measure_rich(text, spans, count, wrap_width, &metrics);
    if (result != RN_OK)
      goto cleanup;

    result = rn_text_render_rich(text, state, 36, 32, spans, count, wrap_width,
                                 RN_TEXT_ALIGNMENT_LEFT);
    if (result != RN_OK)
      goto cleanup;

    result = rn_text_render_wrapped(text, state, 36, 68 + metrics.height,
                                    wrapped, font, wrap_width);
    if (result != RN_OK)
      goto cleanup;

    result = rn_end(state);
    if (result != RN_OK)
      goto cleanup;

    glfwSwapBuffers(window);

    /* nothing animates here, so redraw only when the window receives an event
     */
    glfwWaitEvents();
  }

  exit_code = EXIT_SUCCESS;

cleanup:
  if (result != RN_OK)
    fprintf(stderr, "Text example failed: %s\n", rn_result_to_str(result));

  rn_text_fini(text);
  if (state)
    rn_state_fini(state);

  if (window)
    glfwDestroyWindow(window);

  glfwTerminate();
  return exit_code;
}
