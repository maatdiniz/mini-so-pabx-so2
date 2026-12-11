#include "config.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

const char *ramal_state_to_str(RamalState st) {
    switch (st) {
        case STATE_DESCONECTADO: return "DESCONECTADO";
        case STATE_LIVRE:        return "LIVRE";
        case STATE_TOCANDO:      return "TOCANDO";
        case STATE_EM_CHAMADA:   return "EM CHAMADA";
        case STATE_BLOQUEADO:    return "BLOQUEADO (DND/BLACKLIST)";
        case STATE_ERRO:         return "ERRO";
        default:                 return "DESCONHECIDO";
    }
}

const char *priority_to_str(EventPriority p) {
    switch (p) {
        case PRIO_ALTA:   return "ALTA";
        case PRIO_NORMAL: return "NORMAL";
        case PRIO_BAIXA:  return "BAIXA";
        default:          return "DESCONHECIDA";
    }
}

/* Remove \r e \n para impedir injeção de cabeçalhos/ações no protocolo texto AMI */
void sanitize_ami_field(char *str) {
    if (!str) return;
    size_t j = 0;
    for (size_t i = 0; str[i] != '\0'; i++) {
        if (str[i] != '\r' && str[i] != '\n') {
            str[j++] = str[i];
        }
    }
    str[j] = '\0';
}

void trim_newline(char *str) {
    if (!str) return;
    size_t len = strlen(str);
    while (len > 0 && (str[len - 1] == '\n' || str[len - 1] == '\r' ||
                       isspace((unsigned char)str[len - 1]))) {
        str[--len] = '\0';
    }
}

bool is_blacklisted(SystemContext *ctx, const char *caller) {
    if (!ctx || !caller || caller[0] == '\0') return false;
    for (int i = 0; i < ctx->blacklist_count; i++) {
        if (strcmp(ctx->blacklist[i], caller) == 0) {
            return true;
        }
    }
    return false;
}

bool add_blacklist_number(SystemContext *ctx, const char *caller) {
    if (!ctx || !caller || caller[0] == '\0') return false;
    if (is_blacklisted(ctx, caller)) return true;
    if (ctx->blacklist_count >= MAX_BLACKLIST) return false;
    snprintf(ctx->blacklist[ctx->blacklist_count], MAX_STR_LEN, "%s", caller);
    sanitize_ami_field(ctx->blacklist[ctx->blacklist_count]);
    ctx->blacklist_count++;
    return true;
}

bool remove_blacklist_number(SystemContext *ctx, const char *caller) {
    if (!ctx || !caller || caller[0] == '\0') return false;
    for (int i = 0; i < ctx->blacklist_count; i++) {
        if (strcmp(ctx->blacklist[i], caller) == 0) {
            for (int j = i; j < ctx->blacklist_count - 1; j++) {
                snprintf(ctx->blacklist[j], MAX_STR_LEN, "%s", ctx->blacklist[j + 1]);
            }
            ctx->blacklist_count--;
            ctx->blacklist[ctx->blacklist_count][0] = '\0';
            return true;
        }
    }
    return false;
}

static char *trim_both(char *s) {
    while (*s && isspace((unsigned char)*s)) s++;
    trim_newline(s);
    return s;
}

int config_load(const char *path, AppConfig *cfg) {
    if (!path || !cfg) return -1;
    memset(cfg, 0, sizeof(*cfg));

    /* Valores padrão seguros */
    snprintf(cfg->ami_host, sizeof(cfg->ami_host), "192.168.0.204");
    cfg->ami_port = 5038;
    snprintf(cfg->target_exten, sizeof(cfg->target_exten), "1001");
    cfg->watchdog_interval_sec = 5;
    cfg->modo_simulacao = 1;
    cfg->dnd_inicial = 0;
    snprintf(cfg->admin_pin, sizeof(cfg->admin_pin), "1234");
    cfg->max_pin_attempts = 3;
    snprintf(cfg->log_path, sizeof(cfg->log_path), "log.txt");

    /* Segurança: reforça permissão 0600 no config.txt (contém segredo AMI e PIN) */
    chmod(path, S_IRUSR | S_IWUSR);

    FILE *fp = fopen(path, "r");
    if (!fp) {
        fprintf(stderr, "[ERRO] Não foi possível abrir '%s'.\n", path);
        return -1;
    }

    char line[512];
    int line_no = 0;
    while (fgets(line, sizeof(line), fp)) {
        line_no++;
        char *p = trim_both(line);
        if (p[0] == '\0' || p[0] == '#') continue;

        char *eq = strchr(p, '=');
        if (!eq) {
            fprintf(stderr, "[AVISO] Linha %d ignorada em %s (formato inválido).\n", line_no, path);
            continue;
        }

        *eq = '\0';
        char *key = trim_both(p);
        char *val = trim_both(eq + 1);

        if (strcmp(key, "AMI_HOST") == 0) {
            snprintf(cfg->ami_host, sizeof(cfg->ami_host), "%s", val);
            sanitize_ami_field(cfg->ami_host);
        } else if (strcmp(key, "AMI_PORT") == 0) {
            int port = atoi(val);
            if (port < 1 || port > 65535) {
                fprintf(stderr, "[ERRO] AMI_PORT inválida (%s) em %s.\n", val, path);
                fclose(fp);
                return -1;
            }
            cfg->ami_port = port;
        } else if (strcmp(key, "AMI_USER") == 0) {
            snprintf(cfg->ami_user, sizeof(cfg->ami_user), "%s", val);
            sanitize_ami_field(cfg->ami_user);
        } else if (strcmp(key, "AMI_SECRET") == 0) {
            snprintf(cfg->ami_secret, sizeof(cfg->ami_secret), "%s", val);
            sanitize_ami_field(cfg->ami_secret);
        } else if (strcmp(key, "TARGET_EXTEN") == 0) {
            snprintf(cfg->target_exten, sizeof(cfg->target_exten), "%s", val);
            sanitize_ami_field(cfg->target_exten);
        } else if (strcmp(key, "WATCHDOG_INTERVAL_SEC") == 0) {
            int iv = atoi(val);
            if (iv < 1 || iv > 3600) {
                fprintf(stderr, "[ERRO] WATCHDOG_INTERVAL_SEC fora do intervalo 1..3600 (%s).\n", val);
                fclose(fp);
                return -1;
            }
            cfg->watchdog_interval_sec = iv;
        } else if (strcmp(key, "MODO_SIMULACAO") == 0) {
            if (strcmp(val, "0") != 0 && strcmp(val, "1") != 0) {
                fprintf(stderr, "[ERRO] MODO_SIMULACAO deve ser 0 ou 1.\n");
                fclose(fp);
                return -1;
            }
            cfg->modo_simulacao = atoi(val);
        } else if (strcmp(key, "DND_INICIAL") == 0) {
            cfg->dnd_inicial = (atoi(val) != 0) ? 1 : 0;
        } else if (strcmp(key, "ADMIN_PIN") == 0) {
            snprintf(cfg->admin_pin, sizeof(cfg->admin_pin), "%s", val);
        } else if (strcmp(key, "MAX_PIN_ATTEMPTS") == 0) {
            int m = atoi(val);
            cfg->max_pin_attempts = (m >= 1 && m <= 10) ? m : 3;
        } else if (strcmp(key, "LOG_PATH") == 0) {
            snprintf(cfg->log_path, sizeof(cfg->log_path), "%s", val);
        } else if (strcmp(key, "BLACKLIST") == 0) {
            char buf[512];
            snprintf(buf, sizeof(buf), "%s", val);
            char *tok = strtok(buf, ",");
            while (tok && cfg->blacklist_init_count < MAX_BLACKLIST) {
                char *clean = trim_both(tok);
                if (clean[0] != '\0') {
                    snprintf(cfg->blacklist_init[cfg->blacklist_init_count++], MAX_STR_LEN, "%s", clean);
                }
                tok = strtok(NULL, ",");
            }
        }
    }

    fclose(fp);

    if (cfg->modo_simulacao == 0 && (cfg->ami_user[0] == '\0' || cfg->ami_secret[0] == '\0')) {
        fprintf(stderr, "[ERRO] MODO_SIMULACAO=0 exige AMI_USER e AMI_SECRET preenchidos.\n");
        return -1;
    }

    return 0;
}
