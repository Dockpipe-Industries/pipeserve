// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cerrno>
#include <csignal>
#include <pthread.h>
#include <stdexcept>

namespace pipeserve::detail {

class BlockSocketSignal {
public:
    BlockSocketSignal() {
        sigemptyset(&blocked_);
        sigaddset(&blocked_, SIGPIPE);
        sigset_t pending;
        sigpending(&pending);
        wasPending_ = sigismember(&pending, SIGPIPE) == 1;
        if (pthread_sigmask(SIG_BLOCK, &blocked_, &previous_) != 0)
            throw std::runtime_error("tls.signal_mask: unavailable");
    }

    ~BlockSocketSignal() {
        if (!wasPending_) {
            const timespec immediate{0, 0};
            while (sigtimedwait(&blocked_, nullptr, &immediate) < 0 && errno == EINTR) {}
        }
        pthread_sigmask(SIG_SETMASK, &previous_, nullptr);
    }

private:
    sigset_t blocked_;
    sigset_t previous_;
    bool wasPending_ = false;
};

} // namespace pipeserve::detail
