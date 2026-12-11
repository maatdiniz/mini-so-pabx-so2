#ifndef CONTROLLER_H
#define CONTROLLER_H

#include "common.h"
#include "config.h"
#include "priority_queue.h"
#include "logger.h"
#include "ami_client.h"

typedef struct {
    const AppConfig *cfg;
    SystemContext   *ctx;
    PriorityQueue   *pq;
    AsyncLogger     *logger;
    AmiClient       *ami;
    pthread_t        controller_thread;
    pthread_t        watchdog_thread;
    pthread_mutex_t  wd_mutex;
    pthread_cond_t   wd_cond;
    bool             wd_stop;
} Controller;

int  controller_start(Controller *ctrl, const AppConfig *cfg, SystemContext *ctx,
                      PriorityQueue *pq, AsyncLogger *logger, AmiClient *ami);
void controller_stop(Controller *ctrl);

#endif
