# A cover's clumps placed on the device: which blocks of cells are in view,
# worked out in plain code, and the compute pass that grows them into the
# instances and the draws' arguments the scene draws. Client only: the
# dedicated server links none of it, and a platform Maul RHI is not built
# for has no module at all.
if(NOT TARGET rawframe_render)
    return()
endif()

rawframe_module(NAME cover_gpu SOURCES src/covers.cpp src/plan.cpp DEPS render cover terrain result base)
rawframe_shader_containers(TARGET rawframe_cover_gpu NAMES grow)
rawframe_module_tests(NAME cover_gpu SOURCES tests/covers_test.cpp tests/plan_test.cpp)
