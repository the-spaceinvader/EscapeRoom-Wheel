# Wheel — Fase 5: validação no cenário real

Registo da lógica **anterior** (o jogo arrancava ao retirar o objecto); a lógica invertida tem os testes da secção F no fim. Lista acordada em 2026-12-14, a partir do `SPEC.md` e de `Phase3/` (`Phase3.ino` e `WebPage.h`).

Executados pelo utilizador no cenário em 2026-12-14: todos OK.

Resultado: **OK**, **Falhou** (descrever nas notas) ou **Não feito**. Em branco = por executar.

## Antes de começar

| ID | Verificar | Resultado | Notas |
|---|---|---|---|
| P1 | Confirmado que a HBridge não põe 5 V no Grove a par do step-down (SPEC, "Verificação em bancada") | OK | |
| P2 | 100 nF soldado no motor, díodo na fechadura (cátodo nos +12 V), selector da HBridge em tensão externa | OK | |
| P3 | Cortes de alimentação feitos sem USB ligado, senão o AtomS3 Lite não reinicia | OK | |

## A. Ciclo completo, com o AP ligado e o telemóvel ligado à rede

| ID | Acção | Esperado | Resultado | Notas |
|---|---|---|---|---|
| A1 | Armado (verde), retirar o objecto | Após 3 s roda (amarelo), pára a 180°, e só depois a fechadura abre (azul) | OK | |
| A2 | Retirar e repor antes dos 3 s | Não roda | OK | |
| A3 | Em Aberto, pousar o objecto | Ignorado, a porta continua aberta | OK | |
| A4 | Toque no botão do Mestre, com o objecto presente | Volta a 0°; 3 s depois a fechadura fecha e fica Armado | OK | |
| A5 | O mesmo com o botão externo | Igual a A4 | OK | |
| A6 | Regresso sem objecto | Relé activo até o objecto estar pousado 3 s; retirá-lo antes cancela a contagem | OK | |
| A7 | Pousar o objecto em várias posições do compartimento | É sempre detectado | OK | |
| A8 | 20 ciclos seguidos | Nenhuma falha | OK | |
| A9 | Fora do SPEC: deixar a porta aberta o tempo máximo realista de um jogo | A fechadura mantém-se aberta e não aquece em excesso | OK | |

## B. Botões e AP

| ID | Acção | Esperado | Resultado | Notas |
|---|---|---|---|---|
| B1 | Toque longo no botão do Mestre, duas vezes | 3 piscas magenta; o AP liga e desliga; o jogo continua | OK | |
| B2 | Toque longo no botão externo, em Aberto | Ignorado | OK | |
| B3 | Toque curto em Armado, à espera do objecto e a aguardar rearme | Ignorado | OK | |
| B4 | Ciclo com o AP desligado; depois cortar a alimentação com o AP ligado | O ciclo funciona; arranca com o AP desligado | OK | |

## C. Arranques

| ID | Posição ao ligar | Esperado | Resultado | Notas |
|---|---|---|---|---|
| C1 | 0°, objecto presente | Armado | OK | |
| C2 | 0°, objecto ausente | LED branco, não roda nem abre | OK | |
| C3 | 180° | Volta sozinho a 0°; fechadura fechada | OK | |
| C4 | A meio (cortar durante a rotação) | Volta sozinho a 0° | OK | |

## D. Falhas

| ID | Como provocar | Esperado | Resultado | Notas |
|---|---|---|---|---|
| D1 | Sem energia, desligar um fio do motor; ligar (a 0°, com objecto) e retirar o objecto | Após o tempo máximo: LED vermelho e a porta abre. Um toque passa a "a aguardar rearme" | OK | |
| D2 | Em Aberto, com o motor parado, desligar um fio do motor; tocar duas vezes; religar o fio e tocar | Falha nas duas tentativas, com o relé activo; depois volta a 0° | OK | |
| D3 | Em Armado, encostar um íman ao HALL 180° | Falha imediata, motor inibido, porta fechada, toque ignorado. Sem o íman, um toque recupera | OK | |

## E. Webapp e persistência

| ID | Acção | Esperado | Resultado | Notas |
|---|---|---|---|---|
| E1 | Calibração | Os três HALL mudam em directo | OK | |
| E2 | Estabilidade 4 s, máximo 4 s, abrandamento desligado; guardar e cortar a alimentação | Valores mantidos e com efeito | OK | |
| E3 | Abrandamento ligado com início 1,5 s; guardar e cortar a alimentação | Valor mantido e com efeito | OK | |
| E4 | Valores fora do intervalo (1,5 s; 5,5 s; início 0,7 e 2,1 s) | Recusados, o anterior mantém-se | OK | |
| E5 | Repor os valores de fábrica; cortar a alimentação | Pede confirmação; ficam 3 s, 3 s, ligado, 1,2 s | OK | |
| E6 | Debugging: rodar para 180° e 0°, activar e repor o relé | Estado e erro correctos. Rodar para 180° abre a porta. "Activar relé" a 0° com o objecto fecha sozinho após o tempo de estabilidade | OK | |

## Observações

- Leitura do código (não alterado): se a HBridge não responder no arranque, o LED fica branco indefinidamente, como se estivesse à espera do objecto. O SPEC não prevê esta falha.

## F. Lógica invertida (o jogo arranca ao colocar o objecto)

Executados pelo utilizador em 2026-12-16, só os necessários (F1, F2, F4, F8, F9, F11): todos OK. Resultado: **OK**, **Falhou** ou **Não feito**.

| ID | Acção | Esperado | Resultado | Notas |
|---|---|---|---|---|
| F1 | Armado (verde, janela vazia), pousar o objecto | Após 3 s roda (amarelo), pára a 180°, e só depois a fechadura abre (azul) | OK |  |
| F2 | Pousar e retirar antes dos 3 s | Não roda | OK |  |
| F3 | Em Aberto, retirar e pousar o objecto | Ignorado, a porta continua aberta | Não feito | Código não alterado pela inversão |
| F4 | Toque no botão do Mestre, com o objecto no compartimento | Volta a 0°; o relé fica ativo até retirar o objecto 3 s; depois fecha e fica Armado | OK |  |
| F5 | O mesmo com o botão externo | Igual a F4 | Não feito | Código não alterado pela inversão |
| F6 | Regresso com o objecto retirado | Fecha 3 s depois de chegar a 0°; pousá-lo antes cancela a contagem | Não feito | Coberto pelo F4 |
| F7 | 20 ciclos seguidos | Nenhuma falha | Não feito | Código não alterado pela inversão |
| F8 | Arranque a 0°, janela vazia | Armado (verde) | OK |  |
| F9 | Arranque a 0°, objecto presente | LED branco, não roda nem abre; ao retirar 3 s fica Armado | OK |  |
| F10 | Provocar a falha do motor (como o D1), pousando o objecto | Após o tempo máximo: LED vermelho e a porta abre; 5 s depois volta a 0° | Não feito | Código não alterado pela inversão |
| F11 | Debugging: "Ativar relé" a 0° com a janela vazia | Abre e fecha sozinha ao fim de 3 s; o estado mostra "À espera de retirar o objecto" quando aplicável | OK |  |
