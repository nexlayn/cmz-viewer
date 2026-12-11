# cmz_viewer - OpenGL 3.3 model viewer for CastleMiner Z assets.
# Dependencies: GLFW (system), ImGui + stb_image (vendored), libGL.

find_package(OpenGL REQUIRED)
find_package(glfw3 3.3 REQUIRED)
find_package(ZLIB REQUIRED)

add_executable(cmz_viewer
  main.cpp
  Camera.cpp
  ModelRenderer.cpp
  ShadowMap.cpp
  Skybox.cpp
  SkinnedAnimator.cpp
  TextureCache.cpp
)

target_include_directories(cmz_viewer PRIVATE
  ${CMAKE_SOURCE_DIR}/src
  ${CMAKE_SOURCE_DIR}/third_party/imgui
)

target_sources(cmz_viewer PRIVATE
  # ImGui core
  ${CMAKE_SOURCE_DIR}/third_party/imgui/imgui.cpp
  ${CMAKE_SOURCE_DIR}/third_party/imgui/imgui_demo.cpp
  ${CMAKE_SOURCE_DIR}/third_party/imgui/imgui_draw.cpp
  ${CMAKE_SOURCE_DIR}/third_party/imgui/imgui_tables.cpp
  ${CMAKE_SOURCE_DIR}/third_party/imgui/imgui_widgets.cpp
  # Backends
  ${CMAKE_SOURCE_DIR}/third_party/imgui/backends/imgui_impl_glfw.cpp
  ${CMAKE_SOURCE_DIR}/third_party/imgui/backends/imgui_impl_opengl3.cpp
)

target_link_libraries(cmz_viewer PRIVATE
  cmz_parsing
  glfw
  OpenGL::GL
  ZLIB::ZLIB
)