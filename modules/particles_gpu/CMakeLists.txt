# The particles, trails, and beams on the device: the drawing the scene and
# the canvas share. Client only: the dedicated server links none of it,
# and a platform Maul RHI is not built for has no module at all.
if(NOT TARGET rawframe_render)
    return()
endif()

rawframe_module(NAME particles_gpu SOURCES src/emitter_block.cpp src/particles.cpp src/programs.cpp DEPS render particles result base)
rawframe_shader_containers(TARGET rawframe_particles_gpu NAMES billows particle)
