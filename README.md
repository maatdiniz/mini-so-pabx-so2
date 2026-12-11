# Mini SO de Controle PABX via AMI (`pthreads` em C)

Sistema operacional de controle em espaço de usuário desenvolvido em **C (POSIX / `pthreads`)** para a disciplina de **Sistemas Operacionais II**, integrando **processos/threads concorrentes**, **fila de prioridades**, **sincronização sem espera ocupada**, **sistema de arquivos** e **segurança**, aplicado ao monitoramento e controle em tempo real de um ramal **Asterisk / FreePBX (`AMI :5038`)**.

---

## 1. Estrutura de Arquivos

```text
mini_so_pabx/
├── include/
│   ├── common.h          # Tipos compartilhados, estados do ramal, prioridades e sanitização
│   ├── config.h          # Parser e validação de config.txt
│   ├── priority_queue.h  # Fila de eventos com prioridade (mutex + condvar)
│   ├── logger.h          # Logger assíncrono em log.txt
│   ├── ami_client.h      # Cliente TCP socket puro (AMI 5038) + simulador offline
│   └── controller.h      # Controlador reativo + Watchdog periódico
├── src/                  # Implementação modular em C
├── Makefile              # Compilação padrão Linux / macOS
├── config.txt            # Parâmetros do sistema (chmod 0600)
├── log.txt               # Registro automático gerado em execução (chmod 0640)
└── RELATORIO.md          # Relatório técnico completo (3 a 6 páginas)
```

---

## 2. Compilação e Execução (Linux / macOS)

```bash
make
./mini_so_pabx config.txt
```

Para limpar binários e recompilar do zero:
```bash
make clean && make
```

---

## 3. Modos de Operação (`MODO_SIMULACAO` no `config.txt`)

- **`MODO_SIMULACAO=1` (Padrão para testes offline / avaliação):**
  Não exige conexão com o servidor Asterisk. O sistema inicia todas as 5 threads cooperantes, o Watchdog periódico dispara a cada `WATCHDOG_INTERVAL_SEC` segundos via `pthread_cond_timedwait`, e a opção `6` do menu permite simular chamadas reais (normais, em blacklist ou com DND ativado).
- **`MODO_SIMULACAO=0` (Modo Real conectado ao FreePBX / Asterisk na porta `5038/TCP`):**
  Conecta via socket TCP padrão na AMI, autentica com `AMI_USER`/`AMI_SECRET`, monitora eventos reais (`DialBegin`, `Newstate`, `BridgeEnter`, `Hangup`) para `TARGET_EXTEN` (`1001`) e envia `Action: Hangup` automático quando o modo DND está ativo ou o número está na blacklist.

### Configuração Mínima no Asterisk (`/etc/asterisk/manager_custom.conf` no `LXC 104`)
```ini
[miniso]
secret = trocar_segredo_ami
deny = 0.0.0.0/0.0.0.0
permit = 192.168.0.0/255.255.255.0
permit = 100.64.0.0/255.192.0.0
read = system,call
write = system,call
```
Depois recarregue no servidor: `asterisk -rx "manager reload"`.

---

## 4. Roteiro Rápido de Teste e Demonstração (5–8 min)

1. Execute `./mini_so_pabx config.txt` e escolha **`1`** para ver o estado inicial (`LIVRE`, `ONLINE`, Blacklist ativa).
2. Escolha **`6`** e simule uma chamada de **`1102`** → o ramal passa por `TOCANDO` → `EM CHAMADA` e grava no `log.txt`.
3. Escolha **`2`** (digite PIN errado `0000` para demonstrar **operação negada** no `log.txt` `[SEGURANCA]`, depois digite **`1234`** para ativar DND).
4. Escolha **`6`** novamente simulando **`1102`** ou **`9999`** (blacklist) → o controlador recebe prioridade **`ALTA`**, bloqueia a chamada e envia `Action: Hangup`.
5. Escolha **`7`** para testar rejeição de entrada maliciosa / injeção AMI.
6. Escolha **`0`** para encerrar todas as threads com segurança (`pthread_join`, `destroy`, `close`) e inspecione `log.txt` (`ls -la log.txt` mostrará `-rw-r-----`).
