# World: entity identity, archetype
# storage, queries, command buffers, and the simulation schedule.
rawframe_module(NAME world
    SOURCES
        src/archetype.cpp
        src/column_query.cpp
        src/command_buffer.cpp
        src/lifecycle.cpp
        src/persistent.cpp
        src/queues.cpp
        src/random.cpp
        src/schedule.cpp
        src/time.cpp
        src/world.cpp
    DEPS schema execution diagnostics result base
)

rawframe_module_tests(NAME world SOURCES
    tests/column_query_test.cpp
    tests/command_buffer_test.cpp
    tests/persistent_test.cpp
    tests/query_test.cpp
    tests/queues_test.cpp
    tests/random_test.cpp
    tests/schedule_test.cpp
    tests/world_test.cpp
)
