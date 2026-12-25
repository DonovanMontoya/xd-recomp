# Aurora for the native port: the pinned lib/aurora with local changes, built from
# a generated copy under the build directory so the submodule stays clean.
# Configuration fails if the pinned upstream text no longer matches.
#
# 1. Vertex arrays (lib/gx/command_processor.cpp): Aurora uploads an indexed array
#    into the frame's storage buffer whenever an array slot changes, so scenes that
#    alternate models upload the same arrays many times per frame. The patched
#    command processor keeps one upload per array (pointer, endianness) per frame,
#    reused while it is at least as large as the request. The bridge resets the
#    cache at each frame; after a GX vertex-cache invalidation an upload is reused
#    only if the array's bytes hash the same (CPU-written buffers change in place).
# 2. Frame storage (lib/gfx/resources.hpp): 32 MiB instead of 8 MiB. XD's story
#    scenes draw ~100 distinct vertex arrays (7 MB) in a frame, and Aurora aborts
#    when a frame's storage overflows.
# 3. EFB copies (lib/gfx/tex_copy_conv.cpp): a copy that changes size is filtered, and
#    Aurora's edge samples reach half a texel past the copied rectangle. Widescreen
#    copies are squeezed, so the pixels beside a shadow texture darkened its border,
#    and that border repeats across the scene. Samples now stay inside the rectangle.
# 4. Shutdown (lib/gfx/frame.cpp): Aurora frees its staging buffers while the GPU may still
#    be completing their mapping, which rarely aborted the game as it closed on a Mac.
#    Shutdown now waits, for at most a second, until no mapping is pending.
# 5. Shutdown (lib/gx/gx.cpp): Aurora kept its empty-texture objects until the process
#    exited. They hold the graphics device, so Vulkan was closed after NVIDIA's Linux
#    driver had unloaded, and the game crashed as it closed. Shutdown releases them.
set(xd_aurora_upstream "${XD_ROOT}/lib/aurora")
set(xd_aurora_copy "${CMAKE_CURRENT_BINARY_DIR}/xd-generated/aurora-src")

file(COPY "${xd_aurora_upstream}/" DESTINATION "${xd_aurora_copy}"
     PATTERN ".git" EXCLUDE
     REGEX "/lib/gx/command_processor\\.cpp$" EXCLUDE
     REGEX "/lib/gfx/frame\\.cpp$" EXCLUDE
     REGEX "/lib/gx/gx\\.cpp$" EXCLUDE
     REGEX "/lib/gfx/tex_copy_conv\\.cpp$" EXCLUDE
     REGEX "/lib/gfx/resources\\.hpp$" EXCLUDE)

function(xd_replace needle replacement)
  string(FIND "${xd_text}" "${needle}" offset)
  if (offset EQUAL -1)
    message(FATAL_ERROR "port/render/aurora.cmake does not match the pinned lib/aurora (${xd_file})")
  endif ()
  string(REPLACE "${needle}" "${replacement}" text "${xd_text}")
  set(xd_text "${text}" PARENT_SCOPE)
endfunction()

macro(xd_begin relative)
  set(xd_file "${relative}")
  file(READ "${xd_aurora_upstream}/${relative}" xd_text)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${xd_aurora_upstream}/${relative}")
endmacro()

macro(xd_end)
  file(CONFIGURE OUTPUT "${xd_aurora_copy}/${xd_file}" CONTENT "${xd_text}" @ONLY)
endmacro()

xd_begin(lib/gfx/resources.hpp)
xd_replace("inline constexpr uint64_t StorageBufferSize = 8388608;  // 8 MiB"
           "inline constexpr uint64_t StorageBufferSize = 33554432; // 32 MiB (port/render/aurora.cmake)")
xd_end()

xd_begin(lib/gfx/frame.cpp)
xd_replace("void shutdown() {\n  render_worker::synchronize();\n" [=[
void shutdown() {
  render_worker::synchronize();
  const auto mapping = [] {
    for (const auto& state : g_mappingStates) {
      if (state.load(std::memory_order_acquire) == BufferMapState::Mapping) {
        return true;
      }
    }
    return false;
  };
  const auto deadline = PresentClock::now() + std::chrono::seconds{1};
  while (mapping() && PresentClock::now() < deadline) {
    wait_for_gpu_progress(std::chrono::milliseconds{1});
  }
  render_worker::synchronize();
]=])
xd_end()

xd_begin(lib/gx/gx.cpp)
xd_replace("  sTextureBindGroupLayout = {};\n" [=[
  sTextureBindGroupLayout = {};
  g_emptyTextureBindGroup = {};
  sEmptySampler = {};
  sEmptyTextureView = {};
  sEmptyTexture = {};
  sPipelineLayout = {};
]=])
xd_end()

xd_begin(lib/gfx/tex_copy_conv.cpp)
xd_replace("    let c = textureSample(src, src_samp, uv);\n" [=[
    let half = 0.5 / vec2f(textureDimensions(src));
    let c = textureSample(src, src_samp, clamp(uv, ubuf.offset + half, ubuf.offset + ubuf.scale - half));
]=])
xd_end()

xd_begin(lib/gx/command_processor.cpp)
xd_replace("#include <vector>\n" "#include <vector>\n#include <unordered_map>\n#include <xxhash.h>\n")
xd_replace("namespace aurora::gx::fifo {\nnamespace {\n"
              "namespace aurora::gx::fifo {\nvoid xd_array_uploads_invalidate() noexcept;\nnamespace {\n")
xd_replace("static void push_gx_draw(GXPrimitive prim," [=[
struct XdArrayUpload {
  gfx::Range range;
  u32 size;
  u64 hash;
  u32 epoch;
};
static std::unordered_map<const void*, XdArrayUpload> sXdArrayUploads[2];
static u32 sXdArrayEpoch = 0;

// One upload per array per frame. After a vertex-cache invalidation an upload is
// reused only if the array's bytes still hash the same.
static gfx::Range xd_array_upload(const auto& array) noexcept {
  auto& uploads = sXdArrayUploads[array.le ? 1 : 0];
  const auto* data = static_cast<const uint8_t*>(array.data);
  auto it = uploads.find(array.data);
  if (it != uploads.end() && it->second.size >= array.size) {
    auto& upload = it->second;
    if (upload.epoch == sXdArrayEpoch) {
      return upload.range;
    }
    if (XXH3_64bits(data, upload.size) == upload.hash) {
      upload.epoch = sXdArrayEpoch;
      return upload.range;
    }
  }
  const auto range = gfx::push_storage(data, array.size);
  uploads[array.data] = {range, array.size, XXH3_64bits(data, array.size), sXdArrayEpoch};
  return range;
}

void xd_array_uploads_invalidate() noexcept { ++sXdArrayEpoch; }

void xd_array_uploads_reset() noexcept {
  for (auto& uploads : sXdArrayUploads) {
    uploads.clear();
  }
}

static void push_gx_draw(GXPrimitive prim,]=])
xd_replace("array.cachedRange = gfx::push_storage(static_cast<const uint8_t*>(array.data), array.size);"
              "array.cachedRange = xd_array_upload(array);")
xd_replace([=[    case CP_CMD_INVAL_VTX: {
      for (auto& array : g_gxState.arrays) {]=] [=[    case CP_CMD_INVAL_VTX: {
      xd_array_uploads_invalidate();
      for (auto& array : g_gxState.arrays) {]=])
xd_end()

add_subdirectory("${xd_aurora_copy}" aurora EXCLUDE_FROM_ALL)
