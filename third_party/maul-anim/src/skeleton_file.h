// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The skeleton file's layout, shared by its view and its
// builder: kind 1 of the container, its section tags and record sizes.

#ifndef MAUL_ANIM_SRC_SKELETON_FILE_H
#define MAUL_ANIM_SRC_SKELETON_FILE_H

#include <stdint.h>

#define MANI_SKELETON_FORMAT_VERSION 3u

enum
{
    // u16 per bone: the parent, or MANI_NO_BONE.
    maniSkeletonTagParents = 1,
    // u16 per bone: the end of the bone's subtree, exclusive.
    maniSkeletonTagSubtreeEnds = 2,
    // Ten binary32 per bone: translation, rotation (x, y, z, w), scale.
    maniSkeletonTagRests = 3,
    // u64 per bone: maniHash64 of the name from MANI_HASH_INIT.
    maniSkeletonTagNameHashes = 4,
    // u16 per bone: the bones by increasing name hash.
    maniSkeletonTagNameOrder = 5,
    // u32 offset and u32 length per bone, into the name bytes.
    maniSkeletonTagNameSpans = 6,
    // The names' UTF-8 bytes, in bone order, end to end.
    maniSkeletonTagNameBytes = 7,
    // The rests again in the pose's layout (pose_memory.h), so a whole
    // pose at rest is one copy: per group of eight bones, ten rows of
    // eight binary32 (translation x, y, z, rotation x, y, z, w, scale x,
    // y, z), lane k bone 8 g + k; the last group's lanes past the bones
    // hold the identity, as a pose's padding does.
    maniSkeletonTagRestGroups = 8,
};

#define MANI_SKELETON_REST_SIZE 40u
#define MANI_SKELETON_SPAN_SIZE 8u
#define MANI_SKELETON_SECTIONS  8u
// A group of eight bones' rests in the pose's layout.
#define MANI_SKELETON_GROUP_BONES 8u
#define MANI_SKELETON_GROUP_SIZE  320u

// The rest groups' size for a bone count.
static inline uint64_t maniSkeletonRestGroupsSize(uint64_t boneCount)
{
    return (boneCount + MANI_SKELETON_GROUP_BONES - 1) / MANI_SKELETON_GROUP_BONES *
           MANI_SKELETON_GROUP_SIZE;
}

// The identity: maniHash64 over the bone count (u32), the parents, the
// rests, the name spans and the name bytes, in that order. The other
// sections are derived from these (subtree ends from the parents, name
// hashes and order from the names, the rest groups from the rests) and
// checked against them at open, so
// they add nothing to it; a later format version that adds a section not
// derived from these must add it to the identity.
uint64_t maniSkeletonComputeIdentity(uint32_t boneCount, const uint8_t* parents,
                                     const uint8_t* rests, const uint8_t* spans,
                                     const uint8_t* names, uint64_t nameSize);

#endif // MAUL_ANIM_SRC_SKELETON_FILE_H
