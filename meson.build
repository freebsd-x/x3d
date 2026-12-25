# ── sdk/x3d — a 3D engine for apps and games ─────────────────────────────────
# Included via subdir('sdk/x3d') from the root meson.build, which has set
# vulkan_dep, glslc and gtest_dep. Exports x3d_dep.

x3d_inc = include_directories('include')

# The shaders go into the library: an app in the sandbox opens no files.
x3d_shaders = []
foreach s : ['scene.vert', 'scene.frag']
  x3d_shaders += custom_target('x3d_' + s.underscorify(),
    input : 'shaders' / s, output : s + '.inc',
    command : [glslc, '-O', '--target-env=vulkan1.1', '-Werror', '-mfmt=c', '@INPUT@', '-o', '@OUTPUT@'])
endforeach

libx3d = static_library('x3d',
  'src/scene.cc', 'src/renderer.cc', x3d_shaders,
  include_directories : x3d_inc,
  # (each Vulkan structure's other fields are 0, as its designated initialisers leave them)
  cpp_args : ['-Wno-missing-field-initializers', '-Wno-missing-designated-field-initializers'],
  dependencies : [vulkan_dep])

x3d_dep = declare_dependency(link_with : libx3d, include_directories : x3d_inc, dependencies : [vulkan_dep])

if gtest_dep.found()
  foreach unit : ['scene', 'render']
    test('x3d ' + unit,
      executable('x3d_' + unit + '_test', 'tests/unit' / unit + '_test.cc', dependencies : [x3d_dep, gtest_dep]),
      suite : 'unit', timeout : 120)
  endforeach
endif

# Draws a sample scene to a picture file (PPM), to look at.
x3d_shot = executable('x3d_shot', 'tools/x3d_shot.cc', dependencies : [x3d_dep], build_by_default : false)
