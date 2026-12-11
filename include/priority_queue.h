#ifndef PRIORITY_QUEUE_H
#define PRIORITY_QUEUE_H

#include "common.h"

typedef struct {
    SystemEvent     items[MAX_EVENTS];
    int             count;
    bool            closed;
    pthread_mutex_t mutex;
    pthread_cond_t  not_empty;
} PriorityQueue;

int  pqueue_init(PriorityQueue *pq);
void pqueue_destroy(PriorityQueue *pq);
int  pqueue_push(PriorityQueue *pq, const SystemEvent *evt);
/* Bloqueia com pthread_cond_wait até haver evento ou fila ser encerrada. */
int  pqueue_pop_blocking(PriorityQueue *pq, SystemEvent *out);
void pqueue_close(PriorityQueue *pq);
int  pqueue_size(PriorityQueue *pq);

#endif
