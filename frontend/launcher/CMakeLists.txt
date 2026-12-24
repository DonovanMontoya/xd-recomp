# Galeforce, native-only: the launcher for the native source port,
# without the recomp or ModernGekko. Windows uses this build (scripts/build-launcher-win.cmd).
# scripts/setup.py builds it on Windows, Mac and Linux.
#
# SDL3 and Dear ImGui are the commits ModernGekko's pinned Dolphin vendor tree
# uses for the recomp launcher (lib/ModernGekko -> vendor/dolphin RecompCore
# 10f7ac4f, Externals/SDL/SDL and Externals/imgui/imgui), fetched as GitHub
# archives of those commits and checked against these SHA-256 hashes.
cmake_minimum_required(VERSION 3.24)
project(galeforce_native LANGUAGES C CXX)
if(APPLE)
  enable_language(OBJCXX)  # mac_focus.mm; before any target
endif()
if(MSVC AND NOT DEFINED CMAKE_MSVC_RUNTIME_LIBRARY)
  # Static C++ runtime: a PC may not have the Visual C++ redistributable.
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

set(xd_frontend "${CMAKE_CURRENT_LIST_DIR}/..")
set(xd_root "${xd_frontend}/..")
set(XD_SDL3_COMMIT 5848e584a1b606de26e3dbd1c7e4ecbc34f807a6)    # SDL 3.4.4
set(XD_SDL3_SHA256 84d4666a4300e4dc4b35c69f33e2714588db21ab1522f6baed0159c6d015eb1b)
set(XD_IMGUI_COMMIT 45acd5e0e82f4c954432533ae9985ff0e1aad6d5)   # Dear ImGui 1.92.2b
set(XD_IMGUI_SHA256 97484925aec2f4d3e913d6644d46b234f8d6d8d98c6aa9c50109e0f0df772090)

include(FetchContent)
FetchContent_Declare(xd_sdl3
  URL "https://github.com/libsdl-org/SDL/archive/${XD_SDL3_COMMIT}.tar.gz"
  URL_HASH SHA256=${XD_SDL3_SHA256}
  DOWNLOAD_EXTRACT_TIMESTAMP FALSE)
FetchContent_Declare(xd_imgui
  URL "https://github.com/ocornut/imgui/archive/${XD_IMGUI_COMMIT}.tar.gz"
  URL_HASH SHA256=${XD_IMGUI_SHA256}
  DOWNLOAD_EXTRACT_TIMESTAMP FALSE)
# One self-contained executable: static SDL, nothing else to ship beside it.
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(xd_sdl3 xd_imgui)

if(MSVC)
  add_compile_options(/utf-8 /W3)
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

add_library(xd_imgui STATIC
  "${xd_imgui_SOURCE_DIR}/imgui.cpp"
  "${xd_imgui_SOURCE_DIR}/imgui_draw.cpp"
  "${xd_imgui_SOURCE_DIR}/imgui_tables.cpp"
  "${xd_imgui_SOURCE_DIR}/imgui_widgets.cpp"
  "${xd_imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp"
  "${xd_imgui_SOURCE_DIR}/backends/imgui_impl_sdlrenderer3.cpp")
target_include_directories(xd_imgui PUBLIC "${xd_imgui_SOURCE_DIR}" "${xd_imgui_SOURCE_DIR}/backends")
target_compile_definitions(xd_imgui PUBLIC IMGUI_DISABLE_DEMO_WINDOWS)
target_compile_features(xd_imgui PUBLIC cxx_std_20)
target_link_libraries(xd_imgui PUBLIC SDL3::SDL3-static)

set(xd_manifest)
if(WIN32)
  # UTF-8 code page (paths and arguments) and per-monitor DPI awareness.
  set(xd_manifest "${CMAKE_CURRENT_LIST_DIR}/galeforce.manifest")
endif()
add_executable(galeforce WIN32 "${xd_frontend}/main.cpp" ${xd_manifest})
set_target_properties(galeforce PROPERTIES OUTPUT_NAME "Galeforce")
target_compile_definitions(galeforce PRIVATE XD_NATIVE_ONLY=1)
target_include_directories(galeforce PRIVATE "${xd_frontend}")
target_link_libraries(galeforce PRIVATE xd_imgui SDL3::SDL3-static)
if(APPLE)
  target_sources(galeforce PRIVATE "${CMAKE_CURRENT_LIST_DIR}/mac_focus.mm")
  target_link_libraries(galeforce PRIVATE "-framework AppKit")
endif()
if(MSVC)
  # A GUI program that keeps the standard main().
  target_link_options(galeforce PRIVATE /ENTRY:mainCRTStartup)
endif()

# The launcher font: Karla from the pinned ImGui, with the same notice the recomp
# launcher ships (kept in target.cmake, the single copy of that text).
file(READ "${xd_frontend}/target.cmake" xd_target_cmake)
if(NOT xd_target_cmake MATCHES "XD_Fonts\\.txt\" \\[=\\[\n([^]]*)\\]=\\]")
  message(FATAL_ERROR "Could not find the font notice in frontend/target.cmake")
endif()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/Sys/Resources/XD_Fonts.txt" "${CMAKE_MATCH_1}")
configure_file("${xd_imgui_SOURCE_DIR}/misc/fonts/Karla-Regular.ttf"
  "${CMAKE_CURRENT_BINARY_DIR}/Sys/Resources/XD_Settings.ttf" COPYONLY)

# Launcher checks. game_setup and saves are the shared unit tests (settings_test
# needs ModernGekko's config parser and runs with the recomp checks). process_test
# starts itself to check argument quoting, logging and exit polling.
enable_testing()
foreach(name game_setup saves process)
  add_executable(${name}_test "${xd_root}/tests/${name}_test.cpp")
  target_include_directories(${name}_test PRIVATE "${xd_frontend}")
  target_compile_features(${name}_test PRIVATE cxx_std_20)
  # The checks are assert()s: keep them in optimized builds too.
  target_compile_options(${name}_test PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/UNDEBUG,-UNDEBUG>)
  add_test(NAME ${name} COMMAND ${name}_test)
endforeach()
find_package(Threads REQUIRED)
target_link_libraries(game_setup_test PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
# Starts the real native port through the launcher's Play path (not a unit test:
# it needs a local port build and an extracted disc). See docs/galeforce-app.md.
add_executable(native_launch_check "${xd_root}/tests/native_launch_check.cpp")
target_include_directories(native_launch_check PRIVATE "${xd_frontend}")
target_compile_features(native_launch_check PRIVATE cxx_std_20)
