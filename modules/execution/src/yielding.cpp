#include "rawframe/execution/yielding.h"

#include <cstdlib>

#if defined(_WIN32)
#include <windows.h>
#elif defined(__APPLE__)
#include <pthread.h>
#include <pthread/qos.h>
#endif

namespace rawframe::execution {

Yielding::Yielding() noexcept {
    static const bool kOff = std::getenv("RF_NO_YIELD") != nullptr;
    if (kOff) {
        return;
    }
#if defined(_WIN32)
    before_ = ::GetThreadPriority(::GetCurrentThread());
    yields_ = before_ != THREAD_PRIORITY_ERROR_RETURN && before_ > THREAD_PRIORITY_BELOW_NORMAL &&
              ::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL) != 0;
#elif defined(__APPLE__)
    const qos_class_t kBefore = ::qos_class_self();
    before_ = static_cast<int>(kBefore);
    yields_ = kBefore != QOS_CLASS_UNSPECIFIED && kBefore > QOS_CLASS_UTILITY &&
              ::pthread_set_qos_class_self_np(QOS_CLASS_UTILITY, 0) == 0;
#endif
}

Yielding::~Yielding() {
    if (!yields_) {
        return;
    }
#if defined(_WIN32)
    ::SetThreadPriority(::GetCurrentThread(), before_);
#elif defined(__APPLE__)
    ::pthread_set_qos_class_self_np(static_cast<qos_class_t>(before_), 0);
#endif
}

} // namespace rawframe::execution
