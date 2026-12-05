#ifndef PARALLELPROCESSING_H
#define PARALLELPROCESSING_H

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <exception>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace superccd::parallel {

inline unsigned availableWorkers()
{
    const unsigned detected = std::thread::hardware_concurrency();
    return detected == 0 ? 1u : detected;
}

namespace detail {

inline thread_local bool g_inParallelRegion = false;

class ThreadPool
{
public:
    static ThreadPool &instance()
    {
        static ThreadPool pool;
        return pool;
    }

    unsigned workerCount() const
    {
        return m_totalWorkers;
    }

    // Dispatches task(workerIndex) for workerIndex in [0, activeWorkers).
    // Worker 0 runs on the calling thread; workers 1..activeWorkers-1 run on
    // persistent pool threads. Nested calls run sequentially on the caller.
    template <typename Task>
    void dispatch(unsigned activeWorkers, Task &&task)
    {
        if (activeWorkers <= 1 || g_inParallelRegion || m_threads.empty()) {
            const bool prev = g_inParallelRegion;
            g_inParallelRegion = true;
            try {
                for (unsigned idx = 0; idx < activeWorkers; ++idx) {
                    task(idx);
                }
            } catch (...) {
                g_inParallelRegion = prev;
                throw;
            }
            g_inParallelRegion = prev;
            return;
        }

        const unsigned clamped = std::min(activeWorkers, m_totalWorkers);
        std::unique_lock<std::mutex> dispatchLock(m_dispatchMutex);

        std::exception_ptr firstException;
        std::mutex exceptionMutex;

        auto invoke = [&](unsigned workerIndex) {
            const bool prev = g_inParallelRegion;
            g_inParallelRegion = true;
            try {
                task(workerIndex);
            } catch (...) {
                std::lock_guard<std::mutex> exLock(exceptionMutex);
                if (!firstException) {
                    firstException = std::current_exception();
                }
            }
            g_inParallelRegion = prev;
        };

        std::function<void(unsigned)> job = invoke;
        const unsigned backgroundWorkers = clamped - 1;

        {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            m_currentJob = &job;
            m_activeBackgroundWorkers = backgroundWorkers;
            m_remainingWorkers.store(backgroundWorkers, std::memory_order_release);
            ++m_generation;
        }
        m_startCv.notify_all();

        // Run worker 0 on the calling thread.
        invoke(0);

        // Wait for background workers to complete.
        if (m_remainingWorkers.load(std::memory_order_acquire) > 0) {
            std::unique_lock<std::mutex> lock(m_stateMutex);
            m_doneCv.wait(lock, [&]() {
                return m_remainingWorkers.load(std::memory_order_acquire) == 0;
            });
        }

        {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            m_currentJob = nullptr;
            m_activeBackgroundWorkers = 0;
        }

        dispatchLock.unlock();

        if (firstException) {
            std::rethrow_exception(firstException);
        }
    }

private:
    ThreadPool()
        : m_totalWorkers(availableWorkers())
    {
        if (m_totalWorkers <= 1) {
            return;
        }
        m_threads.reserve(m_totalWorkers - 1);
        for (unsigned workerIndex = 1; workerIndex < m_totalWorkers; ++workerIndex) {
            m_threads.emplace_back([this, workerIndex]() { workerLoop(workerIndex); });
        }
    }

    ~ThreadPool()
    {
        {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            m_shutdown = true;
            ++m_generation;
        }
        m_startCv.notify_all();
        for (std::thread &thread : m_threads) {
            if (thread.joinable()) {
                thread.join();
            }
        }
    }

    void workerLoop(unsigned workerIndex)
    {
        std::size_t seenGeneration = 0;
        for (;;) {
            std::function<void(unsigned)> *job = nullptr;
            {
                std::unique_lock<std::mutex> lock(m_stateMutex);
                m_startCv.wait(lock, [&]() {
                    return m_shutdown || m_generation != seenGeneration;
                });
                if (m_shutdown) {
                    return;
                }
                seenGeneration = m_generation;
                if (workerIndex <= m_activeBackgroundWorkers) {
                    job = m_currentJob;
                }
            }

            if (job) {
                (*job)(workerIndex);
                if (m_remainingWorkers.fetch_sub(1, std::memory_order_acq_rel) == 1) {
                    std::lock_guard<std::mutex> lock(m_stateMutex);
                    m_doneCv.notify_one();
                }
            }
        }
    }

    unsigned m_totalWorkers = 1;
    std::vector<std::thread> m_threads;

    std::mutex m_dispatchMutex;
    std::mutex m_stateMutex;
    std::condition_variable m_startCv;
    std::condition_variable m_doneCv;

    std::function<void(unsigned)> *m_currentJob = nullptr;
    unsigned m_activeBackgroundWorkers = 0;
    std::atomic<unsigned> m_remainingWorkers{0};
    std::size_t m_generation = 0;
    bool m_shutdown = false;
};

} // namespace detail

template <typename Function>
void forRanges(std::size_t begin,
               std::size_t end,
               std::size_t minimumItemsPerWorker,
               Function &&function)
{
    if (end <= begin) {
        return;
    }

    const std::size_t itemCount = end - begin;
    const std::size_t minimumItems = std::max<std::size_t>(minimumItemsPerWorker, 1);
    const unsigned workerCount = static_cast<unsigned>(std::min<std::size_t>(
        availableWorkers(),
        (itemCount + minimumItems - 1) / minimumItems));
    if (workerCount <= 1) {
        function(begin, end, 0);
        return;
    }

    const std::size_t chunkSize =
        (itemCount + static_cast<std::size_t>(workerCount) - 1) /
        static_cast<std::size_t>(workerCount);

    detail::ThreadPool::instance().dispatch(workerCount, [&](unsigned workerIndex) {
        const std::size_t rangeBegin =
            begin + static_cast<std::size_t>(workerIndex) * chunkSize;
        const std::size_t rangeEnd = std::min(end, rangeBegin + chunkSize);
        if (rangeBegin < rangeEnd) {
            function(rangeBegin, rangeEnd, workerIndex);
        }
    });
}

template <typename Function>
void forDynamic(std::size_t begin,
                std::size_t end,
                std::size_t chunkSize,
                Function &&function)
{
    if (end <= begin) {
        return;
    }
    const std::size_t step = std::max<std::size_t>(chunkSize, 1);
    const std::size_t itemCount = end - begin;
    const unsigned workerCount = static_cast<unsigned>(std::min<std::size_t>(
        availableWorkers(),
        (itemCount + step - 1) / step));
    if (workerCount <= 1) {
        function(begin, end, 0);
        return;
    }

    std::atomic<std::size_t> nextIndex{begin};
    detail::ThreadPool::instance().dispatch(workerCount, [&](unsigned workerIndex) {
        for (;;) {
            const std::size_t chunkBegin = nextIndex.fetch_add(step, std::memory_order_relaxed);
            if (chunkBegin >= end) {
                break;
            }
            const std::size_t chunkEnd = std::min(end, chunkBegin + step);
            function(chunkBegin, chunkEnd, workerIndex);
        }
    });
}

template <typename Function>
void forRows(int rowCount, int minimumRowsPerWorker, Function &&function)
{
    if (rowCount <= 0) {
        return;
    }
    forRanges(
        0,
        static_cast<std::size_t>(rowCount),
        static_cast<std::size_t>(std::max(minimumRowsPerWorker, 1)),
        [&](std::size_t begin, std::size_t end, unsigned workerIndex) {
            for (std::size_t row = begin; row < end; ++row) {
                function(static_cast<int>(row), workerIndex);
            }
        });
}

} // namespace superccd::parallel

#endif // PARALLELPROCESSING_H
