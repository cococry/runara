text_deps = [
  dependency('freetype2', required: true),
  dependency('harfbuzz', required: true),
  dependency('icu-uc', required: true),
  dependency('icu-i18n', required: true),
]

runara_module_libraries += static_library(
  'runara-module-text',
  files('font.c', 'text.c'),
  include_directories: [runara_inc, include_directories('../../..')],
  dependencies: runara_deps + text_deps,
  c_args: ['-fno-fast-math'],
)
runara_deps += text_deps
runara_module_headers += files('../../../include/runara/text.h')
runara_module_requires += ['freetype2', 'harfbuzz', 'icu-uc', 'icu-i18n']
