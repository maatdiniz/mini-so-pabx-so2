# Relatório Técnico — Mini Sistema Operacional de Controle de Ramal PABX via AMI

**Disciplina:** Sistemas Operacionais II  
**Professor:** Fernando Gonçalves Abadia  
**Aluno:** Matheus Nogueira Diniz Amorim  
**Data:** 11/12/2026  
**Projeto:** Mini SO de Controle Concorrente em C (`mini_so_pabx`)  
**Ambiente Validado:** Linux Debian 12 (`gcc 12.2.0`, `pthreads`, sockets TCP) e macOS (`clang`)  

---

## 1. Descrição do Cenário e Problema Resolvido

Em sistemas de telefonia IP corporativos baseados em **Asterisk / FreePBX**, o gerenciamento de ramais, bloqueios temporários (*Não Perturbe / DND*), listas de bloqueio (*Blacklist*) e monitoramento de disponibilidade normalmente depende da interface web administrativa ou de módulos pesados.

Neste trabalho foi desenvolvido um **Mini Sistema Operacional de Controle em espaço de usuário em C (`mini_so_pabx`)** que atua como um núcleo lógico concorrente acoplado diretamente à **AMI (*Asterisk Manager Interface*, porta TCP `5038`)** — ou em **Modo Simulação offline (`MODO_SIMULACAO=1`)** para testes e avaliação sem infraestrutura externa.

Diferentemente de um simples leitor passivo de eventos, o sistema **monitora, decide e atua** em tempo real sobre um ramal específico (ex.: ramal `1001`):
- **Monitora** eventos de telefonia (`DialBegin`, `Newstate`, `BridgeEnter`, `Hangup`) e saúde do link (`Ping`, `ExtensionState`).
- **Decide** com base em estado compartilhado (DND ativo/inativo e blacklist) e prioridade do evento.
- **Atua** no servidor enviando `Action: Hangup` na porta `5038` para derrubar imediatamente chamadas indesejadas.

---

## 2. Arquitetura e Tarefas Concorrentes (`pthreads`)

O sistema foi estruturado com **5 tarefas concorrentes cooperantes** usando a biblioteca POSIX Threads (`pthread`):

1. **Thread Leitora AMI / Simuladora (`ami_reader_worker` — Reativa à Rede):**
   - Em `MODO_SIMULACAO=0`, estabelece conexão TCP com o servidor Asterisk (`192.168.0.204:5038`), realiza login (`Action: Login`) e faz leitura bloqueante (`recv` com timeout) de blocos `Chave: Valor` separados por `\r\n\r\n`, filtrando apenas eventos pertencentes ao `TARGET_EXTEN`.
   - Em `MODO_SIMULACAO=1`, sinaliza o ambiente como online e permite a injeção de chamadas simuladas pela CLI usando exatamente a mesma fila de eventos.
2. **Thread Watchdog (`watchdog_worker` — Periódica):**
   - Executa em intervalos configuráveis (`WATCHDOG_INTERVAL_SEC` em `config.txt`) enviando periodicamente eventos `EVT_WATCHDOG_CHECK` para verificar conectividade (`Action: Ping`) e estado do ramal (`Action: ExtensionState`).
3. **Thread Controladora / Atuadora (`controller_worker` — Reativa a Eventos):**
   - Permanece bloqueada na **Fila de Eventos com Prioridade** aguardando notificações. Ao receber um evento, atualiza a máquina de estados do ramal (`DESCONECTADO`, `LIVRE`, `TOCANDO`, `EM CHAMADA`, `BLOQUEADO`) e dispara ações reais no PABX (`ami_send_hangup`).
4. **Thread de Serviço de Log (`logger_worker` — Reativa):**
   - Consome uma fila circular dedicada e grava cada ocorrência em disco (`log.txt`) com timestamp `[AAAA-MM-DD HH:MM:SS]` e severidade (`INFO`, `ALERTA`, `ACAO`, `SEGURANCA`, `ERRO`).
5. **Thread Principal (`main` — Interface CLI):**
   - Exibe o menu textual, valida comandos do usuário, verifica PIN administrativo para operações sensíveis, injeta comandos de controle na fila e coordena o encerramento gracioso de todas as threads.

---

## 3. Mecanismo de Atendimento de Eventos (Fila de Prioridades)

Para atender ao requisito de política explícita de atendimento sem alterar o escalonador do kernel Linux, foi implementada em `priority_queue.c` uma **Fila de Eventos com Prioridade (3 níveis) em memória compartilhada**:

- **`PRIO_ALTA (3)` — Eventos Críticos:** quedas/reconexões da AMI (`EVT_AMI_DISCONNECTED`, `EVT_AMI_CONNECTED`), comandos administrativos urgentes (`EVT_CMD_SET_DND`, `EVT_CMD_FORCE_HANGUP`) e sinal de encerramento (`EVT_SHUTDOWN`).
- **`PRIO_NORMAL (2)` — Eventos Operacionais:** chamadas entrando (`EVT_CALL_RINGING`), atendidas (`EVT_CALL_ANSWERED`), encerradas (`EVT_CALL_HANGUP`) e checagens manuais.
- **`PRIO_BAIXA (1)` — Rotina Periódica:** verificações automáticas do Watchdog (`EVT_WATCHDOG_CHECK`).

Na inserção (`pqueue_push`), eventos de maior prioridade avançam na fila mantendo **ordem FIFO entre eventos de mesma prioridade**. Isso garante que um bloqueio de emergência ou queda de link nunca fique preso atrás de checagens periódicas de rotina.

---

## 4. Comunicação e Sincronização entre Tarefas

### 4.1 Mecanismos de Comunicação (IPC / Memória Compartilhada)
- **Fila de Eventos (`PriorityQueue`):** canal produtor-consumidor que conecta a Thread Leitora AMI, a Thread Watchdog e a CLI (produtoras) à Thread Controladora (consumidora).
- **Fila Circular de Logs (`AsyncLogger`):** canal dedicado para que nenhuma thread de tempo real fique travada em operações de E/S de disco.
- **Socket TCP (`AF_INET`):** comunicação em tempo real com o servidor Asterisk na porta `5038`.

### 4.2 Sincronização e Eliminação de Espera Ocupada (`busy-wait`)
- **`pthread_mutex_t` (`ctx->lock`, `pq->mutex`, `lg->mutex`, `ami->sock_lock`):** protege o estado compartilhado do ramal, os ponteiros das filas e o descritor do socket TCP, evitando **condições de corrida (*race conditions*)**, **inconsistência de estado** (ex.: contar chamadas simultaneamente em duas threads) e **corrupção de buffer**.
- **`pthread_cond_t` (`pq->not_empty`, `lg->not_empty`):** permite **espera bloqueante (`pthread_cond_wait`)** nas threads Controladora e Logger — quando não há eventos, o consumo de CPU é `0%` e não há perda de sinais nem uso de `sleep()` em laço.
- **`pthread_cond_timedwait` (`ctrl->wd_cond`):** utilizada na Thread Watchdog para temporização periódica precisa, permitindo que o comando de encerramento acorde e finalize o Watchdog instantaneamente sem esperar o fim do intervalo.

---

## 5. Sistema de Arquivos: Configuração e Log

- **`config.txt`:** armazenado em formato `CHAVE=VALOR`, lido na inicialização por `config_load()`. Contém parâmetros obrigatórios de negócio e infraestrutura: `AMI_HOST`, `AMI_PORT`, `AMI_USER`, `AMI_SECRET`, `TARGET_EXTEN`, `WATCHDOG_INTERVAL_SEC`, `MODO_SIMULACAO`, `DND_INICIAL`, `ADMIN_PIN`, `MAX_PIN_ATTEMPTS`, `LOG_PATH` e `BLACKLIST`. Parâmetros inválidos (porta fora de `1..65535`, intervalo inválido, `MODO_SIMULACAO != 0/1`) abortam com mensagem clara.
- **`log.txt`:** alimentado automaticamente pela thread `logger_worker` com timestamp completo (`[AAAA-MM-DD HH:MM:SS] [TIPO] Mensagem`), registrando inicialização, eventos de chamada, bloqueios automáticos, tentativas de PIN inválidas, comandos rejeitados e encerramento.

---

## 6. Medidas de Segurança e Proteção

1. **Restrição de operações críticas por PIN administrativo e bloqueio por tentativas:**
   Ativar/desativar DND, adicionar número à blacklist e forçar `Hangup` exigem o `ADMIN_PIN` configurado. Após `MAX_PIN_ATTEMPTS` erros consecutivos (padrão `3`), o perfil administrativo é bloqueado na sessão e o incidente é registrado com severidade `[SEGURANCA]`, evitando acionamento acidental ou não autorizado.
2. **Prevenção contra injeção de comandos no protocolo AMI (`sanitize_ami_field`):**
   Como a AMI é baseada em texto separado por `\r\n`, todas as entradas de configuração e usuário têm caracteres `\r` e `\n` removidos antes de compor pacotes `Chave: Valor`, impedindo que um usuário injete cabeçalhos arbitrários como `Action: Hangup\r\n`.
3. **Permissões restritas de arquivos (`chmod`):**
   - `config.txt` recebe automaticamente **`0600`** (`rw-------`), pois armazena `AMI_SECRET` e `ADMIN_PIN`.
   - `log.txt` recebe automaticamente **`0640`** (`rw-r-----`), protegendo históricos de chamadas contra leitura por terceiros no sistema.
4. **Validação estrita na CLI:** opções fora de `0..7` ou entradas não numéricas são rejeitadas com segurança e registradas no log.

---

## 7. Decisões Técnicas, Dificuldades e Melhorias Possíveis

- **Decisão pelo Modo Simulação Dual (`MODO_SIMULACAO=0|1`):** permitiu manter o realismo de integração com o servidor Asterisk real via Tailscale sem comprometer a portabilidade exigida na avaliação offline em laboratório Linux.
- **Dificuldades enfrentadas:**
  1. Fragmentação de pacotes TCP na leitura da AMI (`recv` pode entregar metade de um bloco de evento) — resolvida com buffer deslizante acumulando até `\r\n\r\n` e `memmove` do restante.
  2. Encerramento limpo sem deadlock quando a thread Watchdog dorme por vários segundos — resolvido substituindo `sleep()` por `pthread_cond_timedwait` com sinalização via `pthread_cond_broadcast`.
- **Melhorias futuras:** persistência automática de alterações da blacklist no `config.txt`, interface separada via `AF_UNIX` socket e envio de alertas via webhook/Telegram em caso de queda prolongada da AMI.
