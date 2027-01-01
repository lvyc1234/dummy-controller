#pragma once
// Host replacements for board, kernel and transport dependencies.
// Motion planning, framing, command dispatch, feedback and CAN packing
// are compiled directly from the firmware.
#include "can.h"
#include "../../firmware/Bsp/communication/ascii_processor.hpp"
#include <cassert>
#include <cstring>
#include <deque>
#include <vector>
#include <functional>
extern StreamSink *usbStreamOutputPtr, *uart4StreamOutputPtr;
inline unsigned mutexDepth = 0, irqDepth = 0;
inline uint32_t ticks = 1;
inline void taskENTER_CRITICAL() { ++irqDepth; }
inline void taskEXIT_CRITICAL() { assert(irqDepth > 0); --irqDepth; }
inline uint32_t HAL_GetTick() { return ticks; }
inline bool resetTriggered=false;
inline void HAL_NVIC_SystemReset() { resetTriggered=true; }
inline std::function<void()> delayed, afterPop;
inline void osDelay(uint32_t n) {
    assert(!mutexDepth && !irqDepth && delayed);
    ticks += n;
    delayed();
}
using osMutexId_t = unsigned*;
struct osMutexAttr_t { unsigned attr_bits; };
constexpr unsigned osMutexRecursive = 1, osMutexPrioInherit = 2, osWaitForever = ~0u;
constexpr int osOK = 0;
inline osMutexId_t osMutexNew(osMutexAttr_t* a) {
    assert(a->attr_bits & osMutexRecursive);
    return &mutexDepth;
}
inline int osMutexAcquire(osMutexId_t m, unsigned) { ++*m; return osOK; }
inline int osMutexRelease(osMutexId_t m) { assert(*m > 0); --*m; return osOK; }
struct StaticQueue_t {};
struct osMessageQueueAttr_t { void* cb_mem; size_t cb_size; void* mq_mem; size_t mq_size; };
struct Queue { size_t capacity, width; std::deque<std::vector<uint8_t>> data; };
using osMessageQueueId_t = Queue*;
inline Queue* osMessageQueueNew(unsigned count, unsigned width, void*) {
    static Queue q{count, width, {}};
    assert(count == 16 && width >= 64);
    return &q;
}
inline int osMessageQueuePut(Queue* q, const void* src, unsigned, unsigned) {
    if (q->data.size() >= q->capacity) return -1;
    auto b = static_cast<const uint8_t*>(src);
    q->data.emplace_back(b, b + q->width);
    return osOK;
}
inline int osMessageQueueGet(Queue* q, void* dst, void*, unsigned) {
    if (q->data.empty()) return -1;
    memcpy(dst, q->data.front().data(), q->width);
    q->data.pop_front();
    if (afterPop) afterPop();
    return osOK;
}
inline unsigned osMessageQueueGetCount(Queue* q) { return unsigned(q->data.size()); }
inline unsigned osMessageQueueGetSpace(Queue* q) { return unsigned(q->capacity-q->data.size()); }
inline void osMessageQueueReset(Queue* q) { q->data.clear(); }
