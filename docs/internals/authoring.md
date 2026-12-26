# Authoring

A game is made without Studio. Every change to an authored document is one of a closed set of typed operations, run the same way by a command line, an agent, a test or Studio. The modules are `scene` (scene documents), `authoring` (deltas, transactions, histories and operations), `authoring_session` (a session holding a game open, shared over QUIC and offered over MCP), `world_tooling` (a running game's tooling endpoint) and `studio` (the editor). No runtime's closure reaches any of them ([overview.md](overview.md#closures)).

## Contents

- [Documents](#documents)
- [Operations, deltas and transactions](#operations-deltas-and-transactions)
- [Histories](#histories)
- [Sessions](#sessions)
- [Agents](#agents)
- [Sharing a session](#sharing-a-session)
- [Previews and running games](#previews-and-running-games)
- [Studio](#studio)

## Documents

Authored sources are text: scenes, prefabs, UI documents and styles, materials, animation documents, action sets, mixers and sounds, string tables, blockouts, terrains, tilemaps, scatters, covers, splines and sequences, each in one canonical form, so the same meaning always gives the same bytes, diffs stay small and merges are meaningful. Binary data appears only where it is a natural external source (a PNG, a glTF, a WAVE) or a cooked artifact. A checkout may end a source's lines with CRLF, as Git does on Windows where it is told to: whoever reads a file of the sources takes that out first (`document/source_text.h`), so the document, its cook and the fingerprint peers compare are the same as with LF. What a tool writes ends its lines with LF. Preview state is never source truth.

A scene's entities are named by a `SourceEntityId`, stable across edits; their components are keyed by type and recorded with the layout mark they were authored against, so a scene written against an older layout of a component can be migrated (`rawframe-author migrate`), field by field, or refused naming what does not carry over. Nothing is silently dropped.

## Operations, deltas and transactions

Operations are the only public way to change an authored document: create, rename, reparent and delete entities, add and remove components, set fields, instance prefabs, and the like, each listed with its arguments by `authoring.describe`. They address what they change by identity: an entity by its `SourceEntityId`, a component by its type, a field by its name in the component's layout. A game's `field` lines add hints (ranges, units, colors, value names, asset kinds) that an editor shows and an agent reads; an operation may still set any value the field's type holds.

Each operation decomposes into **deltas**: one slot of a document, its value before and after, both complete and explicit, so a delta applies forward or backward with nothing but itself, and a journal of them persists as it stands. The kinds are closed (create and destroy a node, reorder, set a field and the rest). Deltas are staged in a **transaction** bound to the document generation it read; a transaction against a changed document is refused as a conflict, never merged blindly. Between processes, a document's generation is its content digest, which a request's `expects` names.

## Histories

Each document keeps its history: entries oldest first, an undo point, where the saved document stands among them, and eviction by named limits, redo first, then oldest. Undo and redo put back the selection and the view from around the change they undo. Each entry has an author, and undo is per author: an author's undo takes back that author's latest change. Choosing and viewing never make a document dirty.

## Sessions

An authoring session reads a game once and keeps its documents open with their histories between requests. It speaks records, one JSON object a line each way, the same request, query and discovery documents the one-shot verbs take. `rawframe-author session <game>` holds one on standard input and output; Studio holds one in its own process and speaks exactly the same records, so Studio can do nothing a session client cannot. Each change is written to its file as it commits, whole, by rename. Long operations (cooking, importing) report progress and can be cancelled.

## Agents

`rawframe-author mcp` offers a session over the Model Context Protocol: every operation `authoring.describe` lists is a tool named for it, and so are the session's own verbs an agent needs (the catalog and assets, undo and redo, history, a new scene, batches, cooking, importing). The bridge only translates: each call becomes one session record and its reply the call's result, and the tools are read from the session's own discovery, never listed a second time, so an agent gains no operation a session client lacks and loses none.

## Sharing a session

A shared session is one session several collaborators speak to over QUIC, on its own application protocol (`rawframe-authoring-v1`), with the host ordering every record as it arrives. A collaborator's hello names a token the host's owner issued, which holds a name and grants (`read`, `edit`, `cook`, `play`, `claim`); a record its token does not grant is refused, and a record's author is the token's name, so no collaborator acts as another. After a record changes a document every other collaborator is told and reads it again from the host, the documents' only holder; presence and claims are broadcast at most ten times a second. A record is at most 16 MiB in either direction, and a hello, all that one who is not admitted yet may send, 8 KiB. An answer past that is refused with `limit_exceeded` and the change it answered is done; a record that comes while the answers before it are not taken is refused before anything is done. A connection takes far less at a time and ends when it is handed more, so what each side says waits with it (`Outbox`) and goes in pieces, and what the other has not read yet waits with its sender, held by QUIC's flow control (`ProviderProfile::receivingWaits`). A collaborator for whom something waits is disconnected once half a minute goes by without room for another 64 KiB of it, so a slow line stays, and of who is present only the last word waits. A token removed from the tokens file disconnects its holder at once.

## Previews and running games

A running client or server can serve a tooling endpoint ([../operations/debugging.md](../operations/debugging.md#a-running-game)). The profiler, network panel and live World read it, and so does a played game's preview: the view each scene is told or stepped to is shown there, edits to a scene reach the running World as the difference between what it authored and what it authors now, and the played game's pictures and input pass through the editor's viewport. A preview splits into up to four views, its window's halves or quarters (`authoring.split`), each another look at the scene, with no setting made ahead in the client. A host that runs the previewed game in its own process, as Studio runs the game it edits, cannot wait on a socket for it: the endpoint answers only in the game's phases, which the waiting thread runs. Such a host lends the game `rawframe.tooling.direct` (`world_tooling/direct.h`), through which the tooling participant answers the same records with the same handling and grants, at once and with no token, and gives its session an opener that reaches the preview so (`ToolingLink::direct`). A client in the process is never granted `debug`, since a stop would hold the thread that asks.

Editing and playing hold different Worlds, and Studio is moving to show them two ways ([rendering.md](rendering.md#editor-viewports)):

- **Editing** is a view of session state, so where Studio holds the session it is drawn in Studio's process. The game opened runs as an editor's World (`world.edited`: only the systems that run while editing tick, so nothing plays) in a composition of its own (`rawframe.studio.edited_game`), built from the game's cooked content and its scenes, which Studio starts as the edit view opens and stops whole as it closes. A committed change reaches it as it reaches a running server's World: the session writes the scene, and the World takes the difference between what it authored and what it authors now, its sources looked at ten times a second. Handing the difference over in memory is to come, and so are the same differences sent over a shared session's connection to a collaborator's own Studio. The scene is drawn into the viewport's rect of Studio's own frame, with no readback and no second process. The session's preview reaches that composition's tooling directly, in the same process (`ToolingLink::direct`, granted inspect, view and run), as it would a client's and a server's endpoints, so picks, marks and run and step go the same way, and the camera is flown by what lands on the viewport in the frame that input is read for ([rendering.md](rendering.md#editor-viewports)). A drag is shown the same way, without the scene: each iteration Studio reads the pointer, works out where the drag puts what it holds, and marks it there with that entity held (`authoring.mark`'s `held`, which the session hands the preview as `tooling.hold`). The preview's renderer draws the entity there until its World puts it there or moves it anywhere else, and the World is not changed. When the drag is let go, Studio writes the scene once, and the hold ends when the World takes that edit, wherever the edit puts it, so an undo or another edit after it is drawn. A pick that comes before the preview's next answer says nothing of its presses (`clicks` null), so a preview in another process slower than the picks does not end a drag. A drag called off writes nothing and lets go of the hold at once.
- **Playing** is a game, so a server decides it: Play starts a server and a client, admitted as any player is. Their picture is to reach Studio's viewport through textures the two processes share on the GPU, with input sent to the client as it arrives; the client's own window stays an option.

A played client is drawn offscreen. Where Studio's adapter shares textures, its picture is placed into two textures it shares with Studio and drawn from there ([rendering.md](rendering.md#editor-viewports)). Otherwise, and until Studio has opened them, it is read back each frame (`render.read_every`) and written whole to a picture stream Studio reads, bounded by `render.frame_transfer_mib`, and so is the edit view of a scene played as cooked at a host joined. The stream stays where a texture cannot be shared: a test drawing on lavapipe, a headless session, a driver that does not share.

## Studio

Studio is a convenience over the session: a window drawn by the engine's own UI renderer, whose panels speak session records and tooling requests. Its surfaces (panels, viewport modes, toolbar commands and the rest) are listed in `modules/studio/src/surfaces.h`, each with the headless path it stands on, and `tools/check_repo.py` refuses a surface without one, as it refuses a table over its budgets (fourteen panels, eight viewport modes, ten toolbar commands). Studio extensions are Kest programs (`rawframe.studio`) run untrusted by the session, adding commands; there is no visual scripting and no editor-only form of a game.
