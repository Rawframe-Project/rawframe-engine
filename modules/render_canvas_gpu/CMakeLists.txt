# The canvas's GPU half over the one device, apart
# from the CPU half because Maul RHI is not on every client yet. Client
# only: the dedicated server links none of it, and a platform Maul RHI is
# not built for has no module at all.
if(NOT TARGET rawframe_render)
    return()
endif()

rawframe_module(NAME render_canvas_gpu SOURCES src/loading.cpp src/loading_participant.cpp src/participant.cpp src/renderer.cpp src/ui.cpp DEPS render render_canvas content world_kest view ui particles_gpu particles texture composition execution diagnostics result base)
rawframe_shader_containers(TARGET rawframe_render_canvas_gpu NAMES sprite ui)

rawframe_module_tests(NAME render_canvas_gpu SOURCES tests/renderer_test.cpp tests/standing_test.cpp tests/ui_test.cpp)
