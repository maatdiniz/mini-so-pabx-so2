#ifndef COMMON_H
#define COMMON_H

#include <stdbool.h>
#include <stddef.h>
#include <pthread.h>

#define MAX_STR_LEN       128
#define MAX_MSG_LEN       256
#define MAX_BLACKLIST     16
#define MAX_EVENTS        64
#define MAX_LOG_QUEUE     128

/* Estados possíveis do ramal monitorado */
typedef enum {
    STATE_DESCONECTADO = 0,
    STATE_LIVRE,
    STATE_TOCANDO,
    STATE_EM_CHAMADA,
    STATE_BLOQUEADO,
    STATE_ERRO
} RamalState;

/* Prioridades da política de atendimento de eventos (maior = mais urgente) */
typedef enum {
    PRIO_BAIXA   = 1, /* Rotina: ping periódico, atualização de status */
    PRIO_NORMAL  = 2, /* Comandos de CLI, eventos normais de chamada */
    PRIO_ALTA    = 3  /* Emergência: chamada de blacklist/DND, falha de link AMI */
} EventPriority;

/* Tipos de eventos tratados pelo controlador */
typedef enum {
    EVT_NONE = 0,
    EVT_WATCHDOG_CHECK,
    EVT_AMI_CONNECTED,
    EVT_AMI_DISCONNECTED,
    EVT_CALL_RINGING,
    EVT_CALL_ANSWERED,
    EVT_CALL_HANGUP,
    EVT_BLACKLIST_HIT,
    EVT_CMD_SET_DND,
    EVT_CMD_FORCE_CHECK,
    EVT_CMD_FORCE_HANGUP,
    EVT_SHUTDOWN
} EventType;

typedef struct {
    EventType     type;
    EventPriority priority;
    char          caller[MAX_STR_LEN];
    char          channel[MAX_STR_LEN];
    char          detail[MAX_MSG_LEN];
} SystemEvent;

/* Estado global compartilhado protegido por mutex */
typedef struct {
    pthread_mutex_t lock;
    RamalState      ramal_state;
    bool            dnd_enabled;        /* Modo Não Perturbe / Bloqueio ativo */
    bool            ami_online;
    bool            running;
    int             total_calls;
    int             blocked_calls;
    int             failed_pin_attempts;
    bool            admin_locked;
    char            active_channel[MAX_STR_LEN];
    char            last_caller[MAX_STR_LEN];
    char            blacklist[MAX_BLACKLIST][MAX_STR_LEN];
    int             blacklist_count;
} SystemContext;

const char *ramal_state_to_str(RamalState st);
const char *priority_to_str(EventPriority p);
void sanitize_ami_field(char *str);
void trim_newline(char *str);
bool is_blacklisted(SystemContext *ctx, const char *caller);
bool add_blacklist_number(SystemContext *ctx, const char *caller);
bool remove_blacklist_number(SystemContext *ctx, const char *caller);

#endif
