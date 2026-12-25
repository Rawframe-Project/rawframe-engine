#pragma once

namespace rawframe::execution {

/// While one lives, its thread takes only what processor time the others leave:
/// for work that is long and may come a little later, such as a pipeline's
/// compile, beside a picture and a World that may not wait for it. The thread is
/// then what it was. One at a time a thread.
///
/// On Linux it does nothing: a thread that gives way there may not take that
/// back without a privilege.
class Yielding {
public:
    Yielding() noexcept;
    Yielding(const Yielding&) = delete;
    Yielding& operator=(const Yielding&) = delete;
    ~Yielding();

private:
    /// What the system calls the priority it had; none where it was not changed.
    [[maybe_unused]] int before_ = 0;
    bool yields_ = false;
};

} // namespace rawframe::execution
