add_library(heliotis_c4_core STATIC
    HeliotisC4.cpp
    Internal/HeliotisAcquisitionPolicy.cpp
    Internal/HeliotisAcquisitionPolicy.h
    Internal/HeliotisPanelAccess.h
    Internal/HeliotisPartFit.h
    Internal/HeliotisConnectionWatch.h
    HeliotisFrameAnomalies.h
    Internal/C4UtilitySdkRuntime.cpp
    Internal/C4UtilitySdkRuntime.h
)
add_library(HeliotisC4::Core ALIAS heliotis_c4_core)

target_compile_features(heliotis_c4_core PUBLIC cxx_std_17)
target_include_directories(heliotis_c4_core
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

if(WIN32)
    set(_heliotisc4_default_sdk_root "C:/Program Files/C4Utility")
elseif(UNIX AND NOT APPLE)
    set(_heliotisc4_default_sdk_root "/opt/Heliotis/C4Utility")
else()
    set(_heliotisc4_default_sdk_root "")
endif()
set(HELIOTISC4_C4UTILITY_ROOT "${_heliotisc4_default_sdk_root}" CACHE PATH
    "C4Utility installation root used by the SDK-enabled implementation")
unset(_heliotisc4_default_sdk_root)
option(HELIOTISC4_ENABLE_SDK "Resolve C4HdlC for implementation work" OFF)
option(HELIOTISC4_BUILD_PLAYGROUND_PLUGIN
    "Build the HeliotisC4 Playground device plugin MODULE." OFF)
option(HELIOTISC4_BUILD_TESTS "Build the standalone HeliotisC4 module tests" OFF)

if(HELIOTISC4_BUILD_PLAYGROUND_PLUGIN)
    set(HELIOTISC4_ENABLE_SDK ON)
    # The MODULE plugin links this static core; PIC must be set after the
    # target is created because CMAKE_POSITION_INDEPENDENT_CODE below is too late.
    set_target_properties(heliotis_c4_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()
if(PROJECT_NAME STREQUAL "HeliotisC4" AND PROJECT_IS_TOP_LEVEL AND
   HELIOTISC4_BUILD_PLAYGROUND_PLUGIN)
    find_package(PlaygroundPluginSDK CONFIG REQUIRED)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
endif()

# The module does not distribute the proprietary SDK. Enable SDK discovery only
# when the consumer provides a compatible C4Utility installation.
if(HELIOTISC4_ENABLE_SDK)
    if(WIN32)
        set(_heliotisc4_c4hdlc_package "${HELIOTISC4_C4UTILITY_ROOT}/c4hdl/win64-x64/c")
    elseif(UNIX AND NOT APPLE)
        set(_heliotisc4_c4hdlc_package "${HELIOTISC4_C4UTILITY_ROOT}/c4hdl/linux64-x64/c")
    else()
        message(FATAL_ERROR
            "[HeliotisC4] C4Utility SDK discovery is currently supported only on Windows and Linux.")
    endif()

    find_package(C4HdlC CONFIG REQUIRED
        PATHS "${_heliotisc4_c4hdlc_package}"
        NO_DEFAULT_PATH
    )
    unset(_heliotisc4_c4hdlc_package)
    set_property(TARGET C4Hdl::C4HdlC PROPERTY IMPORTED_GLOBAL TRUE)
    if(UNIX AND NOT APPLE)
        # libC4HdlC has no RPATH; the linker still has to resolve its GenICam NEEDED entries.
        set(_heliotisc4_genicam_bin "${HELIOTISC4_C4UTILITY_ROOT}/c4hdl/linux64-x64/genicam/bin")
        target_link_options(C4Hdl::C4HdlC INTERFACE
            "LINKER:-rpath-link,${_heliotisc4_genicam_bin}")
        unset(_heliotisc4_genicam_bin)
    endif()
    target_sources(heliotis_c4_core PRIVATE
        HeliotisC4System.cpp
        HeliotisC4System.h
    )
    target_compile_definitions(heliotis_c4_core PUBLIC HELIOTISC4_HAS_SDK)
    target_link_libraries(heliotis_c4_core PUBLIC C4Hdl::C4HdlC)
endif()

if(HELIOTISC4_BUILD_PLAYGROUND_PLUGIN)
    if(NOT HELIOTISC4_ENABLE_SDK)
        message(FATAL_ERROR
            "[HeliotisC4] HELIOTISC4_BUILD_PLAYGROUND_PLUGIN=ON requires "
            "HELIOTISC4_ENABLE_SDK.")
    endif()
    if(NOT HELIOTISC4_C4UTILITY_ROOT OR NOT IS_DIRECTORY "${HELIOTISC4_C4UTILITY_ROOT}")
        message(FATAL_ERROR
            "[Heliotis C4] HELIOTISC4_C4UTILITY_ROOT must point at a C4Utility installation.")
    endif()

    # Stage the curated vendor runtime below the package runtime directory,
    # preserving the C4Utility root layout the plugin selects at load time.
    file(TO_CMAKE_PATH "${HELIOTISC4_C4UTILITY_ROOT}" heliotis_c4_runtime_source_root)
    set(heliotis_c4_runtime_payload "${CMAKE_CURRENT_BINARY_DIR}/heliotis-runtime-payload")
    file(REMOVE_RECURSE "${heliotis_c4_runtime_payload}")
    if(WIN32)
        file(MAKE_DIRECTORY "${heliotis_c4_runtime_payload}/c4hdl/win64-x64/c/bin")
        file(MAKE_DIRECTORY "${heliotis_c4_runtime_payload}/c4hdl/win64-x64/genicam/bin")
        file(MAKE_DIRECTORY "${heliotis_c4_runtime_payload}/diaphus/win64-x64")

        set(heliotis_c4_hdl_dll
            "${heliotis_c4_runtime_source_root}/c4hdl/win64-x64/c/bin/C4HdlC.dll")
        if(NOT EXISTS "${heliotis_c4_hdl_dll}")
            message(FATAL_ERROR
                "[HeliotisC4] Required C4HdlC.dll is missing: ${heliotis_c4_hdl_dll}")
        endif()
        file(COPY "${heliotis_c4_hdl_dll}"
            DESTINATION "${heliotis_c4_runtime_payload}/c4hdl/win64-x64/c/bin")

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
                DESTINATION "${heliotis_c4_runtime_payload}/c4hdl/win64-x64/genicam/bin")
        endforeach()

        set(diaphus_cti
            "${heliotis_c4_runtime_source_root}/diaphus/win64-x64/diaphus.cti")
        if(NOT EXISTS "${diaphus_cti}")
            message(FATAL_ERROR
                "[HeliotisC4] Required Diaphus producer is missing: ${diaphus_cti}")
        endif()
        file(COPY "${diaphus_cti}" DESTINATION "${heliotis_c4_runtime_payload}/diaphus/win64-x64")
    else()
        file(MAKE_DIRECTORY "${heliotis_c4_runtime_payload}/c4hdl/linux64-x64/c/lib")
        file(MAKE_DIRECTORY "${heliotis_c4_runtime_payload}/c4hdl/linux64-x64/genicam/bin")
        file(MAKE_DIRECTORY "${heliotis_c4_runtime_payload}/diaphus/linux64-x64")

        set(heliotis_c4_hdl_lib_dir
            "${heliotis_c4_runtime_source_root}/c4hdl/linux64-x64/c/lib")
        file(GLOB heliotis_c4_hdl_libs "${heliotis_c4_hdl_lib_dir}/libC4HdlC.so*")
        if(NOT heliotis_c4_hdl_libs)
            message(FATAL_ERROR
                "[HeliotisC4] Required libC4HdlC.so is missing under: ${heliotis_c4_hdl_lib_dir}")
        endif()
        file(COPY ${heliotis_c4_hdl_libs}
            DESTINATION "${heliotis_c4_runtime_payload}/c4hdl/linux64-x64/c/lib")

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
                DESTINATION "${heliotis_c4_runtime_payload}/c4hdl/linux64-x64/genicam/bin")
        endforeach()

        set(diaphus_cti
            "${heliotis_c4_runtime_source_root}/diaphus/linux64-x64/diaphus.cti")
        if(NOT EXISTS "${diaphus_cti}")
            message(FATAL_ERROR
                "[HeliotisC4] Required Diaphus producer is missing: ${diaphus_cti}")
        endif()
        file(COPY "${diaphus_cti}" DESTINATION "${heliotis_c4_runtime_payload}/diaphus/linux64-x64")

        # libC4HdlC has no RPATH. Point the staged copy at the sibling GenICam
        # directory so the packaged plugin loads without LD_LIBRARY_PATH.
        find_program(HELIOTISC4_PATCHELF patchelf REQUIRED)
        file(GLOB heliotis_c4_staged_hdl "${heliotis_c4_runtime_payload}/c4hdl/linux64-x64/c/lib/libC4HdlC.so*")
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

    file(TO_CMAKE_PATH "${HELIOTISC4_C4UTILITY_ROOT}" heliotis_c4_plugin_sdk_root)
    playground_add_device_plugin(HeliotisC4Plugin
        ID heliotis-c4
        NAME "Heliotis C4"
        SUBTITLE "C4Utility"
        VERSION 0.4.0
        DESCRIPTION "Configure heliInspect H8 devices and acquire multipart measurement data through C4Utility."
        ENVIRONMENT PLAYGROUND_HELIOTISC4_RUNTIME_ROOT=runtime
        SOURCES
            HeliotisC4DevicePlugin.cpp
            HeliotisFrameConversion.cpp
        LIBRARIES HeliotisC4::Core
        RUNTIME_FILES
            "${heliotis_c4_runtime_payload}/c4hdl"
            "${heliotis_c4_runtime_payload}/diaphus"
        ICON "${CMAKE_CURRENT_SOURCE_DIR}/icon.png"
        IMAGES
            "${CMAKE_CURRENT_SOURCE_DIR}/images/light-48.png"
            "${CMAKE_CURRENT_SOURCE_DIR}/images/stage-init-48.png"
            "${CMAKE_CURRENT_SOURCE_DIR}/images/thermometer-48.png"
        SUPPORTS_3D)
    target_compile_definitions(HeliotisC4Plugin PRIVATE
        HELIOTISC4_SDK_ROOT="${heliotis_c4_plugin_sdk_root}"
    )
    if(MSVC OR CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
        # The plugin selects and loads the exact C4HdlC.dll itself before the
        # first imported SDK function can resolve a different runtime.
        target_link_libraries(HeliotisC4Plugin PRIVATE delayimp)
        target_link_options(HeliotisC4Plugin PRIVATE "/DELAYLOAD:C4HdlC.dll")
    endif()
    if(UNIX AND NOT APPLE)
        # libC4HdlC and GenICam stay under the vendor-relative runtime layout.
        set_target_properties(HeliotisC4Plugin PROPERTIES BUILD_WITH_INSTALL_RPATH ON
            INSTALL_RPATH "$ORIGIN;$ORIGIN/runtime;$ORIGIN/runtime/c4hdl/linux64-x64/c/lib;$ORIGIN/runtime/c4hdl/linux64-x64/genicam/bin")
    endif()
    message(STATUS "[HeliotisC4] HeliotisC4Plugin enabled.")
endif()

if(HELIOTISC4_BUILD_TESTS)
    add_executable(heliotis_c4_sdk_layout_test
        Tests/C4UtilitySdkRuntimeTest.cpp
    )
    target_link_libraries(heliotis_c4_sdk_layout_test PRIVATE HeliotisC4::Core)
    add_test(
        NAME heliotis_c4_sdk_layout
        COMMAND heliotis_c4_sdk_layout_test "${HELIOTISC4_C4UTILITY_ROOT}"
    )

    if(HELIOTISC4_ENABLE_SDK)
        add_executable(heliotis_c4_runtime_open_test
            Tests/C4UtilityRuntimeOpenTest.cpp
        )
        target_link_libraries(heliotis_c4_runtime_open_test PRIVATE HeliotisC4::Core)
        if(WIN32)
            set(_heliotisc4_runtime_open_env
                "PATH=${HELIOTISC4_C4UTILITY_ROOT}/c4hdl/win64-x64/c/bin;${HELIOTISC4_C4UTILITY_ROOT}/c4hdl/win64-x64/genicam/bin;$ENV{PATH}")
        else()
            set(_heliotisc4_runtime_open_env
                "LD_LIBRARY_PATH=${HELIOTISC4_C4UTILITY_ROOT}/c4hdl/linux64-x64/c/lib:${HELIOTISC4_C4UTILITY_ROOT}/c4hdl/linux64-x64/genicam/bin:$ENV{LD_LIBRARY_PATH}")
        endif()
        add_test(
            NAME heliotis_c4_runtime_open
            COMMAND ${CMAKE_COMMAND} -E env
                "${_heliotisc4_runtime_open_env}"
                $<TARGET_FILE:heliotis_c4_runtime_open_test>
                "${HELIOTISC4_C4UTILITY_ROOT}"
        )
        unset(_heliotisc4_runtime_open_env)

        # Regression test for end-of-acquisition errors against a fake C4HdlC:
        # the core sources are compiled into the test and SWIG (the vendor
        # header's own switch) turns its declarations into plain symbols.
        if(WIN32)
            set(_heliotisc4_fake_include "${HELIOTISC4_C4UTILITY_ROOT}/c4hdl/win64-x64/c/include")
        else()
            set(_heliotisc4_fake_include "${HELIOTISC4_C4UTILITY_ROOT}/c4hdl/linux64-x64/c/include")
        endif()
        find_package(Threads REQUIRED)
        add_executable(heliotis_c4_acquisition_end_error_test
            Tests/AcquisitionEndErrorTest.cpp
            HeliotisC4.cpp
            HeliotisC4System.cpp
            Internal/HeliotisAcquisitionPolicy.cpp
            Internal/C4UtilitySdkRuntime.cpp
        )
        target_include_directories(heliotis_c4_acquisition_end_error_test PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}"
            "${_heliotisc4_fake_include}"
        )
        target_compile_features(heliotis_c4_acquisition_end_error_test PRIVATE cxx_std_17)
        target_compile_definitions(heliotis_c4_acquisition_end_error_test PRIVATE
            SWIG
            HELIOTISC4_HAS_SDK
        )
        target_link_libraries(heliotis_c4_acquisition_end_error_test PRIVATE Threads::Threads)
        add_test(NAME heliotis_c4_acquisition_end_error COMMAND heliotis_c4_acquisition_end_error_test)
        unset(_heliotisc4_fake_include)
    endif()

    add_executable(heliotis_c4_frame_contract_test
        Tests/FrameContractTest.cpp
    )
    target_link_libraries(heliotis_c4_frame_contract_test PRIVATE HeliotisC4::Core)
    add_test(
        NAME heliotis_c4_frame_contract
        COMMAND heliotis_c4_frame_contract_test
    )

    add_executable(heliotis_c4_part_fit_test
        Tests/PartFitTest.cpp
    )
    target_link_libraries(heliotis_c4_part_fit_test PRIVATE HeliotisC4::Core)
    add_test(
        NAME heliotis_c4_part_fit
        COMMAND heliotis_c4_part_fit_test
    )

    add_executable(heliotis_c4_acquisition_policy_test
        Tests/HeliotisAcquisitionPolicyTest.cpp
    )
    target_link_libraries(heliotis_c4_acquisition_policy_test PRIVATE HeliotisC4::Core)
    add_test(
        NAME heliotis_c4_acquisition_policy
        COMMAND heliotis_c4_acquisition_policy_test
    )

    add_executable(heliotis_c4_connection_watch_test
        Tests/ConnectionWatchTest.cpp
    )
    target_link_libraries(heliotis_c4_connection_watch_test PRIVATE HeliotisC4::Core)
    add_test(
        NAME heliotis_c4_connection_watch
        COMMAND heliotis_c4_connection_watch_test
    )

    add_executable(heliotis_c4_panel_access_test
        Tests/HeliotisPanelAccessTest.cpp
    )
    target_link_libraries(heliotis_c4_panel_access_test PRIVATE HeliotisC4::Core)
    add_test(
        NAME heliotis_c4_panel_access
        COMMAND heliotis_c4_panel_access_test
    )

    add_executable(heliotis_c4_feature_float_test
        Tests/FeatureFloatTest.cpp
    )
    target_link_libraries(heliotis_c4_feature_float_test PRIVATE HeliotisC4::Core)
    add_test(
        NAME heliotis_c4_feature_float
        COMMAND heliotis_c4_feature_float_test
    )

    if(HELIOTISC4_BUILD_PLAYGROUND_PLUGIN AND TARGET Playground::DevicePluginSDK)
        add_executable(heliotis_c4_frame_conversion_test
            Tests/FrameConversionTest.cpp
            HeliotisFrameConversion.cpp)
        target_link_libraries(heliotis_c4_frame_conversion_test
            PRIVATE HeliotisC4::Core Playground::DevicePluginSDK)
        add_test(NAME heliotis_c4_frame_conversion COMMAND heliotis_c4_frame_conversion_test)
    endif()

endif()

# Keep contract assertions active in Release validation.
foreach(module_test IN ITEMS heliotis_c4_sdk_layout_test heliotis_c4_runtime_open_test heliotis_c4_acquisition_end_error_test heliotis_c4_frame_contract_test heliotis_c4_part_fit_test heliotis_c4_acquisition_policy_test heliotis_c4_panel_access_test heliotis_c4_feature_float_test heliotis_c4_connection_watch_test heliotis_c4_frame_conversion_test)
    if(TARGET ${module_test})
        target_compile_options(${module_test} PRIVATE
            $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG>
            $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-UNDEBUG>)
    endif()
endforeach()
