# Manual de instalação — Wheel (cilindro rotativo)

Montagem das ligações, firmware e primeira colocação em funcionamento. O uso diário está no [manual de utilização](Manual_Utilizacao.md). A parte mecânica (cilindros, eixo, fixação do motor e batentes) não é tratada aqui.

## 1. Material

| Quantidade | Componente |
|---|---|
| 1 | AtomS3 Lite |
| 1 | Atomic Port ABC Base |
| 3 | HALL Unit |
| 1 | Unit HBridge v1.1 |
| 1 | Unit Relay |
| 1 | Botão de pressão (normalmente aberto) |
| 1 | Motor DC 12 V (Cytron *Power Window Motor with Coupling (Right)*) |
| 2 | Cabos em Y Grove, ou Unit Hub |
| 1 | Fonte 12 V DC 300 W (25 A), para o motor |
| 1 | Fonte 12 V DC, para a fechadura |
| 1 | Step-down 12 V para 5 V, para o AtomS3 Lite |
| 1 | Condensador cerâmico de 100 nF |
| 1 | Díodo de roda livre |
| 1 | Fechadura de 12 V DC (abre quando alimentada) |
| 2 | Ímanes para os fins de curso, conforme a mecânica, e 1 no objecto 1 |

## 2. Ligações

### 2.1 Port ABC

| Porta | Fio branco | Fio amarelo |
|---|---|---|
| A (vermelha) | HALL do objecto, G39 | livre |
| B (cinzenta) | HALL 0°, G8 | Botão externo, G7 |
| C (azul) | HALL 180°, G6 | Unit Relay, G5 |

- Nas portas B e C, o cabo em Y (ou o Unit Hub) junta as duas unidades na mesma porta.
- **Botão externo:** um terminal no fio amarelo (G7) e o outro no GND (fio preto). Não precisa de resistência. O toque longo neste botão **abre a fechadura**: coloque-o fora do alcance dos jogadores.
- **Unit HBridge:** no porto Grove do próprio AtomS3 Lite.
- Antes de ligar o relé, confirme 5 V entre o fio vermelho e o preto da porta C.

### 2.2 Posição dos HALL

- **HALL do objecto:** na base fixa, por baixo do compartimento da janela frontal. O objecto 1 leva um íman. O objecto 2 não é detetado.
- **HALL 0° e 180°:** são os fins de curso do cilindro interior. Têm de continuar ativos com o cilindro encostado aos batentes.

### 2.3 Alimentação e proteções

- Fonte de 12 V no terminal de potência da HBridge, com o **selector em tensão externa (12 V)**.
- Step-down 12 V → 5 V para o AtomS3 Lite. Antes de ligar, confirme no esquemático que a HBridge não põe 5 V no Grove ao mesmo tempo que o step-down.
- **100 nF** soldado entre os terminais do motor.
- Fechadura: segunda fonte de 12 V, pelos contactos **COM** e **NO** do relé.
- **Díodo** em paralelo com a bobina da fechadura, com o **cátodo no lado dos +12 V**.
- A Unit Relay suporta até 3 A a 30 V DC: confirme o consumo da fechadura.

Se o cilindro rodar no sentido errado (vai contra o batente dos 0° quando devia ir para os 180°), troque os dois fios do motor.

## 3. Firmware

### 3.1 Software

- [arduino-cli](https://arduino.github.io/arduino-cli/) (ou Arduino IDE).
- Core `m5stack:esp32` 3.3.9.
- Biblioteca `M5UnitHbridge` 1.0.0.

### 3.2 Compilar e carregar

Na pasta do projecto. Descubra a porta:

```bash
arduino-cli board list
```

Compile:

```bash
arduino-cli compile --fqbn m5stack:esp32:m5stack_atoms3:CDCOnBoot=cdc --libraries $HOME/Arduino/libraries Phase3
```

Carregue (substitua `<porta>`):

```bash
arduino-cli upload -p <porta> --fqbn m5stack:esp32:m5stack_atoms3:CDCOnBoot=cdc Phase3
```

**Modo de Download** (se a porta não aparecer): mantenha o botão de reset premido cerca de 2 s, até o LED interno acender a verde, e largue.

A atualização é sempre por USB. Os ajustes guardados mantêm-se.

## 4. Primeira colocação em funcionamento

1. Ligue a fonte de 12 V do motor **antes ou ao mesmo tempo** que o AtomS3 Lite.
2. Se o cilindro não estiver a 0°, volta lá sozinho: mantenha as mãos afastadas.
3. Abra a webapp ([manual de utilização](Manual_Utilizacao.md), secção 4) e, em **Calibração**, confirme que os três HALL mudam entre ON e OFF.
4. Em **Debugging**, rode para 180° e para 0°. **Rodar para 180° abre a fechadura.**
5. Faça um ciclo completo: pousar o objecto 1, apanhar o objecto 2, carregar no botão e retirar o objecto 1.

### Lista de verificação

- [ ] LED verde com o cilindro a 0° e a janela vazia.
- [ ] A fechadura só abre depois de o cilindro chegar aos 180°.
- [ ] O botão do AtomS3 Lite e o externo fazem o cilindro voltar a 0°.
- [ ] A fechadura fecha 3 s depois de o objecto ser retirado.
- [ ] O toque longo (3 s) no botão externo abre a fechadura.
- [ ] A webapp desliga-se sozinha ao fim de 5 min sem telemóvel ligado.
- [ ] A fechadura só abre depois de o objecto 1 ser pousado 3 s.
- [ ] Testes da [fase 5](Phase5/Testes.md) repetidos, se a montagem mudou.

## 5. Resolução de problemas

| Sintoma | Causa provável |
|---|---|
| LED vermelho desde o arranque e nada acontece | A HBridge não responde: verifique o cabo no porto Grove do AtomS3 Lite |
| LED vermelho depois de tentar rodar | Motor sem 12 V, fio do motor solto ou cilindro bloqueado |
| O motor não pára no batente | HALL ou íman fora do sítio |
| O cilindro roda para o lado errado | Fios do motor trocados |
| A fechadura não abre, mas o relé atua | Fonte da fechadura, fios no COM e NO |
| O botão externo não faz nada | Fio amarelo da porta B, GND, base Port ABC |
| Não há porta USB para carregar | Entre em modo de Download |

## 6. Referências

- [AtomS3 Lite](https://docs.m5stack.com/en/core/AtomS3%20Lite)
- [Atomic Port ABC Base](https://docs.m5stack.com/en/atom/Atomic_Port_ABC_Base)
- [Unit HBridge v1.1](https://docs.m5stack.com/en/unit/Unit_HBridge_v1.1)
- [Unit Relay](https://docs.m5stack.com/en/unit/relay)
- [HALL Unit](https://docs.m5stack.com/en/unit/hall)
