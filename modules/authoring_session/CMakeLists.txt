# An authoring session over a game's directory:
# records in, replies out, the scenes it opens kept with their histories,
# and a preview's tooling link. Toolchain only: rawframe-author and Studio
# hold one; no client or server closure contains it.
rawframe_module(NAME authoring_session
    SOURCES src/attach.cpp src/bookmarks.cpp src/cooked_copy.cpp src/cooked_files.cpp src/cooking.cpp src/data_kinds.cpp src/documents.cpp src/extensions.cpp src/files.cpp src/game.cpp src/handles.cpp src/importing.cpp src/host.cpp src/line_client.cpp src/link.cpp src/mcp.cpp src/new_game.cpp src/outbox.cpp src/presence.cpp src/previewing.cpp src/references.cpp src/settings.cpp src/thumbnails.cpp src/asset_references.cpp src/replies.cpp src/session.cpp src/viewing.cpp
    DEPS authoring blockout terrain tilemap scatter sequence cover stand light_volume spline cook animation audio input localization texture mesh material graph ui process world_tooling view network_quic network world_kest kest_library kest content scene schema document execution result base
)

rawframe_module_tests(NAME authoring_session SOURCES tests/viewing_test.cpp tests/link_test.cpp)
if(APPLE AND TEST authoring_session)
    # https://github.com/Rawframe-Project/rawframe-engine/issues/725
    set_tests_properties(authoring_session PROPERTIES LABELS quarantined)
endif()
