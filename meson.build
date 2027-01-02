project(
  'runara',
  'c',
  version: '6.1.1',
  meson_version: '>= 1.2.0',
  default_options: [
    'default_library=shared',
    'c_std=c11',
    'warning_level=3',
    'werror=false',
    'optimization=3',
  ]
)

cc = meson.get_compiler('c')

dep_m = cc.find_library('m', required: true)

backend_option = get_option('backends')

build_opengl = backend_option == 'opengl' or backend_option == 'all'
build_vulkan = backend_option == 'vulkan' or backend_option == 'all'

runara_sources = [
  'src/runara.c',
  'src/log.c',
  'src/backend.c',
  'src/renderer.c',
  'src/damage.c',
  'src/surface.c',
  'src/interop.c',
]

runara_inc = include_directories('include')

runara_includes = [
  runara_inc,
]

runara_deps = [
  dep_m,
]

runara_modules = get_option('modules')
runara_module_headers = []
runara_module_libraries = []
runara_public_deps = []

foreach module : runara_modules
  subdir('src/modules/' + module)
endforeach

runara_profiler = dependency('runara-profiling', required: false)
if not runara_profiler.found()
  runara_profiler = declare_dependency()
endif

runara_cflags = [
  '-march=native',
  '-ffast-math',
]

if build_opengl
  dep_gl = dependency('gl', required: true)

  subdir('vendor/glad')

  runara_sources += [
    'src/opengl/backend.c',
    'src/opengl/egl.c',
    glad_c,
  ]

  runara_includes += [
    glad_inc,
  ]

  runara_deps += [
    dep_gl,
  ]

  if host_machine.system() == 'linux'
    dep_egl = dependency('egl', required: false)
    if dep_egl.found()
      runara_sources += files('src/opengl/import.c')
      runara_deps += dep_egl
      runara_cflags += '-DRN_HAS_EGL_IMPORT=1'
    endif
  endif

  if host_machine.system() != 'windows'
    runara_deps += cc.find_library('dl', required: false)
  endif

  runara_cflags += [
    '-DRN_HAS_OPENGL=1',
  ]
  if get_option('buildtype') == 'release'
    runara_cflags += ['-DRN_GL_NO_ERROR_CHECKS']
  endif
endif

if build_vulkan
  add_languages('cpp')
  dep_vulkan = dependency('vulkan', required: true)
  shaderc_dep = dependency('shaderc', required: true)
  glslang = find_program('glslangValidator', required: true)
  python = find_program('python3', required: true)

  vulkan_shaders = custom_target(
    'runara-vulkan-shaders',
    input: ['shaders/ui.vert', 'shaders/atlas.frag', 'shaders/dedicated.frag'],
    output: ['runara-vulkan-shaders.c', 'runara-vulkan-dedicated.h'],
    command: [
      python,
      files('tools/make_vk_shaders.py'),
      glslang,
      '@OUTPUT@',
      '@INPUT@',
    ],
  )

  runara_sources += [
    'src/vulkan/backend.c',
    'src/vulkan/vma.cpp',
    vulkan_shaders,
  ]

  runara_includes += [include_directories('vendor/vma/include')]
  runara_deps += [dep_vulkan, shaderc_dep]
  runara_public_deps += dep_vulkan.partial_dependency(compile_args: true, includes: true)
  runara_cflags += ['-DRN_HAS_VULKAN=1']
endif

runara_cflags += get_option('c_args')

runara_lib = library(
  'runara',
  sources: runara_sources,
  link_whole: runara_module_libraries,
  include_directories: runara_includes,
  dependencies: runara_deps + [runara_profiler],
  c_args: runara_cflags,
  install: true,
)

if host_machine.system() == 'linux' and not meson.is_cross_build() and get_option('default_library') != 'static'
  meson.add_install_script(
    'sh',
    files('scripts/update-ldcache.sh'),
    install_tag: 'runtime',
    skip_if_destdir: true,
  )
endif

runara_dep = declare_dependency(
  link_with: runara_lib,
  include_directories: runara_inc,
  dependencies: runara_public_deps,
)

install_headers(
  'include/runara/runara.h',
  'include/runara/opengl.h',
  'include/runara/vulkan.h',
  subdir: 'runara',
)

if runara_module_headers.length() > 0
  install_headers(runara_module_headers, subdir: 'runara')
endif

runara_pc = import('pkgconfig')

runara_pc.generate(
  name: 'runara',
  filebase: 'runara',
  description: 'Runara backend-independent 2D rendering library',
  version: meson.project_version(),
  libraries: runara_lib,
  subdirs: ['.', 'runara'],
)

if get_option('examples')
  subdir('examples')
endif

run_target(
  'build-runara',
  command: [
    'meson',
    'compile',
    '-C',
    meson.current_build_dir(),
  ],
)

summary(
  {
    'OpenGL backend': build_opengl,
    'Vulkan backend': build_vulkan,
    'Examples': get_option('examples'),
    'Modules': runara_modules,
  },
  section: 'Runara configuration',
  bool_yn: true,
)

