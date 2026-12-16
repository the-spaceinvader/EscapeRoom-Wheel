# Wheel — Cilindro rotativo

## Objetivo
Quando o jogador coloca o objecto 1 na janela frontal, o cilindro interior roda 180°, revela o objecto 2 e, só depois, abre a fechadura da porta para a sala seguinte.

A parte mecânica (cilindro exterior fixo, cilindro interior rotativo com dois compartimentos, eixo, rolamentos e fixação do motor) já está feita e fica fora desta especificação.

## Componentes

| Nó | Componentes | Função |
|---|---|---|
| **Mestre** (cilindro) | AtomS3 Lite, Atomic Port ABC Base, 3 × HALL Unit, Unit HBridge v1.1, Unit Relay, botão de rearme externo, motor DC 12 V (Cytron *Power Window Motor with Coupling (Right)*: 60 RPM, <15 A nominais, <28 A em bloqueio) | Lê os sensores, comanda o motor, gere o estado do jogo, aciona o relé da fechadura e disponibiliza a webapp |

Há um só nó.

### Ligações do Mestre

| Unidade | Ligação |
|---|---|
| Unit HBridge v1.1 (I2C) | Grove do AtomS3 Lite |
| HALL do objecto | Porta A da Port ABC |
| HALL 0° | Porta B da Port ABC |
| HALL 180° | Porta C da Port ABC |
| Botão de rearme externo | Porta B da Port ABC, fio amarelo (G7), e GND, com `INPUT_PULLUP` interno |
| Unit Relay | Porta C da Port ABC, fio amarelo (G5) |

- Os HALL usam o fio branco. O relé e o botão partilham a porta com um HALL, por cabo em Y ou Unit Hub.

- O HALL do objecto está na base fixa, por baixo do compartimento que fica na janela frontal. O objecto 1 leva um íman. O objecto 2 não é detetado.
- Os HALL 0° e 180° são os fins de curso do cilindro interior.

### Alimentação e proteções

| Nó | Alimentação | Proteção |
|---|---|---|
| Mestre | Fonte 12 V DC 300 W (25 A) no terminal de potência da HBridge, com o selector em tensão externa (12 V). Step-down 12 V para 5 V para o AtomS3 Lite | Condensador cerâmico de 100 nF soldado entre os terminais do motor |
| Fechadura | Segunda fonte 12 V DC, pelos contactos do relé | Díodo de roda livre em paralelo com a bobina da fechadura, com o cátodo no lado dos +12 V |

Verificação em bancada, antes de ligar: confirmar no esquemático se a Unit HBridge v1.1 põe 5 V no Grove a partir dos 12 V, para não haver duas fontes de 5 V em paralelo no Mestre.

## Funcionamento

- Sensor **ativo** = íman detetado.
- O relé é ativado e mantido até ao rearme, como no projecto `EscapeRoom_HALL_Relay` (`HIGH` = ativo). Está em repouso no arranque.

1. **Armado:** cilindro a 0°, objecto ausente, relé em repouso.
2. **Objecto colocado:** se o objecto se mantiver presente durante o tempo de estabilidade, o motor arranca, por PWM, no sentido dos 180°. Se o objecto for retirado antes, a contagem é cancelada.
3. **A rodar:** o HALL do objecto é ignorado. O motor pára ao atingir o HALL 180°.
4. **Aberto:** só depois de o cilindro chegar aos 180° é que o relé é ativado. O relé fica mantido.
5. **Regresso:** um toque curto no botão do Mestre ou no botão externo faz o motor rodar em sentido inverso até ao HALL 0°. O relé continua ativo.
6. **Rearme:** só é aceite com o cilindro a 0°. Quando o objecto se mantém ausente durante o tempo de estabilidade, o relé volta a repouso e o sistema volta a Armado. O objecto é ignorado com o cilindro a rodar, aberto ou a regressar.

### Arranque do Mestre

| Situação ao ligar | Comportamento |
|---|---|
| Cilindro a 0°, objecto ausente | Armado |
| Cilindro a 0°, objecto presente | Fica à espera de que o objecto seja retirado para armar. Não roda nem abre a porta |
| Cilindro a 180° | Volta a 0° sozinho |
| Posição desconhecida (nenhum fim de curso ativo) | Volta a 0° sozinho |

## Falhas

| Situação | Reação |
|---|---|
| Tempo máximo de rotação excedido | O motor pára, estado Falha, LED de erro |
| Os dois fins de curso ativos em simultâneo | Falha, motor inibido |
| HBridge sem resposta no arranque | LED de erro e jogo parado, com o relé em repouso, até a HBridge responder. A ligação é repetida a cada segundo |
| Falha a caminho dos 180° | A porta abre na mesma: o relé é ativado ao entrar em Falha |
| Toque curto (botão do Mestre ou externo) em Falha | Volta sempre a 0°. Se o regresso também falhar, o motor pára, o erro mantém-se e um novo toque tenta outra vez |
| 5 s depois de uma falha por tempo máximo, sem toque | Volta a 0° sozinho, uma só vez. Se o regresso também falhar, só um toque tenta outra vez. Não se aplica com os dois fins de curso ativos |

## Parâmetros ajustáveis

| Parâmetro | Valor de fábrica |
|---|---|
| Tempo de estabilidade | 3 s |
| Tempo máximo de rotação | 3 s |
| Abrandamento antes do fim de curso | Ligado |
| Início do abrandamento | 1,2 s |

Intervalos aceites, em passos de 0,5 s: tempo de estabilidade de 2 s a 5 s; tempo máximo de rotação de 2 s a 5 s. Início do abrandamento de 0,8 s a 2 s, em passos de 0,1 s. Fora do intervalo, a webapp recusa o valor, mantém o anterior e mostra o intervalo aceite.

Motor: PWM a 40 % de duty e 2000 Hz, fixos. Com o abrandamento ligado, a partir do instante de início o duty desce em degraus de 5 %, um a cada 100 ms, até ao duty de aproximação (30 %, fixo), e mantém-se aí até ao HALL do destino. No HALL, desce pelos degraus de 35, 30, 25 e 20 % que estejam abaixo do duty actual, em passos de 100 ms, e faz STOP. Com os dois HALL activos, STOP imediato. Há batentes mecânicos a 0° e a 180°, e os HALL ficam activos com o cilindro encostado.

Na webapp ajustam-se o abrandamento (ligado ou desligado) e o instante de início. Sem abrandamento, o duty mantém-se a 40 % até ao HALL do destino. A rampa na paragem é fixa. O tempo máximo de rotação conta a viagem inteira, incluindo o abrandamento.

Nome do dispositivo e do AP: `Wheel` (fixo). Palavra-passe do AP: `mission2escape` (fixa). Os valores mantêm-se depois de desligar o AP ou a alimentação.

## Modos de operação
- **Normal:** o AP e a webapp ficam desligados, e o jogo funciona de forma autónoma. É o modo em que arranca sempre.
- **Configuração:** um toque longo (3 s) no botão do Mestre liga o AP, e outro toque longo desliga-o. O AP desliga-se sozinho ao fim de 5 min sem nenhum telemóvel ligado; a contagem recomeça quando o último se desliga. O estado é indicado no LED.
- O jogo continua a funcionar normalmente enquanto o AP está ligado.
- O toque curto no botão do Mestre fica reservado para o regresso a 0°.
- O botão externo faz o mesmo que o toque curto no botão do Mestre, com o mesmo filtro de ressaltos. O toque longo (3 s) no botão externo abre a porta: ativa o relé, como o comando da webapp. Em Armado ou à espera do objecto passa a aguardar rearme e, com o objecto ausente, o relé volta a repouso ao fim do tempo de estabilidade. É ignorado com o motor a rodar.

## Feedback visual
- O LED do AtomS3 Lite indica o modo de operação e o erro.
- Os restantes estados a indicar no LED são propostos na implementação e aprovados antes de serem implementados.

## Webapp
- **Ajustes:** tempo de estabilidade, tempo máximo de rotação e abrandamento (ligado ou desligado e início). Repor os valores de fábrica, com pedido de confirmação.
- **Calibração:** estado dos três HALL, em direto.
- **Debugging:** rodar para 0° e para 180°, ativar e repor o relé, e ver o estado do jogo e os erros.

## Atualização de firmware
Por USB.

## Referências
- Unit HBridge v1.1: https://docs.m5stack.com/en/unit/Unit_HBridge_v1.1
- Unit Relay: https://docs.m5stack.com/en/unit/relay
- AtomS3 Lite: https://docs.m5stack.com/en/core/AtomS3%20Lite
- Atomic Port ABC Base: https://docs.m5stack.com/en/atom/Atomic_Port_ABC_Base
