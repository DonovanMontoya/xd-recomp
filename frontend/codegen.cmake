# Build patched emitter/pipeline copies; retain the pinned translator source unchanged.
# Replace one exact pinned-source fragment, failing if the pin has changed.
# A function, unlike a macro, does not re-parse escapes in the fragments.
function(xd_codegen_patch xd_variable xd_needle xd_replacement xd_label)
  set(xd_text "${${xd_variable}}")
  string(FIND "${xd_text}" "${xd_needle}" xd_first)
  string(FIND "${xd_text}" "${xd_needle}" xd_last REVERSE)
  if(xd_first EQUAL -1 OR NOT xd_first EQUAL xd_last)
    message(FATAL_ERROR "XD ${xd_label} integration does not match pinned translator")
  endif()
  string(REPLACE "${xd_needle}" "${xd_replacement}" xd_text "${xd_text}")
  set(${xd_variable} "${xd_text}" PARENT_SCOPE)
endfunction()

function(xd_optimize_codegen)
  get_target_property(xd_sources dr_backend SOURCES)
  if(NOT "src/backend/emitter.c" IN_LIST xd_sources)
    message(FATAL_ERROR "XD integer code generation does not match pinned translator")
  endif()
  file(READ "${CMAKE_CURRENT_SOURCE_DIR}/src/backend/emitter.c" xd_emitter)
  set(xd_needle [=[        fprintf(out, "        u32 n = 0;\n");
        fprintf(out, "        while (n < 32 && ((v & (0x80000000u >> n)) == 0)) n++;\n");]=])
  set(xd_replacement [=[        fprintf(out, "#if defined(__GNUC__) || defined(__clang__)\n");
        fprintf(out, "        u32 n = v ? (u32)__builtin_clz(v) : 32u;\n");
        fprintf(out, "#else\n");
        fprintf(out, "        u32 n = 0;\n");
        fprintf(out, "        while (n < 32 && ((v & (0x80000000u >> n)) == 0)) n++;\n");
        fprintf(out, "#endif\n");]=])
  string(FIND "${xd_emitter}" "${xd_needle}" xd_offset)
  if(xd_offset EQUAL -1)
    message(FATAL_ERROR "XD count-leading-zeros integration does not match pinned emitter")
  endif()
  string(REPLACE "${xd_needle}" "${xd_replacement}" xd_emitter "${xd_emitter}")

  # Direct cross-chunk calls: the pinned emitter can already call a known chunk
  # instead of returning to the dispatcher. XD gates every such call and its
  # resume on runtime-maintained chunk state (see frontend/direct_calls.h).
  xd_codegen_patch(xd_emitter [=[static u32 chunk_start_for(u32 addr) {]=] [=[static u32 chunk_index_for(u32 addr) {
    u32 lo = 0, hi = g_chunk_count;
    while (lo < hi) {
        u32 mid = lo + (hi - lo) / 2u;
        if (g_chunk_starts[mid] <= addr)
            lo = mid + 1u;
        else
            hi = mid;
    }
    return lo - 1u;
}

static u32 chunk_start_for(u32 addr) {]=] "direct-call index")
  xd_codegen_patch(xd_emitter [=[    fprintf(out, "            ctx->pc = 0x%08Xu;\n", inst->branch_target);
    fprintf(out, "            if (dolrecomp_call_enter()) {\n");
    fprintf(out, "                void func_%08X(CPUState* ctx);\n", target_chunk);
    fprintf(out, "                func_%08X(ctx);\n", target_chunk);
    fprintf(out, "                dolrecomp_call_leave();\n");
    fprintf(out, "                if (ctx->pc == 0x%08Xu) goto label_%08X;\n",
            continuation, continuation);
    fprintf(out, "            }\n");]=] [=[    fprintf(out, "            ctx->pc = 0x%08Xu;\n", inst->branch_target);
    fprintf(out, "#if !defined(DOLRECOMP_ENABLE_REPLACEMENTS)\n");
    fprintf(out, "            if (xd_direct_ok(ctx, %uu) && dolrecomp_call_enter()) {\n",
            chunk_index_for(inst->branch_target));
    fprintf(out, "                void func_%08X(CPUState* ctx);\n", target_chunk);
    fprintf(out, "                func_%08X(ctx);\n", target_chunk);
    fprintf(out, "                dolrecomp_call_leave();\n");
    fprintf(out, "                if (ctx->pc == 0x%08Xu && xd_direct_ok(ctx, %uu)) goto label_%08X;\n",
            continuation, chunk_index_for(continuation), continuation);
    fprintf(out, "            }\n");
    fprintf(out, "#endif\n");]=] "direct-call site")
  xd_codegen_patch(xd_emitter [=[        "static inline void dolrecomp_call_leave(void) {\n"
        "    if (dolrecomp_call_depth)\n"
        "        dolrecomp_call_depth--;\n"
        "}\n"]=] [=[        "static inline void dolrecomp_call_leave(void) {\n"
        "    if (dolrecomp_call_depth)\n"
        "        dolrecomp_call_depth--;\n"
        "}\n"
        "\n"
        "/* XD direct calls: the runtime opens a chunk's gate only while dispatch\n"
        "   there would be native and unintercepted. Pending synchronous\n"
        "   exceptions, the loop budget and the scheduler slice return control to\n"
        "   the dispatcher exactly as an ordinary dispatch boundary would. */\n"
        "extern unsigned char xd_direct_gate[];\n"
        "extern const u32* xd_direct_exceptions;\n"
        "extern u32 xd_direct_sync_mask;\n"
        "static inline int xd_direct_ok(const CPUState* ctx, u32 chunk) {\n"
        "    return xd_direct_gate[chunk] &&\n"
        "           (*xd_direct_exceptions & xd_direct_sync_mask) == 0u &&\n"
        "           ctx->downcount > -(s64)DOLRECOMP_C_LOOP_CYCLE_BUDGET &&\n"
        "           ctx->downcount + ctx->cycle_budget > 0;\n"
        "}\n"]=] "direct-call header")
  set(xd_copy "${CMAKE_CURRENT_BINARY_DIR}/xd-generated/emitter.c")
  file(CONFIGURE OUTPUT "${xd_copy}" CONTENT "${xd_emitter}" @ONLY)
  list(REMOVE_ITEM xd_sources src/backend/emitter.c)
  set_property(TARGET dr_backend PROPERTY SOURCES "${xd_sources};${xd_copy}")
  target_include_directories(dr_backend PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/backend")

  # Register chunk entries before each section's emission and record the final
  # chunk order for the module glue's consistency check.
  get_target_property(xd_app_sources dr_app SOURCES)
  if(NOT "src/app/pipeline.c" IN_LIST xd_app_sources)
    message(FATAL_ERROR "XD direct-call integration does not match pinned translator")
  endif()
  file(READ "${CMAKE_CURRENT_SOURCE_DIR}/src/app/pipeline.c" xd_pipeline)
  set(xd_jobs_needle "        u32 active_jobs = effective_chunk_jobs(section_job_count, jobs);")
  set(xd_jobs_replacement [=[        if (xd_direct_calls_enabled()) {
            // funcs only grows, so earlier chunk indices remain stable.
            static u32* xd_chunk_starts;
            free(xd_chunk_starts);
            xd_chunk_starts = (u32*)malloc((size_t)funcs.count * sizeof(u32));
            for (u32 i = 0; xd_chunk_starts && i < funcs.count; ++i)
                xd_chunk_starts[i] = funcs.ranges[i].start;
            emit_set_chunk_table(xd_chunk_starts, xd_chunk_starts ? funcs.count : 0u);
        }
]=])
  xd_codegen_patch(xd_pipeline "${xd_jobs_needle}" "${xd_jobs_replacement}${xd_jobs_needle}" "direct-call table")
  set(xd_report_needle [=[    {
        char smc_report_path[1100];]=])
  set(xd_report_replacement [=[    emit_set_chunk_table(NULL, 0u);
    if (!xd_write_direct_chunks(stem, &funcs)) {
        smc_analysis_free(&smc);
        function_list_free(&funcs);
        fclose(header);
        fclose(manifest);
        return 0;
    }

]=])
  xd_codegen_patch(xd_pipeline "${xd_report_needle}" "${xd_report_replacement}${xd_report_needle}" "direct-call chunk order")
  set(xd_helpers [=[// XD_DIRECT_CALLS=0 restores the return-to-dispatcher form for comparisons.
static int xd_direct_calls_enabled(void) {
    const char* configured = getenv("XD_DIRECT_CALLS");
    return !configured || strcmp(configured, "0") != 0;
}

static int xd_write_direct_chunks(const char* stem, const FunctionList* funcs) {
    char path[1100];
    if (snprintf(path, sizeof(path), "%s_direct_chunks.inc", stem) >= (int)sizeof(path)) {
        fprintf(stderr, "error: output path is too long\n");
        return 0;
    }
    FILE* out = fopen(path, "w");
    if (!out) {
        fprintf(stderr, "error: can't open output '%s'\n", path);
        return 0;
    }
    fprintf(out, "// DolRecomp chunk order for XD direct calls\n");
    fprintf(out, "static const u32 xd_translated_chunks[] = {\n");
    for (u32 i = 0; i < funcs->count; ++i)
        fprintf(out, "    0x%08Xu,\n", funcs->ranges[i].start);
    fprintf(out, "};\n");
    return fclose(out) == 0;
}

]=])
  set(xd_split_needle "int emit_code_sections_split(")
  xd_codegen_patch(xd_pipeline "${xd_split_needle}" "${xd_helpers}${xd_split_needle}" "direct-call helpers")
  set(xd_pipeline_copy "${CMAKE_CURRENT_BINARY_DIR}/xd-generated/pipeline.c")
  file(CONFIGURE OUTPUT "${xd_pipeline_copy}" CONTENT "${xd_pipeline}" @ONLY)
  list(REMOVE_ITEM xd_app_sources src/app/pipeline.c)
  set_property(TARGET dr_app PROPERTY SOURCES "${xd_app_sources};${xd_pipeline_copy}")
  target_include_directories(dr_app PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  if(TARGET dr_llvm)
    # Mach-O section names require a segment/section pair. Keep the existing
    # per-function cold sections on other object formats.
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/src/backend/llvm/fp_fixups.cpp" xd_fixups)
    set(xd_section_needle [=[  function->setSection(".text.unlikely." + function->getName().str());]=])
    string(FIND "${xd_fixups}" "${xd_section_needle}" xd_section_offset)
    if(xd_section_offset EQUAL -1)
      message(FATAL_ERROR "XD native section integration does not match pinned translator")
    endif()
    string(REPLACE "${xd_section_needle}" [=[  if (llvm::Triple(function->getParent()->getTargetTriple()).isOSBinFormatMachO())
    function->setSection("__TEXT,__text");
  else
    function->setSection(".text.unlikely." + function->getName().str());]=]
      xd_fixups "${xd_fixups}")
    string(PREPEND xd_fixups "#include <llvm/TargetParser/Triple.h>\n")
    set(xd_fixups_copy "${CMAKE_CURRENT_BINARY_DIR}/xd-generated/fp_fixups.cpp")
    file(CONFIGURE OUTPUT "${xd_fixups_copy}" CONTENT "${xd_fixups}" @ONLY)
    get_target_property(xd_llvm_sources dr_llvm SOURCES)
    list(REMOVE_ITEM xd_llvm_sources src/backend/llvm/fp_fixups.cpp)
    set_property(TARGET dr_llvm PROPERTY SOURCES "${xd_llvm_sources};${xd_fixups_copy}")
  endif()
  if(BUILD_TESTING)
    set(xd_tests "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../tests")
    add_executable(xd-clz-emit "${xd_tests}/clz_emit.c")
    target_link_libraries(xd-clz-emit PRIVATE dr_backend)
    set(xd_clz_output "${CMAKE_CURRENT_BINARY_DIR}/xd-generated/clz.c")
    add_custom_command(OUTPUT "${xd_clz_output}"
      COMMAND xd-clz-emit "${xd_clz_output}" DEPENDS xd-clz-emit VERBATIM)
    add_executable(xd-clz-check "${xd_tests}/clz_execute.c" "${xd_clz_output}")
    target_include_directories(xd-clz-check PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    # Assertions are the test contract, including in a Release tool build.
    if(MSVC)
      target_compile_options(xd-clz-check PRIVATE /UNDEBUG)
    else()
      target_compile_options(xd-clz-check PRIVATE -UNDEBUG)
    endif()
    add_test(NAME xd_clz_execute COMMAND xd-clz-check)
    add_executable(xd-direct-calls-emit "${xd_tests}/direct_calls_emit.c")
    target_link_libraries(xd-direct-calls-emit PRIVATE dr_backend)
    set(xd_direct_output "${CMAKE_CURRENT_BINARY_DIR}/xd-generated/direct_calls.c")
    add_custom_command(OUTPUT "${xd_direct_output}"
      COMMAND xd-direct-calls-emit "${xd_direct_output}" DEPENDS xd-direct-calls-emit VERBATIM)
    add_executable(xd-direct-calls-check "${xd_tests}/direct_calls_execute.c" "${xd_direct_output}")
    target_include_directories(xd-direct-calls-check PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(xd-direct-calls-check PRIVATE dr_cpu)
    if(MSVC)
      target_compile_options(xd-direct-calls-check PRIVATE /UNDEBUG)
    else()
      target_compile_options(xd-direct-calls-check PRIVATE -UNDEBUG)
    endif()
    add_test(NAME xd_direct_calls COMMAND xd-direct-calls-check)
    add_executable(xd-native-services-check "${xd_tests}/native_services_test.c")
    target_include_directories(xd-native-services-check PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}")
    target_link_libraries(xd-native-services-check PRIVATE dr_cpu)
    if(MSVC)
      target_compile_options(xd-native-services-check PRIVATE /UNDEBUG)
    else()
      target_compile_options(xd-native-services-check PRIVATE -UNDEBUG)
    endif()
    add_test(NAME xd_native_services COMMAND xd-native-services-check)
  endif()
endfunction()
cmake_language(DEFER CALL xd_optimize_codegen)
