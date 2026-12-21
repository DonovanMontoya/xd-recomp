# Renderer bridge for the native port: Aurora (GX on WebGPU) behind a small C API
# (port/include/port/render.h). Built as a shared library the port loads at startup.
cmake_minimum_required(VERSION 3.25)
project(xdrender LANGUAGES C CXX)
if (APPLE)
  enable_language(OBJC OBJCXX)
endif ()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# The port brings its own DVD and card paths; Aurora provides GX, the window, input and
# the THP video decoder (the SDK's is paired-single assembly).
set(AURORA_ENABLE_DVD OFF CACHE BOOL "" FORCE)
set(AURORA_ENABLE_RMLUI OFF CACHE BOOL "" FORCE)
set(AURORA_ENABLE_EXAMPLES OFF CACHE BOOL "" FORCE)
set(AURORA_ENABLE_TESTS OFF CACHE BOOL "" FORCE)

set(XD_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../..)
# Aurora with the port's local changes (see aurora.cmake).
include(${CMAKE_CURRENT_SOURCE_DIR}/aurora.cmake)

add_library(xdrender SHARED xdrender.cpp xdrender_input.cpp)
target_include_directories(xdrender PRIVATE ${XD_ROOT}/port/include)
target_link_libraries(xdrender PRIVATE aurora::core aurora::gx aurora::vi aurora::pad aurora::thp)
set_target_properties(xdrender PROPERTIES C_VISIBILITY_PRESET hidden CXX_VISIBILITY_PRESET hidden
                                          VISIBILITY_INLINES_HIDDEN ON)
