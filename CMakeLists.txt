cmake_minimum_required(VERSION 3.20)
project(cmz-viewer LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

add_compile_options(-Wall -Wextra -Wno-unused-parameter)

# ---------------------------------------------------------------------------
# Parsing library (no rendering dependencies)
# ---------------------------------------------------------------------------
add_library(cmz_parsing STATIC
  src/parsing/Lzx.cpp
  src/parsing/XnbFile.cpp
  src/parsing/XnbContentReader.cpp
  src/parsing/ModelLoader.cpp
)
target_include_directories(cmz_parsing PUBLIC src)
target_compile_features(cmz_parsing PUBLIC cxx_std_20)

# ---------------------------------------------------------------------------
# CLI asset dumper / format test tool
# ---------------------------------------------------------------------------
add_executable(xnb_dump src/tools/xnb_dump.cpp)
target_link_libraries(xnb_dump PRIVATE cmz_parsing)

# ---------------------------------------------------------------------------
# Viewer (GUI) - added once the parser is verified
# ---------------------------------------------------------------------------
option(CMZ_BUILD_VIEWER "Build the OpenGL viewer application" OFF)
if(CMZ_BUILD_VIEWER)
  add_subdirectory(src/viewer)
endif()
