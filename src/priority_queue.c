#include "priority_queue.h"

#include <string.h>

int pqueue_init(PriorityQueue *pq) {
    if (!pq) return -1;
    memset(pq, 0, sizeof(*pq));
    if (pthread_mutex_init(&pq->mutex, NULL) != 0) return -1;
    if (pthread_cond_init(&pq->not_empty, NULL) != 0) {
        pthread_mutex_destroy(&pq->mutex);
        return -1;
    }
    return 0;
}

void pqueue_destroy(PriorityQueue *pq) {
    if (!pq) return;
    pthread_cond_destroy(&pq->not_empty);
    pthread_mutex_destroy(&pq->mutex);
}

int pqueue_push(PriorityQueue *pq, const SystemEvent *evt) {
    if (!pq || !evt) return -1;

    pthread_mutex_lock(&pq->mutex);
    if (pq->closed || pq->count >= MAX_EVENTS) {
        pthread_mutex_unlock(&pq->mutex);
        return -1;
    }

    /* Inserção ordenada por prioridade (maior prioridade fica na frente, FIFO entre iguais) */
    int pos = pq->count;
    while (pos > 0 && pq->items[pos - 1].priority < evt->priority) {
        pq->items[pos] = pq->items[pos - 1];
        pos--;
    }
    pq->items[pos] = *evt;
    pq->count++;

    pthread_cond_signal(&pq->not_empty);
    pthread_mutex_unlock(&pq->mutex);
    return 0;
}

int pqueue_pop_blocking(PriorityQueue *pq, SystemEvent *out) {
    if (!pq || !out) return -1;

    pthread_mutex_lock(&pq->mutex);
    while (pq->count == 0 && !pq->closed) {
        /* Espera bloqueante: zero uso de CPU enquanto não há eventos */
        pthread_cond_wait(&pq->not_empty, &pq->mutex);
    }

    if (pq->count == 0 && pq->closed) {
        pthread_mutex_unlock(&pq->mutex);
        return -1;
    }

    *out = pq->items[0];
    for (int i = 1; i < pq->count; i++) {
        pq->items[i - 1] = pq->items[i];
    }
    pq->count--;

    pthread_mutex_unlock(&pq->mutex);
    return 0;
}

void pqueue_close(PriorityQueue *pq) {
    if (!pq) return;
    pthread_mutex_lock(&pq->mutex);
    pq->closed = true;
    pthread_cond_broadcast(&pq->not_empty);
    pthread_mutex_unlock(&pq->mutex);
}

int pqueue_size(PriorityQueue *pq) {
    if (!pq) return 0;
    pthread_mutex_lock(&pq->mutex);
    int c = pq->count;
    pthread_mutex_unlock(&pq->mutex);
    return c;
}
