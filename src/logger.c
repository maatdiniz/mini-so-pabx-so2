#include "logger.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

static const char *level_to_str(LogLevel lvl) {
    switch (lvl) {
        case LOG_INFO:      return "INFO";
        case LOG_ALERTA:    return "ALERTA";
        case LOG_ACAO:      return "ACAO";
        case LOG_SEGURANCA: return "SEGURANCA";
        case LOG_ERRO:      return "ERRO";
        default:            return "INFO";
    }
}

static void *logger_worker(void *arg) {
    AsyncLogger *lg = (AsyncLogger *)arg;
    char line[MAX_MSG_LEN + 64];

    for (;;) {
        pthread_mutex_lock(&lg->mutex);
        while (lg->count == 0 && !lg->closed) {
            pthread_cond_wait(&lg->not_empty, &lg->mutex);
        }

        if (lg->count == 0 && lg->closed) {
            pthread_mutex_unlock(&lg->mutex);
            break;
        }

        snprintf(line, sizeof(line), "%s", lg->queue[lg->head]);
        lg->head = (lg->head + 1) % MAX_LOG_QUEUE;
        lg->count--;
        pthread_mutex_unlock(&lg->mutex);

        FILE *fp = fopen(lg->filepath, "a");
        if (fp) {
            fprintf(fp, "%s\n", line);
            fclose(fp);
            /* Segurança: permissão 0640 (leitura/escrita dono, leitura grupo, nada para outros) */
            chmod(lg->filepath, S_IRUSR | S_IWUSR | S_IRGRP);
        }
    }

    return NULL;
}

int logger_start(AsyncLogger *lg, const char *filepath) {
    if (!lg || !filepath) return -1;
    memset(lg, 0, sizeof(*lg));
    snprintf(lg->filepath, sizeof(lg->filepath), "%s", filepath);

    if (pthread_mutex_init(&lg->mutex, NULL) != 0) return -1;
    if (pthread_cond_init(&lg->not_empty, NULL) != 0) {
        pthread_mutex_destroy(&lg->mutex);
        return -1;
    }

    if (pthread_create(&lg->thread, NULL, logger_worker, lg) != 0) {
        pthread_cond_destroy(&lg->not_empty);
        pthread_mutex_destroy(&lg->mutex);
        return -1;
    }

    return 0;
}

void logger_log(AsyncLogger *lg, LogLevel level, const char *fmt, ...) {
    if (!lg || !fmt) return;

    char msg[MAX_MSG_LEN];
    va_list args;
    va_start(args, fmt);
    vsnprintf(msg, sizeof(msg), fmt, args);
    va_end(args);

    time_t now = time(NULL);
    struct tm tm_now;
    localtime_r(&now, &tm_now);

    char ts[32];
    strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tm_now);

    char formatted[MAX_MSG_LEN + 64];
    snprintf(formatted, sizeof(formatted), "[%s] [%s] %s", ts, level_to_str(level), msg);

    pthread_mutex_lock(&lg->mutex);
    if (!lg->closed && lg->count < MAX_LOG_QUEUE) {
        snprintf(lg->queue[lg->tail], sizeof(lg->queue[lg->tail]), "%s", formatted);
        lg->tail = (lg->tail + 1) % MAX_LOG_QUEUE;
        lg->count++;
        pthread_cond_signal(&lg->not_empty);
    }
    pthread_mutex_unlock(&lg->mutex);
}

void logger_stop(AsyncLogger *lg) {
    if (!lg) return;

    pthread_mutex_lock(&lg->mutex);
    lg->closed = true;
    pthread_cond_broadcast(&lg->not_empty);
    pthread_mutex_unlock(&lg->mutex);

    pthread_join(lg->thread, NULL);
    pthread_cond_destroy(&lg->not_empty);
    pthread_mutex_destroy(&lg->mutex);
}
