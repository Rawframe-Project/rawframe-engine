# World replication: component codecs, the
# mapping, state, and input payloads, and the server and client replication
# that turns committed World state into state datagrams and input datagrams
# into World input. Owns NetEntityId.
rawframe_module(NAME world_replication
    SOURCES src/bots_participant.cpp src/changed_rows.cpp src/checksum.cpp src/client.cpp src/codec.cpp src/due_slots.cpp src/hanging.cpp src/input_clock.cpp src/interpolation.cpp src/joining.cpp src/kept.cpp src/local_view.cpp src/participants.cpp src/prediction.cpp src/publish.cpp src/records.cpp src/server.cpp
        src/shown_clock.cpp src/shown_instead.cpp src/waiting.cpp
    DEPS game_content world_runtime network world composition schema execution diagnostics result base
)

rawframe_module_tests(NAME world_replication SOURCES tests/checksums_test.cpp tests/effects_test.cpp tests/local_view_test.cpp
                      tests/prediction_test.cpp tests/records_test.cpp)
rawframe_module_fuzz(NAME world_replication TARGET records SEEDS tests/seeds SOURCES tests/fuzz_records.cpp)
