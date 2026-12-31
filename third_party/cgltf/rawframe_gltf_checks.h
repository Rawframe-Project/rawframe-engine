/* Checks Rawframe makes of a glTF that cgltf does not, before cgltf reads
 * its accessors, and the reading of one that may be sparse. This file and rawframe_gltf_checks.c are ours, kept beside
 * cgltf's implementation so every importer that reads glTF shares them. */
#ifndef RAWFRAME_GLTF_CHECKS_H
#define RAWFRAME_GLTF_CHECKS_H

#include "cgltf.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The most objects and arrays inside one another in a glTF's text, and the
 * most nodes from one of a scene's down to another below it. */
#define RAWFRAME_GLTF_MOST_NESTED 128
#define RAWFRAME_GLTF_MOST_NODES_DEEP 1024

/* Whether the text of a glTF or .glb file is one value of JSON (RFC 8259) that
 * nests no deeper than that; white space, or a null character and anything,
 * may follow it. Control characters in strings are let through. Run on the
 * file's bytes before cgltf_parse. */
int rawframe_gltf_text_is_json(const void* source, cgltf_size size);

/* The first node that stands deeper than that, or NULL where none does. Run
 * before cgltf_validate. */
const cgltf_node* rawframe_gltf_deep_node(const cgltf_data* data);

/* Whether every accessor's data, and every sparse accessor's indices and
 * values, starts at an address that is a multiple of its component's size,
 * with a buffer view stride that is one too, as glTF 2.0 requires of the
 * offsets. cgltf reads accessor data through pointers of the component's
 * type, so data that is not aligned would be read misaligned. Run after
 * cgltf_load_buffers and before cgltf_validate or any read. */
int rawframe_gltf_accessors_aligned(const cgltf_data* data);

/* Whether every buffer view lies in its buffer and every accessor's data in
 * its view, and so a sparse accessor's indices and values. cgltf_validate
 * asks the same by sums and products that wrap round for a count as large as
 * a file may name, and reads through a sparse accessor's indices as it does.
 * A sparse accessor's values are packed tightly, as glTF 2.0 says, and only a
 * read that takes them so is bounded by this: cgltf_accessor_unpack_floats
 * goes through them by the stride of the data they replace. Run after
 * cgltf_load_buffers and before cgltf_validate or any read. */
int rawframe_gltf_accessors_fit(const cgltf_data* data);

/* A file may have 2^30 indices gone through in all, those of its sparse
 * accessors and of its primitives. Run before cgltf_validate, which goes
 * through them. */
int rawframe_gltf_indices_few(const cgltf_data* data);

/* Whether every sparse accessor's indices rise strictly and stay below its
 * count, as glTF 2.0 requires, so that there are never more of them than
 * elements. Run after the three above and before cgltf_validate. */
int rawframe_gltf_sparse_rises(const cgltf_data* data);

/* The floats of an accessor's elements from `first` on, `count` of them, with
 * those that a sparse accessor replaces put in. `out` has room for all their
 * components. Nought where they are not there or cannot be read, and then
 * `out` holds nothing of use. The checks above come first: the first of the
 * sparse ones asked for is found by halves, since they rise. */
int rawframe_gltf_read_floats(const cgltf_accessor* accessor, cgltf_size first, cgltf_size count, cgltf_float* out);

#ifdef __cplusplus
}
#endif

#endif
