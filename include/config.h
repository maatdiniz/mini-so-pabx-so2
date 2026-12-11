#ifndef CONFIG_H
#define CONFIG_H

#include "common.h"

typedef struct {
    char ami_host[MAX_STR_LEN];
    int  ami_port;
    char ami_user[MAX_STR_LEN];
    char ami_secret[MAX_STR_LEN];
    char target_exten[MAX_STR_LEN];
    int  watchdog_interval_sec;
    int  modo_simulacao; /* 1 = offline/simulado, 0 = AMI real porta 5038 */
    int  dnd_inicial;    /* 1 = inicia bloqueando chamadas, 0 = normal */
    char admin_pin[32];
    int  max_pin_attempts;
    char log_path[MAX_STR_LEN];
    char blacklist_init[MAX_BLACKLIST][MAX_STR_LEN];
    int  blacklist_init_count;
} AppConfig;

/* Carrega e valida config.txt. Retorna 0 em sucesso, -1 em erro fatal. */
int config_load(const char *path, AppConfig *cfg);

#endif
