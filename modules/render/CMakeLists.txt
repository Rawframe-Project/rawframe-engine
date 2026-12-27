# The one device over Maul RHI,
# which only the rendering cluster declares. Client only: the dedicated
# server links none of it, and a platform Maul RHI is not built for has no
# render module at all.
if(NOT TARGET maul-rhi)
    return()
endif()

rawframe_module(NAME render SOURCES src/builds.cpp src/capture.cpp src/cards.cpp src/device.cpp src/display.cpp src/frame.cpp src/frames.cpp src/loading.cpp src/output.cpp src/pace.cpp src/participant.cpp src/parts.cpp src/pipelines.cpp src/present.cpp src/shared.cpp src/shared_reader.cpp src/shared_ring.cpp src/textures.cpp src/unavailable.cpp src/uploads.cpp DEPS texture window composition execution diagnostics result base)
rawframe_shader_containers(TARGET rawframe_render NAMES display)
target_link_libraries(rawframe_render PUBLIC maul-rhi)
# Vulkan's headers as Maul RHI vendors them, for the objects an OpenXR
# runtime makes, and the loader opened at run time for them.
target_include_directories(rawframe_render SYSTEM PRIVATE ${CMAKE_SOURCE_DIR}/third_party/maul-rhi/khronos)
target_link_libraries(rawframe_render PRIVATE ${CMAKE_DL_LIBS})

rawframe_module_tests(NAME render SOURCES tests/builds_test.cpp tests/capture_test.cpp tests/device_test.cpp tests/frame_test.cpp tests/output_test.cpp tests/textures_test.cpp)
rawframe_module_fuzz(NAME render TARGET shared RUNS 25000 MAX_LEN 512 SEEDS tests/seeds/shared SOURCES tests/fuzz_shared.cpp)
# The device tests play an OpenXR runtime that makes the Vulkan objects.
if(TARGET rawframe_render_tests)
    target_include_directories(rawframe_render_tests SYSTEM PRIVATE ${CMAKE_SOURCE_DIR}/third_party/maul-rhi/khronos)
endif()
