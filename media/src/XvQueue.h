#pragma once

#include "XvFFmpeg.h"

#include <condition_variable>
#include <deque>
#include <mutex>

namespace xv {

// Hands items from one thread to another; the faster one waits.
template <class T>
class Queue {
public:
    explicit Queue(size_t capacity) : m_capacity(capacity) {}

    void push(T item) // throws Cancelled after abort()
    {
        std::unique_lock lock(m_mutex);
        m_space.wait(lock, [&] { return m_aborted || m_items.size() < m_capacity; });
        if (m_aborted)
            throw Cancelled();
        m_items.push_back(std::move(item));
        m_filled.notify_one();
    }

    T pop() // throws Cancelled after abort()
    {
        std::unique_lock lock(m_mutex);
        m_filled.wait(lock, [&] { return m_aborted || !m_items.empty(); });
        if (m_aborted)
            throw Cancelled();
        T item = std::move(m_items.front());
        m_items.pop_front();
        m_space.notify_one();
        return item;
    }

    void limit(size_t capacity) // large items need fewer places
    {
        std::lock_guard lock(m_mutex);
        m_capacity = capacity;
    }

    void abort()
    {
        std::lock_guard lock(m_mutex);
        m_aborted = true;
        m_items.clear();
        m_space.notify_all();
        m_filled.notify_all();
    }

private:
    size_t m_capacity;
    std::mutex m_mutex;
    std::condition_variable m_space, m_filled;
    std::deque<T> m_items;
    bool m_aborted = false;
};

} // namespace xv
