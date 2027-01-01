# Maul3D, vendored at the exact revision recorded in
# docs/operations/dependencies.md. This file is ours; everything else in this
# directory is Maul3D's own, unchanged. Built the way Maul3D's CMake builds its
# static library: C23 with the flags its determinism contract depends on, AVX2
# and FMA kernels on x64 (every backend gives the same bits), and the CPU check
# compiled without them, its public header first, so it can refuse on a CPU
# that lacks them.
add_library(rawframe_maul3d_vendor STATIC
    src/allocator.c
    src/body.c
    src/body_motion.c
    src/body_read.c
    src/body_sleep.c
    src/body_state.c
    src/broad_phase.c
    src/bullets.c
    src/character.c
    src/contact_ahead.c
    src/contact_kernel.c
    src/contact_mass.c
    src/contact_meet.c
    src/contact_prepare.c
    src/contact_seams.c
    src/contact_solver.c
    src/contact_surface.c
    src/contact_update.c
    src/continuous.c
    src/core.c
    src/destruction.c
    src/diff.c
    src/distance.c
    src/distance_joint_params.c
    src/draw.c
    src/dynamic_tree.c
    src/fast_bodies.c
    src/format_layout.c
    src/fpenv.c
    src/further.c
    src/generic_joint_params.c
    src/hash.c
    src/heightfield_paint.c
    src/heightfield_window.c
    src/hull.c
    src/hull_sat.c
    src/integrate.c
    src/island.c
    src/joint.c
    src/joint_create.c
    src/joint_distance.c
    src/joint_gear.c
    src/joint_generic.c
    src/joint_lanes.c
    src/joint_lever.c
    src/joint_motor.c
    src/joint_order.c
    src/joint_parallel.c
    src/joint_params.c
    src/joint_prismatic.c
    src/joint_pulley.c
    src/joint_revolute.c
    src/joint_row.c
    src/joint_solver.c
    src/joint_spherical.c
    src/joint_weld.c
    src/joint_wheel.c
    src/journal.c
    src/journal_replay.c
    src/journal_replay_actors.c
    src/journal_replay_joints.c
    src/journal_replay_shapes.c
    src/kept_contact.c
    src/key_sort.c
    src/manifold.c
    src/manifold_mesh.c
    src/manifold_voxel.c
    src/math_functions.c
    src/mesh_bvh.c
    src/mesh_dense.c
    src/mesh_weld.c
    src/misuse.c
    src/motor_joint_params.c
    src/mover.c
    src/mover_exit.c
    src/mover_plane.c
    src/mover_solve.c
    src/moving.c
    src/narrowphase.c
    src/pair_list.c
    src/pair_rank.c
    src/pair_search.c
    src/parallel.c
    src/query.c
    src/query_proxy.c
    src/quickhull.c
    src/ray_hull.c
    src/ray_seam.c
    src/raycast.c
    src/replay.c
    src/rigid_flow.c
    src/rigid_flow_wide.c
    src/shape.c
    src/shape_bounds.c
    src/shape_cast.c
    src/shape_create.c
    src/shape_data.c
    src/shape_mass.c
    src/shape_params.c
    src/shape_state.c
    src/snapshot.c
    src/snapshot_bounds.c
    src/snapshot_header.c
    src/snapshot_links.c
    src/snapshot_mass.c
    src/snapshot_values.c
    src/snapshot_walk.c
    src/softbody.c
    src/softbody_answer.c
    src/softbody_contact.c
    src/softbody_cull.c
    src/softbody_edges.c
    src/softbody_hold.c
    src/softbody_pairs.c
    src/softbody_push.c
    src/softbody_solver.c
    src/softbody_spin.c
    src/solver.c
    src/solver_math.c
    src/spherical_joint_params.c
    src/state_check.c
    src/state_prefix.c
    src/state_table.c
    src/step_scratch.c
    src/submerged.c
    src/tree_rebuild.c
    src/triangle_contact.c
    src/vehicle.c
    src/vehicle_drivetrain.c
    src/voxel.c
    src/voxel_coverage.c
    src/voxel_fracture.c
    src/voxel_patch.c
    src/water.c
    src/wheel_joint_params.c
    src/world.c
    src/world_events.c
    src/world_hash.c
    src/world_state.c
    src/world_stats.c
)
add_library(rawframe_maul3d_cpu OBJECT src/cpu.c)
target_sources(rawframe_maul3d_vendor PRIVATE $<TARGET_OBJECTS:rawframe_maul3d_cpu>)
add_library(maul3d::maul3d ALIAS rawframe_maul3d_vendor)
target_include_directories(rawframe_maul3d_vendor PUBLIC include PRIVATE src)
target_include_directories(rawframe_maul3d_cpu PRIVATE include src)
if(MSVC)
    target_compile_options(rawframe_maul3d_cpu PRIVATE /FImaul3d/base.h)
else()
    target_compile_options(rawframe_maul3d_cpu PRIVATE -include maul3d/base.h)
endif()
foreach(target rawframe_maul3d_vendor rawframe_maul3d_cpu)
    set_target_properties(${target} PROPERTIES C_STANDARD 23 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF
                                                C_VISIBILITY_PRESET hidden)
    # Maul3D's own warnings, but not -Werror: a new compiler's new warning
    # in code we do not edit must not stop the engine building.
    rawframe_gnu_options(${target} PRIVATE -ffp-contract=off -fno-fast-math -fno-unsafe-math-optimizations
                                             -fno-math-errno -Wall -Wextra)
    # clang-cl takes C23 from Clang's own spelling, as Maul3D's CMake gives it.
    if(MSVC)
        target_compile_options(${target} PRIVATE $<$<COMPILE_LANGUAGE:C>:/clang:-std=c23>)
    endif()
endforeach()
if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64" AND RAWFRAME_GNU_OPTIONS)
    rawframe_gnu_options(rawframe_maul3d_vendor PRIVATE -mavx2 -mfma)
    target_compile_definitions(rawframe_maul3d_vendor PRIVATE MAUL3D_BUILT_FOR_AVX2=1)
    target_compile_definitions(rawframe_maul3d_cpu PRIVATE MAUL3D_BUILT_FOR_AVX2=1)
endif()
target_link_libraries(rawframe_maul3d_vendor PUBLIC ${RAWFRAME_MATH_LIBRARY})
