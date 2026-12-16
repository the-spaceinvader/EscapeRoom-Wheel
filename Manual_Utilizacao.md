# Manual de utilização — Wheel (cilindro rotativo)

Uso diário, LED, webapp e resolução de erros. A montagem e o firmware estão no [manual de instalação](Manual_Instalacao.md).

## 1. O que o sistema faz

Quando o jogador coloca o objecto 1 na janela, o cilindro roda 180°, mostra o objecto 2 e **só depois** abre a fechadura da sala seguinte.

> **Atenção:** o cilindro move-se sozinho (no arranque e após uma falha). Não mexa no interior com o sistema ligado.

## 2. Preparar uma sessão de jogo

1. Cilindro a 0° e janela vazia (sem o objecto 1).
2. Ligue a alimentação. LED **verde** = pronto.

### Durante o jogo

1. O jogador pousa o objecto 1 na janela.
2. Se o objecto se mantiver 3 s, o cilindro roda 180° (LED amarelo) e mostra o objecto 2.
3. Só quando o cilindro chega aos 180° é que a fechadura abre (LED azul). Fica aberta até ao rearme.

### Entre sessões

Com o sistema ligado:

1. Feche a porta e volte a pôr o objecto 2 no seu compartimento.
2. Carregue no **botão** (o do AtomS3 Lite ou o externo): o cilindro volta a 0°. A fechadura continua aberta.
3. Retire o objecto 1, que voltou à janela com o cilindro. Ao fim de 3 s a fechadura fecha e o LED fica verde.

**Abrir a porta à mão:** mantenha premido o botão externo durante 3 s. Com a janela vazia, a fechadura volta a fechar ao fim de 3 s (o tempo de estabilidade). Não funciona com o motor a rodar. Em Falha, só abre a fechadura.

O objecto é ignorado com o cilindro a rodar, aberto ou a regressar. Retirar o objecto antes dos 3 s cancela o arranque.

### Ao ligar

| Situação | O que acontece |
|---|---|
| 0°, objecto ausente | Armado (verde) |
| 0°, objecto presente | Espera que o objecto seja retirado (branco) |
| 180° ou posição desconhecida | Volta sozinho a 0° |

## 3. O que significa o LED

| Cor | Significado |
|---|---|
| Branco | À espera de retirar o objecto |
| Verde | Armado |
| Amarelo | Cilindro a rodar |
| Azul | Aberto, ou a aguardar rearme (fechadura aberta) |
| Vermelho | Falha |
| 3 piscas magenta | Toque longo reconhecido no botão do AtomS3 Lite |
| 1 pulso magenta longo a cada 3 s | Webapp ligada, sem telemóvel |
| 2 pulsos magenta curtos a cada 3 s | Webapp ligada, com telemóvel |

## 4. Abrir a webapp

1. Mantenha premido o botão **do AtomS3 Lite** durante 3 s (o externo não serve).
2. No telemóvel, ligue à rede Wi-Fi **Wheel**, palavra-passe **mission2escape**.
3. Abra `http://192.168.4.1` no browser.

Outro toque longo desliga a webapp. Sem nenhum telemóvel ligado à rede durante 5 min, desliga-se sozinha. Ao ligar o sistema, está sempre desligada. O jogo continua a funcionar com ela ligada.

### 4.1 Ajustes

| Parâmetro | De fábrica | Intervalo |
|---|---|---|
| Tempo de estabilidade | 3 s | 2 a 5 s, passos de 0,5 s |
| Tempo máximo de rotação | 3 s | 2 a 5 s, passos de 0,5 s |
| Abrandar antes do fim de curso | ligado | ligado ou desligado |
| Início do abrandamento | 1,2 s | 0,8 a 2 s, passos de 0,1 s |

Carregue em **Guardar**. Um valor fora do intervalo é recusado. Com o motor a rodar, o novo valor só se aplica quando parar. **Repor valores de fábrica** pede confirmação.

O tempo máximo conta a viagem toda: o abrandamento torna a rotação mais lenta, sobretudo se começar cedo. Depois de o mudar, confirme que a rotação ainda cabe no tempo máximo.

### 4.2 Calibração

Mostra os três HALL em direto: **ON** = íman detetado, **OFF** = sem íman.

### 4.3 Debugging

- **Estado:** estado do jogo, motor, relé e último erro (apaga-se ao desligar).
- **Rodar para 0° / 180°:** comporta-se como o jogo. Chegar aos 180° **abre a fechadura**. Em Falha, só se pode rodar para 0°.
- **Ativar relé:** abre a fechadura. A 0°, o sistema passa a aguardar rearme e, com o objecto ausente, fecha ao fim do tempo de estabilidade.
- **Repor relé:** fecha a fechadura.

Com o motor a rodar, os botões são recusados.

## 5. Falhas

Nas falhas do motor e dos sensores, o motor pára e o LED fica vermelho.

| Falha | O que o sistema faz | O que fazer |
|---|---|---|
| Tempo máximo de rotação excedido | 5 s depois tenta voltar a 0°, **uma só vez** | Retire o que bloqueia e carregue num botão |
| Falha a caminho dos 180° | A fechadura **abre na mesma** | Igual à anterior |
| Os dois fins de curso ativos | Motor inibido, sem tentativa automática | Verifique ímanes e HALL, depois carregue num botão |
| HBridge sem resposta no arranque | Fica vermelho e tenta de novo a cada segundo | Verifique o cabo da HBridge |
| STOP não confirmado pela HBridge | Erro registado, continua a tentar parar | **Desligue os 12 V** |

Pode carregar no botão antes dos 5 s: o cilindro volta logo. Se o regresso automático também falhar, só o botão tenta outra vez.

## 6. Resumo

| Quero | Faço |
|---|---|
| Voltar a 0° (cilindro aberto ou em falha) | Toque curto num dos botões |
| Fechar a porta | Retirar o objecto da janela e esperar 3 s |
| Ligar ou desligar a webapp | Toque longo (3 s) no botão do AtomS3 Lite |
| Abrir a fechadura à mão | Toque longo (3 s) no botão externo, ou webapp → Debugging → Ativar relé |
