#include "controller.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

/* Tarefa periódica: usa pthread_cond_timedwait (sem busy-wait) para checar saúde do PABX */
static void *watchdog_worker(void *arg) {
    Controller *ctrl = (Controller *)arg;

    pthread_mutex_lock(&ctrl->wd_mutex);
    while (!ctrl->wd_stop) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += ctrl->cfg->watchdog_interval_sec;

        int rc = pthread_cond_timedwait(&ctrl->wd_cond, &ctrl->wd_mutex, &ts);
        if (ctrl->wd_stop) break;

        if (rc == ETIMEDOUT) {
            SystemEvent ev;
            memset(&ev, 0, sizeof(ev));
            ev.type = EVT_WATCHDOG_CHECK;
            ev.priority = PRIO_BAIXA;
            snprintf(ev.detail, sizeof(ev.detail),
                     "Watchdog periodico (%ds) no ramal %s",
                     ctrl->cfg->watchdog_interval_sec, ctrl->cfg->target_exten);
            pqueue_push(ctrl->pq, &ev);
        }
    }
    pthread_mutex_unlock(&ctrl->wd_mutex);
    return NULL;
}

/* Tarefa reativa: consome fila com prioridade, decide e atua no PABX */
static void *controller_worker(void *arg) {
    Controller *ctrl = (Controller *)arg;
    SystemEvent ev;

    while (pqueue_pop_blocking(ctrl->pq, &ev) == 0) {
        if (ev.type == EVT_SHUTDOWN) {
            logger_log(ctrl->logger, LOG_INFO, "Controlador recebeu EVT_SHUTDOWN.");
            break;
        }

        switch (ev.type) {
            case EVT_AMI_CONNECTED:
                pthread_mutex_lock(&ctrl->ctx->lock);
                ctrl->ctx->ami_online = true;
                if (ctrl->ctx->ramal_state == STATE_DESCONECTADO ||
                    ctrl->ctx->ramal_state == STATE_ERRO) {
                    ctrl->ctx->ramal_state = ctrl->ctx->dnd_enabled ? STATE_BLOQUEADO : STATE_LIVRE;
                }
                pthread_mutex_unlock(&ctrl->ctx->lock);
                logger_log(ctrl->logger, LOG_INFO, "[PRIO %s] %s",
                           priority_to_str(ev.priority), ev.detail);
                break;

            case EVT_AMI_DISCONNECTED:
                pthread_mutex_lock(&ctrl->ctx->lock);
                ctrl->ctx->ami_online = false;
                ctrl->ctx->ramal_state = STATE_DESCONECTADO;
                ctrl->ctx->active_channel[0] = '\0';
                pthread_mutex_unlock(&ctrl->ctx->lock);
                logger_log(ctrl->logger, LOG_ERRO, "[PRIO %s] %s",
                           priority_to_str(ev.priority), ev.detail);
                break;

            case EVT_WATCHDOG_CHECK:
                pthread_mutex_lock(&ctrl->ctx->lock);
                bool online = ctrl->ctx->ami_online;
                pthread_mutex_unlock(&ctrl->ctx->lock);
                if (online) {
                    if (ami_send_ping(ctrl->ami) != 0 ||
                        ami_send_extension_state(ctrl->ami, ctrl->cfg->target_exten) != 0) {
                        logger_log(ctrl->logger, LOG_ALERTA,
                                   "Watchdog detectou falha ao enviar Ping/ExtensionState.");
                    } else {
                        logger_log(ctrl->logger, LOG_INFO, "[PRIO %s] %s",
                                   priority_to_str(ev.priority), ev.detail);
                    }
                }
                break;

            case EVT_CALL_RINGING: {
                bool must_block = false;
                char reason[64] = {0};

                pthread_mutex_lock(&ctrl->ctx->lock);
                ctrl->ctx->total_calls++;
                snprintf(ctrl->ctx->last_caller, MAX_STR_LEN, "%s", ev.caller);
                snprintf(ctrl->ctx->active_channel, MAX_STR_LEN, "%s", ev.channel);

                if (ctrl->ctx->dnd_enabled) {
                    must_block = true;
                    snprintf(reason, sizeof(reason), "Modo Nao Perturbe (DND)");
                } else if (is_blacklisted(ctrl->ctx, ev.caller)) {
                    must_block = true;
                    snprintf(reason, sizeof(reason), "Numero em Blacklist");
                }

                if (must_block) {
                    ctrl->ctx->blocked_calls++;
                    ctrl->ctx->ramal_state = STATE_BLOQUEADO;
                } else {
                    ctrl->ctx->ramal_state = STATE_TOCANDO;
                }
                pthread_mutex_unlock(&ctrl->ctx->lock);

                if (must_block) {
                    logger_log(ctrl->logger, LOG_ACAO,
                               "[PRIO ALTA] Chamada de '%s' no canal '%s' BLOQUEADA (%s).",
                               ev.caller, ev.channel, reason);
                    ami_send_hangup(ctrl->ami, ev.channel);
                } else {
                    logger_log(ctrl->logger, LOG_INFO,
                               "Chamada recebida de '%s' tocando no ramal %s (%s).",
                               ev.caller, ctrl->cfg->target_exten, ev.channel);
                }
                break;
            }

            case EVT_CALL_ANSWERED:
                pthread_mutex_lock(&ctrl->ctx->lock);
                ctrl->ctx->ramal_state = STATE_EM_CHAMADA;
                pthread_mutex_unlock(&ctrl->ctx->lock);
                logger_log(ctrl->logger, LOG_INFO, "Chamada atendida (%s).", ev.channel);
                break;

            case EVT_CALL_HANGUP:
                pthread_mutex_lock(&ctrl->ctx->lock);
                ctrl->ctx->active_channel[0] = '\0';
                ctrl->ctx->ramal_state = ctrl->ctx->dnd_enabled ? STATE_BLOQUEADO : STATE_LIVRE;
                pthread_mutex_unlock(&ctrl->ctx->lock);
                logger_log(ctrl->logger, LOG_INFO, "Chamada encerrada (%s).", ev.detail);
                break;

            case EVT_CMD_SET_DND: {
                bool enable_dnd = (strcmp(ev.detail, "ON") == 0);
                char active_ch[MAX_STR_LEN] = {0};

                pthread_mutex_lock(&ctrl->ctx->lock);
                ctrl->ctx->dnd_enabled = enable_dnd;
                if (enable_dnd) {
                    if (ctrl->ctx->ramal_state == STATE_TOCANDO && ctrl->ctx->active_channel[0] != '\0') {
                        snprintf(active_ch, sizeof(active_ch), "%s", ctrl->ctx->active_channel);
                    }
                    ctrl->ctx->ramal_state = STATE_BLOQUEADO;
                } else if (ctrl->ctx->ami_online) {
                    ctrl->ctx->ramal_state = STATE_LIVRE;
                }
                pthread_mutex_unlock(&ctrl->ctx->lock);

                logger_log(ctrl->logger, LOG_ACAO, "Modo DND alterado para: %s",
                           enable_dnd ? "ATIVADO" : "DESATIVADO");
                if (active_ch[0] != '\0') {
                    ami_send_hangup(ctrl->ami, active_ch);
                }
                break;
            }

            case EVT_CMD_FORCE_HANGUP: {
                char active_ch[MAX_STR_LEN] = {0};
                pthread_mutex_lock(&ctrl->ctx->lock);
                snprintf(active_ch, sizeof(active_ch), "%s", ctrl->ctx->active_channel);
                if (active_ch[0] != '\0') {
                    ctrl->ctx->active_channel[0] = '\0';
                    ctrl->ctx->ramal_state = ctrl->ctx->dnd_enabled ? STATE_BLOQUEADO : STATE_LIVRE;
                }
                pthread_mutex_unlock(&ctrl->ctx->lock);

                if (active_ch[0] != '\0') {
                    ami_send_hangup(ctrl->ami, active_ch);
                    logger_log(ctrl->logger, LOG_ACAO,
                               "[PRIO ALTA] Hangup manual executado no canal %s.", active_ch);
                } else {
                    logger_log(ctrl->logger, LOG_ALERTA,
                               "Hangup manual solicitado, mas nao ha chamada ativa.");
                }
                break;
            }

            case EVT_CMD_FORCE_CHECK:
                ami_send_ping(ctrl->ami);
                ami_send_extension_state(ctrl->ami, ctrl->cfg->target_exten);
                logger_log(ctrl->logger, LOG_INFO, "Verificacao manual enviada ao ramal %s.",
                           ctrl->cfg->target_exten);
                break;

            default:
                break;
        }
    }

    return NULL;
}

int controller_start(Controller *ctrl, const AppConfig *cfg, SystemContext *ctx,
                     PriorityQueue *pq, AsyncLogger *logger, AmiClient *ami) {
    if (!ctrl || !cfg || !ctx || !pq || !logger || !ami) return -1;
    memset(ctrl, 0, sizeof(*ctrl));
    ctrl->cfg = cfg;
    ctrl->ctx = ctx;
    ctrl->pq = pq;
    ctrl->logger = logger;
    ctrl->ami = ami;

    if (pthread_mutex_init(&ctrl->wd_mutex, NULL) != 0) return -1;
    if (pthread_cond_init(&ctrl->wd_cond, NULL) != 0) {
        pthread_mutex_destroy(&ctrl->wd_mutex);
        return -1;
    }

    if (pthread_create(&ctrl->controller_thread, NULL, controller_worker, ctrl) != 0) {
        pthread_cond_destroy(&ctrl->wd_cond);
        pthread_mutex_destroy(&ctrl->wd_mutex);
        return -1;
    }

    if (pthread_create(&ctrl->watchdog_thread, NULL, watchdog_worker, ctrl) != 0) {
        pqueue_close(pq);
        pthread_join(ctrl->controller_thread, NULL);
        pthread_cond_destroy(&ctrl->wd_cond);
        pthread_mutex_destroy(&ctrl->wd_mutex);
        return -1;
    }

    return 0;
}

void controller_stop(Controller *ctrl) {
    if (!ctrl) return;

    pthread_mutex_lock(&ctrl->wd_mutex);
    ctrl->wd_stop = true;
    pthread_cond_broadcast(&ctrl->wd_cond);
    pthread_mutex_unlock(&ctrl->wd_mutex);
    pthread_join(ctrl->watchdog_thread, NULL);

    SystemEvent ev = { .type = EVT_SHUTDOWN, .priority = PRIO_ALTA };
    pqueue_push(ctrl->pq, &ev);
    pqueue_close(ctrl->pq);
    pthread_join(ctrl->controller_thread, NULL);

    pthread_cond_destroy(&ctrl->wd_cond);
    pthread_mutex_destroy(&ctrl->wd_mutex);
}
