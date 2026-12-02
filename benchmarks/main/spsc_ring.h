#ifndef SPSC_RING_H
#define SPSC_RING_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SPSC_CAPACITY 64U /* Potencia de 2 obrigatoria */
#define SPSC_MASK     (SPSC_CAPACITY - 1U)

typedef struct {
    uint32_t buffer[SPSC_CAPACITY];
    _Atomic size_t head; /* Escrito apenas pelo produtor */
    _Atomic size_t tail; /* Escrito apenas pelo consumidor */
} spsc_ring_t;

static inline void spsc_init(spsc_ring_t *rb) {
    atomic_init(&rb->head, 0U);
    atomic_init(&rb->tail, 0U);
}

static inline bool spsc_push(spsc_ring_t *rb, uint32_t value) {
    size_t head = atomic_load_explicit(&rb->head, memory_order_relaxed);
    size_t next = (head + 1U) & SPSC_MASK;
    if (next == atomic_load_explicit(&rb->tail, memory_order_acquire)) {
        return false; /* Cheio */
    }
    rb->buffer[head] = value;
    atomic_store_explicit(&rb->head, next, memory_order_release);
    return true;
}

static inline bool spsc_pop(spsc_ring_t *rb, uint32_t *out) {
    size_t tail = atomic_load_explicit(&rb->tail, memory_order_relaxed);
    if (tail == atomic_load_explicit(&rb->head, memory_order_acquire)) {
        return false; /* Vazio */
    }
    *out = rb->buffer[tail];
    atomic_store_explicit(&rb->tail, (tail + 1U) & SPSC_MASK, memory_order_release);
    return true;
}

#endif /* SPSC_RING_H */