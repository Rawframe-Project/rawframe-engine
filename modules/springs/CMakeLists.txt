# Springs as a figure is drawn with them: the chains an `animation.springs` document
# names, moved behind its pose from picture to picture. Client only: what they do is
# seen and never simulated, so the dedicated server links none of this. Maul Anim,
# which moves them, is linked privately, so no header above this module can include it.
rawframe_module(NAME springs
    SOURCES src/springs.cpp
    DEPS animation result base
)
target_link_libraries(rawframe_springs PRIVATE maul-anim)

rawframe_module_tests(NAME springs SOURCES tests/springs_test.cpp)
