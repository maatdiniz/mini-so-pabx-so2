#ifndef LOGGER_H
#define LOGGER_H

#include "common.h"

typedef enum {
    LOG_INFO = 0,
    LOG_ALERTA,
    LOG_ACAO,
    LOG_SEGURANCA,
    LOG_ERRO
} LogLevel;

typedef struct {
    char     filepath[MAX_STR_LEN];
    char     queue[MAX_LOG_QUEUE][MAX_MSG_LEN + 64];
    int      head;
    int      tail;
    int      count;
    bool     closed;
    pthread_mutex_t mutex;
    pthread_cond_t  not_empty;
    pthread_t       thread;
} AsyncLogger;

int  logger_start(AsyncLogger *lg, const char *filepath);
void logger_log(AsyncLogger *lg, LogLevel level, const char *fmt, ...);
void logger_stop(AsyncLogger *lg);

#endif
