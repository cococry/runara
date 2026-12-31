<img align="left" style="width:100px" src="https://github.com/cococry/runara/blob/master/branding/logo.svg" width="100px">

**runara is a simple, well documented, bloatless 2D rendering library**

[runara](https://librunara.dev) is a high-level 2D rendering engine that renders and manages 2D textures and rectangles. It also lays out, shapes, caches and renders text.

It implements an **instanced batch renderer** that efficiently draws queued lists of textures and rectangles in an **immediate-mode
manner**. One can upload texture data into runara's managed texture atlas or to directly to a dedicated texture. 


runara also implements a sophisticated **2D text engine** that supports layouting, fallback fonts, bidi, unicode rendering, colored emojis, 
ligatures via text shaping, **multi-level caching** & more. The text engine is an optional module that can be enabled if needed.  

---

## Features
- **Vulkan & OpenGL** backend support 
- Efficient instanced & batched 2D renderer
- Merging of adjacent render batches
- Optimized 3D texture atlas
- Small and readable codebase
- **Highly embeddable**; does not force any display platform  
- Ability to supply [custom shaders](https://github.com/cococry/runara/blob/master/examples/custom-shader-gl.c)
- Very fast and sophisticated but optional [text subsystem](https://github.com/cococry/runara/tree/master/src/modules/text)
- Opt-in [partial/damage-driven rendering](https://github.com/cococry/runara/blob/master/examples/damage-gl.c) & presentation that is display platform agnostic
- Functionality to import external DMA-BUF and SHM buffers and render them directly with the engine
- DMA-BUF/SHM buffer importing for OpenGL and Vulkan with support for many formats and modifiers
- High performance builtin rounded corner rendering
- [Documentation](https://www.librunara.dev/docs/)

## Example using GLFW & OpenGL

```c

#include <stdlib.h>

#define GLFW_INCLUDE_NONE
#include "runara/opengl.h"
#include <GLFW/glfw3.h>

struct rn_state_t *state = NULL;

static void *_gl_load_proc(const char *name) {
  union {
    GLFWglproc function;
    void *pointer;
  } proc = {.function = glfwGetProcAddress(name)};
  return proc.pointer;
}

void resize_cb(GLFWwindow *window, int width, int height) {
  (void)window;
  struct rn_box_u32_t bounds = {.width = width, .height = height};
  rn_canvas_set_bounds(state, &bounds);
}

int main(void) {
  if (!glfwInit())
    return EXIT_FAILURE;

  glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
  glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
  glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);

  GLFWwindow *window = glfwCreateWindow(800, 600, "runara rect", NULL, NULL);
  if (!window) {
    glfwTerminate();
    return EXIT_FAILURE;
  }

  glfwSetFramebufferSizeCallback(window, resize_cb);
  glfwMakeContextCurrent(window);

  const struct rn_gl_init_options_t gl = {.load_proc = _gl_load_proc};
  struct rn_init_options_t options = {
      .render_backend = RN_RENDER_BACKEND_OPENGL,
      .gl_options = &gl,
  };

  state = rn_state_init(&options);

  if (!state) {
    glfwDestroyWindow(window);
    glfwTerminate();
    return EXIT_FAILURE;
  }

  while (!glfwWindowShouldClose(window)) {
    glfwPollEvents();

    if (rn_begin(state) != RN_OK)
      break;

    rn_clear_color(state, (rn_color_t){0.2, 0.2, 0.2, 1.0}); 

    rn_draw_rect(state, (struct rn_rect_t){50, 50, 100, 100},
                 (rn_color_t){1, 0, 0, 1});

    rn_end(state);

    glfwSwapBuffers(window);
  }

  rn_state_fini(state);
  glfwDestroyWindow(window);
  glfwTerminate();
  return EXIT_SUCCESS;
}
```

> [!NOTE]
> You can find the same example implemented for **Vulkan** [here](https://github.com/cococry/runara/blob/master/examples/rect-vk.c)

## Building and installing

runara 2.0 uses **Meson** as its build system and supports both OpenGL and Vulkan rendering backends.

Make sure you have the following build dependencies installed before building runara:

## Dependencies

```text
meson, ninja, gcc, pkg-config
```

Depending on the rendering backends you want, you will also need:

- **OpenGL:** OpenGL development libraries: `libgl-dev`
- **Vulkan:** `g++`, `libvulkan-dev`, `libshaderc-dev`, `glslang-tools`, `python3`
- **Examples:** GLFW3, X11 & SDL development libraries: `libglfw3-dev`, `libx11-dev`, `libsdl2-dev`

> [!NOTE]
> You can disable any windowing system examples if you don't want to install their dependencies:
```console
-Dx11-examples=false, -Dglfw-examples=false, -Dsdl-examples=false
``` 

## Building

Clone the repository:

```console
git clone https://github.com/cococry/runara.git
cd runara
```

Configure the build with both rendering backends and examples enabled:

```console
meson setup build -Dbackends=all -Dexamples=true
```

Compile runara:

```console
meson compile -C build
```

Alternatively, you can build only one rendering backend:

```console
meson setup build -Dbackends=opengl -Dexamples=true
```

Or:

```console
meson setup build -Dbackends=vulkan -Dexamples=false
```

You can also opt-in to build and use the text module:
```console
meson setup build -Dmodules=text
```

### Running examples
 > [!IMPORTANT]
> **Examples expect to run from build/examples, not from the root of the repository.**

After building the examples, run:
```console
cd build/examples
./runara-image-gl
```

### Installing

After building runara, install the library, headers and pkg-config file with:

```console
sudo meson install -C build
```

runara links its own backend dependencies. Thus, you can simply add `-lrunara` to your application
to use the library after a successful installation.

To build a static runara archive, configure with `-Ddefault_library=static` and
use `pkg-config --static --cflags --libs runara` to get its dependency flags.

## Documentation

You can find the official runara docs for every release [here](https://www.librunara.dev/docs/).

You can also take a look at the [examples](https://github.com/cococry/runara/tree/master/examples) or read the [header file](https://github.com/cococry/runara/blob/master/include/runara/runara.h) to get started with using runara. For Vulkan specific documentation, see the [Vulkan header file](https://github.com/cococry/runara/blob/master/include/runara/vulkan.h) or the [GLFW Vulkan example](https://github.com/cococry/runara/blob/master/examples/image-vk.c). OpenGL specific functions are also documented in the [OpenGL header file](https://github.com/cococry/runara/blob/master/include/runara/opengl.h).
