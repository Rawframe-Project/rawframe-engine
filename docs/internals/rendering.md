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

`render` owns the process's one device: Maul RHI's instance, the adapter chosen and the device opened on it, lent to the canvas and scene renderers. Nothing else holds a device. Opening is a request answered later, as Maul RHI answers every request, so a client starts and plays before its device is ready. Vulkan draws on Linux and Android, Direct3D 12 on Windows, Metal on Apple's platforms, and WebGPU in the browser. In a headset the device is made by the XR runtime. With no GPU the tests draw on lavapipe, Mesa's CPU rasterizer, and read pixels back. Where `render.pipeline_cache` names a file, the device is made from the driver's pipeline cache an earlier run wrote there, in Maul RHI's envelope, which Maul RHI checks as hostile input and uses only from the same ABI version, driver and adapter; the client writes the cache anew, whole or not at all, as it ends, and its `device_ready` record says what became of the old one (`pipelineCache`).

## Frames and stages

Each Host iteration makes one frame:

1. **Extract** (`presentation_extract`): the CPU halves (`render_canvas`, `render_scene`) copy what they draw out of the World, so the World is free again before any drawing work.
2. **Queue** (`present`): they cull against each view's cameras, order and batch, and queue draws.
3. **Record**: the GPU halves record the queued draws into the frame `render` owns, the scene first, then the canvas, then the UI over both.
4. **Display**: the frame is submitted once and shown on each window's surface.

Textures and meshes are uploaded once, and again when a reload replaces them; a frame's uploads keep within a budget, and what would pass it waits for a later frame. A view whose frames would draw the same picture as before draws nothing, so an idle editor viewport costs no processor.

## Views

A local player sees the game through the camera on their entity, in their region of the window: the game's `layout` lines split the window for local players, and its `aspect` line keeps each view's shape, with bars of a declared color around it. Each player's view is drawn apart and copied into its region, joining the frame when its region is first placed, as a preview's split views do. One frame holds every view it draws, so the device allows each frame 512 passes and 4 MiB of commands (`render::DeviceSettings`), room for four views of a scene like the plaza. A client's `frame_summary` says the most any frame took of each limit (`mostPasses`, `mostCommandBytes` and the others) and the limit its frames came closest to, in percent (`fullestLimit`, `fullestShare`); a frame a limit refused ends the frames with `frame_failed`, whose `limit` names it. A render texture (`rendertexture` lines) is a picture a camera's view is drawn into, every frame or when asked, which a material reads as it reads a texture. Each view's render scale follows its frames: fewer pixels while frames take clearly longer than they should, more once they keep well within it. In a headset each eye is a view of its own.

## The canvas

The canvas draws 2D: sprites (`rawframe.canvas.Sprite`) where their poses put them, tilemaps, particle emitters and trails, culled against the player's camera, put in draw order, and batched by texture into quads. Canvas materials color and light what a sprite shows.

## The scene

The scene draws 3D: models (`rawframe.model`) with a physically based lit model, skinned by a compute pass where animated; a sun with cascaded shadows; clustered point and spot lights with atlas shadows and soft filtering; an image-lit sky and reflection probes; ambient occlusion, screen-space reflections and contact shadows; decals; bloom, motion blur and depth of field; temporal, FXAA and multisampled anti-aliasing; and post-process materials inserted into the chain. Probes are baked offline by `rawframe-bake`.

## Editor viewports

Studio draws its edit viewport in its own frame ([authoring.md](authoring.md#previews-and-running-games)). Its host composes the scene's CPU and GPU halves beside the canvas and the UI, so its one device draws the scene and the window together: `studio` gains `render_scene`, `render_scene_gpu`, `world_runtime`, `world_kest` and `game_content` in `tools/modules.txt`, and the Studio host registers their participants. No runtime reaches `studio`, so no closure changes, and the dedicated server still reaches none of them. The scene's CPU half reads the editor's World through the same client worlds a client lends it, one World and no player, and its camera from the session's view where there is no player's camera.

- **Drawing.** The viewport is a view drawn apart (`render_scene_gpu::TextureView`) at the viewport's pixels times its render scale, and the UI's image in the viewport's rect samples its picture in the same frame, as a material samples a render texture. Split views are four of them. Nothing is read back and nothing is copied on the processor.
- **Frame pacing.** Where a window has a swapchain, Studio's loop waits on it, not on a timer: on Direct3D 12 the swapchain's frame-latency waitable object, on Vulkan present wait, so an iteration begins as the display can take a frame and reads its input as late as it can. Under `render.present = vsync` that is the display's rate; under `immediate`, as fast as frames are made. Each iteration makes at most one frame, as a client's does. A loop with no swapchain to wait on (headless, offscreen or capped by `render.frame_rate`) waits on the host's precise timer ([runtime.md](runtime.md)). An idle viewport draws nothing; while its view moves, a gizmo is dragged or its World changes, it draws every frame.
- **Input.** A camera move, drag or pick read from the window in an iteration is applied to the view before that iteration's extract, so it is in the next frame submitted: no record crosses a process and no picture waits on a stream.
- **Render scale.** An edit view follows its frames as a player's does (`scene.render_scale_percent` and `scene.render_scale_least_percent`, which Studio sets to 50) while it moves, and once it is still it draws one frame at its full scale, so a still viewport is always shown at its own pixels.
- **Playing.** A played client's picture arrives in textures Maul RHI shares between the two processes' devices, a ring of two or three the client draws into and hands over in turn; Studio samples the newest handed over and hands back the ones it did not draw. Neither process waits on the other's fences. Direct3D 12 shares them on every adapter; Vulkan and Metal follow as Maul RHI grants them there, and WebGPU never does.
- **Fallback.** Where a texture cannot be shared (a driver Maul RHI does not share on, lavapipe, no window), a client draws offscreen, reads its frames back and streams them; Studio uploads each picture into the texture it holds when the picture keeps its shape.

Each is measured on a release build of Studio at the viewport's own pixels, 2600 by 1180 on a 3840 by 2160 desktop at 192%, through Direct3D 12 and Vulkan on the workstation's GPU, and reported in Studio's `frame_summary`:

| | empty scene | the plaza |
|---|---|---|
| Edit viewport, `immediate` | 500 frames a second, CPU under 1 ms a frame | 144 frames a second at full scale |
| Edit viewport, `vsync` at 120 Hz | every refresh | every refresh, scale at least 75% while moving |
| Input to photon, edit, `vsync` at 120 Hz | 2 refreshes (17 ms) | 2 refreshes (17 ms) |
| Played picture, shared | the client's rate, 1 Studio frame behind | the client's rate, 1 Studio frame behind |
| Input to photon, played, `vsync` at 120 Hz | the client's own plus 1 Studio frame | the client's own plus 1 Studio frame |

Input to photon is the time from the window's event to the present of the first frame that shows it, read from the device's present timing where the driver reports it and from the frame's completion plus one refresh where it does not. A benchmark in the `full` tier draws both scenes in the edit viewport for a fixed number of frames on lavapipe and fails when the CPU time a frame takes grows past its recorded bound, so a regression is caught without the workstation's GPU.

## Color

Lighting is computed in linear light, in physical units. The picture is tonemapped (AgX, PBR Neutral, or a linear clamp for measuring), graded by tables, and drawn into an sRGB texture, blended in linear light, before display. A window's output mode is chosen from the closed set its surface offers, and reported with the reference white standard-range content is shown at.

## Shaders

Slang is the one first-party GPU language. No shipped program compiles a shader: `tools/gen_shaders.py` compiles each module's shaders offline with the pinned Slang compiler into containers carrying every driver family's code (SPIR-V for Vulkan, WGSL for WebGPU, MSL for Metal, DXIL for Direct3D 12), which are committed. A build embeds only the container its driver reads, so the web client carries no Metal or Direct3D 12 code. Every engine shader's WGSL is compiled by a real browser's WebGPU in the `full` tier.

A fragment shader must read every input it declares: crossed to HLSL for Direct3D 12, an unread input is left out and the rest no longer line up with the vertex stage's outputs. `tools/check_repo.py` enforces it.

## What a server carries

The scene's CPU half is client only. A dedicated server links no rendering, window, UI or audio code; it carries the same components as plain data, which replicate to clients that draw them.
