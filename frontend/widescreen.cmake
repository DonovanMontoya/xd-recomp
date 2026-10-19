# Build a patched copy of the single integration point, leaving vendor files
# untouched. Fail configuration if the pinned upstream insertion points change.
set(xd_vertex_source "${CMAKE_CURRENT_SOURCE_DIR}/vendor/dolphin/Source/Core/VideoCommon/VertexManagerBase.cpp")
file(READ "${xd_vertex_source}" xd_vertex_text)
set(xd_vertex_needle "  vertex_shader_manager.SetConstants(texture_names, xf_state_manager);")
string(FIND "${xd_vertex_text}" "${xd_vertex_needle}" xd_vertex_offset)
if(xd_vertex_offset EQUAL -1)
  message(FATAL_ERROR "XD widescreen integration does not match pinned VertexManagerBase.cpp")
endif()
string(REPLACE "  std::array<SamplerState, 8> samplers;"
  "  std::array<SamplerState, 8> samplers;\n  bool xd_full_surface = !used_textures;"
  xd_vertex_text "${xd_vertex_text}")
string(REPLACE "const auto cache_entry = g_texture_cache->Load(i);"
  "const auto cache_entry = g_texture_cache->Load(i);\n        if (cache_entry && cache_entry->IsEfbCopy()) xd_full_surface = true;"
  xd_vertex_text "${xd_vertex_text}")
string(REPLACE "${xd_vertex_needle}" "
  const bool xd_wide_ui = xd::wide::requested() && xd::wide::screen_ui(VertexLoaderManager::GetCurrentVertexFormat()->GetVertexDeclaration());
  if (xd_wide_ui)
    xf_state_manager.SetProjectionChanged();
${xd_vertex_needle}
  if (xd_wide_ui)
  {
    xd::wide::correct_ui(vertex_shader_manager, xd_full_surface,
                        m_base_buffer_pointer, m_cur_buffer_pointer,
                        VertexLoaderManager::GetCurrentVertexFormat()->GetVertexDeclaration());
  }
" xd_vertex_text "${xd_vertex_text}")
string(PREPEND xd_vertex_text "#include \"${CMAKE_CURRENT_LIST_DIR}/widescreen.hpp\"\n")
set(xd_patched_vertex "${CMAKE_CURRENT_BINARY_DIR}/xd-generated/VertexManagerBase.cpp")
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/xd-generated")
file(CONFIGURE OUTPUT "${xd_patched_vertex}" CONTENT "${xd_vertex_text}" @ONLY)
get_target_property(xd_video_sources videocommon SOURCES)
list(REMOVE_ITEM xd_video_sources VertexManagerBase.cpp)
set_property(TARGET videocommon PROPERTY SOURCES "${xd_video_sources};${xd_patched_vertex}")
