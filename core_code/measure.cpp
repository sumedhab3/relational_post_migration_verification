#include "measure.hpp"


void* operator new(std::size_t sz) {
    void* raw = std::malloc(sz + sizeof(std::size_t));
    if (!raw) throw std::bad_alloc{};
    *static_cast<std::size_t*>(raw) = sz;
    if (g_allocState.active) {
        g_allocState.currentBytes += sz;
        if (g_allocState.currentBytes > g_allocState.peakBytes)
            g_allocState.peakBytes = g_allocState.currentBytes;
    }
    return static_cast<char*>(raw) + sizeof(std::size_t);
}

// inline 
void operator delete(void* ptr) noexcept {
    if (!ptr) return;
    void* raw = static_cast<char*>(ptr) - sizeof(std::size_t);
    std::size_t sz = *static_cast<std::size_t*>(raw);
    if (g_allocState.active) g_allocState.currentBytes -= sz;
    std::free(raw);
}

// inline 
void* operator new[](std::size_t sz) {
    void* raw = std::malloc(sz + sizeof(std::size_t));
    if (!raw) throw std::bad_alloc{};
    *static_cast<std::size_t*>(raw) = sz;
    if (g_allocState.active) {
        g_allocState.currentBytes += sz;
        if (g_allocState.currentBytes > g_allocState.peakBytes)
            g_allocState.peakBytes = g_allocState.currentBytes;
    }
    return static_cast<char*>(raw) + sizeof(std::size_t);
}

// inline 
void operator delete[](void* ptr) noexcept {
    if (!ptr) return;
    void* raw = static_cast<char*>(ptr) - sizeof(std::size_t);
    std::size_t sz = *static_cast<std::size_t*>(raw);
    if (g_allocState.active) g_allocState.currentBytes -= sz;
    std::free(raw);
}
