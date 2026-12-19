#pragma once

#include "projection/mesh/SingleTaskWorker.h"
#include "projection/mesh/WorkerTaskBoundary.h"

#include <atomic>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <type_traits>
#include <utility>

namespace lholo::structure::detail {

// Owns one persistent thread and publishes at most one completed result.
// submit/poll/stop belong to the owner thread; the worker only publishes
// through the mutex. stop() drains accepted work before releasing captures.
template <class Result>
class PersistentResultWorker {
public:
    using Task = std::function<Result()>;

    PersistentResultWorker() = default;
    ~PersistentResultWorker() { stop(); }
    PersistentResultWorker(PersistentResultWorker const&) = delete;
    PersistentResultWorker& operator=(PersistentResultWorker const&) = delete;

    bool submit(Task task) {
        if (pending_.exchange(true, std::memory_order_acq_rel)) return false;
        try {
            {
                std::lock_guard lock(mutex_);
                if (!results_.empty() || failed_.load(std::memory_order_acquire)) {
                    pending_.store(false, std::memory_order_release);
                    return false;
                }
            }
            auto accepted = executor_.submit([this, task = std::move(task)]() mutable noexcept {
                projection::detail::publishWorkerTask(
                    [&]() -> Result { return std::invoke(task); },
                    [&](Result&& result) {
                        std::lock_guard lock(mutex_);
                        results_.emplace_back(std::move(result));
                    },
                    [&]() noexcept { failed_.store(true, std::memory_order_release); });
            }, &pending_);
            if (!accepted) {
                pending_.store(false, std::memory_order_release);
                return false;
            }
            return true;
        } catch (...) {
            pending_.store(false, std::memory_order_release);
            throw;
        }
    }

    bool busy() const noexcept { return pending_.load(std::memory_order_acquire); }

    bool consumeFailed() noexcept {
        return !busy() && failed_.exchange(false, std::memory_order_acq_rel);
    }

    std::optional<Result> poll() {
        std::lock_guard lock(mutex_);
        if (busy() || results_.empty()) return std::nullopt;
        // Drop the queue entry even if Result's move constructor throws.
        // The owner catches that failure and requests a complete baseline.
        struct PopFront {
            std::deque<Result>& results;
            ~PopFront() { results.pop_front(); }
        } pop{results_};
        return std::optional<Result>(std::move(results_.front()));
    }

    void stop() {
        executor_.stop();
        std::lock_guard lock(mutex_);
        results_.clear();
        pending_.store(false, std::memory_order_release);
        failed_.store(false, std::memory_order_release);
    }

private:
    projection::detail::SingleTaskWorker executor_;
    std::mutex mutex_;
    std::deque<Result> results_;
    std::atomic_bool pending_{};
    std::atomic_bool failed_{};
};

} // namespace lholo::structure::detail
