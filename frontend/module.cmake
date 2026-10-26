# Native services, direct-call gates and GameCube memory access are integrated
# into generated copies of module glue and the runtime header.
function(xd_add_native_services)
  if(NOT TARGET "${MODULE_NAME}")
    message(FATAL_ERROR "XD module integration does not match pinned module target")
  endif()
  set(xd_support "${CMAKE_CURRENT_BINARY_DIR}/xd-generated")
  execute_process(COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../scripts/module_support.py"
    "${CMAKE_CURRENT_SOURCE_DIR}/module_export.c" "${xd_support}" "${GXRUNTIME_DIR}/include"
    COMMAND_ERROR_IS_FATAL ANY)
  # The prepared core/cpu.h replaces the pinned header for this GameCube module.
  target_include_directories("${MODULE_NAME}" BEFORE PRIVATE "${xd_support}")
  get_target_property(xd_sources "${MODULE_NAME}" SOURCES)
  if(NOT "module_export.c" IN_LIST xd_sources)
    message(FATAL_ERROR "XD module integration does not match pinned export source")
  endif()
  list(REMOVE_ITEM xd_sources module_export.c)
  set_property(TARGET "${MODULE_NAME}" PROPERTY SOURCES "${xd_sources};${xd_support}/module_export.c")
  if(UNIX AND NOT APPLE)
    # Export the direct-call gates through the prepared version script.
    get_target_property(xd_link_options "${MODULE_NAME}" LINK_OPTIONS)
    set(xd_version_script "LINKER:--version-script=${CMAKE_CURRENT_SOURCE_DIR}/module.exports")
    if(NOT "${xd_version_script}" IN_LIST xd_link_options)
      message(FATAL_ERROR "XD module exports do not match pinned module target")
    endif()
    list(REMOVE_ITEM xd_link_options "${xd_version_script}")
    list(APPEND xd_link_options "LINKER:--version-script=${xd_support}/module.exports")
    set_property(TARGET "${MODULE_NAME}" PROPERTY LINK_OPTIONS "${xd_link_options}")
    set_property(TARGET "${MODULE_NAME}" APPEND PROPERTY LINK_DEPENDS "${xd_support}/module.exports")
  endif()
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/native_services.h"
    "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/direct_calls.h"
    "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/direct_calls_module.h"
    "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../scripts/module_support.py"
    "${GXRUNTIME_DIR}/include/core/cpu.h")
endfunction()
cmake_language(DEFER CALL xd_add_native_services)
