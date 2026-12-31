#include "rawframe_gltf_checks.h"

#include <stdint.h>
#include <string.h>

int rawframe_gltf_nests_shallow(const void* source, cgltf_size size) {
    const char* text = (const char*)source;
    /* A .glb file: its header, then its first chunk's, which holds the text. */
    if (size >= 20 && memcmp(text, "glTF", 4) == 0) {
        uint32_t length = 0;
        memcpy(&length, text + 12, sizeof(length));
        text += 20;
        size = length < size - 20 ? length : size - 20;
    }
    cgltf_size depth = 0;
    int quoted = 0;
    for (cgltf_size i = 0; i < size && text[i] != '\0'; ++i) {
        if (quoted) {
            if (text[i] == '\\') {
                ++i;
            } else if (text[i] == '"') {
                quoted = 0;
            }
        } else if (text[i] == '"') {
            quoted = 1;
        } else if (text[i] == '{' || text[i] == '[') {
            if (++depth > RAWFRAME_GLTF_MOST_NESTED) {
                return 0;
            }
        } else if ((text[i] == '}' || text[i] == ']') && depth > 0) {
            --depth;
        }
    }
    return 1;
}

const cgltf_node* rawframe_gltf_deep_node(const cgltf_data* data) {
    for (cgltf_size i = 0; i < data->nodes_count; ++i) {
        const cgltf_node* above = &data->nodes[i];
        for (int depth = 0; above != NULL; ++depth) {
            if (depth == RAWFRAME_GLTF_MOST_NODES_DEEP) {
                return &data->nodes[i];
            }
            above = above->parent;
        }
    }
    return NULL;
}

/* The bytes of one component, or nought for a type cgltf_validate refuses. */
static cgltf_size component_size(cgltf_component_type type) {
    switch (type) {
    case cgltf_component_type_r_8:
    case cgltf_component_type_r_8u:
        return 1;
    case cgltf_component_type_r_16:
    case cgltf_component_type_r_16u:
        return 2;
    case cgltf_component_type_r_32u:
    case cgltf_component_type_r_32f:
        return 4;
    default:
        return 0;
    }
}

/* Whether data in `view` at `offset` is aligned to `size`. No view, no
 * loaded data, or a type of no size reads nothing through such a pointer. */
static int aligned(const cgltf_buffer_view* view, cgltf_size offset, cgltf_size size) {
    if (view == NULL || size == 0) {
        return 1;
    }
    const uint8_t* const base = cgltf_buffer_view_data(view);
    if (base == NULL) {
        return 1;
    }
    return ((uintptr_t)base + offset) % size == 0 && view->stride % size == 0;
}

int rawframe_gltf_accessors_aligned(const cgltf_data* data) {
    for (cgltf_size i = 0; i < data->accessors_count; ++i) {
        const cgltf_accessor* const accessor = &data->accessors[i];
        const cgltf_size size = component_size(accessor->component_type);
        if (!aligned(accessor->buffer_view, accessor->offset, size)) {
            return 0;
        }
        if (accessor->is_sparse) {
            const cgltf_accessor_sparse* const sparse = &accessor->sparse;
            if (!aligned(sparse->indices_buffer_view, sparse->indices_byte_offset,
                         component_size(sparse->indices_component_type)) ||
                !aligned(sparse->values_buffer_view, sparse->values_byte_offset, size)) {
                return 0;
            }
        }
    }
    return 1;
}

/* Whether `count` elements of `size` bytes, `stride` apart from `offset` on,
 * lie in `view`. Nothing here is added or multiplied before it is known to
 * fit. No elements read nothing, and a size of nought is of a type that
 * cgltf_validate refuses. */
static int holds(const cgltf_buffer_view* view, cgltf_size offset, cgltf_size stride, cgltf_size size,
                 cgltf_size count) {
    if (view == NULL || count == 0 || size == 0) {
        return 1;
    }
    if (offset > view->size || size > view->size - offset) {
        return 0;
    }
    return stride != 0 && count - 1 <= (view->size - offset - size) / stride;
}

int rawframe_gltf_accessors_fit(const cgltf_data* data) {
    for (cgltf_size i = 0; i < data->buffer_views_count; ++i) {
        const cgltf_buffer_view* const view = &data->buffer_views[i];
        if (view->buffer != NULL &&
            (view->offset > view->buffer->size || view->size > view->buffer->size - view->offset)) {
            return 0;
        }
    }
    for (cgltf_size i = 0; i < data->accessors_count; ++i) {
        const cgltf_accessor* const accessor = &data->accessors[i];
        const cgltf_size size = cgltf_calc_size(accessor->type, accessor->component_type);
        if (!holds(accessor->buffer_view, accessor->offset, accessor->stride, size, accessor->count)) {
            return 0;
        }
        if (accessor->is_sparse) {
            const cgltf_accessor_sparse* const sparse = &accessor->sparse;
            const cgltf_size index = cgltf_component_size(sparse->indices_component_type);
            if (!holds(sparse->indices_buffer_view, sparse->indices_byte_offset, index, index, sparse->count) ||
                !holds(sparse->values_buffer_view, sparse->values_byte_offset, size, size, sparse->count)) {
                return 0;
            }
        }
    }
    return 1;
}
