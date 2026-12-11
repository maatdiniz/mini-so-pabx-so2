#ifndef AMI_CLIENT_H
#define AMI_CLIENT_H

#include "common.h"
#include "config.h"
#include "priority_queue.h"
#include "logger.h"

typedef struct {
    const AppConfig *cfg;
    SystemContext   *ctx;
    PriorityQueue   *pq;
    AsyncLogger     *logger;
    int              sock_fd;
    pthread_mutex_t  sock_lock;
    pthread_t        thread;
} AmiClient;

int  ami_client_start(AmiClient *ami, const AppConfig *cfg, SystemContext *ctx,
                      PriorityQueue *pq, AsyncLogger *logger);
void ami_client_stop(AmiClient *ami);

/* Envia comandos reais para a porta 5038 (ou registra ação simulada se MODO_SIMULACAO=1) */
int  ami_send_ping(AmiClient *ami);
int  ami_send_extension_state(AmiClient *ami, const char *exten);
int  ami_send_hangup(AmiClient *ami, const char *channel);

/* Injeta evento simulado manualmente (útil na demonstração ao vivo) */
void ami_inject_simulated_call(AmiClient *ami, const char *caller, bool answer_after);

#endif
