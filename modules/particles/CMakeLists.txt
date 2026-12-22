# Particles, trails, and beams on a client: the component
# triad as C++ reads it, and one view's accounting of them from frame to
# frame, which the scene and the canvas both draw through. Client only: the
# dedicated server carries the components as plain values and links none of
# this. Maul VFX, which simulates the particles, is linked privately, so no
# header above this module can include it.
rawframe_module(NAME particles
    SOURCES src/body.cpp src/effect.cpp src/particles.cpp src/playback.cpp src/ribbons.cpp src/shades.cpp src/simulation.cpp
    DEPS vfx world diagnostics result base
)
target_link_libraries(rawframe_particles PRIVATE maul-vfx)

rawframe_module_tests(NAME particles SOURCES tests/body_test.cpp tests/particle_test.cpp tests/playback_test.cpp tests/ribbon_test.cpp tests/shades_test.cpp)
