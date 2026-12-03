# Heliotis C4-owned Playground plugin runtime payload. The host copies
# PLAYGROUND_PLUGIN_RUNTIME_PAYLOAD_DIR into plugins/heliotis-c4/current/runtime.

function(heliotis_c4_prepare_playground_plugin_runtime target_name)
    if(NOT TARGET ${target_name})
        message(FATAL_ERROR
            "[HeliotisC4] ${target_name} must exist before its plugin runtime is prepared.")
    endif()
    if(APPLE)
        return()
    endif()
    if(NOT WIN32 AND NOT UNIX)
        return()
    endif()
    if(NOT HELIOTISC4_C4UTILITY_ROOT OR NOT IS_DIRECTORY "${HELIOTISC4_C4UTILITY_ROOT}")
        message(FATAL_ERROR
            "[HeliotisC4] HELIOTISC4_C4UTILITY_ROOT must point at a C4Utility installation.")
    endif()

    file(TO_CMAKE_PATH "${HELIOTISC4_C4UTILITY_ROOT}" heliotis_c4_runtime_source_root)
    set(payload_dir "${CMAKE_CURRENT_BINARY_DIR}/plugin-runtime")
    file(REMOVE_RECURSE "${payload_dir}")
    if(WIN32)
        file(MAKE_DIRECTORY "${payload_dir}/c4hdl/win64-x64/c/bin")
        file(MAKE_DIRECTORY "${payload_dir}/c4hdl/win64-x64/genicam/bin")
        file(MAKE_DIRECTORY "${payload_dir}/diaphus/win64-x64")

        set(heliotis_c4_hdl_dll
            "${heliotis_c4_runtime_source_root}/c4hdl/win64-x64/c/bin/C4HdlC.dll")
        if(NOT EXISTS "${heliotis_c4_hdl_dll}")
            message(FATAL_ERROR
                "[HeliotisC4] Required C4HdlC.dll is missing: ${heliotis_c4_hdl_dll}")
        endif()
        file(COPY "${heliotis_c4_hdl_dll}"
            DESTINATION "${payload_dir}/c4hdl/win64-x64/c/bin")

        foreach(genicam_dll
                GenApi_MD_VC141_v3_2.dll
                GCBase_MD_VC141_v3_2.dll
                MathParser_MD_VC141_v3_2.dll
                XmlParser_MD_VC141_v3_2.dll
                Log_MD_VC141_v3_2.dll
                log4cpp_MD_VC141_v3_2.dll
                NodeMapData_MD_VC141_v3_2.dll)
            set(genicam_dll_path
                "${heliotis_c4_runtime_source_root}/c4hdl/win64-x64/genicam/bin/${genicam_dll}")
            if(NOT EXISTS "${genicam_dll_path}")
                message(FATAL_ERROR
                    "[HeliotisC4] Required GenICam runtime is missing: ${genicam_dll_path}")
            endif()
            file(COPY "${genicam_dll_path}"
                DESTINATION "${payload_dir}/c4hdl/win64-x64/genicam/bin")
        endforeach()

        set(diaphus_cti
            "${heliotis_c4_runtime_source_root}/diaphus/win64-x64/diaphus.cti")
        if(NOT EXISTS "${diaphus_cti}")
            message(FATAL_ERROR
                "[HeliotisC4] Required Diaphus producer is missing: ${diaphus_cti}")
        endif()
        file(COPY "${diaphus_cti}" DESTINATION "${payload_dir}/diaphus/win64-x64")
    else()
        file(MAKE_DIRECTORY "${payload_dir}/c4hdl/linux64-x64/c/lib")
        file(MAKE_DIRECTORY "${payload_dir}/c4hdl/linux64-x64/genicam/bin")
        file(MAKE_DIRECTORY "${payload_dir}/diaphus/linux64-x64")

        set(heliotis_c4_hdl_lib_dir
            "${heliotis_c4_runtime_source_root}/c4hdl/linux64-x64/c/lib")
        file(GLOB heliotis_c4_hdl_libs "${heliotis_c4_hdl_lib_dir}/libC4HdlC.so*")
        if(NOT heliotis_c4_hdl_libs)
            message(FATAL_ERROR
                "[HeliotisC4] Required libC4HdlC.so is missing under: ${heliotis_c4_hdl_lib_dir}")
        endif()
        file(COPY ${heliotis_c4_hdl_libs}
            DESTINATION "${payload_dir}/c4hdl/linux64-x64/c/lib")

        foreach(genicam_so
                libGenApi_gcc48_v3_2.so
                libGCBase_gcc48_v3_2.so
                libMathParser_gcc48_v3_2.so
                libXmlParser_gcc48_v3_2.so
                libLog_gcc48_v3_2.so
                liblog4cpp_gcc48_v3_2.so
                libNodeMapData_gcc48_v3_2.so)
            set(genicam_so_path
                "${heliotis_c4_runtime_source_root}/c4hdl/linux64-x64/genicam/bin/${genicam_so}")
            if(NOT EXISTS "${genicam_so_path}")
                message(FATAL_ERROR
                    "[HeliotisC4] Required GenICam runtime is missing: ${genicam_so_path}")
            endif()
            file(COPY "${genicam_so_path}"
                DESTINATION "${payload_dir}/c4hdl/linux64-x64/genicam/bin")
        endforeach()

        set(diaphus_cti
            "${heliotis_c4_runtime_source_root}/diaphus/linux64-x64/diaphus.cti")
        if(NOT EXISTS "${diaphus_cti}")
            message(FATAL_ERROR
                "[HeliotisC4] Required Diaphus producer is missing: ${diaphus_cti}")
        endif()
        file(COPY "${diaphus_cti}" DESTINATION "${payload_dir}/diaphus/linux64-x64")

        # libC4HdlC has no RPATH. Point the staged copy at the sibling GenICam
        # directory so the packaged plugin loads without LD_LIBRARY_PATH.
        find_program(HELIOTISC4_PATCHELF patchelf REQUIRED)
        file(GLOB heliotis_c4_staged_hdl "${payload_dir}/c4hdl/linux64-x64/c/lib/libC4HdlC.so*")
        foreach(staged_hdl IN LISTS heliotis_c4_staged_hdl)
            if(IS_SYMLINK "${staged_hdl}")
                continue()
            endif()
            execute_process(
                COMMAND "${HELIOTISC4_PATCHELF}" --set-rpath "$ORIGIN/../../genicam/bin" "${staged_hdl}"
                RESULT_VARIABLE heliotis_c4_patchelf_result
                ERROR_VARIABLE heliotis_c4_patchelf_error
            )
            if(NOT heliotis_c4_patchelf_result EQUAL 0)
                message(FATAL_ERROR
                    "[HeliotisC4] patchelf failed for ${staged_hdl}: ${heliotis_c4_patchelf_error}")
            endif()
        endforeach()
    endif()

    set_target_properties(${target_name} PROPERTIES
        PLAYGROUND_PLUGIN_RUNTIME_PAYLOAD_DIR "${payload_dir}"
        PLAYGROUND_PLUGIN_RUNTIME_DEPENDENCY_DEST "runtime"
        PLAYGROUND_PLUGIN_RUNTIME_SEARCH_PATHS "${heliotis_c4_runtime_source_root}"
    )
endfunction()
