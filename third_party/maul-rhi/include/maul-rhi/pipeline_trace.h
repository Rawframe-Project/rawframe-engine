// Writes the shaders and pipelines a program makes to one file, for maul-rhi's measurements (C17 or C++20).
// Not part of the library. Call each function after the creation it names, all from one thread.
//   mrhiTraceShader(def, id)      after mrhiCreateShader
//   mrhiTraceGraphics(def)        after mrhiCreateGraphicsPipeline
//   mrhiTraceCompute(def)         after mrhiCreateComputePipeline
// The file is the one MAUL_RHI_PIPELINE_TRACE names; without the variable nothing is written.
#pragma once
#include "maul-rhi/pipeline.h"
#include "maul-rhi/shader.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
inline FILE* mrhiTraceFile(void) {
    static FILE* file;
    static int tried;
    if (!tried) {
        tried = 1;
        const char* path = getenv("MAUL_RHI_PIPELINE_TRACE");
        file = path != NULL ? fopen(path, "wb") : NULL;
    }
    return file;
}
inline void mrhiTracePart(FILE* file, const void* bytes, size_t size) {
    const uint64_t count = size;
    fwrite(&count, sizeof count, 1, file);
    if (size > 0) {
        fwrite(bytes, 1, size, file);
    }
}
inline void mrhiTraceShader(const mrhiShaderDef* def, mrhiShaderId id) {
    FILE* file = mrhiTraceFile();
    if (file != NULL) {
        const uint32_t head[3] = {1, id.index1, id.generation};
        mrhiTracePart(file, head, sizeof head);
        mrhiTracePart(file, def->bytes, def->byteCount);
        fflush(file);
    }
}
inline void mrhiTraceGraphics(const mrhiGraphicsPipelineDef* def) {
    FILE* file = mrhiTraceFile();
    if (file != NULL) {
        const uint32_t head[3] = {2, def->shader.index1, def->shader.generation};
        mrhiTracePart(file, head, sizeof head);
        mrhiTracePart(file, def, sizeof *def);
        mrhiTracePart(file, def->label, def->labelLength);
        mrhiTracePart(file, def->vertexEntry, def->vertexEntryLength);
        mrhiTracePart(file, def->fragmentEntry, def->fragmentEntryLength);
        mrhiTracePart(file, def->vertexBuffers, def->vertexBufferCount * sizeof *def->vertexBuffers);
        mrhiTracePart(file, def->vertexAttributes, def->vertexAttributeCount * sizeof *def->vertexAttributes);
        mrhiTracePart(file, def->colorTargets, def->colorTargetCount * sizeof *def->colorTargets);
        mrhiTracePart(file, def->constants, def->constantCount * sizeof *def->constants);
        fflush(file);
    }
}
inline void mrhiTraceCompute(const mrhiComputePipelineDef* def) {
    FILE* file = mrhiTraceFile();
    if (file != NULL) {
        const uint32_t head[3] = {3, def->shader.index1, def->shader.generation};
        mrhiTracePart(file, head, sizeof head);
        mrhiTracePart(file, def, sizeof *def);
        mrhiTracePart(file, def->label, def->labelLength);
        mrhiTracePart(file, def->entry, def->entryLength);
        mrhiTracePart(file, def->constants, def->constantCount * sizeof *def->constants);
        fflush(file);
    }
}

inline mrhiResult mrhiTracedShader(mrhiDevice* device, const mrhiShaderDef* def, mrhiShaderId* shader) {
    const mrhiResult kMade = mrhiCreateShader(device, def, shader);
    if (kMade == mrhi_success) {
        mrhiTraceShader(def, *shader);
    }
    return kMade;
}
