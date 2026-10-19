# Explicit integration for the pinned XD descriptor. Upstream hooks otherwise
# restore every register. Build a copy; keep vendor source/other mods unchanged.
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/src/runtime/mod_loader.cpp" xd_loader)
set(xd_loader_needle "  std::vector<PendingReturn> pending_returns;")
string(FIND "${xd_loader}" "${xd_loader_needle}" xd_loader_match)
if(xd_loader_match EQUAL -1)
  message(FATAL_ERROR "XD hook integration does not match pinned mod_loader.cpp")
endif()
foreach(xd_required "      auto &hooks = m_impl->hooks[hook.address];" "      (*it)(state);\n      *state = saved;" "      function(state);\n      *state = saved;")
  string(FIND "${xd_loader}" "${xd_required}" xd_found)
  if(xd_found EQUAL -1)
    message(FATAL_ERROR "XD argument-hook integration no longer matches pinned loader")
  endif()
endforeach()
string(REPLACE "${xd_loader_needle}" "${xd_loader_needle}\n  std::unordered_set<ModernGekkoModFunction> xd_argument_hooks;" xd_loader "${xd_loader}")
string(REPLACE "      auto &hooks = m_impl->hooks[hook.address];" "
      if (std::strcmp(desc->game_id, \"GXXE01\")==0 &&
          std::strcmp(desc->id, \"xd.widescreen\")==0 &&
          std::strcmp(desc->version, \"0.3.0\")==0)
        m_impl->xd_argument_hooks.insert(hook.function);
      auto &hooks = m_impl->hooks[hook.address];" xd_loader "${xd_loader}")
string(REPLACE "      (*it)(state);\n      *state = saved;" "      (*it)(state);\n      xd_restore_hook(state, saved, m_impl->xd_argument_hooks.contains(*it));" xd_loader "${xd_loader}")
string(REPLACE "      function(state);\n      *state = saved;" "      function(state);\n      xd_restore_hook(state, saved, m_impl->xd_argument_hooks.contains(function));" xd_loader "${xd_loader}")
string(REPLACE "  m_impl->pending_returns.clear();" "  m_impl->pending_returns.clear();\n  m_impl->xd_argument_hooks.clear();" xd_loader "${xd_loader}")
string(PREPEND xd_loader "#include \"${CMAKE_CURRENT_LIST_DIR}/hook_registers.hpp\"\n")
set(xd_loader_copy "${CMAKE_CURRENT_BINARY_DIR}/xd-generated/mod_loader.cpp")
file(CONFIGURE OUTPUT "${xd_loader_copy}" CONTENT "${xd_loader}" @ONLY)
get_target_property(xd_loader_sources moderngekko SOURCES)
list(REMOVE_ITEM xd_loader_sources src/runtime/mod_loader.cpp)
set_property(TARGET moderngekko PROPERTY SOURCES "${xd_loader_sources};${xd_loader_copy}")
