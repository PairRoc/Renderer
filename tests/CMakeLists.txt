# GLFW is test-only and shared across components through GLFW_SOURCE_PATH: the
# aggregator injects the repository-level thirdparty/glfw submodule, while a
# standalone Renderer build falls back to the same fork at its pinned commit.
if(NOT GLFW_SOURCE_PATH)
    include(FetchContent)
    FetchContent_Declare(renderer_test_glfw
        GIT_REPOSITORY https://github.com/MetaHookSv/glfw
        GIT_TAG 92dcf4ce74f2e2554a98fea09be7c705c17daa5a
        GIT_SUBMODULES "" GIT_SUBMODULES_RECURSE FALSE
        SOURCE_SUBDIR _renderer_glfw_source_only)
    FetchContent_MakeAvailable(renderer_test_glfw)
    set(GLFW_SOURCE_PATH "${renderer_test_glfw_SOURCE_DIR}")
endif()
if(NOT EXISTS "${GLFW_SOURCE_PATH}/include/GLFW/glfw3.h")
    message(FATAL_ERROR "GLFW_SOURCE_PATH must provide include/GLFW/glfw3.h: ${GLFW_SOURCE_PATH}")
endif()
# Configure the shared source tree without its docs, examples, tests or install
# rules; EXCLUDE_FROM_ALL keeps GLFW out of the plugin build unless a test uses it.
# A sibling component's tests may have added the target already, so guard on it.
set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
set(USE_MSVC_RUNTIME_LIBRARY_DLL OFF CACHE BOOL "" FORCE)
if(NOT TARGET glfw)
    add_subdirectory("${GLFW_SOURCE_PATH}" "${CMAKE_CURRENT_BINARY_DIR}/glfw" EXCLUDE_FROM_ALL)
endif()

foreach(test studio_model_validation_tests studio_model_load_tests ringbuffer_tests sc_client_tests graphic_engine_initialization_tests studio_interface_tests triapi_tests enginesurface_texture_tests)
    add_executable(${test} "${CMAKE_CURRENT_SOURCE_DIR}/${test}.cpp")
    target_link_libraries(${test} PRIVATE renderer_settings)
    # These tests include production translation units and discard unused handlers.
    # Assertions must remain enabled in Release as in the original test runner.
    target_compile_options(${test} PRIVATE /UNDEBUG /Gy $<$<CONFIG:Release>:/O1>)
    target_link_options(${test} PRIVATE /OPT:REF /INCREMENTAL:NO)
    add_test(NAME ${test} COMMAND ${test})
endforeach()
target_link_libraries(triapi_tests PRIVATE libglew_static)
target_link_libraries(enginesurface_texture_tests PRIVATE opengl32)

# Unlike the CPU regression suites above nothing here is patched out: the probe
# opens a real GL context through GLFW, so it links the vendored GLEW and GLFW
# rather than only reading their headers.
add_executable(gl_parallel_shader_compile_tests gl_parallel_shader_compile_tests.cpp)
target_compile_definitions(gl_parallel_shader_compile_tests PRIVATE GLEW_STATIC GLFW_INCLUDE_NONE)
target_link_libraries(gl_parallel_shader_compile_tests PRIVATE renderer_settings libglew_static glfw)
add_test(NAME gl_parallel_shader_compile_tests COMMAND gl_parallel_shader_compile_tests)
# The probe needs a driver-backed GL context. Runners that cannot provide one
# (WGL reports no OpenGL support, e.g. headless CI) exit with this code so CTest
# marks the test skipped instead of failing the build.
set_tests_properties(gl_parallel_shader_compile_tests PROPERTIES SKIP_RETURN_CODE 2)

add_executable(gl_shader_parallel_scheduler_tests gl_shader_parallel_scheduler_tests.cpp ../src/gl_shader_parallel.cpp)
target_compile_definitions(gl_shader_parallel_scheduler_tests PRIVATE GLEW_STATIC)
target_compile_options(gl_shader_parallel_scheduler_tests PRIVATE /UNDEBUG)
target_link_libraries(gl_shader_parallel_scheduler_tests PRIVATE renderer_settings libglew_static opengl32)
add_test(NAME gl_shader_parallel_scheduler_tests COMMAND gl_shader_parallel_scheduler_tests)

add_executable(gl_shader_cache_tests gl_shader_cache_tests.cpp)
target_compile_features(gl_shader_cache_tests PRIVATE cxx_std_20)
target_compile_options(gl_shader_cache_tests PRIVATE /UNDEBUG)
add_test(NAME gl_shader_cache_tests COMMAND gl_shader_cache_tests)

add_executable(adaptive_flashlight_tests adaptive_flashlight_tests.cpp)
target_compile_features(adaptive_flashlight_tests PRIVATE cxx_std_20)
target_compile_options(adaptive_flashlight_tests PRIVATE /UNDEBUG)
add_test(NAME adaptive_flashlight_tests COMMAND adaptive_flashlight_tests)

add_executable(bsp_light_import_tests bsp_light_import_tests.cpp)
target_compile_features(bsp_light_import_tests PRIVATE cxx_std_20)
target_compile_options(bsp_light_import_tests PRIVATE /UNDEBUG)
add_test(NAME bsp_light_import_tests COMMAND bsp_light_import_tests)

add_executable(gl_shader_parallel_integration_tests gl_shader_parallel_integration_tests.cpp ../src/gl_shader_parallel.cpp)
target_compile_definitions(gl_shader_parallel_integration_tests PRIVATE GLEW_STATIC GLFW_INCLUDE_NONE)
target_compile_options(gl_shader_parallel_integration_tests PRIVATE /UNDEBUG)
target_link_libraries(gl_shader_parallel_integration_tests PRIVATE renderer_settings libglew_static glfw opengl32)
add_test(NAME gl_shader_parallel_integration_tests COMMAND gl_shader_parallel_integration_tests)
set_tests_properties(gl_shader_parallel_integration_tests PROPERTIES SKIP_RETURN_CODE 2 TIMEOUT 180)

add_executable(gl_scene_copy_tests gl_scene_copy_tests.cpp)
target_compile_definitions(gl_scene_copy_tests PRIVATE GLEW_STATIC GLFW_INCLUDE_NONE)
target_compile_options(gl_scene_copy_tests PRIVATE /UNDEBUG)
target_link_libraries(gl_scene_copy_tests PRIVATE renderer_settings libglew_static glfw)
add_test(NAME gl_scene_copy_tests COMMAND gl_scene_copy_tests)
set_tests_properties(gl_scene_copy_tests PROPERTIES SKIP_RETURN_CODE 2)

add_executable(triapi_shader_tests triapi_shader_tests.cpp)
target_compile_definitions(triapi_shader_tests PRIVATE GLEW_STATIC GLFW_INCLUDE_NONE)
target_compile_options(triapi_shader_tests PRIVATE /UNDEBUG)
target_link_libraries(triapi_shader_tests PRIVATE renderer_settings libglew_static glfw)
add_test(NAME triapi_shader_tests COMMAND triapi_shader_tests
    "${PROJECT_SOURCE_DIR}/assets/svencoop/renderer/shader")
set_tests_properties(triapi_shader_tests PROPERTIES SKIP_RETURN_CODE 2)

add_executable(wsurf_parallax_shader_tests wsurf_parallax_shader_tests.cpp ../src/mathlib2.cpp)
target_compile_definitions(wsurf_parallax_shader_tests PRIVATE GLEW_STATIC GLFW_INCLUDE_NONE)
target_compile_options(wsurf_parallax_shader_tests PRIVATE /UNDEBUG /Gy)
target_link_options(wsurf_parallax_shader_tests PRIVATE /OPT:REF /INCREMENTAL:NO)
target_link_libraries(wsurf_parallax_shader_tests PRIVATE renderer_settings libglew_static glfw)
add_test(NAME wsurf_parallax_shader_tests COMMAND wsurf_parallax_shader_tests
    "${PROJECT_SOURCE_DIR}/assets/svencoop/renderer/shader")
set_tests_properties(wsurf_parallax_shader_tests PROPERTIES SKIP_RETURN_CODE 2 TIMEOUT 60)

# Real cs_assault geometry and lights, comparing cached depth with an uncached
# oracle on the GPU. No engine ABI stubs or test copies of the cache policy.
add_executable(gl_shadow_cache_tests gl_shadow_cache_tests.cpp "${TINYOBJLOADER_SOURCE_PATH}/tiny_obj_loader.cc")
target_compile_definitions(gl_shadow_cache_tests PRIVATE GLEW_STATIC GLFW_INCLUDE_NONE)
target_link_libraries(gl_shadow_cache_tests PRIVATE renderer_settings libglew_static glfw)
add_test(NAME gl_shadow_cache_tests COMMAND gl_shadow_cache_tests
    "${PROJECT_SOURCE_DIR}/assets/cstrike/maps/cs_assault_shadow.obj"
    "${PROJECT_SOURCE_DIR}/assets/cstrike/maps/cs_assault_entity.txt")
set_tests_properties(gl_shadow_cache_tests PROPERTIES SKIP_RETURN_CODE 2 TIMEOUT 180)

add_test(NAME gl_cubemap_shadow_sampling_tests COMMAND gl_shadow_cache_tests
    "${PROJECT_SOURCE_DIR}/assets/cstrike/maps/cs_assault_shadow.obj"
    "${PROJECT_SOURCE_DIR}/assets/cstrike/maps/cs_assault_entity.txt"
    --sampling "${PROJECT_SOURCE_DIR}/assets/svencoop/renderer/shader")
set_tests_properties(gl_cubemap_shadow_sampling_tests PROPERTIES SKIP_RETURN_CODE 2 TIMEOUT 180)

add_executable(startup_video_tests startup_video_tests.cpp ../src/startup_video.cpp)
target_link_libraries(startup_video_tests PRIVATE renderer_settings)
target_compile_options(startup_video_tests PRIVATE /UNDEBUG)
add_test(NAME startup_video_tests COMMAND startup_video_tests
    "${RENDERER_MILE_FFMPEG_ROOT}/Redist/x86/Mile.FFmpeg.dll")

add_executable(startup_video_gl_tests startup_video_gl_tests.cpp
    ../src/startup_video.cpp ../src/startup_video_gl.cpp)
target_compile_definitions(startup_video_gl_tests PRIVATE GLFW_INCLUDE_NONE)
target_compile_options(startup_video_gl_tests PRIVATE /UNDEBUG)
target_link_libraries(startup_video_gl_tests PRIVATE renderer_settings libglew_static glfw)
add_test(NAME startup_video_gl_tests COMMAND startup_video_gl_tests)
set_tests_properties(startup_video_gl_tests PROPERTIES SKIP_RETURN_CODE 2 TIMEOUT 60)
