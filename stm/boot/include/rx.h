#pragma once
#include "stm32f4xx.h"
#include <stdbool.h>
/* ISR producer and thread reader. On overflow/error, discard all stale bytes,
 * fail the current line and wait for LF before accepting another command. */
typedef struct {
    volatile uint16_t head,tail;
    volatile bool reset,discard;
    uint8_t data[4096];
} rx_t;

static inline void rx_reset(rx_t *q,bool discard) {
    q->tail=q->head;
    q->discard=discard;
    q->reset=true;
}

static inline void rx_push(rx_t *q,uint8_t c) {
    const uint16_t next=(q->head+1u)&4095u;
    if (next==q->tail) rx_reset(q,true);
    if (q->discard) {
        if (c=='\n') q->discard=false;
        return;
    }
    q->data[q->head]=c;
    __DMB();
    q->head=next;
}

static inline int rx_take(rx_t *q) {
    const uint32_t saved=__get_PRIMASK();
    __disable_irq();
    int c=-1;
    if (q->reset) {
        q->reset=false;
        c=-2;
    } else if (q->tail!=q->head) {
        c=q->data[q->tail];
        q->tail=(q->tail+1u)&4095u;
    }
    __set_PRIMASK(saved);
    return c;
}
