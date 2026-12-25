# Wind: the World's own and the air that sources move at a place, a fan's or a
# blast's, by one formula for the picture, for a game's rules and for bodies.
rawframe_module(NAME wind
    SOURCES src/wind.cpp
    DEPS base
)

rawframe_module_tests(NAME wind SOURCES tests/wind_test.cpp)
