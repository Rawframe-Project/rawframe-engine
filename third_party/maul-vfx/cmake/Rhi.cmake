# The GPU part, maul-vfx-rhi: a static library beside maul-vfx, its
# kernels run with Maul RHI, found installed or fetched as its release's
# source archive. The core never depends on it.
#
# The archive is taken by its SHA-256, the digest the release's SHA256SUMS
# gives for maul-rhi-VERSION.tar.gz: a tag can move, an archive of that
# digest cannot. A move of the pin sets both.

set(MAUL_VFX_RHI_VERSION 0.52.0)
set(MAUL_VFX_RHI_SHA256 932883a2cca5c5caa2f39b79d75d78cf1be05a7affbba511094e6595d3f9f71b)
find_package(maul-rhi ${MAUL_VFX_RHI_VERSION} QUIET)
if(NOT maul-rhi_FOUND)
    set(MAUL_RHI_BUILD_TESTS OFF)
    set(MAUL_RHI_BUILD_BENCH OFF)
    set(MAUL_RHI_BUILD_SAMPLES OFF)
    set(MAUL_RHI_INSTALL OFF)
    # The part's tests run on its test driver as well as on a device.
    set(MAUL_RHI_TEST_DRIVER ${MAUL_VFX_BUILD_TESTS})
    include(FetchContent)
    # Its files get the time they are unpacked at. With the archive's own,
    # which may lie before the last build, a move of the pin leaves the old
    # release's objects in a build tree that is kept.
    FetchContent_Declare(maul-rhi
        URL "https://github.com/Rawframe-Project/maul-rhi/releases/download/v${MAUL_VFX_RHI_VERSION}/maul-rhi-${MAUL_VFX_RHI_VERSION}.tar.gz"
        URL_HASH SHA256=${MAUL_VFX_RHI_SHA256}
        DOWNLOAD_EXTRACT_TIMESTAMP FALSE)
    FetchContent_MakeAvailable(maul-rhi)
endif()

add_library(maul-vfx-rhi STATIC rhi/src/allocator.c rhi/src/collider_words.c rhi/src/grid_numbers.c
    rhi/src/grids.c rhi/src/kernel_needs.c
    rhi/src/kernels.c rhi/src/mesh_image.c rhi/src/numbers.c rhi/src/record.c rhi/src/records.c
    rhi/src/sim.c rhi/src/sim_cover.c rhi/src/sim_contacts.c rhi/src/sim_events.c rhi/src/sim_gas.c rhi/src/sim_grid.c
    rhi/src/sim_attach.c rhi/src/sim_follow.c rhi/src/sim_liquid.c rhi/src/sim_liquid_gas.c
    rhi/src/sim_frame.c rhi/src/sim_lanes.c rhi/src/sim_mesh.c
    rhi/src/sim_sizes.c rhi/src/sim_plexus.c rhi/src/sim_records.c rhi/src/sim_rigid.c rhi/src/sim_self.c rhi/src/sim_step.c
    rhi/src/sim_spawn.c rhi/src/sim_splat.c rhi/src/sim_surface_gas.c rhi/src/sim_tables.c
    rhi/src/sim_water.c rhi/src/sim_water_sample.c rhi/src/samples.c rhi/src/sim_gas_read.c
    rhi/src/marching_words.c rhi/src/sim_surface_mesh.c)
add_library(maul-vfx-rhi::maul-vfx-rhi ALIAS maul-vfx-rhi)
target_include_directories(maul-vfx-rhi PUBLIC
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/rhi/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)

# The kernel containers are committed as bytes, FOLDER/NAME.container
# (tools/gen_kernels.py), and the build writes each into the C array
# kernels/NAME_container.h under MVFX_KERNEL_HEADERS, which the sources
# include. The target TARGET writes a folder's arrays. clang-tidy reads the
# code and runs nothing, so its trees set MAUL_VFX_KERNEL_BYTES and get the
# first bytes alone: over all 70 MB of rows it took many minutes.
set(MAUL_VFX_KERNEL_BYTES "" CACHE STRING
    "The most bytes of each kernel to write, for a build that is read and never run")
mark_as_advanced(MAUL_VFX_KERNEL_BYTES)
if(MAUL_VFX_KERNEL_BYTES)
    message(STATUS "Kernels cut to ${MAUL_VFX_KERNEL_BYTES} bytes each: no GPU object can be made")
endif()
set(MVFX_KERNEL_HEADERS "${PROJECT_BINARY_DIR}/mvfx-kernels")
function(mvfx_kernel_containers target folder)
    file(GLOB containers CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/${folder}/*.container")
    set(headers "")
    foreach(container IN LISTS containers)
        get_filename_component(name "${container}" NAME_WE)
        set(header "${MVFX_KERNEL_HEADERS}/kernels/${name}_container.h")
        add_custom_command(OUTPUT "${header}"
            COMMAND "${CMAKE_COMMAND}" -DNAME=${name} -DFOLDER=${folder} "-DIN=${container}"
                    "-DOUT=${header}" "-DMOST=${MAUL_VFX_KERNEL_BYTES}"
                    -P "${PROJECT_SOURCE_DIR}/cmake/KernelContainer.cmake"
            DEPENDS "${container}" "${PROJECT_SOURCE_DIR}/cmake/KernelContainer.cmake"
            COMMENT "Writing kernels/${name}_container.h"
            VERBATIM)
        list(APPEND headers "${header}")
    endforeach()
    add_custom_target(${target} DEPENDS ${headers})
endfunction()
mvfx_kernel_containers(mvfx-rhi-kernels rhi/kernels)
add_dependencies(maul-vfx-rhi mvfx-rhi-kernels)
target_include_directories(maul-vfx-rhi PRIVATE "${MVFX_KERNEL_HEADERS}")
target_link_libraries(maul-vfx-rhi PUBLIC maul-vfx maul-rhi::maul-rhi)
set_target_properties(maul-vfx-rhi PROPERTIES LINKER_LANGUAGE C)
maul_apply_flags(maul-vfx-rhi)
mvfx_limit_frames(maul-vfx-rhi)
