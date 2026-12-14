# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

# Wheel — Cilindro rotativo

A especificação funcional está em @SPEC.md. Em caso de dúvida, é a referência.

O projecto `EscapeRoom_HALL_Relay` (pasta irmã em `ClaudeProjects`) serve de referência para a leitura dos HALL, o relé mantido, o AP com toque longo e a estrutura da webapp. Ficheiros a consultar: `Master/Master.ino` (leitura dos HALL, validada em hardware), `Game/Game.ino` (relé mantido, `setRelay()`) e `Webapp/Webapp.ino` (AP e webapp).

Diferenças a ter em conta ao reaproveitar o `Master.ino`: o projecto irmão usa 4 HALL (o quarto no Grove do AtomS3 Lite, pino 1), mas o Wheel usa 3, porque o Grove fica para a HBridge. No projecto irmão, a saída do HALL é activa a LOW e as portas A, B e C da Port ABC usam os GPIO 39, 8 e 6. Valores lidos no código do projecto irmão, a confirmar em bancada na fase 1.

## Estado do projecto
Sem git. `Phase2/Phase2.ino` é o jogo com o relé simulado (fase 2, testada em bancada; `SAVE_TEST_VALUES` e `EXHAUSTION_TEST` a 0, `USE_STOP_RAMP` a 1). `Phase2b/Phase2b.ino` junta o relé real (G5) e o botão de rearme externo (G7) (fase 2b, ciclo completo testado em bancada). `Phase3/Phase3.ino` e `Phase3/WebPage.h` acrescentam a webapp (fase 3, validada em hardware em 14-12-2026). A fase 5 (validação no cenário real) está concluída: 29 testes OK, registados em `Phase5/Testes.md`. Depois da fase 5 juntou-se à `Phase3` o regresso automático a 0°, 5 s após uma falha por tempo máximo (uma só tentativa), testado pelo utilizador; a versão anterior, validada no cenário, está em `Phase3_validado/`. Há quatro sketches de bancada: `Phase1/Phase1.ino` (fase 1, fechada: mede o tempo de rotação com os HALL), `PwmTest/PwmTest.ino`, `PwmTestV2/PwmTestV2.ino` e `PwmTestV3/PwmTestV3.ino` (testes de PWM e de leitura I2C da HBridge). Compilam e carregam com `arduino-cli` (ver Toolchain); não há testes automáticos.

## Arquitectura (visão global)
- Um só nó AtomS3 Lite (**Mestre**): 3 × HALL, Unit HBridge, Unit Relay da fechadura (G5), botão de rearme externo (G7), estado do jogo, AP e webapp. Sem Remoto nem ESP-NOW.
- Sensor activo = íman detectado. O HALL do objecto é ignorado enquanto o cilindro roda.
- Fluxo: Armado → objecto ausente durante o tempo de estabilidade → A rodar (0°→180°) → Aberto (só então o relé é activado) → Regresso (toque curto no botão do Mestre ou no externo) → Rearme (só a 0°, com o objecto presente durante o tempo de estabilidade). Em Falha, a porta abre na mesma.
- O jogo continua a funcionar com o AP ligado.

## Toolchain
- Usa `arduino-cli`. Nunca pedir a porta série: descobre-a com `arduino-cli board list`.
- FQBN do AtomS3 Lite: `m5stack:esp32:m5stack_atoms3` (usado em `compile` e `upload` no `.claude/settings.local.json` do projecto irmão `EscapeRoom_HALL_Relay`).

## Regras de trabalho
- Comunica em português de Portugal.
- Antes de escrever, rever ou explicar código ou circuitos, consulta a skill `physical-computing-dev`.
- Antes de gerar código ou ficheiros, apresenta a análise e o plano, e aguarda a minha confirmação explícita.
- "Avança" autoriza a geração, mas não dispensa uma análise que ainda não tenha sido feita e confirmada.
- Não alteres valores que não foram pedidos.
- Não acrescentes funções ou comandos que não estejam na especificação sem me perguntares primeiro.
- Se a especificação for omissa ou contraditória, pergunta em vez de assumir.
- Uma decisão que eu já tenha respondido fica fechada: não a voltes a perguntar. Um pormenor realmente novo é apresentado à parte, identificado como novo.
- Cada fase corre numa sessão própria.
- Não carregues para a placa sem a minha autorização explícita.

## Fases de implementação
Implementa uma fase de cada vez e aguarda o meu teste em hardware antes de passar à seguinte.

1. Mestre, sensores e motor: leitura dos três HALL e comando do motor por PWM nos dois sentidos através da Unit HBridge v1.1. Serve para medir em bancada o tempo de rotação. A leitura da corrente foi abandonada por decisão minha: a 100 kHz bloqueia a HBridge com o motor a rodar (a 50 kHz não bloqueou nos testes) e não detecta carga a 40 %. A protecção é só o tempo máximo de rotação.
2. Jogo: sequência completa, arranque, falhas e persistência dos valores, com o relé simulado e sem webapp.
2b. Relé real e botão de rearme externo, em `Phase2b/`, a partir do `Phase2.ino`, sem webapp.
3. Webapp (parte da 2b): modo de configuração com AP e toque longo, ajustes, calibração, debugging e repor os valores de fábrica.
4. Retirada (era o Remoto).
5. Validação: teste no cenário real, incluindo o AP ligado durante o jogo.

## Valores a definir em bancada
Os valores de fábrica do tempo de estabilidade, do tempo máximo de rotação e do motor já estão definidos no SPEC.md, com os intervalos aceites na webapp. A frequência PWM é fixa em 2000 Hz (40 %, com rampa), sem ajuste na webapp. Para qualquer outro valor que falte, pergunta-me. Não o inventes.

## Por decidir
- Estados do LED para além do modo de operação e do erro: a propor e aprovar na implementação.
