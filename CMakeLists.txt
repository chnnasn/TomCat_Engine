cmake_minimum_required(VERSION 3.22)

if(NOT DEFINED CMAKE_POLICY_VERSION_MINIMUM)
    set(CMAKE_POLICY_VERSION_MINIMUM 3.5 CACHE STRING "Minimum policy version for vendored submodules")
endif()

if(WIN32 AND NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_CONFIGURATION_TYPES "Debug;Release;Dist" CACHE STRING "Build configurations" FORCE)
endif()

project(TomCat LANGUAGES C CXX)

if(EMSCRIPTEN OR ANDROID)
    message(FATAL_ERROR "Use Web/CMakeLists.txt for Emscripten Web builds. This entry point targets desktop Windows and Linux.")
endif()
if(NOT (CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_SYSTEM_NAME STREQUAL "Windows"))
    message(FATAL_ERROR "This entry point targets desktop Windows and Linux.")
endif()
if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64)$")
    message(FATAL_ERROR "Desktop TomCat builds target x86_64.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(UNIX)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
endif()

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build configuration" FORCE)
endif()

if(MSVC)
    if(CMAKE_CONFIGURATION_TYPES)
        list(FIND CMAKE_CONFIGURATION_TYPES "Dist" _tc_has_dist)
        if(_tc_has_dist EQUAL -1)
            set(CMAKE_CONFIGURATION_TYPES "Debug;Release;Dist" CACHE STRING "Build configurations" FORCE)
        endif()
    endif()
    set(CMAKE_C_FLAGS_DIST "${CMAKE_C_FLAGS_RELEASE}" CACHE STRING "Flags used by the C compiler during Dist builds." FORCE)
    set(CMAKE_CXX_FLAGS_DIST "${CMAKE_CXX_FLAGS_RELEASE}" CACHE STRING "Flags used by the CXX compiler during Dist builds." FORCE)
    set(CMAKE_EXE_LINKER_FLAGS_DIST "${CMAKE_EXE_LINKER_FLAGS_RELEASE}" CACHE STRING "Flags used by the linker during Dist builds." FORCE)
    set(CMAKE_SHARED_LINKER_FLAGS_DIST "${CMAKE_SHARED_LINKER_FLAGS_RELEASE}" CACHE STRING "Flags used by the linker during Dist builds." FORCE)
    set(CMAKE_STATIC_LINKER_FLAGS_DIST "${CMAKE_STATIC_LINKER_FLAGS_RELEASE}" CACHE STRING "Flags used by the linker during Dist builds." FORCE)
    set(CMAKE_MODULE_LINKER_FLAGS_DIST "${CMAKE_MODULE_LINKER_FLAGS_RELEASE}" CACHE STRING "Flags used by the linker during Dist builds." FORCE)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
    add_compile_options(/MP)
endif()

set(TC_SRC "${CMAKE_CURRENT_SOURCE_DIR}/TomCat/src")
set(TC_VENDOR "${CMAKE_CURRENT_SOURCE_DIR}/TomCat/vendor")
foreach(dependency GLFW glm spdlog Box2D ImGuizmo Assimp)
    if(NOT EXISTS "${TC_VENDOR}/${dependency}/.git")
        message(FATAL_ERROR "Initialize TomCat/vendor/${dependency} with git submodule update --init --recursive TomCat/vendor/${dependency}")
    endif()
endforeach()

find_program(DOTNET_EXECUTABLE dotnet REQUIRED)

if(UNIX)
    find_package(Threads REQUIRED)
    find_package(OpenGL REQUIRED)
    find_package(OpenAL REQUIRED)
    find_package(Vulkan REQUIRED)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(SHADERC REQUIRED IMPORTED_TARGET shaderc_combined)
    find_package(glslang CONFIG REQUIRED)
    find_package(SPIRV-Tools CONFIG REQUIRED)
    find_package(SPIRV-Tools-opt CONFIG REQUIRED)
    # Ubuntu 24.04's SPIRV-Cross predates plain-uniform reflection used by cooked shaders.
    include(FetchContent)
    foreach(feature CLI TESTS HLSL MSL CPP REFLECT C_API UTIL)
        set(SPIRV_CROSS_ENABLE_${feature} OFF CACHE BOOL "" FORCE)
    endforeach()
    set(SPIRV_CROSS_STATIC ON CACHE BOOL "" FORCE)
    set(SPIRV_CROSS_CLI OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(spirv_cross
        URL https://github.com/KhronosGroup/SPIRV-Cross/archive/d8e3e2b141b8c8a167b2e3984736a6baacff316c.tar.gz
        URL_HASH SHA256=18e4abb4ae97451c3d90bb23eb1c22859c8ef08bd5d8d3ec09e035846bbf6556
        SOURCE_DIR "${CMAKE_BINARY_DIR}/dependencies/spirv_cross")
    FetchContent_MakeAvailable(spirv_cross)
elseif(WIN32)
    set(TC_VULKAN_SDK_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/vendor/VulkanSDK")
    set(TC_VULKAN_SDK_INCLUDE "${TC_VULKAN_SDK_ROOT}/Include")
    set(TC_VULKAN_SDK_LIB "${TC_VULKAN_SDK_ROOT}/Lib")
    set(TC_VULKAN_SDK_BIN "${TC_VULKAN_SDK_ROOT}/Bin")
    if(NOT EXISTS "${TC_VULKAN_SDK_LIB}/vulkan-1.lib")
        message(FATAL_ERROR "Vendored Windows Vulkan SDK is missing under ${TC_VULKAN_SDK_ROOT}")
    endif()
endif()

# Use the pinned GLFW fork (including the Editor's window styling extensions).
set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
if(UNIX)
    set(GLFW_BUILD_WAYLAND OFF CACHE BOOL "X11/XWayland is the initial Linux backend")
endif()
add_subdirectory("${TC_VENDOR}/GLFW" dependencies/glfw EXCLUDE_FROM_ALL)

# Keep Assimp static on both Windows and Linux so exported Players and tools
# need no extra Assimp shared-library dependency. Scope BUILD_SHARED_LIBS so
# other dependencies keep their own settings.
function(tc_add_assimp)
    set(BUILD_SHARED_LIBS OFF)
    set(ASSIMP_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(ASSIMP_BUILD_SAMPLES OFF CACHE BOOL "" FORCE)
    set(ASSIMP_BUILD_ASSIMP_TOOLS OFF CACHE BOOL "" FORCE)
    set(ASSIMP_BUILD_USE_CCACHE OFF CACHE BOOL "" FORCE)
    set(ASSIMP_INSTALL OFF CACHE BOOL "" FORCE)
    set(ASSIMP_NO_EXPORT ON CACHE BOOL "" FORCE)
    set(ASSIMP_BUILD_ZLIB ON CACHE BOOL "" FORCE)
    set(ASSIMP_WARNINGS_AS_ERRORS OFF CACHE BOOL "" FORCE)
    add_subdirectory("${TC_VENDOR}/Assimp" dependencies/assimp EXCLUDE_FROM_ALL)
endfunction()
tc_add_assimp()

if(MSVC)
    # Apply /utf-8 after third-party add_subdirectory targets (Assimp sets /source-charset:utf-8).
    add_compile_options(/utf-8)
    # Raise the COFF section limit for every engine target. Debug builds of the
    # templated editor panels and the regression tests exceed the default
    # 65,279-section cap (C1128); the old Premake build applied /bigobj to the
    # engine, so targets without it here fail to compile in Debug.
    add_compile_options(/bigobj)
endif()

file(GLOB_RECURSE TC_BOX2D CONFIGURE_DEPENDS "${TC_VENDOR}/Box2D/src/*.cpp")
add_library(tc_box2d STATIC ${TC_BOX2D})
target_include_directories(tc_box2d PUBLIC "${TC_VENDOR}/Box2D/include" PRIVATE "${TC_VENDOR}/Box2D/src")

file(GLOB_RECURSE TC_JOLT CONFIGURE_DEPENDS "${TC_VENDOR}/JoltPhysics/Jolt/*.cpp")
add_library(tc_jolt STATIC ${TC_JOLT})
target_include_directories(tc_jolt PUBLIC "${TC_VENDOR}/JoltPhysics")
if(UNIX)
    target_link_libraries(tc_jolt PUBLIC Threads::Threads)
endif()

file(GLOB TC_YAML CONFIGURE_DEPENDS "${TC_VENDOR}/yaml-cpp/src/*.cpp")
add_library(tc_yaml STATIC ${TC_YAML})
target_include_directories(tc_yaml PUBLIC "${TC_VENDOR}/yaml-cpp/include")
target_compile_definitions(tc_yaml PUBLIC YAML_CPP_STATIC_DEFINE)

add_library(tc_glad STATIC "${TC_VENDOR}/Glad/src/glad.c")
target_include_directories(tc_glad PUBLIC "${TC_VENDOR}/Glad/include")
if(UNIX)
    target_link_libraries(tc_glad PUBLIC ${CMAKE_DL_LIBS})
endif()

add_library(tc_imgui STATIC
    "${TC_VENDOR}/ImGui/imgui.cpp" "${TC_VENDOR}/ImGui/imgui_draw.cpp"
    "${TC_VENDOR}/ImGui/imgui_tables.cpp" "${TC_VENDOR}/ImGui/imgui_widgets.cpp"
    "${TC_VENDOR}/ImGui/imgui_demo.cpp" "${TC_VENDOR}/ImGuizmo/ImGuizmo.cpp")
target_include_directories(tc_imgui PUBLIC "${TC_VENDOR}/ImGui" "${TC_VENDOR}/ImGuizmo")

file(GLOB_RECURSE TC_SOURCES CONFIGURE_DEPENDS "${TC_SRC}/*.cpp")
list(FILTER TC_SOURCES EXCLUDE REGEX "/platform/Web/")
if(WIN32)
    list(FILTER TC_SOURCES EXCLUDE REGEX "/platform/Linux/")
elseif(UNIX)
    list(REMOVE_ITEM TC_SOURCES "${TC_SRC}/platform/Window/WindowsPlatformUtils.cpp")
endif()

file(GLOB TC_ASTC CONFIGURE_DEPENDS "${TC_VENDOR}/astcenc/Source/astcenc_*.cpp")
file(GLOB_RECURSE TC_ETC CONFIGURE_DEPENDS "${TC_VENDOR}/etc2comp/EtcLib/*.cpp")
set(TC_VENDOR_EMBEDDED
    ${TC_ASTC}
    ${TC_ETC}
    "${TC_VENDOR}/harfbuzz/src/harfbuzz.cc"
    "${TC_VENDOR}/meshoptimizer/simplifier.cpp"
    "${TC_VENDOR}/stb_image/stb_image.cpp")
set_source_files_properties(${TC_ASTC} PROPERTIES COMPILE_DEFINITIONS
    "ASTCENC_NEON=0;ASTCENC_SVE=0;ASTCENC_SSE=20;ASTCENC_AVX=0;ASTCENC_POPCNT=0;ASTCENC_F16C=0")

# Recast Navigation 1.6.0 (b4554541b658630816dba41466eb1cefb624519e)
foreach(lib Recast Detour)
    file(GLOB tc_nav_sources CONFIGURE_DEPENDS "${TC_VENDOR}/recastnavigation/${lib}/Source/*.cpp")
    add_library(tc_${lib} STATIC ${tc_nav_sources})
    target_include_directories(tc_${lib} PUBLIC "${TC_VENDOR}/recastnavigation/${lib}/Include")
endforeach()

add_library(TomCat STATIC ${TC_SOURCES} ${TC_VENDOR_EMBEDDED})
target_link_libraries(TomCat PRIVATE tc_Recast tc_Detour)
target_include_directories(TomCat PUBLIC
    "${TC_SRC}" "${TC_VENDOR}" "${TC_VENDOR}/spdlog/include" "${TC_VENDOR}/glm"
    "${TC_VENDOR}/entt/include" "${TC_VENDOR}/meshoptimizer" "${TC_VENDOR}/stb_image"
    PRIVATE "${TC_VENDOR}/etc2comp/EtcLib/Etc" "${TC_VENDOR}/etc2comp/EtcLib/EtcCodec")

if(UNIX)
    target_include_directories(TomCat PUBLIC "${CMAKE_BINARY_DIR}/dependencies")
    target_compile_definitions(TomCat PUBLIC TC_PLATFORM_LINUX=1 GLFW_INCLUDE_NONE
        "$<$<CONFIG:Debug>:TC_DEBUG>"
        "$<$<CONFIG:Release>:TC_RELEASE>"
        "$<$<CONFIG:Dist>:TC_DIST>"
        "$<$<AND:$<NOT:$<CONFIG:Debug>>,$<NOT:$<CONFIG:Release>>,$<NOT:$<CONFIG:Dist>>>:TC_RELEASE>"
        PRIVATE _GNU_SOURCE)
    target_link_libraries(TomCat PUBLIC tc_box2d tc_jolt tc_yaml tc_glad tc_imgui glfw assimp::assimp
        Threads::Threads OpenGL::GL OpenAL::OpenAL Vulkan::Vulkan ${CMAKE_DL_LIBS}
        PkgConfig::SHADERC glslang::SPIRV glslang::glslang SPIRV-Tools-opt SPIRV-Tools-static
        spirv-cross-glsl spirv-cross-core)
    # The pinned ImGui fork calls TomCat's title-bar callbacks. Model the static
    # archive cycle so GNU ld rescans the engine for headless consumers as well.
    target_link_libraries(tc_imgui INTERFACE TomCat)
elseif(WIN32)
    target_include_directories(TomCat PUBLIC "${TC_VULKAN_SDK_INCLUDE}")
    target_compile_definitions(TomCat PUBLIC
        TC_PLATFORM_WINDOWS
        _CRT_SECURE_NO_WARNINGS
        GLFW_INCLUDE_NONE
        YAML_CPP_STATIC_DEFINE
        "$<$<CONFIG:Debug>:TC_DEBUG>"
        "$<$<CONFIG:Release>:TC_RELEASE>"
        "$<$<CONFIG:Dist>:TC_DIST>")
    if(MSVC)
        set_source_files_properties(${TC_VENDOR_EMBEDDED} PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
        target_precompile_headers(TomCat PRIVATE "${TC_SRC}/tcpch.h")
    endif()
    target_link_libraries(TomCat PUBLIC
        tc_box2d tc_jolt tc_yaml tc_glad tc_imgui glfw assimp::assimp
        opengl32 delayimp
        "${TC_VULKAN_SDK_LIB}/vulkan-1.lib"
        "$<$<CONFIG:Debug>:${TC_VULKAN_SDK_LIB}/shaderc_sharedd.lib>"
        "$<$<NOT:$<CONFIG:Debug>>:${TC_VULKAN_SDK_LIB}/shaderc_shared.lib>"
        "$<$<CONFIG:Debug>:${TC_VULKAN_SDK_LIB}/spirv-cross-cored.lib>"
        "$<$<NOT:$<CONFIG:Debug>>:${TC_VULKAN_SDK_LIB}/spirv-cross-core.lib>"
        "$<$<CONFIG:Debug>:${TC_VULKAN_SDK_LIB}/spirv-cross-glsld.lib>"
        "$<$<NOT:$<CONFIG:Debug>>:${TC_VULKAN_SDK_LIB}/spirv-cross-glsl.lib>")
    # Delay-load vulkan-1.dll so OpenGL/headless tools work without a Vulkan installation.
    target_link_options(TomCat INTERFACE "/DELAYLOAD:vulkan-1.dll")
endif()

# TomCatEditor: editor-side services kept out of the runtime library the Player
# links. src/platform/Web is built only by Web/CMakeLists.txt.
set(TC_EDITOR_LIB_SRC "${CMAKE_CURRENT_SOURCE_DIR}/TomCatEditor/src")
file(GLOB_RECURSE tc_editor_sources CONFIGURE_DEPENDS "${TC_EDITOR_LIB_SRC}/TomCat/*.cpp")
add_library(tc_editor STATIC ${tc_editor_sources})
target_include_directories(tc_editor PUBLIC "${TC_EDITOR_LIB_SRC}")
target_link_libraries(tc_editor PUBLIC TomCat)

# TomCatBuild: the cook/build pipeline shared by the Editor and TomCatCLI.
set(TC_BUILD_SRC "${CMAKE_CURRENT_SOURCE_DIR}/TomCatBuild/src")
file(GLOB_RECURSE tc_build_sources CONFIGURE_DEPENDS "${TC_BUILD_SRC}/*.cpp")
add_library(tc_build_tools STATIC ${tc_build_sources})
target_include_directories(tc_build_tools PUBLIC "${TC_BUILD_SRC}")
target_link_libraries(tc_build_tools PUBLIC TomCat)

function(tc_stage_windows_shaderc target)
    if(WIN32)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<$<CONFIG:Debug>:${TC_VULKAN_SDK_BIN}/shaderc_sharedd.dll>$<$<NOT:$<CONFIG:Debug>>:${TC_VULKAN_SDK_BIN}/shaderc_shared.dll>"
                "$<TARGET_FILE_DIR:${target}>"
            VERBATIM)
    endif()
endfunction()

function(tc_set_target_output_dir target linux_subdir)
    if(UNIX)
        set_target_properties(${target} PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/${linux_subdir}"
            LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/${linux_subdir}")
    elseif(WIN32)
        set_target_properties(${target} PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>/${target}"
            LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>/${target}")
    endif()
endfunction()

# Required built-in authoring/CLI package assets validated at configure time.
set(TC_REQUIRED_EDITOR_ASSETS
    "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TomCatInut/Packages/Resources/Sprites/TomCat/Circle.tga"
    "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TomCatInut/Packages/Resources/Sprites/TomCat/Square.tga"
    "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TomCatInut/Packages/Resources/Sprites/TomCat/Capsule.tga"
    "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TomCatInut/Packages/Resources/Sprites/TomCat/NineSliced.tga"
    "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TomCatInut/Packages/Resources/Sprites/TomCat/HexagonFlat.tga"
    "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TomCatInut/Packages/Resources/Sprites/TomCat/HexagonPointed.tga"
    "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TomCatInut/Packages/Resources/Sprites/TomCat/IsometricDiamond.tga"
    "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TomCatInut/Packages/Resources/Sprites/TomCat/Triangle.tga"
    "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TomCatInut/Packages/fonts/opensans/OpenSans-Regular.ttf"
    "${CMAKE_CURRENT_SOURCE_DIR}/Web/fonts/NotoSansSC-Regular.otf")
foreach(required_asset IN LISTS TC_REQUIRED_EDITOR_ASSETS)
    if(NOT EXISTS "${required_asset}")
        message(FATAL_ERROR "Required built-in package asset is missing: ${required_asset}")
    endif()
endforeach()

function(tc_application target source linux_output packages)
    file(GLOB_RECURSE sources CONFIGURE_DEPENDS "${source}/*.cpp")
    set(extra_sources "")
    if(WIN32)
        get_filename_component(app_dir "${source}" DIRECTORY)
        if(EXISTS "${app_dir}/${target}.rc")
            list(APPEND extra_sources "${app_dir}/${target}.rc")
        endif()
    endif()
    add_executable(${target} ${sources} ${extra_sources})
    target_link_libraries(${target} PRIVATE TomCat)
    target_include_directories(${target} PRIVATE "${source}")
    tc_set_target_output_dir(${target} "${linux_output}")
    tc_stage_windows_shaderc(${target})
    if(packages)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory "${packages}" "$<TARGET_FILE_DIR:${target}>/Packages"
            VERBATIM)
        # Reuse the checked-in OFL font; desktop builds must not depend on OS
        # language packs. Staging via a custom target repairs fonts even when
        # the executable is already up to date.
        set(font_directory "$<TARGET_FILE_DIR:${target}>/Packages/fonts/noto")
        add_custom_target(${target}_fonts
            COMMAND ${CMAKE_COMMAND} -E make_directory "${font_directory}"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/Web/fonts/NotoSansSC-Regular.otf"
                "${CMAKE_CURRENT_SOURCE_DIR}/Web/fonts/LICENSE"
                "${font_directory}"
            VERBATIM)
        add_dependencies(${target} ${target}_fonts)
    endif()
    if(WIN32)
        get_filename_component(app_dir "${source}" DIRECTORY)
        if(EXISTS "${app_dir}/imgui.ini")
            add_custom_command(TARGET ${target} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${app_dir}/imgui.ini"
                    "$<TARGET_FILE_DIR:${target}>/imgui.ini"
                VERBATIM)
        endif()
    endif()
endfunction()

tc_application(TomCatInut "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TomCatInut/src" Editor "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TomCatInut/Packages")
target_link_libraries(TomCatInut PRIVATE tc_editor tc_build_tools)
if(CMAKE_GENERATOR MATCHES "^Visual Studio")
    # F5 should launch the editor, not CMake's ALL_BUILD utility target.
    set_property(DIRECTORY PROPERTY VS_STARTUP_PROJECT TomCatInut)
    set_property(TARGET TomCatInut PROPERTY VS_DEBUGGER_WORKING_DIRECTORY "$<TARGET_FILE_DIR:TomCatInut>")
endif()
if(WIN32)
    target_link_libraries(TomCatInut PRIVATE Ws2_32)
    add_custom_command(TARGET TomCatInut POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E rm -f "$<TARGET_FILE_DIR:TomCatInut>/Packages/Resources/Icons/TomCat/Asset/assets-root.png"
        VERBATIM)
endif()

tc_application(Manager "${CMAKE_CURRENT_SOURCE_DIR}/Builder/Manager/src" Hub "${CMAKE_CURRENT_SOURCE_DIR}/Builder/Manager/Packages")
target_link_libraries(Manager PRIVATE tc_editor)

tc_application(TomCatPlayer "${CMAKE_CURRENT_SOURCE_DIR}/Player/TomCatPlayer/src" Player "")

if(WIN32)
    add_executable(TomCatLauncher WIN32 "${CMAKE_CURRENT_SOURCE_DIR}/Player/TomCatLauncher/main.cpp")
    set_target_properties(TomCatLauncher PROPERTIES
        CXX_STANDARD 17
        CXX_STANDARD_REQUIRED ON
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_definitions(TomCatLauncher PRIVATE UNICODE _UNICODE)
    tc_set_target_output_dir(TomCatLauncher Player)
endif()

if(UNIX)
    tc_application(TomCatCLI "${CMAKE_CURRENT_SOURCE_DIR}/Tools/TomCatCLI/src" CLI "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TomCatInut/Packages")
else()
    tc_application(TomCatCLI "${CMAKE_CURRENT_SOURCE_DIR}/Tools/TomCatCLI/src" CLI "")
    add_custom_command(TARGET TomCatCLI POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:TomCatCLI>/Packages/Resources/Sprites/TomCat"
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:TomCatCLI>/Packages/fonts/opensans"
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:TomCatCLI>/Packages/fonts/noto"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TomCatInut/Packages/Resources/Sprites/TomCat/Circle.tga"
            "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TomCatInut/Packages/Resources/Sprites/TomCat/Square.tga"
            "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TomCatInut/Packages/Resources/Sprites/TomCat/Capsule.tga"
            "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TomCatInut/Packages/Resources/Sprites/TomCat/NineSliced.tga"
            "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TomCatInut/Packages/Resources/Sprites/TomCat/HexagonFlat.tga"
            "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TomCatInut/Packages/Resources/Sprites/TomCat/HexagonPointed.tga"
            "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TomCatInut/Packages/Resources/Sprites/TomCat/IsometricDiamond.tga"
            "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TomCatInut/Packages/Resources/Sprites/TomCat/Triangle.tga"
            "$<TARGET_FILE_DIR:TomCatCLI>/Packages/Resources/Sprites/TomCat"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TomCatInut/Packages/fonts/opensans/OpenSans-Regular.ttf"
            "$<TARGET_FILE_DIR:TomCatCLI>/Packages/fonts/opensans"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/Web/fonts/NotoSansSC-Regular.otf"
            "$<TARGET_FILE_DIR:TomCatCLI>/Packages/fonts/noto"
        VERBATIM)
endif()
target_link_libraries(TomCatCLI PRIVATE tc_build_tools tc_editor)

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/Tools/CoinRunnerGen/src")
    tc_application(CoinRunnerGen "${CMAKE_CURRENT_SOURCE_DIR}/Tools/CoinRunnerGen/src" Tools "")
endif()

if(UNIX)
    add_custom_target(tc_managed ALL
        COMMAND "${DOTNET_EXECUTABLE}" build "${CMAKE_CURRENT_SOURCE_DIR}/Managed/TomCat.Managed.slnx"
            --configuration Release --nologo -nodeReuse:false -p:UseSharedCompilation=false
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" VERBATIM)
else()
    add_custom_target(tc_managed
        COMMAND "${DOTNET_EXECUTABLE}" build "${CMAKE_CURRENT_SOURCE_DIR}/Managed/TomCat.Managed.slnx"
            --configuration Release --nologo -nodeReuse:false -p:UseSharedCompilation=false
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" VERBATIM)
endif()

set(TC_MANAGED_OUTPUT "${CMAKE_CURRENT_SOURCE_DIR}/Managed/TomCat.ScriptHost/bin/Release/net10.0")
set(TC_MANAGED_FILES
    "${TC_MANAGED_OUTPUT}/TomCat.Managed.dll"
    "${TC_MANAGED_OUTPUT}/TomCat.ScriptHost.dll"
    "${TC_MANAGED_OUTPUT}/TomCat.ScriptHost.runtimeconfig.json"
    "${TC_MANAGED_OUTPUT}/TomCat.ScriptHost.deps.json"
    "${CMAKE_CURRENT_SOURCE_DIR}/Managed/TomCat.ScriptGenerator/bin/Release/net10.0/TomCat.ScriptGenerator.dll")
if(UNIX)
    foreach(app TomCatInut TomCatCLI)
        add_dependencies(${app} tc_managed)
        add_custom_target(${app}_managed ALL
            COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:${app}>/Managed"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${TC_MANAGED_FILES} "$<TARGET_FILE_DIR:${app}>/Managed"
            DEPENDS ${app} tc_managed VERBATIM)
    endforeach()
endif()

if(WIN32)
    set(TC_DESKTOP_APP_TARGETS TomCatInut Manager TomCatPlayer TomCatLauncher TomCatCLI)
    if(TARGET CoinRunnerGen)
        list(APPEND TC_DESKTOP_APP_TARGETS CoinRunnerGen)
    endif()
    add_custom_target(tc_apps DEPENDS ${TC_DESKTOP_APP_TARGETS})
endif()

include(CTest)
if(BUILD_TESTING)
    if(UNIX)
        foreach(test InputRegression SaveDataRegression LinuxPlatformRegression AudioRegression LinuxAudioRegression)
            file(GLOB sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Tests/${test}/src/*.cpp")
            add_executable(${test} ${sources})
            # InputRegression and LinuxPlatformRegression test editor-side services.
            target_link_libraries(${test} PRIVATE tc_editor)
            add_test(NAME ${test} COMMAND ${test})
            set_tests_properties(${test} PROPERTIES WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 60 ENVIRONMENT "TC_RENDERER=opengl")
        endforeach()
        # Windows regressions that run unchanged on Linux. The desktop sources
        # are shared with the browser and the Linux runtime, so the coverage
        # gap is closed here instead of being asserted on Windows alone.
        foreach(test Advanced2DRegression SceneMigrationRegression)
            file(GLOB_RECURSE sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Tests/${test}/src/*.cpp")
            add_executable(${test} ${sources})
            target_link_libraries(${test} PRIVATE TomCat)
            add_test(NAME ${test} COMMAND ${test})
            set_tests_properties(${test} PROPERTIES WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 300 ENVIRONMENT "TC_RENDERER=opengl")
        endforeach()
        # The profiler regression replaces the GL query entry points with its
        # own stubs, so it needs neither a GPU nor a window.
        file(GLOB_RECURSE tc_profiler_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Tests/ProfilerRegression/src/*.cpp")
        add_executable(ProfilerRegression ${tc_profiler_sources}
            "${TC_SRC}/platform/OpenGL/OpenGLProfiler.cpp")
        target_include_directories(ProfilerRegression PRIVATE
            "${TC_SRC}" "${TC_VENDOR}/spdlog/include" "${TC_VENDOR}/Glad/include" "${TC_VENDOR}/glm")
        add_test(NAME ProfilerRegression COMMAND ProfilerRegression)
        set_tests_properties(ProfilerRegression PROPERTIES WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 60)
        # The editor recovery regression exercises the editor services only.
        # Its exited lock owner case is compiled out on non-Windows platforms
        # (EditorRecoveryRegression.cpp:399), the rest is file and thread work.
        file(GLOB_RECURSE tc_editor_recovery_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Tests/EditorRecoveryRegression/src/*.cpp")
        add_executable(EditorRecoveryRegression ${tc_editor_recovery_sources})
        target_link_libraries(EditorRecoveryRegression PRIVATE tc_editor)
        add_test(NAME EditorRecoveryRegression COMMAND EditorRecoveryRegression)
        set_tests_properties(EditorRecoveryRegression PROPERTIES WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 300 ENVIRONMENT "TC_RENDERER=opengl")
        # The sprite regression resolves its package resources next to the
        # executable. Linux reports the working directory instead, so the test
        # runs there and the resources are copied next to the binary.
        file(GLOB_RECURSE tc_sprite_asset_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Tests/SpriteAssetRegression/src/*.cpp")
        add_executable(SpriteAssetRegression ${tc_sprite_asset_sources})
        target_link_libraries(SpriteAssetRegression PRIVATE TomCat)
        add_custom_target(SpriteAssetRegression_assets
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TomCatInut/Packages/Resources/Sprites/TomCat"
                "$<TARGET_FILE_DIR:SpriteAssetRegression>/Packages/Resources/Sprites/TomCat"
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TomCatInut/Packages/fonts/opensans"
                "$<TARGET_FILE_DIR:SpriteAssetRegression>/Packages/fonts/opensans"
            VERBATIM)
        add_dependencies(SpriteAssetRegression SpriteAssetRegression_assets)
        add_test(NAME SpriteAssetRegression COMMAND SpriteAssetRegression)
        set_tests_properties(SpriteAssetRegression PROPERTIES
            WORKING_DIRECTORY "$<TARGET_FILE_DIR:SpriteAssetRegression>" TIMEOUT 300
            ENVIRONMENT "TC_RENDERER=opengl")
        # The remaining Windows regressions stay Windows only:
        # - Editor3DRegression opens a real editor window and reads
        #   Samples/PBRLighting/preview.png (Editor3DRegression.cpp:33,44,147);
        #   the Linux ctest run has no display.
        # - ImporterRegression and PhysicsRegression require an OpenGL 4.6
        #   context with SPIR-V specialization (ImporterRegression.cpp:66-67,80),
        #   while the Linux desktop window only requests OpenGL 4.5
        #   (WindowsWindow.cpp:35-42).
        # - ModuleSdkRegression loads the Windows fixture TestModule.dll
        #   (ModuleSdkRegression.cpp:73,79,101).
        # - P0SafetyRegression asserts Win32 semantics such as
        #   CreateDirectoryW and the extended UNC root
        #   (P0SafetyRegression.cpp:94,401-404).
        # - PerformanceBaseline is a measurement tool that needs an output CSV
        #   argument (PerformanceBaseline.cpp:26) and opens a window
        #   (PerformanceBaseline.cpp:30); the Windows registration builds it
        #   without a test as well.
        # - RHIRegression opens a real window and includes the Vulkan device
        #   headers (RHIRegression.cpp:17-18,668-670).
        # - ScriptCompilerRegression fails on every non-Windows platform
        #   (ScriptCompilerRegression.cpp:1080,1223,1247).
        add_test(NAME PlayerVersion COMMAND TomCatPlayer --version)
        add_test(NAME LinuxAudioDevice COMMAND LinuxAudioRegression --device)
        set_tests_properties(LinuxAudioDevice PROPERTIES ENVIRONMENT "ALSOFT_DRIVERS=null" TIMEOUT 30)
        add_test(NAME LinuxAudioUnavailable COMMAND LinuxAudioRegression --unavailable)
        set_tests_properties(LinuxAudioUnavailable PROPERTIES ENVIRONMENT "ALSOFT_DRIVERS=tomcat-unavailable-backend" TIMEOUT 30)
        add_test(NAME EditorIdentity COMMAND TomCatInut --product-info-json)
        add_test(NAME HubIdentity COMMAND Manager --product-info-json)
        set_tests_properties(PlayerVersion EditorIdentity HubIdentity PROPERTIES TIMEOUT 30 ENVIRONMENT "TC_RENDERER=opengl")
        add_executable(LinuxRuntimeRegression Tests/LinuxRuntimeRegression/src/LinuxRuntimeRegression.cpp)
        target_link_libraries(LinuxRuntimeRegression PRIVATE tc_build_tools)
        add_dependencies(LinuxRuntimeRegression TomCatCLI_managed TomCatInut_managed)
        find_program(XVFB_RUN xvfb-run REQUIRED)
        add_executable(Renderer3DRegression Tests/Renderer3DRegression/src/Renderer3DRegression.cpp)
        target_link_libraries(Renderer3DRegression PRIVATE TomCat)
        add_executable(Physics3DRegression Tests/Physics3DRegression/src/Physics3DRegression.cpp)
        target_link_libraries(Physics3DRegression PRIVATE TomCat)
        add_test(NAME Physics3DRegression COMMAND Physics3DRegression)
        set_tests_properties(Physics3DRegression PROPERTIES TIMEOUT 120 WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
        add_test(NAME Renderer3DRegression COMMAND Renderer3DRegression)
        set_tests_properties(Renderer3DRegression PROPERTIES TIMEOUT 60
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" ENVIRONMENT "TC_RENDERER=opengl")
        foreach(backend opengl vulkan)
            add_test(NAME Renderer3D_${backend} COMMAND "${XVFB_RUN}" -a
                "$<TARGET_FILE:Renderer3DRegression>" --gpu --expect-backend "${backend}")
            set_tests_properties(Renderer3D_${backend} PROPERTIES TIMEOUT 180
                WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
                ENVIRONMENT "TC_RENDERER=${backend};LIBGL_ALWAYS_SOFTWARE=1")
        endforeach()
        set_property(TEST Renderer3D_vulkan APPEND PROPERTY ENVIRONMENT "TC_VULKAN_VALIDATION=1")
        add_test(NAME LinuxRuntimeRegression COMMAND "${XVFB_RUN}" -a "$<TARGET_FILE:LinuxRuntimeRegression>"
            "$<TARGET_FILE:TomCatCLI>" "${CMAKE_BINARY_DIR}/bin/Editor/Packages/PlayerTemplates/linux-x64"
            "${CMAKE_BINARY_DIR}/acceptance-game")
        set_tests_properties(LinuxRuntimeRegression PROPERTIES TIMEOUT 600
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
            ENVIRONMENT "TC_RENDERER=opengl;LIBGL_ALWAYS_SOFTWARE=1;ALSOFT_DRIVERS=null")
        add_executable(ImGuiFontRegression Tests/ImGuiFontRegression/src/ImGuiFontRegression.cpp)
        target_link_libraries(ImGuiFontRegression PRIVATE TomCat)
        add_dependencies(ImGuiFontRegression Manager TomCatInut)
        foreach(app Manager TomCatInut)
            add_test(NAME ${app}ChineseFonts COMMAND ImGuiFontRegression
                "${CMAKE_CURRENT_SOURCE_DIR}/Builder/Manager/src/ExampleLayer.cpp")
            set_tests_properties(${app}ChineseFonts PROPERTIES
                WORKING_DIRECTORY "$<TARGET_FILE_DIR:${app}>" TIMEOUT 60)
        endforeach()
        find_package(X11 REQUIRED)
        add_executable(WindowIconRegression Tests/WindowIconRegression/src/WindowIconRegression.cpp)
        target_link_libraries(WindowIconRegression PRIVATE TomCat X11::X11)
        add_dependencies(WindowIconRegression Manager TomCatInut)
        add_test(NAME LinuxWindowIcons COMMAND "${XVFB_RUN}" -a "$<TARGET_FILE:WindowIconRegression>"
            "$<TARGET_FILE_DIR:Manager>/Packages/Resources/Icons/HubLogo.ico"
            "$<TARGET_FILE_DIR:TomCatInut>/Packages/Resources/Icons/Logo.ico")
        set_tests_properties(LinuxWindowIcons PROPERTIES TIMEOUT 60
            ENVIRONMENT "TC_RENDERER=opengl;LIBGL_ALWAYS_SOFTWARE=1")
    elseif(WIN32)
        file(GLOB_RECURSE tc_test_module_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Tests/TestModule/src/*.cpp")
        add_library(TestModule SHARED ${tc_test_module_sources})
        target_include_directories(TestModule PRIVATE
            "${TC_SRC}" "${TC_VENDOR}" "${TC_VENDOR}/spdlog/include"
            "${TC_VENDOR}/Box2D/include" "${TC_VENDOR}/glm"
            "${TC_VENDOR}/entt/include" "${TC_VENDOR}/yaml-cpp/include")
        target_compile_definitions(TestModule PRIVATE
            TC_PLATFORM_WINDOWS
            YAML_CPP_STATIC_DEFINE
            "$<$<CONFIG:Debug>:TC_DEBUG>"
            "$<$<CONFIG:Release>:TC_RELEASE>"
            "$<$<CONFIG:Dist>:TC_DIST>")
        tc_set_target_output_dir(TestModule Tests)

        file(GLOB_RECURSE tc_profiler_test_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Tests/ProfilerRegression/src/*.cpp")
        add_executable(ProfilerRegression
            ${tc_profiler_test_sources}
            "${TC_SRC}/platform/OpenGL/OpenGLProfiler.cpp")
        target_include_directories(ProfilerRegression PRIVATE
            "${TC_SRC}" "${TC_VENDOR}/spdlog/include"
            "${TC_VENDOR}/Glad/include" "${TC_VENDOR}/glm")
        tc_set_target_output_dir(ProfilerRegression Tests)
        add_test(NAME ProfilerRegression COMMAND ProfilerRegression)
        set_tests_properties(ProfilerRegression PROPERTIES WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 60)

        function(tc_add_windows_regression name)
            cmake_parse_arguments(ARG "NO_TEST" "" "LIBS;EXTRA_SOURCES;EXTRA_INCLUDES" ${ARGN})
            file(GLOB_RECURSE sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Tests/${name}/src/*.cpp")
            add_executable(${name} ${sources} ${ARG_EXTRA_SOURCES})
            target_link_libraries(${name} PRIVATE ${ARG_LIBS} TomCat)
            if(ARG_EXTRA_INCLUDES)
                target_include_directories(${name} PRIVATE ${ARG_EXTRA_INCLUDES})
            endif()
            tc_set_target_output_dir(${name} Tests)
            tc_stage_windows_shaderc(${name})
            if(NOT ARG_NO_TEST)
                add_test(NAME ${name} COMMAND ${name})
                set_tests_properties(${name} PROPERTIES
                    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
                    TIMEOUT 300
                    ENVIRONMENT "TC_RENDERER=opengl")
            endif()
        endfunction()

        tc_add_windows_regression(Advanced2DRegression)
        tc_add_windows_regression(AudioRegression)
        add_custom_target(Editor3DRegression_sprites
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TomCatInut/Packages/Resources/Sprites/TomCat"
                "$<TARGET_FILE_DIR:Editor3DRegression>/Packages/Resources/Sprites/TomCat"
            VERBATIM)
        tc_add_windows_regression(Editor3DRegression
            LIBS tc_editor tc_build_tools tc_glad
            EXTRA_SOURCES
                "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TomCatInut/src/panels/ContentBrowserPanel.cpp"
                "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TomCatInut/src/panels/SceneAuthoringEditorsPanel.cpp"
                "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TomCatInut/src/panels/HierarchyPanelShared.cpp"
                "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TomCatInut/src/panels/TerrainSurfaceTool.cpp"
                "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TomCatInut/src/panels/AssetAuthoringPanel.cpp"
            EXTRA_INCLUDES "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TomCatInut/src")
        add_dependencies(Editor3DRegression Editor3DRegression_sprites)
        tc_add_windows_regression(EditorRecoveryRegression LIBS tc_editor)
        tc_add_windows_regression(ImporterRegression)
        tc_add_windows_regression(InputRegression LIBS tc_editor)
        tc_add_windows_regression(ModuleSdkRegression)
        add_dependencies(ModuleSdkRegression TestModule)
        tc_add_windows_regression(P0SafetyRegression LIBS tc_editor)
        tc_add_windows_regression(PathVillageRegression LIBS tc_editor tc_build_tools)
        add_custom_target(PathVillageRegression_assets
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TomCatInut/Packages/fonts/opensans"
                "$<TARGET_FILE_DIR:PathVillageRegression>/Packages/fonts/opensans"
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TomCatInut/Packages/Resources/Sprites/TomCat"
                "$<TARGET_FILE_DIR:PathVillageRegression>/Packages/Resources/Sprites/TomCat"
            VERBATIM)
        add_dependencies(PathVillageRegression PathVillageRegression_assets)
        # PerformanceBaseline is a measurement tool, not a pass/fail regression: it
        # requires an output CSV path (PerformanceBaseline.cpp:26 rejects argc != 2),
        # opens a hidden window and rewrites the working directory. Registering it
        # through tc_add_windows_regression made ctest fail on Windows with a usage
        # error, because add_test passes no arguments. It is still built as part of
        # tc_tests so the benchmark stays available.
        tc_add_windows_regression(PerformanceBaseline NO_TEST)
        tc_add_windows_regression(Physics3DRegression)
        tc_add_windows_regression(PhysicsRegression LIBS tc_editor)
        add_custom_target(PhysicsRegression_assets
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TomCatInut/Packages/fonts/opensans"
                "$<TARGET_FILE_DIR:PhysicsRegression>/Packages/fonts/opensans"
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TomCatInut/Packages/fonts/noto"
                "$<TARGET_FILE_DIR:PhysicsRegression>/Packages/fonts/noto"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/Web/fonts/NotoSansSC-Regular.otf"
                "$<TARGET_FILE_DIR:PhysicsRegression>/Packages/fonts/noto/NotoSansSC-Regular.otf"
            VERBATIM)
        add_dependencies(PhysicsRegression PhysicsRegression_assets)
        tc_add_windows_regression(RHIRegression)
        tc_add_windows_regression(Renderer3DRegression)
        add_custom_target(Renderer3DRegression_assets
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TomCatInut/Packages/fonts/opensans"
                "$<TARGET_FILE_DIR:Renderer3DRegression>/Packages/fonts/opensans"
            VERBATIM)
        add_dependencies(Renderer3DRegression Renderer3DRegression_assets)
        tc_add_windows_regression(SaveDataRegression)
        tc_add_windows_regression(SceneMigrationRegression)
        tc_add_windows_regression(ScriptCompilerRegression LIBS tc_build_tools tc_editor)
        tc_add_windows_regression(SpriteAssetRegression)
        add_custom_target(SpriteAssetRegression_assets
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TomCatInut/Packages/Resources/Sprites/TomCat"
                "$<TARGET_FILE_DIR:SpriteAssetRegression>/Packages/Resources/Sprites/TomCat"
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TomCatInut/Packages/fonts/opensans"
                "$<TARGET_FILE_DIR:SpriteAssetRegression>/Packages/fonts/opensans"
            VERBATIM)
        add_dependencies(SpriteAssetRegression SpriteAssetRegression_assets)

        add_custom_target(tc_tests DEPENDS
            TestModule ProfilerRegression Advanced2DRegression AudioRegression
            Editor3DRegression EditorRecoveryRegression ImporterRegression InputRegression
            ModuleSdkRegression P0SafetyRegression PathVillageRegression PerformanceBaseline Physics3DRegression
            PhysicsRegression RHIRegression Renderer3DRegression SaveDataRegression
            SceneMigrationRegression ScriptCompilerRegression SpriteAssetRegression)
    endif()
endif()
