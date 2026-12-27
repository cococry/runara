example_sources = []

if get_option('glfw-examples')
  if build_opengl
    example_sources += [
      'image-gl',
      'multi-image-gl',
      'rect-gl',
      'damage-gl',
      'custom-log-gl',
      'custom-shader-gl',
      'rect-benchmark-gl',
    ]
  endif

  if build_vulkan
    example_sources += [
      'multi-image-vk',
      'image-vk',
      'rect-vk',
      'damage-vk',
      'rect-benchmark-vk',
      'multi-window-vk',
      'custom-shader-vk',
    ]
  endif
endif

if get_option('x11-examples')
  if build_opengl
    example_sources += ['image-gl-x11']
  endif

  if build_vulkan
    example_sources += ['image-vk-x11']
  endif
endif

if get_option('sdl-examples')
  if build_opengl
    example_sources += ['rect-gl-sdl']
  endif

  if build_vulkan
    example_sources += ['rect-vk-sdl']
  endif
endif

configure_file(
  input: 'image.png',
  output: 'image.png',
  copy: true,
)

configure_file(
  input: 'image2.jpg',
  output: 'image2.jpg',
  copy: true,
)

dep_glfw = dependency('glfw3', required: get_option('glfw-examples'))
dep_x11 = dependency('x11', required: get_option('x11-examples'))
dep_sdl2 = dependency('sdl2', required: get_option('sdl-examples'))

if get_option('glfw-examples') and build_opengl and 'text' in runara_modules
  configure_file(
    input: 'IosevkaNerdFont-Regular.ttf',
    output: 'IosevkaNerdFont-Regular.ttf',
    copy: true,
  )

  executable(
    'runara-text-gl',
    'text-gl.c',
    dependencies: [runara_dep, dep_glfw],
    c_args: ['-DRN_TEXT_EXAMPLE_FONT="' + meson.current_build_dir() + '/IosevkaNerdFont-Regular.ttf' + '"'],
    install: false,
  )
endif

foreach name : example_sources
  deps = [runara_dep, dep_m]
  c_args = []

  if name.endswith('-x11')
    deps += [dep_x11]
    if name == 'image-gl-x11'
      deps += dep_gl
    else
      deps += dep_vulkan
    endif
  elif name.endswith('-sdl')
    deps += [dep_sdl2]
  else 
    deps += [dep_glfw]
  endif

  if name == 'damage-gl' and cc.has_header('EGL/egl.h')
    c_args += ['-DRN_EXAMPLE_EGL']
  endif

  executable(
    'runara-' + name,
    name + '.c',
    dependencies: deps,
    c_args: c_args,
    install: false,
  )
endforeach

