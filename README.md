# Wheel — cilindro rotativo de escape room

Quando o jogador retira o objecto 1 da janela frontal, um cilindro interior roda 180°, revela o objecto 2 e, só depois, abre a fechadura da porta para a sala seguinte. Usa um AtomS3 Lite (ESP32-S3) com uma página de configuração no telemóvel.

## Documentação

| Ficheiro | Conteúdo |
|---|---|
| [`SPEC.md`](SPEC.md) | Especificação funcional (a referência) |
| [`Manual_Instalacao.md`](Manual_Instalacao.md) | Material, ligações, firmware e primeira colocação em funcionamento |
| [`Manual_Utilizacao.md`](Manual_Utilizacao.md) | Uso diário, LED, webapp e falhas |
| [`Phase5/Testes.md`](Phase5/Testes.md) | Validação no cenário real |

A parte mecânica (cilindros, eixo, fixação do motor e batentes) não está documentada aqui.

## Hardware

[AtomS3 Lite](https://docs.m5stack.com/en/core/AtomS3%20Lite), [Atomic Port ABC Base](https://docs.m5stack.com/en/atom/Atomic_Port_ABC_Base), 3 × [HALL Unit](https://docs.m5stack.com/en/unit/hall), [Unit HBridge v1.1](https://docs.m5stack.com/en/unit/Unit_HBridge_v1.1), [Unit Relay](https://docs.m5stack.com/en/unit/relay), um botão de pressão e um motor DC 12 V de limpa-vidros/elevador de vidros com acoplamento.

HALL nos GPIO 39, 8 e 6; relé no GPIO 5; botão externo no GPIO 7; HBridge no porto Grove.

## Firmware

O firmware em uso está em `Phase3/` (`Phase3.ino` e `WebPage.h`). A pasta `arquivo/` guarda versões anteriores e sketches de bancada.

Core `m5stack:esp32` 3.3.9 e biblioteca `M5UnitHbridge` 1.0.0:

```bash
arduino-cli compile --fqbn m5stack:esp32:m5stack_atoms3:CDCOnBoot=cdc Phase3
```

**Antes de usar, troque a palavra-passe do ponto de acesso** (`AP_PASSWORD`, em `Phase3/Phase3.ino`): o valor do repositório é público.

## Segurança

O cilindro move-se sozinho no arranque e após uma falha. O motor não tem leitura de corrente: a única protecção é o tempo máximo de rotação.

## Estado

Implementado e testado em hardware. Não há testes automáticos.

## Licença

GPL-3.0. Ver o ficheiro `LICENSE`.
