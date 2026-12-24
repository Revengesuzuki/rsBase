// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#pragma once
// A thread with a stack that is large enough for the search.
//
// macOS gives every thread except the first one 512 KB. Each ply of the search takes about 4 KB and a line can be
// MAX_PLY = 128 plies long, so a deep search of an endgame could run over the end of the stack there. Linux gives 8 MB
// and Windows the 2 MB that the linker writes into the program.

#include <exception>
#include <system_error>
#include <thread>
#include <utility>

#if defined(_WIN32)

namespace rs {
using SearchThread = std::thread;
}

#else

#include <functional>
#include <memory>
#include <pthread.h>

namespace rs {

class SearchThread {
public:
    static constexpr size_t STACK = size_t(8) << 20;

    SearchThread() = default;
    explicit SearchThread(std::function<void()> work) {
        auto f = std::make_unique<std::function<void()>>(std::move(work));
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setstacksize(&attr, STACK);
        const int err = pthread_create(&handle_, &attr, &SearchThread::run, f.get());
        pthread_attr_destroy(&attr);
        if (err) throw std::system_error(err, std::generic_category(), "cannot start a search thread");
        (void)f.release();   // the new thread owns it now
        joinable_ = true;
    }
    SearchThread(SearchThread&& o) noexcept : handle_(o.handle_), joinable_(std::exchange(o.joinable_, false)) {}
    // like std::thread: a running thread must be joined before another one takes its place
    SearchThread& operator=(SearchThread&& o) noexcept {
        if (joinable_) std::terminate();
        handle_ = o.handle_;
        joinable_ = std::exchange(o.joinable_, false);
        return *this;
    }
    ~SearchThread() { if (joinable_) std::terminate(); }

    bool joinable() const { return joinable_; }
    void join() { pthread_join(handle_, nullptr); joinable_ = false; }

private:
    static void* run(void* p) {
        const std::unique_ptr<std::function<void()>> f(static_cast<std::function<void()>*>(p));
        (*f)();
        return nullptr;
    }

    pthread_t handle_{};
    bool joinable_ = false;
};

} // namespace rs

#endif
