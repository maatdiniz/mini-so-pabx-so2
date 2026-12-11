#include "ami_client.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

static int send_raw_ami(AmiClient *ami, const char *payload) {
    if (!ami || !payload) return -1;
    if (ami->cfg->modo_simulacao) {
        return 0;
    }

    pthread_mutex_lock(&ami->sock_lock);
    int fd = ami->sock_fd;
    if (fd < 0) {
        pthread_mutex_unlock(&ami->sock_lock);
        return -1;
    }

    size_t total = strlen(payload);
    size_t sent = 0;
    while (sent < total) {
        ssize_t n = send(fd, payload + sent, total - sent, 0);
        if (n <= 0) {
            pthread_mutex_unlock(&ami->sock_lock);
            return -1;
        }
        sent += (size_t)n;
    }
    pthread_mutex_unlock(&ami->sock_lock);
    return 0;
}

int ami_send_ping(AmiClient *ami) {
    if (ami->cfg->modo_simulacao) return 0;
    return send_raw_ami(ami, "Action: Ping\r\n\r\n");
}

int ami_send_extension_state(AmiClient *ami, const char *exten) {
    if (ami->cfg->modo_simulacao) return 0;
    char clean[MAX_STR_LEN];
    snprintf(clean, sizeof(clean), "%s", exten);
    sanitize_ami_field(clean);

    char cmd[256];
    snprintf(cmd, sizeof(cmd),
             "Action: ExtensionState\r\nExten: %s\r\nContext: from-internal\r\n\r\n",
             clean);
    return send_raw_ami(ami, cmd);
}

int ami_send_hangup(AmiClient *ami, const char *channel) {
    if (!channel || channel[0] == '\0') return -1;
    if (ami->cfg->modo_simulacao) {
        logger_log(ami->logger, LOG_ACAO,
                   "[SIMULACAO] Enviado Action: Hangup para canal %s", channel);
        return 0;
    }

    char clean[MAX_STR_LEN];
    snprintf(clean, sizeof(clean), "%s", channel);
    sanitize_ami_field(clean);

    char cmd[256];
    snprintf(cmd, sizeof(cmd), "Action: Hangup\r\nChannel: %s\r\n\r\n", clean);
    return send_raw_ami(ami, cmd);
}

void ami_inject_simulated_call(AmiClient *ami, const char *caller, bool answer_after) {
    if (!ami || !caller) return;

    char clean_caller[MAX_STR_LEN];
    snprintf(clean_caller, sizeof(clean_caller), "%s", caller);
    sanitize_ami_field(clean_caller);

    char ch[MAX_STR_LEN];
    snprintf(ch, sizeof(ch), "PJSIP/%.90s-00000042", ami->cfg->target_exten);

    SystemEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = EVT_CALL_RINGING;
    ev.priority = PRIO_NORMAL;
    snprintf(ev.caller, sizeof(ev.caller), "%s", clean_caller);
    snprintf(ev.channel, sizeof(ev.channel), "%s", ch);
    snprintf(ev.detail, sizeof(ev.detail), "Chamada simulada recebida no ramal %s",
             ami->cfg->target_exten);
    pqueue_push(ami->pq, &ev);

    if (answer_after) {
        struct timespec ts = { .tv_sec = 1, .tv_nsec = 500000000 };
        nanosleep(&ts, NULL);
        pthread_mutex_lock(&ami->ctx->lock);
        bool still_ringing = (ami->ctx->ramal_state == STATE_TOCANDO);
        pthread_mutex_unlock(&ami->ctx->lock);
        if (still_ringing) {
            ev.type = EVT_CALL_ANSWERED;
            ev.priority = PRIO_NORMAL;
            snprintf(ev.detail, sizeof(ev.detail), "Chamada simulada atendida em %s", ch);
            pqueue_push(ami->pq, &ev);
        }
    }
}

static int connect_tcp(const char *host, int port) {
    struct addrinfo hints, *res = NULL, *rp = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%d", port);

    if (getaddrinfo(host, port_str, &hints, &res) != 0) {
        return -1;
    }

    int fd = -1;
    for (rp = res; rp != NULL; rp = rp->ai_next) {
        fd = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
        if (fd < 0) continue;

        struct timeval tv = { .tv_sec = 3, .tv_usec = 0 };
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

        if (connect(fd, rp->ai_addr, rp->ai_addrlen) == 0) {
            break;
        }
        close(fd);
        fd = -1;
    }

    freeaddrinfo(res);
    return fd;
}

static void process_ami_block(AmiClient *ami, const char *block) {
    char event_name[64] = {0};
    char channel[MAX_STR_LEN] = {0};
    char caller[MAX_STR_LEN] = {0};
    char exten[MAX_STR_LEN] = {0};
    char dest_exten[MAX_STR_LEN] = {0};
    char dest_channel[MAX_STR_LEN] = {0};
    char chan_state_desc[64] = {0};

    char copy[2048];
    snprintf(copy, sizeof(copy), "%s", block);

    char *saveptr = NULL;
    char *line = strtok_r(copy, "\n", &saveptr);
    while (line) {
        trim_newline(line);
        if (strncmp(line, "Event: ", 7) == 0) {
            snprintf(event_name, sizeof(event_name), "%s", line + 7);
        } else if (strncmp(line, "Channel: ", 9) == 0) {
            snprintf(channel, sizeof(channel), "%s", line + 9);
        } else if (strncmp(line, "DestChannel: ", 13) == 0) {
            snprintf(dest_channel, sizeof(dest_channel), "%s", line + 13);
        } else if (strncmp(line, "CallerIDNum: ", 13) == 0) {
            snprintf(caller, sizeof(caller), "%s", line + 13);
        } else if (strncmp(line, "Exten: ", 7) == 0) {
            snprintf(exten, sizeof(exten), "%s", line + 7);
        } else if (strncmp(line, "DestExten: ", 11) == 0) {
            snprintf(dest_exten, sizeof(dest_exten), "%s", line + 11);
        } else if (strncmp(line, "ChannelStateDesc: ", 18) == 0) {
            snprintf(chan_state_desc, sizeof(chan_state_desc), "%s", line + 18);
        }
        line = strtok_r(NULL, "\n", &saveptr);
    }

    if (event_name[0] == '\0') return;

    const char *target = ami->cfg->target_exten;
    char target_prefix[MAX_STR_LEN + 16];
    snprintf(target_prefix, sizeof(target_prefix), "PJSIP/%s-", target);

    bool matches_target =
        (strcmp(exten, target) == 0) ||
        (strcmp(dest_exten, target) == 0) ||
        (strncmp(channel, target_prefix, strlen(target_prefix)) == 0) ||
        (strncmp(dest_channel, target_prefix, strlen(target_prefix)) == 0);

    if (!matches_target) return;

    SystemEvent ev;
    memset(&ev, 0, sizeof(ev));
    snprintf(ev.caller, sizeof(ev.caller), "%s", caller[0] ? caller : "Desconhecido");
    snprintf(ev.channel, sizeof(ev.channel), "%s",
             dest_channel[0] ? dest_channel : channel);

    if (strcmp(event_name, "DialBegin") == 0 ||
        (strcmp(event_name, "Newstate") == 0 && strcmp(chan_state_desc, "Ringing") == 0)) {
        ev.type = EVT_CALL_RINGING;
        ev.priority = PRIO_NORMAL;
        snprintf(ev.detail, sizeof(ev.detail), "AMI %s no ramal %s", event_name, target);
        pqueue_push(ami->pq, &ev);
    } else if (strcmp(event_name, "BridgeEnter") == 0 ||
               (strcmp(event_name, "Newstate") == 0 && strcmp(chan_state_desc, "Up") == 0)) {
        ev.type = EVT_CALL_ANSWERED;
        ev.priority = PRIO_NORMAL;
        snprintf(ev.detail, sizeof(ev.detail), "AMI %s (em chamada)", event_name);
        pqueue_push(ami->pq, &ev);
    } else if (strcmp(event_name, "Hangup") == 0) {
        ev.type = EVT_CALL_HANGUP;
        ev.priority = PRIO_NORMAL;
        snprintf(ev.detail, sizeof(ev.detail), "AMI Hangup no canal %s", ev.channel);
        pqueue_push(ami->pq, &ev);
    }
}

static void *ami_reader_worker(void *arg) {
    AmiClient *ami = (AmiClient *)arg;

    if (ami->cfg->modo_simulacao) {
        SystemEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.type = EVT_AMI_CONNECTED;
        ev.priority = PRIO_ALTA;
        snprintf(ev.detail, sizeof(ev.detail), "Modo Simulacao iniciado (offline)");
        pqueue_push(ami->pq, &ev);

        /* Mantém thread cooperativa em espera controlada até encerramento */
        while (1) {
            pthread_mutex_lock(&ami->ctx->lock);
            bool run = ami->ctx->running;
            pthread_mutex_unlock(&ami->ctx->lock);
            if (!run) break;
            struct timespec ts = { .tv_sec = 0, .tv_nsec = 300000000 };
            nanosleep(&ts, NULL);
        }
        return NULL;
    }

    char read_buf[4096];
    size_t buf_len = 0;

    while (1) {
        pthread_mutex_lock(&ami->ctx->lock);
        bool run = ami->ctx->running;
        pthread_mutex_unlock(&ami->ctx->lock);
        if (!run) break;

        int fd = connect_tcp(ami->cfg->ami_host, ami->cfg->ami_port);
        if (fd < 0) {
            SystemEvent ev = { .type = EVT_AMI_DISCONNECTED, .priority = PRIO_ALTA };
            snprintf(ev.detail, sizeof(ev.detail), "Falha ao conectar em %s:%d",
                     ami->cfg->ami_host, ami->cfg->ami_port);
            pqueue_push(ami->pq, &ev);
            struct timespec ts = { .tv_sec = 3, .tv_nsec = 0 };
            nanosleep(&ts, NULL);
            continue;
        }

        pthread_mutex_lock(&ami->sock_lock);
        ami->sock_fd = fd;
        pthread_mutex_unlock(&ami->sock_lock);

        char login_pkt[512];
        snprintf(login_pkt, sizeof(login_pkt),
                 "Action: Login\r\nUsername: %s\r\nSecret: %s\r\nEvents: on\r\n\r\n",
                 ami->cfg->ami_user, ami->cfg->ami_secret);
        send_raw_ami(ami, login_pkt);

        SystemEvent ev_up = { .type = EVT_AMI_CONNECTED, .priority = PRIO_ALTA };
        snprintf(ev_up.detail, sizeof(ev_up.detail), "Conectado na AMI %s:%d",
                 ami->cfg->ami_host, ami->cfg->ami_port);
        pqueue_push(ami->pq, &ev_up);

        buf_len = 0;
        while (1) {
            pthread_mutex_lock(&ami->ctx->lock);
            bool still_running = ami->ctx->running;
            pthread_mutex_unlock(&ami->ctx->lock);
            if (!still_running) break;

            ssize_t n = recv(fd, read_buf + buf_len, sizeof(read_buf) - buf_len - 1, 0);
            if (n < 0) {
                if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
                    continue;
                }
                break;
            }
            if (n == 0) break;

            buf_len += (size_t)n;
            read_buf[buf_len] = '\0';

            char *sep;
            char *cursor = read_buf;
            while ((sep = strstr(cursor, "\r\n\r\n")) != NULL) {
                *sep = '\0';
                process_ami_block(ami, cursor);
                cursor = sep + 4;
            }
            size_t rem = strlen(cursor);
            if (rem > 0 && cursor != read_buf) {
                memmove(read_buf, cursor, rem);
            }
            buf_len = rem;
        }

        pthread_mutex_lock(&ami->sock_lock);
        if (ami->sock_fd >= 0) {
            close(ami->sock_fd);
            ami->sock_fd = -1;
        }
        pthread_mutex_unlock(&ami->sock_lock);

        SystemEvent ev_down = { .type = EVT_AMI_DISCONNECTED, .priority = PRIO_ALTA };
        snprintf(ev_down.detail, sizeof(ev_down.detail), "Conexao AMI encerrada");
        pqueue_push(ami->pq, &ev_down);
    }

    return NULL;
}

int ami_client_start(AmiClient *ami, const AppConfig *cfg, SystemContext *ctx,
                     PriorityQueue *pq, AsyncLogger *logger) {
    if (!ami || !cfg || !ctx || !pq || !logger) return -1;
    memset(ami, 0, sizeof(*ami));
    ami->cfg = cfg;
    ami->ctx = ctx;
    ami->pq = pq;
    ami->logger = logger;
    ami->sock_fd = -1;

    if (pthread_mutex_init(&ami->sock_lock, NULL) != 0) return -1;
    if (pthread_create(&ami->thread, NULL, ami_reader_worker, ami) != 0) {
        pthread_mutex_destroy(&ami->sock_lock);
        return -1;
    }
    return 0;
}

void ami_client_stop(AmiClient *ami) {
    if (!ami) return;
    pthread_mutex_lock(&ami->sock_lock);
    if (ami->sock_fd >= 0) {
        shutdown(ami->sock_fd, SHUT_RDWR);
        close(ami->sock_fd);
        ami->sock_fd = -1;
    }
    pthread_mutex_unlock(&ami->sock_lock);

    pthread_join(ami->thread, NULL);
    pthread_mutex_destroy(&ami->sock_lock);
}
