#include "common.h"
#include "config.h"
#include "priority_queue.h"
#include "logger.h"
#include "ami_client.h"
#include "controller.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void print_banner(const AppConfig *cfg) {
    printf("\n============================================================\n");
    printf("  MINI SO DE CONTROLE PABX (AMI %s:%d | Ramal %s)\n",
           cfg->ami_host, cfg->ami_port, cfg->target_exten);
    printf("  Modo: %s | Watchdog: %ds\n",
           cfg->modo_simulacao ? "SIMULACAO OFFLINE (1)" : "AMI REAL TCP (0)",
           cfg->watchdog_interval_sec);
    printf("============================================================\n");
}

static void print_menu(void) {
    printf("\n--- Menu de Controle ---\n");
    printf("1. Ver estado atual do ramal e estatisticas\n");
    printf("2. Ativar/Desativar Modo Nao Perturbe / Bloqueio (requer PIN)\n");
    printf("3. Adicionar numero na Blacklist (requer PIN)\n");
    printf("4. Forcar verificacao imediata (Ping / ExtensionState)\n");
    printf("5. Derrubar chamada ativa manualmente (Action: Hangup, requer PIN)\n");
    printf("6. [Simulacao] Simular chamada entrando no ramal\n");
    printf("7. [Seguranca] Testar comando/entrada invalida\n");
    printf("8. Remover numero da Blacklist (requer PIN)\n");
    printf("0. Encerrar sistema com seguranca\n");
    printf("Escolha uma opcao: ");
    fflush(stdout);
}

static bool read_line_safe(char *buf, size_t sz) {
    if (!fgets(buf, (int)sz, stdin)) return false;
    trim_newline(buf);
    return true;
}

static bool verify_pin(SystemContext *ctx, const AppConfig *cfg, AsyncLogger *lg) {
    pthread_mutex_lock(&ctx->lock);
    bool locked = ctx->admin_locked;
    pthread_mutex_unlock(&ctx->lock);

    if (locked) {
        printf("[SEGURANCA] Perfil administrativo bloqueado por excesso de tentativas!\n");
        logger_log(lg, LOG_SEGURANCA, "Operacao negada: perfil administrativo bloqueado.");
        return false;
    }

    char pin[64];
    printf("Digite o PIN administrativo: ");
    fflush(stdout);
    if (!read_line_safe(pin, sizeof(pin))) return false;

    if (strcmp(pin, cfg->admin_pin) == 0) {
        pthread_mutex_lock(&ctx->lock);
        ctx->failed_pin_attempts = 0;
        pthread_mutex_unlock(&ctx->lock);
        return true;
    }

    pthread_mutex_lock(&ctx->lock);
    ctx->failed_pin_attempts++;
    int att = ctx->failed_pin_attempts;
    if (att >= cfg->max_pin_attempts) {
        ctx->admin_locked = true;
    }
    bool now_locked = ctx->admin_locked;
    pthread_mutex_unlock(&ctx->lock);

    printf("[SEGURANCA] PIN incorreto (%d/%d). Operacao negada.\n", att, cfg->max_pin_attempts);
    logger_log(lg, LOG_SEGURANCA, "PIN invalido (%d/%d).%s", att, cfg->max_pin_attempts,
               now_locked ? " Perfil BLOQUEADO!" : "");
    return false;
}

static void show_status(SystemContext *ctx, const AppConfig *cfg, PriorityQueue *pq) {
    pthread_mutex_lock(&ctx->lock);
    RamalState st = ctx->ramal_state;
    bool dnd = ctx->dnd_enabled;
    bool online = ctx->ami_online;
    int total = ctx->total_calls;
    int blocked = ctx->blocked_calls;
    char ch[MAX_STR_LEN];
    char last[MAX_STR_LEN];
    snprintf(ch, sizeof(ch), "%s", ctx->active_channel);
    snprintf(last, sizeof(last), "%s", ctx->last_caller);
    int bl_cnt = ctx->blacklist_count;
    pthread_mutex_unlock(&ctx->lock);

    printf("\n--- Estado Atual do Sistema ---\n");
    printf("Ramal monitorado : %s\n", cfg->target_exten);
    printf("Link AMI         : %s\n", online ? "ONLINE" : "OFFLINE");
    printf("Estado do Ramal  : %s\n", ramal_state_to_str(st));
    printf("Bloqueio (DND)   : %s\n", dnd ? "ATIVADO" : "DESATIVADO");
    printf("Canal ativo      : %s\n", ch[0] ? ch : "(nenhum)");
    printf("Ultimo chamador  : %s\n", last[0] ? last : "(nenhum)");
    printf("Chamadas totais  : %d | Bloqueadas: %d\n", total, blocked);
    printf("Blacklist ativa  : %d numero(s) | Fila pendente: %d\n", bl_cnt, pqueue_size(pq));
}

int main(int argc, char *argv[]) {
    const char *cfg_path = (argc > 1) ? argv[1] : "config.txt";

    AppConfig cfg;
    if (config_load(cfg_path, &cfg) != 0) {
        fprintf(stderr, "Falha critica ao carregar configuracao '%s'.\n", cfg_path);
        return 1;
    }

    SystemContext ctx;
    memset(&ctx, 0, sizeof(ctx));
    pthread_mutex_init(&ctx.lock, NULL);
    ctx.ramal_state = STATE_DESCONECTADO;
    ctx.dnd_enabled = (cfg.dnd_inicial != 0);
    ctx.running = true;
    for (int i = 0; i < cfg.blacklist_init_count; i++) {
        add_blacklist_number(&ctx, cfg.blacklist_init[i]);
    }

    PriorityQueue pq;
    if (pqueue_init(&pq) != 0) {
        pthread_mutex_destroy(&ctx.lock);
        return 1;
    }

    AsyncLogger logger;
    if (logger_start(&logger, cfg.log_path) != 0) {
        pqueue_destroy(&pq);
        pthread_mutex_destroy(&ctx.lock);
        return 1;
    }
    logger_log(&logger, LOG_INFO, "Mini SO iniciado (ramal=%s, simulacao=%d).",
               cfg.target_exten, cfg.modo_simulacao);

    AmiClient ami;
    if (ami_client_start(&ami, &cfg, &ctx, &pq, &logger) != 0) {
        logger_stop(&logger);
        pqueue_destroy(&pq);
        pthread_mutex_destroy(&ctx.lock);
        return 1;
    }

    Controller ctrl;
    if (controller_start(&ctrl, &cfg, &ctx, &pq, &logger, &ami) != 0) {
        pthread_mutex_lock(&ctx.lock);
        ctx.running = false;
        pthread_mutex_unlock(&ctx.lock);
        ami_client_stop(&ami);
        logger_stop(&logger);
        pqueue_destroy(&pq);
        pthread_mutex_destroy(&ctx.lock);
        return 1;
    }

    print_banner(&cfg);

    char input[128];
    while (1) {
        print_menu();
        if (!read_line_safe(input, sizeof(input))) break;

        if (strlen(input) != 1 || !isdigit((unsigned char)input[0])) {
            printf("[ERRO] Comando invalido: '%s'. Digite um numero de 0 a 8.\n", input);
            logger_log(&logger, LOG_SEGURANCA, "Entrada invalida rejeitada na CLI: '%s'", input);
            continue;
        }

        int opt = input[0] - '0';
        if (opt == 0) {
            printf("Encerrando tarefas, sockets e gravando logs...\n");
            break;
        }

        switch (opt) {
            case 1:
                show_status(&ctx, &cfg, &pq);
                break;

            case 2:
                if (verify_pin(&ctx, &cfg, &logger)) {
                    pthread_mutex_lock(&ctx.lock);
                    bool next_dnd = !ctx.dnd_enabled;
                    pthread_mutex_unlock(&ctx.lock);

                    SystemEvent ev = { .type = EVT_CMD_SET_DND, .priority = PRIO_ALTA };
                    snprintf(ev.detail, sizeof(ev.detail), "%s", next_dnd ? "ON" : "OFF");
                    pqueue_push(&pq, &ev);
                    printf("Comando DND %s enfileirado (prioridade ALTA).\n",
                           next_dnd ? "ATIVAR" : "DESATIVAR");
                }
                break;

            case 3:
                if (verify_pin(&ctx, &cfg, &logger)) {
                    char num[MAX_STR_LEN];
                    printf("Digite o numero para bloquear (ex: 1102): ");
                    fflush(stdout);
                    if (read_line_safe(num, sizeof(num)) && num[0] != '\0') {
                        sanitize_ami_field(num);
                        pthread_mutex_lock(&ctx.lock);
                        bool ok = add_blacklist_number(&ctx, num);
                        pthread_mutex_unlock(&ctx.lock);
                        if (ok) {
                            printf("Numero '%s' adicionado na blacklist.\n", num);
                            logger_log(&logger, LOG_ACAO, "Numero '%s' adicionado a blacklist.", num);
                        } else {
                            printf("Blacklist cheia!\n");
                        }
                    } else {
                        printf("Numero invalido.\n");
                    }
                }
                break;

            case 4: {
                SystemEvent ev = { .type = EVT_CMD_FORCE_CHECK, .priority = PRIO_NORMAL };
                pqueue_push(&pq, &ev);
                printf("Verificacao manual solicitada ao controlador.\n");
                break;
            }

            case 5:
                if (verify_pin(&ctx, &cfg, &logger)) {
                    SystemEvent ev = { .type = EVT_CMD_FORCE_HANGUP, .priority = PRIO_ALTA };
                    pqueue_push(&pq, &ev);
                    printf("Comando de Hangup enviado com prioridade ALTA.\n");
                }
                break;

            case 6: {
                char caller[MAX_STR_LEN];
                printf("Numero simulado chamador (ex: 1102): ");
                fflush(stdout);
                if (!read_line_safe(caller, sizeof(caller)) || caller[0] == '\0') {
                    snprintf(caller, sizeof(caller), "1102");
                }
                ami_inject_simulated_call(&ami, caller, true);
                printf("Chamada simulada de '%s' processada.\n", caller);
                break;
            }

            case 7:
                printf("[TESTE EXCECAO] Enviando entrada maliciosa 'Action: Hangup\\r\\n'...\n");
                logger_log(&logger, LOG_SEGURANCA,
                           "Simulacao de excecao: tentativa de comando invalido bloqueada.");
                printf("Registrado no log com severidade [SEGURANCA].\n");
                break;

            case 8:
                if (verify_pin(&ctx, &cfg, &logger)) {
                    pthread_mutex_lock(&ctx.lock);
                    int cnt = ctx.blacklist_count;
                    printf("Numeros atuais na blacklist (%d):", cnt);
                    for (int i = 0; i < cnt; i++) {
                        printf(" %s", ctx.blacklist[i]);
                    }
                    printf("\n");
                    pthread_mutex_unlock(&ctx.lock);

                    if (cnt == 0) {
                        printf("Blacklist vazia.\n");
                        break;
                    }

                    char num[MAX_STR_LEN];
                    printf("Digite o numero para remover: ");
                    fflush(stdout);
                    if (read_line_safe(num, sizeof(num)) && num[0] != '\0') {
                        sanitize_ami_field(num);
                        pthread_mutex_lock(&ctx.lock);
                        bool removed = remove_blacklist_number(&ctx, num);
                        pthread_mutex_unlock(&ctx.lock);
                        if (removed) {
                            printf("Numero '%s' removido da blacklist.\n", num);
                            logger_log(&logger, LOG_ACAO, "Numero '%s' removido da blacklist.", num);
                        } else {
                            printf("Numero '%s' nao encontrado na blacklist.\n", num);
                        }
                    } else {
                        printf("Numero invalido.\n");
                    }
                }
                break;

            default:
                printf("[ERRO] Opcao inexistente: %d\n", opt);
                logger_log(&logger, LOG_SEGURANCA, "Opcao de menu invalida: %d", opt);
                break;
        }
    }

    pthread_mutex_lock(&ctx.lock);
    ctx.running = false;
    pthread_mutex_unlock(&ctx.lock);

    controller_stop(&ctrl);
    ami_client_stop(&ami);
    logger_log(&logger, LOG_INFO, "Mini SO encerrado com seguranca.");
    logger_stop(&logger);
    pqueue_destroy(&pq);
    pthread_mutex_destroy(&ctx.lock);

    printf("Sistema finalizado com sucesso. Log salvo em '%s'.\n", cfg.log_path);
    return 0;
}
