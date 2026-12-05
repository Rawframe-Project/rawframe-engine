# A view's geometry: the eye's
# axes from its aim, and the four verbs between view points and the World,
# perspective and orthographic, from declared camera state alone. The
# scene and the canvas draw by the same geometry. And the local players'
# views as the presentation last derived them, lent by a client host; and
# the tooling endpoint's look onto a preview. Client and tools only.
rawframe_module(NAME view
    SOURCES src/view.cpp src/players.cpp src/typing.cpp src/flight.cpp src/tooling.cpp src/control.cpp src/gizmo.cpp
    DEPS ui world_tooling composition execution diagnostics result base
)

rawframe_module_tests(NAME view SOURCES tests/view_test.cpp tests/players_test.cpp tests/pointing_test.cpp
                       tests/control_test.cpp tests/gizmo_test.cpp)
