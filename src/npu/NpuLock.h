#pragma once

#include <atomic>

namespace speecher::npu {

// Held around everything given to the NPU, first come, first served. Its
// runtime has one queue for the whole program and drops work that two threads
// give it at once, reporting success. A std::mutex let speech go again and
// again while telling speakers apart waited 17 s.
class NpuLock {
public:
    void lock()
    {
        const unsigned mine = m_next++;
        for (unsigned serving = m_serving; serving != mine; serving = m_serving) {
            m_serving.wait(serving);
        }
    }
    void unlock()
    {
        ++m_serving;
        m_serving.notify_all();
    }

private:
    std::atomic<unsigned> m_next = 0;
    std::atomic<unsigned> m_serving = 0;
};

inline NpuLock &npuLock()
{
    static NpuLock lock;
    return lock;
}

} // namespace speecher::npu
