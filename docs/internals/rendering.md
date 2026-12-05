# Rendering

How a client draws its mirrored World. The modules are `render` (the one device and its frames), `render_canvas` and `render_canvas_gpu` (2D), `render_scene` and `render_scene_gpu` (3D), `particles` and `particles_gpu`, `view` (what each local player sees), and `material` ([materials.md](materials.md)). Every GPU call goes through Maul RHI, which only these modules include.

## Contents

- [The device](#the-device)
- [Frames and stages](#frames-and-stages)
- [Views](#views)
- [The canvas](#the-canvas)
- [The scene](#the-scene)
- [Editor viewports](#editor-viewports)
- [Color](#color)
- [Shaders](#shaders)
- [What a server carries](#what-a-server-carries)

## The device

`render` owns the process's one device: Maul RHI's instance, the adapter chosen and the device opened on it, lent to the canvas and scene renderers. Nothing else holds a device. Opening is a request answered later, as Maul RHI answers every request, so a client starts and plays before its device is ready. Vulkan draws on Linux and Android, Direct3D 12 on Windows, Metal on Apple's platforms, and WebGPU in the browser. In a headset the device is made by the XR runtime. With no GPU the tests draw on lavapipe, Mesa's CPU rasterizer, and read pixels back. Where `render.pipeline_cache` names a file, the device is made from the driver's pipeline cache an earlier run wrote there, in Maul RHI's envelope, which Maul RHI checks as hostile input and uses only from the same ABI version, driver and adapter; the client writes the cache anew, whole or not at all, as it ends, and its `device_ready` record says what became of the old one (`pipelineCache`). Pipelines are asked for as Maul RHI answers requests: what every frame draws with when the scene renderer is made, each optional effect's when a view first wants it, each material program's when a frame first names it. Where `scene.pipeline_states` names a file, the effects the last run wanted (`render_scene_gpu::PipelineStates`, one canonical text) are asked for as the renderer is made, while the game loads, and this run's are written there as it ends.

## Frames and stages

Each Host iteration makes one frame:

1. **Extract** (`presentation_extract`): the CPU halves (`render_canvas`, `render_scene`) copy what they draw out of the World, so the World is free again before any drawing work.
2. **Queue** (`present`): they cull against each view's cameras, order and batch, and queue draws.
3. **Record**: the GPU halves record the queued draws into the frame `render` owns, the scene first, then the canvas, then the UI over both.
4. **Display**: the frame is submitted once and shown on each window's surface.

Textures and meshes are uploaded once, and again when a reload replaces them; a frame's uploads keep within a budget, and what would pass it waits for a later frame. The runtime reads and draws a compressed texture in BC7, ASTC 4x4 or ETC2 with EAC alpha (`texture::Format`), though the cook writes BC7 alone for now. A device asks for each of those features its adapter has, and a texture whose format it cannot sample is drawn as nothing, never as garbage, and said once (`scene_texture_refused`, naming the texture and its format). A view whose frames would draw the same picture as before draws nothing, so an idle editor viewport costs no processor.

## Views

A local player sees the game through the camera on their entity, in their region of the window: the game's `layout` lines split the window for local players, and its `aspect` line keeps each view's shape, with bars of a declared color around it. Each player's view is drawn apart and copied into its region, joining the frame when its region is first placed, as a preview's split views do. One frame holds every view it draws, so the device allows each frame 512 passes and 4 MiB of commands (`render::DeviceSettings`), room for four views of a scene like the plaza. A client's `frame_summary` says the most any frame took of each limit (`mostPasses`, `mostCommandBytes` and the others) and the limit its frames came closest to, in percent (`fullestLimit`, `fullestShare`); a frame a limit refused ends the frames with `frame_failed`, whose `limit` names it. A render texture (`rendertexture` lines) is a picture a camera's view is drawn into, every frame or when asked, which a material reads as it reads a texture. Each view's render scale follows its frames: fewer pixels while frames take clearly longer than they should, more once they keep well within it. In a headset each eye is a view of its own.

## The canvas

The canvas draws 2D: sprites (`rawframe.canvas.Sprite`) where their poses put them, tilemaps, particle emitters and trails, culled against the player's camera, put in draw order, and batched by texture into quads. Canvas materials color and light what a sprite shows.

## The scene

The scene draws 3D: models (`rawframe.model`) with a physically based lit model, skinned by a compute pass where animated; a sun with cascaded shadows; clustered point and spot lights with atlas shadows and soft filtering; an image-lit sky and reflection probes; ambient occlusion, screen-space reflections and contact shadows; decals; bloom, motion blur and depth of field; temporal, FXAA and multisampled anti-aliasing; and post-process materials inserted into the chain. Probes are baked offline by `rawframe-bake`.

## Editor viewports

Studio's edit viewport is drawn in Studio's own frame, from an editor's World kept in Studio's process beside the session: a view of session state needs no server, so it needs no readback, no CPU copies and no second process. A played game, and a scene edited at a host joined, are shown from a second process: a hidden client draws offscreen, reads each frame back and streams it, and Studio copies, uploads and draws it ([authoring.md](authoring.md#previews-and-running-games)), which holds a 2600 by 1180 viewport near 60 frames a second on the workstation. A played game keeps its server and client, and where the adapter shares textures its picture crosses between the processes as a shared texture rather than as bytes, as below.

The module graph allows it: `studio` may depend on `render_scene`, `render_scene_gpu`, `world_runtime`, `world_kest`, `world_replication`, `world_animation`, `physics2d`, `physics3d` and `game_content`, the parts of an opened game's own composition, which Studio starts when a game opens and stops when it closes, its tooling answered to the authoring session in the same process with no socket; and the Studio host on `render_scene`, `render_scene_gpu` and `particles_gpu` (`tools/modules.txt`). No runtime reaches `studio`, so no closure changes, and Maul RHI stays behind the rendering modules. The parts land one by one, each saying here how it works as it does: the scene drawn from an editor's World with no player into the viewport's rect, frames paced on the window's swapchain where it has one, and a played game's picture shared between the processes, then the time from Play to the first played frame and Studio's memory while playing plaza measured and recorded, and a device lost in the viewport shown there for the author to reopen it.

The first is in place. A World with no player, an editor's, is seen from where the preview camera looks (`view::PreviewCamera`), with the marks, outlines and split views a player's preview has. Placed in a part of the frame (`PreviewCamera::placeIn`, fractions of the frame's width and height), the preview is drawn there as a split-screen player's view is drawn in its region: its split views and a game's own regions divide that part, and the rest of the frame is cleared to the color the editor names. Studio runs the opened game's set in a composition of its own lent Studio's frames, so the scene is recorded first in Studio's own frame; each iteration it places the preview in the viewport's rect and clears around it to the window's fill, and its panels, drawn over, leave that rect unpainted while the scene is drawn there. What lands on the viewport is read in the iteration's `ingress` and steers the camera (`view::PreviewControl`), which is flown before the scene is extracted, so a flight shows in the frame it was read for.

The gizmo drawn on what an author chose has one definition, `view/gizmo.h`, for its drawing (`render_scene`) and its picking (`authoring_session`) alike. Until each moves onto it, both still draw and pick the older mark of three axes and a ring. It has three tools' parts: Move's arrows, plane squares and center box; Rotate's ring about each axis; and Scale's cube-ended axes and center. Its shapes are in gizmo units, an axis one long, and `gizmoScale` makes a unit a fixed share of the view's height where the gizmo stands, so it keeps its size on the screen. `gizmoPick` gives the part a ray picks within a reach of the shapes: a cone or a cube before a plane's square, the center, a shaft, and a ring. `gizmoSeen` leaves out an arrow or a cube along the line of sight and a square seen edge-on, in drawing and picking alike.

The device's half of the shared picture is in place. Where the adapter shares textures with other processes (`AdapterDescription::sharedTextures`: Direct3D 12, and Vulkan drivers with external memory and timeline semaphores, not lavapipe), `Device::share` makes a texture whose frames place their picture into it (`FrameTarget::images`), and `Device::describe` gives what another process opens it from (`render::SharedTexture`, crossing as 100 bytes, `bytesOf`), with handles of the maker's own that the other process takes into its own (`DuplicateHandle` from the child Studio started on Windows, `pidfd_getfd` on Linux) and `closeHandles` closes. The two devices take turns on it, the maker's first: a frame places into it only in its own turn (`Device::sharedReady`), so it never waits on the other process, and hands it over once placed; the other side's `Device::openShared` opens it, samples or copies it in its turn and hands it back. A description and the handles it names are the client's word, untrusted as anything another process sends: Studio reads it with `sharedOf`, which takes only the exact bytes `bytesOf` writes, takes from the child it started only the two handles it names (`process::Child::takeHandle`), and opens the texture with `openShared` from those handles of its own, never from the numbers the client wrote: Maul RHI checks a handle's kind, not whose it is, and a number the client wrote may name a handle Studio already holds. There Maul RHI refuses another driver or adapter, a size or format the device does not take, a handle of another kind, and memory that does not match the description. Studio closes the handles it took whatever the outcome, and a description it refuses leaves the picture coming through the stream. The client's half is in place too. Drawn offscreen with `render.share` naming a file, a client whose adapter shares textures makes two at the picture's size and describes them there (`render::SharedPictures`, a generation new each time they are made anew at another size), and places each frame's picture into one in its turn. The editor holds the newest it was given and hands the other back as it shows a newer one, so neither side waits on the other. Until the editor's note beside the file (`.taken`) names the generation, the picture is still read back and streamed, and placed only into a texture in the client's turn, so an editor that cannot open them is shown the stream; once it does, the client closes its handles, reads nothing back, and makes no frame while the editor holds both. The client says how it went as it stops (`frame_share`: frames shared, plans left while the editor held both, generations, whether they were taken, and why sharing was refused, if it was). Studio's half is in place as well. Where Studio's own adapter shares textures, it gives the viewport's client `render.share` beside `render.stream`, and once the stream has given the start screen's tile (`studio::kSharedAfter` pictures) it follows the file with `render::SharedPicturesReader`: each new generation opened from handles it took from the client (`Play::takeHandle`), the note written, and each iteration a texture newly given made the one shown and the one shown before handed back by Studio's next frame (`Device::handOver`). The viewport's image is then drawn from the texture where it is (`ui::UiFrames::deviceImage`, lent to the UI's frame by `render_canvas_gpu`), so the picture is neither read back, copied nor uploaded. A refused generation leaves the stream, and Studio's `viewported` record says how many shared pictures it showed and why the last refused generation was refused.

The targets they are measured against, on a release build of Studio at the viewport's own pixels, 2600 by 1180 on a 3840 by 2160 desktop at 192%, through Direct3D 12 and Vulkan on the workstation's GPU:

| Target | empty scene | the plaza |
|---|---|---|
| Edit viewport, presenting immediately | 500 frames a second, CPU under 1 ms a frame | 144 frames a second at full scale |
| Edit viewport, vsync at 120 Hz | every refresh | every refresh, scale at least 75% while moving |
| Input to photon, edit, vsync at 120 Hz | 2 refreshes (17 ms) | 2 refreshes (17 ms) |
| Played picture, shared | the client's rate, 1 Studio frame behind | the client's rate, 1 Studio frame behind |
| Input to photon, played, vsync at 120 Hz | the client's own plus 1 Studio frame | the client's own plus 1 Studio frame |

Input to photon is the time from the window's event to the present of the first frame that shows it. On lavapipe the edit viewport is measured in the `full` tier (`studio_viewport_paces`): Studio opens plaza's gate, its camera is flown by right-drags on the viewport, and as the edited game closes Studio says how its viewport kept up (`edited_viewport_pace`): each iteration's time from its start to its end, and each flight from the input read to the frame that shows it, submitted and done (`render::FramePace`). On the workstation an iteration takes a median 23 ms there, and a flight is submitted in the iteration that read it and done by a median 26 ms; the test fails at four times that. The rows above are the GPU's, measured by hand.

## Color

Lighting is computed in linear light, in physical units. The picture is tonemapped (AgX, PBR Neutral, or a linear clamp for measuring), graded by tables, and drawn into an sRGB texture, blended in linear light, before display. A window's output mode is chosen from the closed set its surface offers, and reported with the reference white standard-range content is shown at.

## Shaders

Slang is the one first-party GPU language. No shipped program compiles a shader: `tools/gen_shaders.py` compiles each module's shaders offline with the pinned Slang compiler into containers carrying every driver family's code (SPIR-V for Vulkan, WGSL for WebGPU, MSL for Metal, DXIL for Direct3D 12), which are committed. A build embeds only the container its driver reads, so the web client carries no Metal or Direct3D 12 code. Every engine shader's WGSL is compiled by a real browser's WebGPU in the `full` tier.

A fragment shader must read every input it declares: crossed to HLSL for Direct3D 12, an unread input is left out and the rest no longer line up with the vertex stage's outputs. `tools/check_repo.py` enforces it.

## What a server carries

The scene's CPU half is client only. A dedicated server links no rendering, window, UI or audio code; it carries the same components as plain data, which replicate to clients that draw them.
