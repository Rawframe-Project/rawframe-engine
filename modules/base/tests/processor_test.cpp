#include "rawframe/base/processor.h"
#include "rawframe/test/test.h"

#include <string>

using rawframe::base::Processor;
using rawframe::base::processorRefused;

RAWFRAME_TEST(AnOldProcessorIsRefusedByName) {
    RAWFRAME_EXPECT(processorRefused({}).empty());
    const std::string kOld = processorRefused({.name = "Intel(R) Core(TM) i7 CPU 920", .avx2 = false, .fma = false});
    RAWFRAME_EXPECT(kOld ==
                    "this processor (Intel(R) Core(TM) i7 CPU 920) lacks AVX2 and FMA, which Rawframe needs on x86-64");
    RAWFRAME_EXPECT(processorRefused({.name = "", .avx2 = false, .fma = true}) ==
                    "this processor lacks AVX2, which Rawframe needs on x86-64");
}
