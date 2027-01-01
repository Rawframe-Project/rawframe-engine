#pragma once

#include "rawframe/composition/registrar.h"

#include <cstdint>

namespace rawframe::render {

/// Contributes the Runtime-scoped participant `rawframe.render.device`,
/// which asks for the process's one device when it starts, moves
/// its opening on in `present` until it is ready, and lends it as
/// `rawframe.render.device` (`DeviceHolder`). Never in a dedicated server.
/// Without `render.device` it asks for none, and lends none. Where a
/// headset that answered is lent (`rawframe.render.headset`), its
/// runtime makes the device. Where the host
/// lends its windows (`rawframe.window.surfaces`), it waits for the
/// first window's surface before asking, makes each window's surface
/// generation a surface of the device, prepares a window's surface for a
/// frame that draws to it, and logs a summary of them when it stops.
///
/// Configuration keys:
///
///   render.device    which adapters may serve: `hardware` (a GPU), `any` (a
///                    software rasterizer too, where there is no GPU: CI and
///                    tests) or `software`; absent for no device
///   render.adapter   a part of the name of the adapter to draw with, for a
///                    machine with several; one that none has is told in the
///                    log. Without it one with memory of its own goes first
///   render.present   the present policy: `vsync` (the default),
///                    `adaptive_vsync`, `low_latency_vsync`, or `immediate`
///   render.unavailable_says  `true` to end the program where no device could
///                    be had, and to say so in the platform's message box as
///                    it ends for that or for a device that draws no more:
///                    which card, why, and what to try, in the person's
///                    language (`false`). For a program that is nothing
///                    without its view, as a player's client or an editor is
///   render.unavailable_log   the log's file, which that message names (none)
///
/// And the World-scoped participant `rawframe.render.frame`, which
/// owns the frames (`rawframe.render.frames`, frame.h): at the start of each
/// `present` it plans one, at the first window's size where the host lends
/// its windows, else offscreen when `render.offscreen` asks; the bridges
/// that joined (the scene, the canvas) prepare their parts and say they are
/// ready, and the last makes the frame, while the GPU has no more than
/// `render.frames_in_flight` allows. Where a
/// headset is lent and present, each planned frame begins the headset's,
/// paced by its runtime, and the picture is placed into its views' images
/// as well, at their size where no window shows it. Every so
/// often it reads the picture back and counts the pixels drawn over and
/// its colors. It logs a summary when the World stops. Without a device,
/// or without a window or `render.offscreen`, or with no bridge joined, it
/// is idle.
///
///   render.offscreen   `true` to draw offscreen (`false`)
///   render.width       the offscreen picture's width in pixels (1280)
///   render.height      its height (720)
///   render.read_every  one frame in this many is read back (60; 0 for
///                      none, refused beside render.capture and
///                      render.stream, which write what is read back)
///   render.capture     a TGA file the last picture read back that holds
///                      more than one color is written to when the World
///                      stops
///   render.film        an empty folder, or one to make, each picture is
///                      written to as a TGA file, 000000.tga first: one a
///                      step of the Host's time (host.step_rate, which it
///                      needs), from the end of the loading on. The time
///                      stands while a picture lacks something
///   render.film_from   how many of the first are left out (0)
///   render.stream      a file each picture read back is put in, whole
///                      (capture.h's stream file), for an editor showing
///                      them; with render.offscreen, drawn
///                      offscreen though a window is lent
///   render.share       with render.offscreen, a file the textures the
///                      picture is shared through are described in
///                      (capture.h's SharedPictures), where the adapter
///                      shares textures; once the editor's note beside it
///                      says it took them, the picture is no longer read
///                      back for the stream
///   render.leave_out_parts  `true` to go on without a part of the picture
///                      that fails (parts.h), as a player's game does; else
///                      no more frames are made and the Host stops (false)
///   render.refuse_every  the first of every so many frames is made whole and
///                      refused as by a limit of the device, for a test of
///                      what a frame left out leaves behind (0, none)
///   render.tell_frames  after this many frames a record, `frames_made`, is
///                      logged once, for what waits for them however fast
///                      the machine draws. The count begins with the first
///                      whole picture of what is drawn, a scene or a
///                      canvas, or once nothing more of it has come or
///                      been compiled for five seconds (loading.h); a
///                      frame not made since nothing changed counts
///                      (0, none is logged)
///   render.frame_rate  the most frames made a second, as a game's frame
///                      limit (0, as many as the Host's iterations)
///   render.frames_in_flight  how many frames the GPU may have at a time, 1
///                      or 2 (2); always 1 for a headset, for a picture
///                      shared or streamed, and where every frame is read
///                      back
///   render.submitting_beside  `true` to submit a frame on a thread of its
///                      own while the next is begun (where the processor
///                      runs three threads or more); never for a headset
///                      or on a phone
void registerParticipants(composition::ParticipantRegistrar& registrar) noexcept;

inline constexpr std::uint8_t kScopes = composition::scopeBit(composition::LifetimeScope::Runtime) |
                                        composition::scopeBit(composition::LifetimeScope::World);

} // namespace rawframe::render
