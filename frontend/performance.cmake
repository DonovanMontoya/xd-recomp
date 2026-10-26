# Build explicit copies of the pinned runtime integration points. No guest code,
# timing, hook coverage, or upstream source is changed.
# Replace one exact pinned-source fragment, failing if the pin has changed.
function(xd_runtime_patch xd_variable xd_needle xd_replacement xd_label)
  set(xd_text "${${xd_variable}}")
  string(FIND "${xd_text}" "${xd_needle}" xd_first)
  if(xd_first EQUAL -1)
    message(FATAL_ERROR "XD ${xd_label} integration does not match pinned runtime")
  endif()
  string(REPLACE "${xd_needle}" "${xd_replacement}" xd_text "${xd_text}")
  set(${xd_variable} "${xd_text}" PARENT_SCOPE)
endfunction()

option(XD_ENABLE_LLVM_REGION_QUERIES "Enable the experimental native-region query bridge" OFF)
get_target_property(xd_core_sources core SOURCES)
set(xd_core_units StaticRecompCore.cpp StaticRecompCore_SMC.cpp StaticRecompCore_Run.cpp)
if(XD_ENABLE_LLVM_REGION_QUERIES)
  list(APPEND xd_core_units StaticRecompCore_Hooks.cpp)
endif()
foreach(xd_unit IN LISTS xd_core_units)
  set(xd_relative "PowerPC/StaticRecomp/${xd_unit}")
  if(NOT "${xd_relative}" IN_LIST xd_core_sources)
    message(FATAL_ERROR "XD fallback lookup integration does not match pinned core sources")
  endif()
  file(READ "${CMAKE_CURRENT_SOURCE_DIR}/vendor/dolphin/Source/Core/Core/${xd_relative}" xd_core_text)
  if(xd_unit STREQUAL "StaticRecompCore.cpp")
    set(xd_lookup_needle "  jo.enableBlocklink = false;")
    set(xd_lookup_replacement "  xd::fallback::normalize(m_forced_fallback_ranges);\n${xd_lookup_needle}")
  elseif(xd_unit STREQUAL "StaticRecompCore_Run.cpp")
    # With no REL metadata every chunk is directly mapped. Keep relocation
    # resolution for REL modules, and keep the exact forced-range predicate.
    set(xd_lookup_needle [=[    if (m_has_rel_modules || !m_forced_fallback_ranges.empty())
      return FastDispatchableAt(address);]=])
    set(xd_lookup_replacement [=[    if (m_has_rel_modules)
      return FastDispatchableAt(address);
    if (fallback_pages.possible(address) && IsForcedFallbackAddress(address))
      return false;]=])
  elseif(xd_unit STREQUAL "StaticRecompCore_Hooks.cpp")
    set(xd_lookup_needle [=[  return core->m_module_source.host_call &&
         core->m_module_source.host_call(cpu, address, core->m_module_source.host_call_user);]=])
    set(xd_lookup_replacement [=[  if (address == xd::native_regions::query_address &&
      cpu->external_rid == xd::native_regions::pending)
  {
    cpu->external_rid = xd::native_regions::handled;
    if (!core->m_module_active || core->m_has_rel_modules ||
        core->m_lockstep_verifier->IsEnabled() ||
        !core->m_module_source.host_call_range_contains)
      return true;
    return !xd::native_regions::available(
        cpu->external_addr, cpu->external_value, core->m_forced_fallback_ranges,
        [core](u32 start, u32 end) {
          return core->m_module_source.host_call_range_contains(
              start, end, core->m_module_source.host_call_user);
        },
        [core](u32 pc) -> u32 {
          if (!core->DispatchableAt(pc))
            return pc;
          const int index = core->ChunkIndexOf(pc);
          return index < 0 ? pc : core->m_module->chunk_ranges[index].end;
        });
  }
  return core->m_module_source.host_call &&
         core->m_module_source.host_call(cpu, address, core->m_module_source.host_call_user);]=])
  else()
    set(xd_lookup_needle [=[  for (const StaticRecompRange& range : m_forced_fallback_ranges)
  {
    if (address >= range.start && address < range.end)
      return true;
  }
  return false;]=])
    set(xd_lookup_replacement "  return xd::fallback::contains(m_forced_fallback_ranges, address);")
  endif()
  xd_runtime_patch(xd_core_text "${xd_lookup_needle}" "${xd_lookup_replacement}" "${xd_unit} fallback lookup")
  if(xd_unit STREQUAL "StaticRecompCore_Run.cpp")
    # Ranges are immutable after core initialization. Build once per Run(),
    # outside the dispatch loop; positive filter hits still use exact lookup.
    xd_runtime_patch(xd_core_text "  const auto fast_dispatchable_at = [this](u32 address) {"
      "  const xd::fallback::PageFilter fallback_pages(m_forced_fallback_ranges);\n  const auto fast_dispatchable_at = [this, &fallback_pages](u32 address) {"
      "dispatch lookup")
  endif()
  # Direct cross-chunk calls: keep each module gate equal to "dispatch here
  # would be native and unintercepted" (frontend/direct_calls.hpp).
  if(xd_unit STREQUAL "StaticRecompCore.cpp")
    xd_runtime_patch(xd_core_text "  m_chunk_lookup_table.clear();\n" [=[  m_chunk_lookup_table.clear();
  {
    std::vector<u32> xd_starts;
    for (u32 i = 0; i < desc->num_chunk_ranges; ++i)
      xd_starts.push_back(desc->chunk_ranges[i].start);
    const auto xd_get = m_library.IsOpen() ?
        reinterpret_cast<XdDirectCallsFn>(m_library.GetSymbolAddress(XD_DIRECT_CALLS_SYMBOL)) :
        nullptr;
    if (xd::direct::gates.attach(xd_get ? xd_get() : nullptr, std::move(xd_starts)))
      std::fprintf(stderr, "[staticrecomp] direct calls: %u chunk gates\n", desc->num_chunk_ranges);
  }
]=] "direct-call module load")
    xd_runtime_patch(xd_core_text [=[  m_module = nullptr;
  if (m_library.IsOpen())]=] [=[  xd::direct::gates.detach();
  m_module = nullptr;
  if (m_library.IsOpen())]=] "direct-call shutdown")
    xd_runtime_patch(xd_core_text [=[  std::fill(m_chunk_state.begin(), m_chunk_state.end(), u8{CHUNK_UNVERIFIED});]=]
      [=[  std::fill(m_chunk_state.begin(), m_chunk_state.end(), u8{CHUNK_UNVERIFIED});
  xd::direct::gates.invalidate();]=] "direct-call cache clear")
  elseif(xd_unit STREQUAL "StaticRecompCore_SMC.cpp")
    xd_runtime_patch(xd_core_text [=[    m_chunk_state[i] = CHUNK_UNVERIFIED;
    m_effective_chunk_hashes[i] = m_module->chunk_hashes[i];]=] [=[    m_chunk_state[i] = CHUNK_UNVERIFIED;
    xd::direct::gates.set_verified(i, false);
    m_effective_chunk_hashes[i] = m_module->chunk_hashes[i];]=] "direct-call REL remap")
    xd_runtime_patch(xd_core_text [=[      m_chunk_state[i] = CHUNK_UNVERIFIED;
      ++m_reverify_events;]=] [=[      m_chunk_state[i] = CHUNK_UNVERIFIED;
      xd::direct::gates.set_verified(i, false);
      ++m_reverify_events;]=] "direct-call invalidation")
    xd_runtime_patch(xd_core_text "    m_chunk_state[index] = CHUNK_VERIFIED;\n" [=[    m_chunk_state[index] = CHUNK_VERIFIED;
    xd::direct::gates.set_verified(index, true);
]=] "direct-call verification")
    xd_runtime_patch(xd_core_text "    m_chunk_state[index] = CHUNK_FAILED;\n" [=[    m_chunk_state[index] = CHUNK_FAILED;
    xd::direct::gates.set_verified(index, false);
]=] "direct-call failed verification")
  elseif(xd_unit STREQUAL "StaticRecompCore_Run.cpp")
    xd_runtime_patch(xd_core_text [=[        SyncIn();
        ++m_bursts;]=] [=[        SyncIn();
        ++m_bursts;
        xd::direct::gates.refresh(
            &ppc.Exceptions, SYNC_EXCEPTION_MASK,
            [&](u32 index) {
              const StaticRecompRange& chunk = m_module->chunk_ranges[index];
              const auto& source = m_module_source;
              const bool host_call_free =
                  !source.host_call_contains ||
                  (source.host_call_range_contains &&
                   !source.host_call_range_contains(chunk.start, chunk.end, source.host_call_user));
              return !m_has_rel_modules && !lockstep_enabled && !dispatch_trace &&
                     host_call_free &&
                     !xd::fallback::overlaps(m_forced_fallback_ranges, chunk.start, chunk.end) &&
                     !(m_idle_pc != 0 && m_idle_pc >= chunk.start && m_idle_pc < chunk.end);
            },
            [&](u32 index) { return m_chunk_state[index] == CHUNK_VERIFIED; });]=] "direct-call burst")
    # The module compares its accumulated charge with the remaining slice,
    # exactly as the dispatcher checks ppc.downcount after each dispatch.
    xd_runtime_patch(xd_core_text "          m_module->dispatch(&m_guest, linked_dispatch_address);" [=[          if (!lockstep_enabled)
            m_guest.cycle_budget = ppc.downcount;
          m_module->dispatch(&m_guest, linked_dispatch_address);]=] "direct-call slice")
    # A handled host call may queue a return hook at the link register.
    xd_runtime_patch(xd_core_text [=[          bool handled = m_guest.host_call(&m_guest, m_guest.pc);
          if (!handled && m_guest.pc < m_guest.ram_size)
            handled = m_guest.host_call(&m_guest, m_guest.pc | 0x80000000u);]=] [=[          xd::direct::gates.block(m_guest.lr);
          bool handled = m_guest.host_call(&m_guest, m_guest.pc);
          if (!handled && m_guest.pc < m_guest.ram_size)
            handled = m_guest.host_call(&m_guest, m_guest.pc | 0x80000000u);
          xd::direct::gates.block(m_guest.lr);]=] "direct-call host call")
  endif()
  if(NOT xd_unit STREQUAL "StaticRecompCore_Hooks.cpp")
    string(PREPEND xd_core_text "#include \"${CMAKE_CURRENT_LIST_DIR}/direct_calls.hpp\"\n")
  endif()
  string(PREPEND xd_core_text "#include \"${CMAKE_CURRENT_LIST_DIR}/fallback_ranges.hpp\"\n")
  if(xd_unit STREQUAL "StaticRecompCore_Hooks.cpp")
    string(PREPEND xd_core_text "#include \"${CMAKE_CURRENT_LIST_DIR}/native_regions.hpp\"\n")
  endif()
  set(xd_core_copy "${CMAKE_CURRENT_BINARY_DIR}/xd-generated/${xd_unit}")
  file(CONFIGURE OUTPUT "${xd_core_copy}" CONTENT "${xd_core_text}" @ONLY)
  list(REMOVE_ITEM xd_core_sources "${xd_relative}")
  list(APPEND xd_core_sources "${xd_core_copy}")
endforeach()
set_property(TARGET core PROPERTY SOURCES "${xd_core_sources}")

# FPS alone hides slow game time, especially with the 60 Hz preview enabled.
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/src/runtime/dolphin_runtime.cpp" xd_runtime_text)
xd_runtime_patch(xd_runtime_text "fmt::format(\"{} | {:.1f} FPS\", title, fps)"
  "fmt::format(\"{} | {:.1f} FPS | {:.0f}% speed\", title, fps, Core::System::GetInstance().GetPerfMetrics().GetSpeed() * 100.0)"
  "speed display")
set(xd_runtime_copy "${CMAKE_CURRENT_BINARY_DIR}/xd-generated/dolphin_runtime.cpp")
file(CONFIGURE OUTPUT "${xd_runtime_copy}" CONTENT "${xd_runtime_text}" @ONLY)
get_target_property(xd_runtime_sources moderngekko SOURCES)
if(NOT "src/runtime/dolphin_runtime.cpp" IN_LIST xd_runtime_sources)
  message(FATAL_ERROR "XD speed display does not match pinned runtime sources")
endif()
list(REMOVE_ITEM xd_runtime_sources src/runtime/dolphin_runtime.cpp)
set_property(TARGET moderngekko PROPERTY SOURCES "${xd_runtime_sources};${xd_runtime_copy}")
target_include_directories(moderngekko PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/runtime")
