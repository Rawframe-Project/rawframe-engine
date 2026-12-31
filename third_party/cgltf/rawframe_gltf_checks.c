#include "rawframe_gltf_checks.h"

#include <stdint.h>
#include <string.h>

/* What is left of a text. */
typedef struct {
    const char* at;
    const char* end;
} Text;

static void skip_space(Text* text) {
    while (text->at < text->end &&
           (*text->at == ' ' || *text->at == '\t' || *text->at == '\r' || *text->at == '\n')) {
        ++text->at;
    }
}

/* Each of these steps over what it names, or answers nought: `take` and
 * `take_word` then stay where they were, the others anywhere. */
static int take(Text* text, char letter) {
    if (text->at == text->end || *text->at != letter) {
        return 0;
    }
    ++text->at;
    return 1;
}

static int take_word(Text* text, const char* word) {
    const size_t length = strlen(word);
    if ((size_t)(text->end - text->at) < length || memcmp(text->at, word, length) != 0) {
        return 0;
    }
    text->at += length;
    return 1;
}

static int take_string(Text* text) {
    if (!take(text, '"')) {
        return 0;
    }
    while (text->at < text->end && *text->at != '\0') {
        const char letter = *text->at++;
        if (letter == '"') {
            return 1;
        }
        if (letter != '\\') {
            continue;
        }
        if (text->at == text->end || *text->at == '\0' || strchr("\"\\/bfnrtu", *text->at) == NULL) {
            return 0;
        }
        if (*text->at++ == 'u') {
            for (int digit = 0; digit < 4; ++digit, ++text->at) {
                if (text->at == text->end || *text->at == '\0' ||
                    strchr("0123456789abcdefABCDEF", *text->at) == NULL) {
                    return 0;
                }
            }
        }
    }
    return 0;
}

static int take_digits(Text* text) {
    const char* const first = text->at;
    while (text->at < text->end && *text->at >= '0' && *text->at <= '9') {
        ++text->at;
    }
    return text->at != first;
}

static int take_number(Text* text) {
    take(text, '-');
    if (!take(text, '0') && !take_digits(text)) {
        return 0;
    }
    if (take(text, '.') && !take_digits(text)) {
        return 0;
    }
    if (take(text, 'e') || take(text, 'E')) {
        if (!take(text, '+')) {
            take(text, '-');
        }
        return take_digits(text);
    }
    return 1;
}

/* A value that holds no other. */
static int take_plain(Text* text) {
    if (text->at < text->end && *text->at == '"') {
        return take_string(text);
    }
    return take_word(text, "true") || take_word(text, "false") || take_word(text, "null") || take_number(text);
}

static int take_name(Text* text) {
    skip_space(text);
    if (!take_string(text)) {
        return 0;
    }
    skip_space(text);
    return take(text, ':');
}

int rawframe_gltf_text_is_json(const void* source, cgltf_size size) {
    Text text = {(const char*)source, (const char*)source + size};
    /* A .glb file: its header, then its first chunk's, which holds the text. */
    if (size >= 20 && memcmp(text.at, "glTF", 4) == 0) {
        uint32_t length = 0;
        memcpy(&length, text.at + 12, sizeof(length));
        text.at += 20;
        if (length < size - 20) {
            text.end = text.at + length;
        }
    }
    /* What closes each object and array that is open. */
    char closes[RAWFRAME_GLTF_MOST_NESTED];
    int depth = 0;
    for (;;) {
        /* A value. */
        skip_space(&text);
        const int object = take(&text, '{');
        if (object || take(&text, '[')) {
            if (depth == RAWFRAME_GLTF_MOST_NESTED) {
                return 0;
            }
            closes[depth++] = object ? '}' : ']';
            skip_space(&text);
            if (!take(&text, closes[depth - 1])) {
                if (object && !take_name(&text)) {
                    return 0;
                }
                continue;
            }
            --depth;
        } else if (!take_plain(&text)) {
            return 0;
        }
        /* What closes after it, up to the next one. */
        for (skip_space(&text); depth > 0 && take(&text, closes[depth - 1]); skip_space(&text)) {
            --depth;
        }
        if (depth == 0) {
            return text.at == text.end || *text.at == '\0';
        }
        if (!take(&text, ',') || (closes[depth - 1] == '}' && !take_name(&text))) {
            return 0;
        }
    }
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

/* The most indices a file may have gone through. */
#define MOST_INDICES ((cgltf_size)1 << 30)

int rawframe_gltf_indices_few(const cgltf_data* data) {
    cgltf_size left = MOST_INDICES;
    for (cgltf_size i = 0; i < data->accessors_count; ++i) {
        const cgltf_accessor* const accessor = &data->accessors[i];
        if (accessor->is_sparse) {
            if (accessor->sparse.count > left) {
                return 0;
            }
            left -= accessor->sparse.count;
        }
    }
    for (cgltf_size i = 0; i < data->meshes_count; ++i) {
        for (cgltf_size j = 0; j < data->meshes[i].primitives_count; ++j) {
            const cgltf_accessor* const indices = data->meshes[i].primitives[j].indices;
            /* None are gone through where there is no data. */
            if (indices != NULL && indices->buffer_view != NULL) {
                if (indices->count > left) {
                    return 0;
                }
                left -= indices->count;
            }
        }
    }
    return 1;
}

/* Where a sparse accessor's indices are, or NULL where there are none or they
 * are of a type glTF does not allow. */
static const uint8_t* sparse_indices(const cgltf_accessor_sparse* sparse) {
    if (sparse->indices_component_type != cgltf_component_type_r_8u &&
        sparse->indices_component_type != cgltf_component_type_r_16u &&
        sparse->indices_component_type != cgltf_component_type_r_32u) {
        return NULL;
    }
    const uint8_t* const data =
        sparse->indices_buffer_view != NULL ? cgltf_buffer_view_data(sparse->indices_buffer_view) : NULL;
    return data != NULL ? data + sparse->indices_byte_offset : NULL;
}

static cgltf_size index_at(const uint8_t* data, cgltf_component_type type, cgltf_size at) {
    switch (type) {
    case cgltf_component_type_r_8u:
        return data[at];
    case cgltf_component_type_r_16u:
        return ((const uint16_t*)data)[at];
    default:
        return ((const uint32_t*)data)[at];
    }
}

int rawframe_gltf_sparse_rises(const cgltf_data* data) {
    for (cgltf_size i = 0; i < data->accessors_count; ++i) {
        const cgltf_accessor* const accessor = &data->accessors[i];
        const cgltf_accessor_sparse* const sparse = &accessor->sparse;
        if (!accessor->is_sparse || sparse->count == 0) {
            continue;
        }
        const uint8_t* const indices = sparse_indices(sparse);
        if (indices == NULL) {
            return 0;
        }
        cgltf_size next = 0;
        for (cgltf_size each = 0; each < sparse->count; ++each) {
            const cgltf_size at = index_at(indices, sparse->indices_component_type, each);
            if (at < next || at >= accessor->count) {
                return 0;
            }
            next = at + 1;
        }
    }
    return 1;
}

int rawframe_gltf_read_floats(const cgltf_accessor* accessor, cgltf_size first, cgltf_size count, cgltf_float* out) {
    if (first > accessor->count || count > accessor->count - first) {
        return 0;
    }
    if (count == 0) {
        return 1;
    }
    const cgltf_size width = cgltf_num_components(accessor->type);
    cgltf_accessor dense = *accessor;
    dense.is_sparse = 0;
    dense.offset += first * accessor->stride;
    dense.count = count;
    if (cgltf_accessor_unpack_floats(&dense, out, count * width) != count * width) {
        return 0;
    }
    const cgltf_accessor_sparse* const sparse = &accessor->sparse;
    if (!accessor->is_sparse || sparse->count == 0) {
        return 1;
    }
    const uint8_t* const indices = sparse_indices(sparse);
    if (indices == NULL || sparse->values_buffer_view == NULL) {
        return 0;
    }
    /* cgltf goes through these by the stride of the data below, and glTF packs
     * them tightly. */
    cgltf_accessor replaced = *accessor;
    replaced.is_sparse = 0;
    replaced.buffer_view = sparse->values_buffer_view;
    replaced.offset = sparse->values_byte_offset;
    replaced.stride = cgltf_calc_size(accessor->type, accessor->component_type);
    replaced.count = sparse->count;
    cgltf_size each = 0;
    for (cgltf_size end = sparse->count; each < end;) {
        const cgltf_size middle = each + (end - each) / 2;
        if (index_at(indices, sparse->indices_component_type, middle) < first) {
            each = middle + 1;
        } else {
            end = middle;
        }
    }
    for (; each < sparse->count; ++each) {
        const cgltf_size at = index_at(indices, sparse->indices_component_type, each);
        if (at < first || at - first >= count) {
            break;
        }
        if (!cgltf_accessor_read_float(&replaced, each, out + (at - first) * width, width)) {
            return 0;
        }
    }
    return 1;
}
