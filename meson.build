# ── sdk/x3d — a 3D engine for apps and games ─────────────────────────────────
# Included via subdir('sdk/x3d') from the root meson.build, which has set
# vulkan_dep, glslc and gtest_dep. Exports x3d_dep.

x3d_inc = include_directories('include')

# The shaders go into the library: an app in the sandbox opens no files.
x3d_shaders = []
foreach s : ['scene.vert', 'scene.frag', 'shadow.vert', 'shadow.frag', 'present.vert', 'present.frag']
  x3d_shaders += custom_target('x3d_' + s.underscorify(),
    input : 'shaders' / s, output : s + '.inc',
    command : [glslc, '-O', '--target-env=vulkan1.1', '-Werror', '-mfmt=c', '@INPUT@', '-o', '@OUTPUT@'])
endforeach

libx3d = static_library('x3d',
  'src/scene.cc', 'src/gltf.cc', 'src/renderer.cc', x3d_shaders,
  install : true,
  include_directories : x3d_inc,
  # (each Vulkan structure's other fields are 0, as its designated initialisers leave them)
  cpp_args : ['-Wno-missing-field-initializers', '-Wno-missing-designated-field-initializers'],
  dependencies : [vulkan_dep])

x3d_dep = declare_dependency(link_with : libx3d, include_directories : x3d_inc, dependencies : [vulkan_dep])

if gtest_dep.found()
  foreach unit : ['scene', 'gltf', 'render', 'starter']
    test('x3d ' + unit,
      executable('x3d_' + unit + '_test', 'tests/unit' / unit + '_test.cc', dependencies : [x3d_dep, gtest_dep]),
      suite : 'unit', timeout : 120)
  endforeach
endif

# Draws a sample scene to a picture file (PPM), to look at.
x3d_shot = executable('x3d_shot', 'tools/x3d_shot.cc', dependencies : [x3d_dep], build_by_default : false)

# The view for xkit windows: compiled against xkit, and linked with whichever the program has
# (libfbx-ui for the apps, the static one in tests), so there's never a second xkit.
x3d_view_inc = [x3d_inc, xkit_inc, xrender_inc]
libx3d_view = static_library('x3d_view', 'view/scene_view.cc', 'view/texture_file.cc',
  install : true,
  include_directories : x3d_view_inc,
  cpp_args : ['-Wno-missing-field-initializers', '-Wno-missing-designated-field-initializers'],
  dependencies : [xkit_dep.partial_dependency(includes : true, compile_args : true), freetype_dep.partial_dependency(includes : true, compile_args : true),
                  harfbuzz_dep.partial_dependency(includes : true, compile_args : true), x3d_dep.partial_dependency(includes : true)])
x3d_view_dep = declare_dependency(link_with : [libx3d_view, libx3d], include_directories : x3d_inc, dependencies : [vulkan_dep])

if gtest_dep.found()
  test('x3d view',
    executable('x3d_view_test', 'tests/runtime/view_test.cc', include_directories : x3d_view_inc,
      dependencies : [x3d_view_dep, gtest_dep, xkit_dep, libjpeg_dep]),
    suite : 'runtime', timeout : 120,
    env : ['FREEBSDX_SHADER_DIR=' + meson.project_build_root() / 'freebsdx.p'])
endif

# Installed with the SDK, for apps made outside this tree: dependency('fbx-3d') in their
# meson.build. `xpkg new NAME --3d` copies the starter in template/. (The guide is installed by
# the root meson.build, with the others.)
install_subdir('include/x3d', install_dir : get_option('includedir') / 'freebsdx')
install_subdir('include/x3d_view', install_dir : get_option('includedir') / 'freebsdx')
install_subdir('template', install_dir : get_option('datadir') / 'freebsdx' / 'sdk' / 'template-3d',
  strip_directory : true, exclude_directories : ['build', 'Gizmo.xapp/bin'])
import('pkgconfig').generate(name : 'fbx-3d', filebase : 'fbx-3d', subdirs : ['freebsdx'], version : '0.1.0',
  description : 'Drawing in 3D for FreeBSD-X apps and games (x3d)',
  requires : ['fbx-ui', 'vulkan'], libraries : ['-L${libdir}', '-lx3d_view', '-lx3d'])
