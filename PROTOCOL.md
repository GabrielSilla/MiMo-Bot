# Brobot Serial Protocol

Fonte única de verdade para o protocolo de texto usado na comunicação Serial
entre o **Brobot Core** (Arduino/ESP32) e o **Brobot Virtual Display** (PC).

Ambos os lados devem se manter sincronizados com este documento. Resolução
lógica: sempre **160x128** (paisagem).

Formato geral: uma linha ASCII por comando, terminada em `\n`, campos
separados por espaço. Parâmetros de cor são sempre `r g b` (0-255).

## Comandos de controle (host → Brobot Core)

Enviados via Serial Monitor ou por um script de teste no PC, para o Arduino.

| Comando        | Descrição                                              |
|----------------|----------------------------------------------------------|
| `FACE <nome>`  | Define a expressão. Valores: `NEUTRAL`, `HAPPY`, `SAD`, `ANGRY`, `SWEATING`, `SLEEPING`, `SLEEPY`, `COFFEE`, `MUSIC`, `WATCHING`, `MEETING`, `BUILDING`, `ERROR`, `READING`, `FINISHED`, `THINKING`, `PLAYING`, `BYE`, `IDLE` (limpa reunião+jogo+mídia de uma vez), `IDLE_MEETING`, `IDLE_GAME`, `IDLE_MEDIA` (cada um limpa só o próprio tier, ver Notificações abaixo) |
| `MSG <texto>`  | Define o texto exibido abaixo dos olhos (resto da linha). `MSG` sem texto limpa a mensagem. |
| `WEATHER <tempC> <condicao>` | Selo persistente de clima (canto superior esquerdo). `tempC` é inteiro (pode ser negativo). Condições: `CLEAR`, `CLOUDY`, `RAIN`, `STORM`, `SNOW`, `FOG`. `WEATHER` sem argumentos limpa o selo. |
| `TIME <HH:MM>` | Relógio persistente (canto superior direito). Core não tem RTC nem rede própria — quem envia isso é o app PC conectado. `TIME` sem texto limpa o relógio. A hora também define o **mood** do Peemo, mostrado como uma bateriazinha no topo, centralizada entre clima e relógio: Animado 07–16h (cheia), Fim de Dia 16–22h (metade), Cansado 22–07h (1 célula piscando). No `PEEMO84`, que não tem selos, a bateria fica à direita do cabeçalho "PEEMO SYSTEM v2.6". Sem `TIME`, sem selo. Ver specs/mood.md. |
| `THEME <nome>` | Estilo visual do display inteiro. Valores: `DEFAULT` (olhos + balão de mensagem, o padrão), `MATRIX` (olhos menores no canto inferior + log estilo console em verde no topo, ver abaixo), `P2M2` (a tela inteira vira um close da cúpula do R2D2, ver abaixo) `PEEMO84` (terminal CRT âmbar de 1984, ver abaixo) ou `GATINHO` (o `DEFAULT` com orelhas, focinho e bigodes), `GAMEBOY` (mesmo layout do `DEFAULT` nos 4 tons de verde do LCD do Game Boy original: fundo claro, tinta escura) ou `TAMAGOTCHI` (LCD de bichinho virtual de 1997: olhos de matriz de pontos, ícones de status nas laterais, boot com ovo chocando) ou `XP` (desktop do Windows XP: céu Bliss que muda com a hora do `TIME` — dia até 16h, fim de tarde até 19h, noite até 6h —, barra de tarefas com relógio, ícones de pasta e lixeira, balão amarelo para mensagens, boot com barra de progresso e tela "Desligando" no `BYE`). Persistente, como `WEATHER`/`TIME` — fica valendo até o próximo `THEME` chegar. |
| `LIGHT <ON\|OFF>` | **Só no `TAMAGOTCHI`** — `OFF` apaga a luz: a tela escurece (fundo escuro, tinta clara) e o bichinho fica dormindo, parado, sem andar, piscar nem mudar de rosto. Todo o resto continua visível e funcionando normalmente: clima, hora, mensagens, notificações, mídia e atividade da IA. `ON` volta ao normal. Qualquer `THEME` (inclusive o reenviado a cada reconexão) acende a luz de novo — o app PC reenvia `LIGHT OFF` logo depois se for o caso. Brobot.Sender manda isso com CTRL+SHIFT+L, que só fica registrado enquanto o tema Tamagotchi está selecionado. |
| `CLASSICCOLOR <cor>` | Cor primária do tema `DEFAULT` (olhos, ícones de canto e o selo de clima/hora) — **sem efeito nos outros temas**, que têm paleta própria e ignoram este comando por completo. Valores: `BLUE` (o teal original, padrão do Core), `GREEN` (o mesmo verde do `MATRIX`), `AMBER` (o mesmo âmbar do `PEEMO84`), `RED`, `PINK` ou `WHITE`. Persistente como `THEME` — fica guardado até o próximo `CLASSICCOLOR` chegar, mesmo trocando de tema e voltando para `DEFAULT`. |
| `SOUND <ON\|OFF>` | Liga/desliga os sons do buzzer (bipes R2D2 por expressão, ver Buzzer.cpp). Persistente — fica valendo até o próximo `SOUND` chegar. Padrão do Core: `ON`. Texto não reconhecido é ignorado (mantém o valor atual). |
| `BRIGHTNESS <0-100>` | Brilho do backlight em %, só no build da CYD (PWM nos GPIO 21/27, curva quadrática, mínimo efetivo 3%). Nos outros builds o valor é aceito e ignorado. Persistente até o próximo `BRIGHTNESS`; padrão `100`. Texto não numérico é ignorado. |
| `SCANLINES <ON\|OFF>` | Liga/desliga o filtro CRT completo da tela física (scanline rolante + chromatic fringing + tint quente + vinheta — ver ST7735PhysicalDisplay.cpp). Sem efeito no Brobot Virtual Display/build nativo, que nunca aplicam esse pós-processamento. Persistente — fica valendo até o próximo `SCANLINES` chegar. Padrão do Core: `ON`. |
| `STATS <cpu%> <cpuTempC> <gpu%> <gpuTempC> <ram%> <fps>` | Carga da máquina, para o Game Mode (ver abaixo). Todos inteiros; **-1** em qualquer campo significa "o app do PC não conseguiu essa medida" e é desenhado como `--`. `fps` é o único campo que não é carga/temperatura (vem do sensor "Framerate" do MSI Afterburner) — por isso é desenhado sem sufixo `%`/`C`. `STATS` sem argumentos limpa. Persistente como `WEATHER`/`TIME` — e, como eles, **não conta como interação**: chega a cada 2s enquanto um jogo está aberto, e se contasse o Peemo nunca mais dormiria. |
| `AISTATS <contexto%> <custoCents> <limite5h%> <limite7d%> <modelo>` | Telemetria da sessão de IA (ver abaixo). Os quatro primeiros são inteiros com a mesma convenção do `STATS`: **-1** = "o app do PC não tinha esse dado", desenhado como `--`. O custo vai em **centavos de dólar** porque o protocolo só carrega inteiros; o Core imprime de volta como `$1.24`. `<modelo>` é texto livre até o fim da linha (pode ter espaço, pode ser vazio). `AISTATS` sem argumentos limpa. Persistente e sem contar como interação, exatamente como `STATS`. |
| `NOTIFY <EXPRESSÃO> <texto>` | Levanta uma **notificação**: a maior prioridade do display, acima até da IA. Toma a tela inteira por 10s com uma animação dedicada e some sozinha (ver abaixo). Uma linha só, atômica, de propósito. |
| `ACHIEVEMENT <ID> <texto>` | Uma notificação especial pra uma das 10 conquistas do Peemo (ver abaixo) — mesma prioridade/duração/formato atômico do `NOTIFY`, só que `<ID>` escolhe qual acabamento único some ao troféu em vez de uma expressão comum. `<ID>`: `FIRST_CONTACT`, `EARLY_BIRD`, `NIGHT_OWL`, `COFFEE_MACHINE`, `ONE_MORE_GAME`, `VICTORY_ROYALE`, `AI_OVERLOAD`, `AUDIOPHILE`, `BREAK_TAKER`, `IDENTITY_CRISIS`. Um `<ID>` não reconhecido cai no acabamento de `FIRST_CONTACT` em vez de falhar a notificação inteira. |
| `REPORT <buildOk> <buildFail> <commits> <minReuniao> <minMidia> <minVideo> <minRedeSocial> <minJogo> <RATING> <texto>` | O Relatório do dia do Brobot.Sender (ver abaixo) — mesma prioridade/duração/formato atômico do `NOTIFY`/`ACHIEVEMENT`, com oito inteiros e um `<RATING>` (`PESSIMO`, `RUIM`, `QUESTIONAVEL`, `MEDIO`, `BOM`, `EXCELENTE`) antes do texto livre. `<minVideo>` (YouTube) e `<minRedeSocial>` (TikTok/Instagram/Facebook somados) são ambos subconjuntos de `<minMidia>`, mas contados separados um do outro — ver `YouTubeTabDetector.cs`/`SocialMediaTabDetector.cs`. O Core desenha os nove números como nove linhas separadas, não como frase — é a única notificação com olhos pequenos **no topo** em vez de à esquerda. |
| `PONG START` | Liga o minijogo Pong (ver abaixo), o "ANTI STRESS BUTTON" do Brobot.Sender — exclusivo, acima até de `NOTIFY`. |
| `PONG KEY <LEFT\|RIGHT> <DOWN\|UP>` | Estado bruto de uma tecla de seta (pressionada/solta) — quem decide velocidade/física da raquete é o Core, o app do PC só reporta a transição. |
| `PONG STOP` | Encerra o Pong na hora, jogo em andamento ou já na tela de fim de jogo, e volta ao normal. |
| `RPG START` | Liga a Batalha RPG (ver abaixo), sorteando 2 inimigos — exclusiva, igual ao Pong. |
| `RPG LEFT` / `RPG RIGHT` | Um passo do cursor no menu atual (ação, magia ou alvo) — evento discreto por tecla pressionada, não "segurar para mover" como o `PONG KEY`. |
| `RPG CONFIRM` | Confirma a opção selecionada. |
| `RPG STOP` | Encerra a batalha na hora e volta ao normal. |
| `STREAM START` | Liga o modo de vídeo (ver abaixo) — exclusivo, no mesmo nível do `PONG`/`RPG`: nenhum dos três roda ao mesmo tempo que outro. |
| `FRAME <seq> <bytes>` | Uma linha de cabeçalho seguida imediatamente de exatamente `<bytes>` de payload **binário** (não texto) no mesmo Stream — ver abaixo. Só tem efeito com `STREAM` ativo. |
| `STREAM STOP` | Encerra o modo de vídeo na hora e volta ao normal. Também acontece sozinho se nenhum `FRAME` chegar por 3s (app do PC caiu). |
| `BUZZ <cue>` | **Só para teste manual** — toca uma vinheta do buzzer direto, sem precisar chegar no evento real que a dispara. `<cue>`: `VICTORY` (a fanfarra de vitória de Final Fantasy do fim da Batalha RPG, ver `Buzzer::playRpgVictory`). Respeita `SOUND OFF`. Nome não reconhecido é ignorado. |
| `HOST USB` | **Keepalive do link USB** (o Core não responde). O Core escuta comandos tanto no WiFi/TCP quanto na porta USB (`Serial`, o USB nativo do ESP32-C3); o app PC que abre a USB manda `PING`, confere o `PEEMO`, e passa a mandar `HOST USB` a cada ~2s. Enquanto esse keepalive chega, o Core **desliga o WiFi** (rádio, servidor TCP e portal de configuração) e responde só pela USB. Sem ele por `USB_HOST_TIMEOUT_MS` (20s, `Config.h` — era 6s, mas uma travada de ~6s na UI do Sender já derrubava o modo USB) — cabo puxado, app fechado — o WiFi volta sozinho (`WiFi.begin()` na última rede que funcionou) e o app reconecta por TCP. Se o Core nunca chegou a subir o WiFi neste boot (a USB assumiu durante a tentativa de conexão ou o portal), perder a USB reinicia a placa para o boot normal. Qualquer byte na USB durante esse boot também aborta a espera por WiFi/portal, para um PC já plugado não esperar ~25s. Em modo USB o Core também escreve, a cada 5s, uma linha de diagnóstico `DIAG up=<millis desde o boot> rx=… heap=… maxblock=… abandoned=… dropped=…`. O `up=` existe para o app PC detectar um **reboot do Core sem a porta COM cair** (o USB-Serial-JTAG do C3 pode sobreviver ao reset): `up` diminuindo — ou >20s sem `DIAG` com a porta aberta — conta como reconexão e o Sender reenvia `THEME`, `CLASSICCOLOR` etc., que o Core esquece ao reiniciar. |
| `PING` | **O único comando que o Core responde** — devolve a linha `PEEMO <revisão>` (hoje `PEEMO 4`) para quem perguntou. Não mexe em nada: não é sobre o Brobot, é sobre o link. Existe para o app PC conseguir *achar* o Peemo na rede (ver abaixo). |

`WEATHER`, `TIME`, `THEME`, `CLASSICCOLOR`, `SOUND` e `SCANLINES` são independentes de `FACE`/`MSG`: não interrompem nem são interrompidos por eles, não "expiram" sozinhos, e ficam visíveis/valendo até o próximo comando do mesmo tipo substituí-los.

### Game Mode

Quando o Brobot.Sender detecta um jogo, ele já manda `FACE PLAYING` + `MSG
Jogando <nome>`; agora manda `STATS` junto, a cada 2 segundos. O Core decide
o que fazer com isso — o app do PC não escolhe tela nenhuma, só fornece os
números, igual ao que faz com clima e hora.

O que aparece depende do tema:

- **`MATRIX`**: uma terceira aba no log, `IA MIDIA [MONITOR]`. Ela mostra o
  nome do jogo (com o mesmo prefixo `> ` e a mesma quebra de linha de
  qualquer entrada do log) e, embaixo, quatro linhas: `CPU 25% 53C`,
  `GPU 12% 38C`, `RAM 66%`, `FPS 60`. O nome do jogo saiu da aba MIDIA e
  passou a viver aqui — música e vídeo continuam na MIDIA, que não tem
  stats. `FPS` vem do sensor "Framerate" do MSI Afterburner (ver
  `AfterburnerSensors.cs`) e só aparece com o Afterburner aberto; sem ele o
  campo chega como `--`, do mesmo jeito que qualquer outra leitura sem
  fonte.
- **`PEEMO84`**: mesma terceira aba `IA MIDIA [MONITOR]` do `MATRIX` (é o
  mesmo `LogTab`, não uma cópia), mas os números viram medidores de barra:
  uma linha por leitura, com rótulo, dez células, o percentual e a
  temperatura — `CPU [######····] 43% 61C`. As células são retângulos
  desenhados, não caracteres de bloco: a Font5x7 não tem glifo de bloco, e
  nesse tamanho um retângulo sai mais nítido. `FPS` é a exceção: sem barra
  (não é uma leitura de 0-100% — um monitor de alta taxa passa disso
  tranquilamente) e sem sufixo, só o rótulo e o número. As quatro linhas
  ficam em `y` fixo, então o nome do jogo quebrando em mais ou menos linhas
  não empurra os números — mesma razão pela qual `DEFAULT`/`P2M2` ancoram
  os deles na base da caixa.
- **`DEFAULT`**: a caixa de mensagem cresce e vira um painel fixo com o nome
  do jogo acima e, embaixo, uma grade 2x2 — `FPS`/`RAM` numa linha, `CPU`/
  `GPU` na de baixo:
  ```
  Jogando <nome>

  FPS 60                RAM 66%
  CPU 25% 53C   GPU 12% 38C
  ```
  A caixa tem 5 linhas: os olhos encolhem e sobem para o topo da tela
  enquanto o jogo roda, liberando espaço, e a grade usa só 2 dessas 5 —
  sobrando 3 para o nome do jogo (antes eram 3 medidores empilhados, um por
  linha, sobrando 2). Ela **não digita e não expira** — é um mostrador
  atualizado a cada 2s, e redigitar a cada atualização deixaria os números
  ilegíveis. `FPS`/`RAM` dividem uma linha por nenhum dos dois ter
  temperatura para mostrar, mesma razão de `CPU`/`GPU` dividirem a outra.
- **`P2M2`**: mesmo painel de `DEFAULT`, mas sem `FPS` e sem a grade — um
  medidor por linha (`CPU`, `GPU`, `RAM`), como antes. A caixa tem 4 linhas
  e a chapa do R2 fica intocada — a lente termina em y=77 e uma caixa de 5
  linhas começaria em y=71, cobrindo o olho dele; com 4 linhas ela começa em
  80 e passa raspando, sem sobra pra uma quarta leitura. Os três medidores
  ficam ancorados na base da caixa, então os números não se mexem conforme
  o nome do jogo quebra em mais ou menos linhas.

Os stats só são desenhados enquanto `PLAYING` é a expressão em cena. Um
`STATS` recebido fora disso é guardado e simplesmente não aparece, do mesmo
jeito que um `WEATHER` chega antes de haver espaço pra ele.

### Pong

O "ANTI STRESS BUTTON" do Brobot.Sender: um Pong solo, raquete embaixo,
controlada pelas setinhas esquerda/direita do PC. Quem manda é o app do PC,
mas quem decide tudo — posição da bola, colisão, pontuação, quando acabou —
é o Core, igual ao resto do protocolo. O app do PC só relata qual tecla
mudou de estado.

`PONG START` liga um modo **exclusivo**: enquanto está ativo, o Core para de
atualizar/desenhar `Personality`/`Face` por completo (nem pisca, nem olha ao
redor, nem dorme) e passa a atualizar/desenhar só o jogo — não é mais um tier
de prioridade, é um desvio total, acima até de `NOTIFY`. `PONG STOP` encerra
na hora, jogo em andamento ou já na tela de fim de jogo, e devolve a tela
para `Personality` no quadro seguinte.

Perder (a bola passa da raquete) mostra "GAME OVER" + a pontuação por alguns
segundos e volta ao normal sozinho — sem precisar de `PONG STOP`. Nesse
instante o Core manda uma linha de volta, a única deste protocolo que não é
resposta a um comando de desenho nem ao `PING`:

```
PONG OVER <pontuação>
```

Escrita direto no mesmo `Stream`, do mesmo jeito que a resposta do `PING`
(ver `Protocol.cpp`), seguida de um `PRESENT` — o que a deixa passar pelo
mesmo agrupamento em quadro que `BrobotConnection` já usa do lado do PC, sem
precisar de mecanismo novo. O Brobot.Sender usa essa linha só para saber a
hora certa de parar de escutar o teclado; ela não é redesenhada em lugar
nenhum.

### Batalha RPG

O segundo minigame exclusivo do Brobot.Sender, no mesmo espírito do Pong
acima: uma batalha por turno estilo Final Fantasy 1 contra 2 inimigos
temáticos de tecnologia (Bug, Vírus, Drone, Firewall, Roteador, IA Rebelde —
sorteados entre os seis, podendo repetir), com menu de Atacar/Magias/Fugir
embaixo e as magias limitadas a Bola de Fogo e Cura. Quem decide tudo — vida,
dano sorteado, ordem de turno e as animações — é o Core; o app do PC só
relata qual tecla mudou de estado, igual ao Pong. Atacar e Bola de Fogo
sorteiam entre 5 e 20 de dano; Cura e o ataque de cada inimigo sorteiam
entre 1 e 10 — os dois primeiros são mais fortes de propósito, senão uma
batalha contra 2 inimigos de 50 de vida cada, revidando 1-10 por rodada,
se arrastava bem mais do que uma pausa rápida devia.

`RPG START` sorteia o número de inimigos, a vida de cada um (sempre 50) e a
do Peemo (sempre 100), e liga o mesmo tipo de desvio exclusivo do Pong:
enquanto ativo, `Personality`/`Face` param de ser atualizados/desenhados por
completo. `Protocol::dispatch` é quem garante que o Pong e a Batalha RPG
nunca ficam ativos ao mesmo tempo — um `PONG START` chegando com a batalha
em andamento (ou vice-versa) é simplesmente ignorado.

Como o Pong, perder termina a batalha (`DERROTA...`) e volta ao normal
sozinho depois de alguns segundos — só que aqui só existe **uma vida**: ao
contrário de "perder a bola e jogar de novo", a Batalha RPG acaba de vez ao
zerar a vida do Peemo, com vitória (todos os inimigos derrotados) ou fuga
(`Fugir`, sempre bem-sucedida, sem chance de falha) como os outros dois
finais possíveis. Ao terminar por qualquer um desses três — nunca por um
`RPG STOP` vindo do app do PC, que já sabe o motivo — o Core manda uma linha
de volta, no mesmo formato do `PONG OVER`:

```
RPG OVER <VICTORY|DEFEAT|FLED>
```

Escrita direto no `Stream` seguida de um `PRESENT`, exatamente como o
`PONG OVER` — o Brobot.Sender usa essa linha só para saber a hora certa de
parar de escutar o teclado.

### STREAM / FRAME (vídeo)

Um terceiro modo exclusivo, no mesmo espírito do Pong e da Batalha RPG acima
— usado hoje pelo card GBA do Brobot.Sender (mGBA rodando no PC via
libretro, ver `specs/sender-gba.md`) e pelo teste de padrão sintético do
Modo teste. `STREAM START` liga um modo de vídeo genérico (não é "modo
GBA" — a ideia de espelhar a tela do PC também vai poder reaproveitar isso
depois): `Personality`/`Face` param de atualizar/desenhar por completo, o
framebuffer é limpo para preto **uma vez** e a partir daí só recebe dados de
stream. `Protocol::dispatch` garante que `STREAM` nunca fica ativo ao mesmo
tempo que `PONG`/`RPG`, e vice-versa, do mesmo jeito que os outros dois já se
excluem entre si.

Diferente de `PONG`/`RPG`, `FRAME` não é uma linha de texto: é um cabeçalho
`FRAME <seq> <bytes>` seguido imediatamente de exatamente `<bytes>` de
payload binário no mesmo Stream, antes de qualquer outra linha de comando.
`Protocol::poll` alterna para consumir bytes crus enquanto o payload não
termina, em vez de acumular linha por linha. O payload é uma sequência de
registros de linha, cada um com um cabeçalho de tamanho fixo seguido de
payload de tamanho variável:

```
[linha y (1 byte)] [codificação (1 byte)] [tamanho (2 bytes, big-endian)] [payload, <tamanho> bytes]
```

`codificação` é `0` (cru — exatamente 320 bytes, 160 pixels RGB565
big-endian) ou `1` (run-length: uma sequência de trincas
`[repetições (1 byte)] [pixel, 2 bytes big-endian]`, cada uma expandindo
para `repetições` cópias daquele pixel, até completar as 160 colunas da
linha). Quem decide qual codificação usar por linha é o remetente (ver
`GbaSession.EncodeRow`) — escolhe a que sair menor, então RLE nunca é pior
que cru, só melhor ou igual. `tamanho` é o que deixa o Core pular para o
próximo registro sem precisar entender RLE, só contar bytes; um registro
malformado (linha cortada no meio) é descartado sem travar o parser, e
`<bytes>` do cabeçalho `FRAME` continua sendo a contagem definitiva de
quando o payload inteiro terminou. Depois de aplicar o frame inteiro, o Core
responde direto no Stream, seguido de `PRESENT` — mesmo padrão de
`PONG OVER`/`RPG OVER`, para reaproveitar o agrupamento em quadro que o lado
do PC já
tem:

```
FRAMEOK <seq>
```

Um `FRAME` que chega sem `STREAM` ativo, ou enquanto outro `FRAME` ainda
está em andamento, é ignorado. Se nenhum `FRAME` chegar por 3s com `STREAM`
ativo, o Core assume que o app do PC caiu e volta sozinho para
`Personality`, sem precisar de `STREAM STOP`.

O filtro CRT (`SCANLINES`) e o próprio `present()` (push em SPI por
scanline) são os mesmos de sempre — o vídeo escreve direto no framebuffer
que `present()` já sabe desenhar, então nenhum dos dois precisou de código
novo. `main.cpp` segura `present()` enquanto `Protocol::isReceivingFrame()`
for verdadeiro: empurrar o canvas pro painel físico no meio de um `FRAME`
ainda chegando mostraria um quadro misturado (parte já atualizada, parte
ainda o frame anterior) — visível como *tearing*, um corte horizontal na
imagem — em vez de esperar o registro terminar de aplicar. O Brobot Virtual
Display (simulador) está fora de escopo por enquanto: `STREAM` ainda bloqueia
`Personality` nele (via `isActive()`), mas nenhuma linha de desenho é
gerada — ver `specs/sender-gba.md`.

### Telemetria da sessão de IA (`AISTATS`)

`AISTATS` é para uma sessão de IA o que o `STATS` é para um jogo: os números
que ficam **embaixo** da aba correspondente do log. Quem envia é o
`peemo-claude-statusline.ps1` — a *statusLine* do Claude Code, não um hook —,
que recebe um payload muito mais rico que qualquer hook (modelo, custo,
janela de contexto, limites de uso) e reenvia a cada nova resposta do
assistente.

Aparece só nos dois temas que têm log — `MATRIX` e `PEEMO84` — e só na aba
`IA`, em duas linhas ancoradas na base da região, com o log rolando acima:

```
Opus CTX 42%
$1.24 5H 31% 7D 12%
```

Duas linhas, e não cinco, porque a aba IA não tem folga: cada linha gasta
aqui é uma linha a menos de log. Ficam ancoradas embaixo pelo mesmo motivo
que os medidores do Game Mode ficam ancorados na base da caixa — são um
mostrador atualizado o tempo todo, e um número que dança conforme o texto
acima dele quebra não dá pra ler.

Nos temas sem log (`DEFAULT` e `P2M2`) o `AISTATS` é guardado e não
desenhado; lá a mesma informação continua chegando como uma `MSG` comum,
que é o que esses temas têm para mostrá-la.

Como é persistente, quem manda também precisa limpar: o Brobot.Sender manda
`AISTATS` sem argumentos quando a sessão do Claude Code termina
(`SessionEnd`) ou quando a ponte é desinstalada — senão a última leitura fica
congelada na tela para sempre, anunciando uma sessão que não existe mais.

### `PING` e a descoberta do Peemo na rede

O IP do Peemo vem do DHCP do roteador, então ele **muda sozinho** — um
desligar/ligar (do Peemo ou do roteador) pode devolver um endereço diferente,
e o endereço salvo no card Conexão do Brobot.Sender passa a apontar pra nada.
Quando isso acontece, o Sender varre a rede local procurando o Peemo
(`PeemoDiscovery`, ver CLAUDE.md): abre uma conexão em cada host da(s) sub-rede(s)
do próprio PC, e em cada um que aceitar a conexão manda `PING`.

Só quem responde `PEEMO` é adotado. Isso não é preciosismo: a porta 5555 não é
reservada pra este projeto (o ADB-over-network do Android, entre outros, usa a
mesma), e na própria rede onde isso foi desenvolvido havia um aparelho não
relacionado escutando nela — uma varredura do tipo "primeira porta aberta
vence" teria adotado esse aparelho como se fosse o Peemo e passado a mandar
`FACE`/`MSG` pra ele. A única exceção é o endereço que **já estava sendo
usado**: se ele continua aceitando conexão mas não responde `PING`, é assumido
como Peemo mesmo assim (placa com firmware anterior ao `PING`).

Consequência prática: **achar um Peemo que mudou de IP exige o firmware com
`PING`**. Sem ele, a varredura só consegue reconfirmar um endereço que já
funcionava.

**`THEME MATRIX`**: recolore tudo em verde e troca o balão de mensagem por um log estilo terminal no topo da tela (linhas prefixadas com `> `, mais antigas saem conforme novas entram — até 6 entradas). Toda mensagem que normalmente apareceria no balão (IA, mídia, jogos, pausa, boa-noite) vira uma linha nova nesse log. Os selos de clima e relógio **não** são trocados — continuam fixos nos cantos superiores exatamente como no `DEFAULT`, e o log começa abaixo deles. Como os dois já ficam visíveis o tempo todo, o log não carrega nenhuma linha periódica de hora/clima (uma versão anterior deste tema carregava, de quando os selos eram suprimidos aqui e o log era a única forma de ver essa informação). Puramente visual — os comandos `FACE`/`MSG`/`WEATHER`/`TIME` continuam funcionando exatamente igual por baixo, só a forma de desenhar muda.

**`THEME P2M2`**: a tela inteira deixa de ser um rosto no preto e vira um *close* da chapa da cúpula do R2D2 — fundo claro cobrindo o frame, painéis azul-marinho embutidos, a lente preta grande do fotorreceptor e, à direita dela, o painel lógico (a "bolinha") e um vent prateado. Diferente dos outros temas, **nenhuma expressão muda a forma do olho**: a lente é um disco preto fixo, que não pisca, não espreme e não muda de cor. Quem carrega tudo é a bolinha — que é como o R2 de verdade se expressa, piscando painéis em vez de mexer o olho (que nele é um vidro parado):

| Estado | Bolinha |
|---|---|
| repouso | vermelho vivo, piscando (apaga e volta) no lugar da piscada do olho |
| `THINKING` | pisca de forma intermitente e irregular |
| `ERROR` | três flashes em vermelho vivo, depois fica acesa |
| `FINISHED` | verde |
| `SLEEPING` | apagada |
| `COFFEE` | sem animação — só a mensagem (a xícara não é desenhada neste tema) |

O olhar em volta também é diferente: em vez de deslocar o olho, desliza o ponto branco de reflexo pela lente — numa lente preta lisa, o reflexo é a única coisa capaz de mostrar que ela girou. A diagonal superior-esquerda é excluída do sorteio de direções neste tema (é a única cujo deslocamento levaria o reflexo pra fora do vidro). Selos de clima/hora ficam azul-marinho (o fundo claro apaga as cores dos outros temas) e os ícones de canto (música/vídeo/livro/jogos/café/"Z Z Z") ficam vermelhos como a bolinha. O balão de mensagem continua cinza escuro com texto branco, igual ao `DEFAULT`.

Referência ao R2D2 no texto: cada caractere da mensagem, assim que revelado pelo efeito de digitação normal, aparece por um instante em **Aurebesh vermelho** antes de virar a **fonte latina branca** — fonte e cor trocam juntas, no relógio individual de cada caractere, então a frase mostra uma "frente de decodificação" atravessando a linha, com o começo já resolvido em branco e o fim ainda alienígena em vermelho. Funciona tanto no Brobot Virtual Display/build nativo (fonte bitmap própria, `AurebeshFont.cs`) quanto no firmware físico (ST7735, `GFXfont` própria, `AurebeshGFXFont.h`) — cobre só `A-Z`/`0-9` nos dois lados; qualquer outro caractere (espaço, pontuação, minúsculas/acentos) sempre desenha na fonte latina, mesmo que `AUREBESH` seja pedido.

**`FACE BYE`**: a despedida, e a única expressão em que o Peemo tem **mão**.
Uma mão só, à esquerda, com o rosto ao lado dela: dois dedos erguidos em V,
a palma e o polegar apontando para dentro.

Cada peça da mão é um quadrilátero dado pelos quatro cantos, e o aceno é uma
**rotação de verdade em torno do pulso** — os cantos são transformados e o
quadrilátero resultante é preenchido por scanline (achando onde cada linha
cruza as arestas). A primeira versão usava cisalhamento, deslocando cada
linha em proporção à altura, e o resultado *tomba* em vez de girar: a linha
do pulso fica parada, o que nesse tamanho lê claramente como o movimento
errado. Custa 16 pontos transformados por frame e nada por pixel.

Duas coisas que o giro exige e que a versão parada não exigia. A mão girando
varre uma caixa bem maior — os cantos chegam a ~26px de um lado e ~29px do
outro do pulso — então o pivô precisa dessa distância tanto da borda quanto
do rosto. E o `BYE` entra na lista de "ficar parado" do `Personality`: com os
olhos fixados ao lado da mão, o look-around os empurraria contra ela, o mesmo
motivo pelo qual o `COFFEE` já está nessa lista.

Como essa lista também zera a piscada normal, o `BYE` desenha **uma piscada
própria**, 1,4s após começar, ancorada em `FaceState::expressionStartedMs` —
um rosto de olhar fixo durante a despedida inteira lê como travado.

Lado e tamanho são aplicados na transformação (`BYE_HAND_FLIP_X`,
`BYE_HAND_SCALE`), não na tabela de cantos: os quads continuam legíveis como
a mão que saiu da referência, e ajustar vira dois números em vez de dezesseis
coordenadas. A mão sai **na cor que o tema dá aos olhos**. No `MATRIX` e no
`PEEMO84` a expressão cede a área de conteúdo do tema, igual ao `COFFEE`, porque
o log é desenhado por último e imprimiria por cima da mão.

**`THEME PEEMO84`**: um terminal CRT âmbar de 1984 — preto e uma única cor de
tinta (âmbar `255,176,0`, mais um âmbar escuro só para o "cromo": réguas,
rótulos e células apagadas das barras). É o oposto do `P2M2`: em vez de
substituir o rosto, ele substitui a *moldura*. O topo da tela vira um
cabeçalho fixo de terminal e os olhos do `MATRIX` (pequenos, presos na base
do frame) continuam embaixo, com as mesmas formas por expressão.

```
PEEMO SYSTEM v2.6
TIME 17:42  RAIN 18C
------------------------
[IA] MIDIA MONITOR
------------------------
> Executando comando...
> Analisando o
repositorio pra achar o
problema
>THINKING_

        ( o )  ( o )
```

Reaproveita o log e as abas do `MATRIX` inteiros — mesmo `logLines`, mesmo
`LogTab`, mesma lógica do lado do `Personality` — então "qual aba está
ativa" e "o que uma mensagem da IA faz com o log" são decididos num lugar
só, para os dois temas. Consequência: a prioridade automática das abas (IA
ganha de mídia, que ganha de nada) não precisou de código novo em lugar
nenhum; ela já cai fora do fato de o tier foreground vencer o background.

Diferenças próprias em relação ao `MATRIX`:

- **Hora e clima viram texto, não selos.** As duas leituras dividem uma
  única linha (`TIME 17:42  RAIN 18C`) e os pictogramas são suprimidos —
  seria a mesma informação duas vezes, numa faixa que o cabeçalho já ocupa.
  A condição é impressa com o mesmo nome do token de `WEATHER`
  (`CLEAR`/`CLOUDY`/`RAIN`/`STORM`/`SNOW`/`FOG`), em vez de um segundo
  vocabulário que poderia divergir do que é enviado. Sem símbolo de grau: a
  Font5x7 não tem, e o selo de clima já imprime `18C` seco pelo mesmo motivo.
- **`THINKING` não usa os olhos glitchados.** Aqui ele é carregado por duas
  coisas: os olhos piscando de forma intermitente e irregular (o mesmo
  stutter que a bolinha do `P2M2` já usava) e uma linha de prompt
  `>THINKING_` que se digita letra por letra, apaga e recomeça enquanto a
  IA estiver pensando. Essa linha ocupa **só a última linha** da aba IA — o
  log continua rolando acima dela, de modo que os rótulos de ferramenta que
  o hook manda (`Executando comando...`) continuam visíveis, exatamente como
  no `MATRIX`.
- **Os dois estados de sono** digitam um prompt próprio,
  `>Z..Z..Z...Z.._`, usando exatamente a mesma mecânica do `>THINKING_` (é
  a mesma função, com texto e ritmo como parâmetros). O ritmo é de
  propósito ~2x mais lento que o da IA: na velocidade dela os mesmos
  caracteres passam sensação de ocupado, não de sonolento. Os pontos
  irregulares estão no próprio texto, e não numa temporização variável.
  - **`SLEEPING`** (o sono de 10 min ocioso) põe o prompt na última linha
    da aba IA, igual ao THINKING, com o log rolando acima e o frame inteiro
    já escurecido.
  - **`SLEEPY`** (a hora de dormir) troca a área de conteúdo por um aviso
    de sistema (`SYSTEM NOTICE` / `HUMAN ACTIVITY: LOW`), com a frase em
    PT-BR que o próprio `Personality` sorteia no meio e o prompt na última
    linha. Ela já chega pelo log, então nada extra foi ligado para isso.
    Cromo em inglês, conteúdo em português: é a regra do tema inteiro.
- **`COFFEE`** mantém o cabeçalho, a linha de status e as abas, e cede só a
  área de conteúdo para a xícara — que, como todo o resto, é desenhada em
  âmbar. Mesma ideia do `MATRIX`, que também suprime o log enquanto a
  xícara está na tela e o traz de volta sozinho quando ela sai.
- **Sons são os mesmos dos outros temas** — as cues estilo R2D2 continuam
  tocando aqui. Foi uma decisão explícita de não mexer no `Buzzer`, que hoje
  não recebe o tema; dar beeps próprios ao `PEEMO84` seria um parâmetro `Theme`
  em `playForExpression` e uma tabela `SoundSegment` nova, nada estrutural.

**Sequência de boot.** Ao receber `THEME PEEMO84`, o Core roda uma
inicialização de ~4s antes de mostrar a interface: `PEEMO-84 BIOS`, quatro
linhas de POST aparecendo uma a uma (`MEMORY ........ OK`, `DISPLAY`,
`AI CORE`, `AUDIO`), `SYSTEM READY`, e então o letreiro `PEEMO SYSTEM v2.6`
centralizado. Terminado isso, os olhos "acendem" como uma lâmpada velha —
apagados, duas partidas falhas que acendem e morrem, e daí subindo até o
brilho cheio.

Ela roda a **cada** comando `THEME PEEMO84`, não uma vez por boot da placa, e
isso é de propósito: o Core não tem nenhum sinal próprio de "um app do PC
acabou de conectar", mas o Brobot.Sender manda o `THEME` como primeira coisa
num link novo e o remanda a cada reconexão. Ou seja, o comando *é* esse
sinal, e a sequência acaba tocando exatamente quando o Peemo volta a ter
contato com o PC.

**Efeito CRT.** O tema não traz nenhum sistema de CRT próprio — usa o que já
existe (`SCANLINES`, no display físico). O tint de fósforo quente do
pós-processamento empurra justamente para o lado do âmbar, e o escurecimento
das scanlines é de propósito fraco, o que importa mais aqui do que em
qualquer outro tema, já que este é quase todo texto de 7px.

## Notificações

Notificação é o topo da escala de prioridade do display:

```
Notificação  >  IA  >  Reunião  >  Jogos  >  Mídia
```

São as coisas pelas quais o Peemo **interrompe** você: os lembretes de pausa
(card Pausa), os alertas de mudança do clima (card Clima) e os avisos de
hora de dormir. Diferente de todo o resto, uma notificação **toma a tela
inteira** — sem olhos, sem selos, sem log, sem balão — mostra uma animação
dedicada mais o texto, e **expira sozinha depois de 10s**.

Nada precisa ser restaurado quando ela sai: nenhum tier abaixo é tocado para
abrir espaço, então o frame seguinte simplesmente desenha o que já estava
lá. Se a IA estava com `THINKING` na tela, ela volta por conta própria, sem
o app do PC reenviar coisa alguma.

Chega numa **linha só** (`NOTIFY <EXPRESSÃO> <texto>`), e não no par
`FACE`+`MSG` de sempre. É de propósito: sendo a coisa de maior prioridade do
display, ela não pode ser pega meia-aplicada entre dois comandos, nem ter um
`MSG` solto roteado para outro tier pelo `_lastCommandTier`. O aviso de
dormir não passa por aqui — o Core o levanta sozinho, sem app nenhum
envolvido.

A tela **segue a paleta do tema ativo**: teal no `DEFAULT`, verde no
`MATRIX`, âmbar no `PEEMO84`, e azul-marinho sobre a chapa clara no `P2M2` —
esse é o único tema cujo fundo não é preto, e cair para preto ali leria como
a tela ter desligado, não como o Peemo falando.

**O rosto do Peemo aparece em todas as notificações.** Uma versão anterior
dava o frame inteiro para a arte, e quem não tinha ilustração própria caía
num card genérico — uma moldura vazia que ninguém entendia, porque não
representava nada. Fazer do rosto a constante e da arte o opcional eliminou
a necessidade de placeholder.

- **`COFFEE`** (Pausa): olhos à esquerda e **acima** da linha de repouso da
  xícara, que fica à direita, com a mensagem embaixo. A cada ~2,8s a xícara
  **sobe e se aproxima do rosto**, fica um instante lá em cima e desce de
  volta ao pires — o Peemo tomando um gole. É só deslocamento, sem rotação:
  nesta resolução uma caneca inclinada composta de retângulos lê como caneca
  quebrada, não como caneca tombada, então quem carrega o gesto é o
  trajeto. A xícara é a mesma função de desenho do ícone de canto, com a
  geometria parametrizada, e não uma cópia.
- **`EMAIL`** (Notificações, card Notificações do Brobot.Sender, quando o
  `NotificationClassifier` reconhece a origem como Outlook/Gmail): mesmos
  olhos pequenos à esquerda do `COFFEE`, com um **envelope** à direita no
  lugar da xícara — retângulo **oco** (preenchido e depois esvaziado por
  dentro, mesmo truque de parede que a xícara do `COFFEE` já usa pra ler
  como caneca aberta em vez de bloco sólido) mais as duas linhas diagonais
  da aba se encontrando no meio da altura. Uma primeira versão recortava a
  aba como um triângulo de fundo por cima de um bloco sólido — na primeira
  linha os dois cortes (um de cada canto) se encontravam exatamente no meio,
  apagando a borda de cima inteira, e o ícone lia como uma mancha
  arredondada, não como envelope, até ser refeito assim: contorno oco mais
  linhas de vinco visíveis é o que faz um envelope ler como envelope nessa
  resolução, não só a silhueta. Um pontinho pisca no canto superior direito
  do envelope (ciclo de 1s, mais aceso que apagado) marcando "tem algo
  esperando". Sem deslocamento nenhum — ao contrário do `COFFEE`, não há
  gesto natural de "ler um email" que valesse a pena animar, e o pisco do
  ponto já é suficiente para a cena não ficar parada. A mensagem embaixo é
  só o título do email (sem repetir "você recebeu um email" — o envelope já
  diz isso).
- **`MEETING`** (Notificações, quando o `NotificationClassifier` reconhece
  um lembrete de reunião do Outlook em vez de um email novo — mesmo app,
  diferenciado pela linha de dia/hora que só o lembrete tem, ver
  `NotificationClassifier.cs`): mesmos olhos pequenos à esquerda do
  `COFFEE`/`EMAIL`, com uma **câmera de vídeo** à direita — corpo
  preenchido mais uma aba de lente saindo do lado direito, ápice encostado no
  corpo e alargando até uma base reta na ponta (desenhada coluna por coluna,
  o mesmo truque em pontos da aba do `EMAIL`, só que ao longo do eixo
  horizontal em vez do vertical) — a mesma silhueta corpo+visor que ícones
  de chamada de vídeo já usam, seguindo uma referência visual pedida
  diretamente. Ao contrário do envelope, é preenchido sólido em vez de oco:
  um retângulo puro precisa de linhas internas pra não ler como mancha, mas
  corpo-mais-lente já é uma silhueta com partes suficientes pra ler como
  câmera sozinha. Mesmo pontinho piscando do `EMAIL` (ciclo de 1s), agora
  sobre o corpo da câmera marcando "a chamada está no ar". A mensagem
  embaixo é `Meet: <título> <hora>` (ex.: "Meet: Testes SSO Sanepar
  10h15") — sem "às", removido a pedido depois de soar estranho na tela.
- **`WEATHER`** (alerta de clima): o Peemo ao lado de um guarda-chuva, com
  chuva caindo atrás dos dois. A chuva é desenhada **antes** do domo e dos
  olhos, então as gotas que cairiam sobre o guarda-chuva simplesmente não
  aparecem — lê como abrigo sem precisar de nenhum teste de colisão por
  gota. Cada coluna tem posição, velocidade e fase próprias, tiradas de um
  hash do índice da coluna, mesmo truque sem-estado da chuva do Matrix.
  **O token no fio é só `WEATHER`**: qual arte aparece vem da
  `WeatherCondition` que o comando `WEATHER` já guardou para o selo. Isso
  impede o alerta e o selo de discordarem, e faz cada condição nova custar
  um `case`, não um comando e uma expressão novos. Um guarda-chuva ao lado de
  um alerta de tempo bom contradiria o próprio aviso, então cada condição traz
  a sua cena:
  - **`RAIN`**: o Peemo ao lado de um guarda-chuva, com chuva caindo atrás dos
    dois. As gotas são desenhadas antes da copa e dos olhos, então as que
    cairiam sobre o guarda-chuva são simplesmente pintadas por cima — lê como
    abrigo, sem nenhum teste de colisão por gota.
  - **`STORM`**: o `RAIN` mais um raio e o clarão. O clarão **inverte a
    paleta** por alguns frames — o fundo vira a cor do tema e tudo o que
    estava desenhado vira a cor do fundo — em vez de pintar um retângulo
    claro por cima, que esconderia a cena inteira. Como toda a arte já recebe
    fundo e tinta por parâmetro, uma troca silhueta chuva, guarda-chuva,
    olhos e mensagem de uma vez. São dois piscos por ciclo de 2,6s, porque
    relâmpago tremula em vez de dar um pulso só. O raio fica inteiro **acima
    dos olhos**: estar "atrás" não vale nada quando os dois são da mesma cor,
    e sobrepondo ele fundia com o olho.
  - **`CLEAR`**: um solzinho girando no canto superior direito — disco redondo
    montado em linhas (mesmo estilo do domo do guarda-chuva, espelhado nos
    dois eixos) e 8 raios de 2 blocos cada, posicionados por ângulo e girando
    uma volta a cada 6s. Só `sin` é usado, com o cosseno tirado de
    `sin(t + pi/2)`: o shim de `Arduino.h` do build nativo não liga
    `<math.h>`, o `sin` chega lá por inclusão transitiva e não vale apostar
    no `cos`.
  - **`CLOUDY`**: duas nuvens compridas à deriva acima do rosto, cada uma com
    base reta e três calombos no topo, em alturas e velocidades diferentes
    (8-12s para atravessar) e uma delas espelhada. A base reta é o detalhe que
    faz a forma ler como nuvem em vez de mancha. Deliberadamente **não** é uma
    nuvem passando na frente do sol: as duas seriam da cor da tinta, então a
    nuvem não cobriria o sol, ela se fundiria com ele.
  - **`FOG`**: faixas horizontais à deriva em **duas passadas** — metade em
    tinta, atrás do Peemo, para algo visivelmente passar; metade na cor do
    fundo, na frente dele, para ele ser comido e voltar. Nenhuma funciona
    sozinha: só tinta lê como listras na tela, só fundo lê como falha de
    renderização. As da frente são mais finas que as de trás (2-3px contra
    3-6px); iguais, elas levavam três quartos do Peemo junto. Bem lenta de
    propósito — 15 a 25s para atravessar, o efeito mais lento do projeto.
  - **`SNOW`** não tem arte e fica no fallback do Peemo sozinho e
    centralizado, por decisão: no Brasil não neva.

  O quanto o Peemo desloca para a esquerda depende do que a cena ocupa: o
  guarda-chuva pede uma coluna inteira, o sol só o canto, e névoa/nuvens
  nenhum deslocamento. **Ordem importa:** o app do PC precisa mandar o
  `WEATHER` antes do `NOTIFY WEATHER`, senão o alerta é ilustrado com a
  condição anterior.
- **`SLEEPY`** (aviso de dormir): aqui os olhos *são* a animação, e por isso
  esta notificação não precisa de ícone. Ciclo de 3,6s, que roda ~2x dentro
  dos 10s: as pálpebras caem devagar como quem cochila (curva quadrática —
  quase paradas no começo, cedendo depois), ficam um instante quase
  fechadas, **abrem de susto** passando do tamanho normal, e então piscam
  três vezes rápido antes de recomeçar. Medida a partir de
  `notificationStartedMs`, e não de `nowMs` solto, para o ciclo sempre
  começar acordado — de um relógio livre ele poderia abrir no meio da queda,
  o que lê como falha e não como sono.
- **`SWEATING`** (Alertas de desempenho do Brobot.Sender, CPU/RAM acima de
  90%): os olhos centralizados de sempre, mas **preocupados** — o topo de
  cada olho é inclinado, alto no canto de dentro e caindo para o de fora
  (sobrancelha interna erguida), recortado do olho pronto em cor de fundo,
  uma linha por pixel de inclinação. Uma **gotinha de suor** (ponta em cima,
  redonda embaixo) aparece ao lado do canto externo do olho direito e
  escorre com aceleração de gravidade, some por um instante e recomeça
  (ciclo de 1,9s). A gota usa a cor do texto — branca no `DEFAULT`, para
  não se misturar com os olhos seja qual for o `CLASSICCOLOR`. Também vale
  como `FACE SWEATING` fora de notificação (sem gota no `P2M2`, que não
  tem olhos gêmeos).
- **`SATELLITE`** (um satélite famoso passando no céu do usuário — ver
  `SpaceMessages` em specs/sender-thoughts.md): olhos centralizados ~20%
  menores que os de sempre (32px em vez de 40, mesma linha de centro), num
  céu de estrelinhas que piscam cada uma no seu ritmo, e um **satélite**
  (corpo, dois painéis solares com divisórias de célula e uma antena com a
  ponta piscando) **inclinado ~30°**, asa direita para cima, cruzando o topo
  da esquerda para a direita num arco raso — mais alto no meio, como uma
  passagem de verdade. A inclinação é feita por mapeamento inverso: cada
  pixel da caixa é girado de volta para o sistema do satélite e consultado
  lá (sem buracos), e cada linha sai como trechos horizontais de uma cor, ou
  seja, algumas dezenas de `fillRect` por frame em vez de um por pixel. Os
  olhos deslizam para os lados **seguindo o satélite** e, no intervalo entre
  uma passagem e outra, voltam devagar para a esquerda, de onde ele vai
  surgir. Satélite na tinta do tema, estrelas e farol na cor do texto.
  Ciclo de 5s (~2 passagens nos 10s), medido a partir de
  `notificationStartedMs` para a primeira sempre entrar pela borda.
  Desenhado com primitivas como todo o resto, não bitmap: o `IDisplay` não
  tem blit, e no display virtual cada pixel seria um comando no fio. Como
  `FACE SATELLITE` comum é só o rosto neutro.
- **`SPACE`** (qualquer outro comentário espacial): a mesma cena do
  `SATELLITE` — olhos menores, céu de estrelinhas — **sem o satélite**, e
  por isso com os olhos parados no centro. `FACE SPACE` comum é só o rosto
  neutro.

  **`SATELLITE` e `SPACE` abrem com uma linha fixa**: o Core primeiro
  digita "Transmissão Espacial Recebida!!!", segura 1,5s depois de
  terminar, e só então troca pelo texto que veio no `NOTIFY` (digitado do
  zero), reiniciando os 10s para a mensagem de verdade ter o tempo de
  leitura inteiro. Fica no Core de propósito: é *como* a tela aparece, não
  *o que* é dito — o app do PC manda só a mensagem, sem repetir a abertura.
- **Qualquer outra**: o rosto centralizado, piscando no ritmo normal do
  `Personality`, com a mensagem embaixo. **Atenção:** isso inclui `ANGRY`/
  `SAD`, que aqui **não** mudam o formato dos olhos — o fallback desenha
  sempre os olhos neutros.
- **`ACHIEVEMENT`** (uma das 10 conquistas do Peemo, ver `AchievementMonitor`
  no Brobot.Sender): olhos pequenos à esquerda (a mesma posição/tamanho do
  `COFFEE`) e um **troféu** saltando para dentro do quadro à direita — a
  mesma silhueta em todas as 10, pra ficar claro de cara que é uma conquista,
  igual a um jogo de verdade sempre mostra *um* troféu não importa qual foi
  ganho. O salto é uma tabela de pontos fixos (mesma ideia do estrondo da
  lâmpada do boot do `PEEMO84`): sobe rápido, passa um pouco do lugar, volta um
  pouco de menos, e assenta — depois disso balança de leve pelo resto dos
  10s, pra não ficar parado o tempo todo. `<ID>` escolhe o **acabamento**
  que faz cada conquista parecer única:
  - **`FIRST_CONTACT`**: uma mãozinha acenando, balançando de um lado pro
    outro.
  - **`EARLY_BIRD`**: um solzinho nascendo sobre uma linha de horizonte —
    parado, porque o próprio salto do troféu já é o momento de movimento
    desse ícone.
  - **`NIGHT_OWL`**: uma lua crescente (o mesmo truque de "recortar com a
    cor de fundo" usado em todo o projeto) e umas estrelinhas que piscam de
    forma aleatória.
  - **`COFFEE_MACHINE`**: a mesma xícara fumegante do `COFFEE`, só que em
    miniatura.
  - **`ONE_MORE_GAME`**: o mesmo controle de vídeo game do ícone de canto do
    `PLAYING`.
  - **`VICTORY_ROYALE`**: duas espadas cruzadas.
  - **`AI_OVERLOAD`**: o troféu inteiro **gagueja** como os olhos do
    `THINKING` — não ganha um ícone à parte, o próprio troféu tremendo já é
    o acabamento.
  - **`AUDIOPHILE`**: três notas musicais (a mesma nota do ícone de canto do
    `MUSIC`) quicando fora de fase, tipo um equalizador.
  - **`BREAK_TAKER`**: um bonequinho se espreguiçando, com os braços
    erguidos, balançando bem devagar.
  - **`IDENTITY_CRISIS`**: a cor do troféu **fica trocando** entre as cores
    de cada tema (o teal do Classic, o verde do Matrix, o âmbar do PEEMO84, um
    vermelho no lugar do P2M2) — não ganha ícone à parte, é a própria cor
    do troféu que carrega o efeito, e não tem relação com o tema realmente
    ativo no momento.
  Um `<ID>` que o Core não reconhece cai no acabamento do `FIRST_CONTACT`
  em vez de falhar a notificação inteira.
- **`REPORT`** (o Relatório do dia do Brobot.Sender, ver `DailyReportTracker.cs`
  e o card Relatório): a única notificação cujos olhos encolhem **pra cima**
  em vez de pra esquerda — toda outra notificação com arte própria libera o
  lado direito para um ícone (xícara, envelope, câmera, troféu); esta
  precisa da tela inteira **abaixo** dos olhos para linhas empilhadas, uma
  por item, em vez de uma frase só. Chega numa linha própria, atômica como
  `ACHIEVEMENT`, mas com **oito números** antes do texto:
  `REPORT <buildOk> <buildFail> <commits> <minutosReuniao> <minutosMidia>
  <minutosVideo> <minutosRedeSocial> <minutosJogo> <RATING> <texto>`.
  `<commits>` vem do hook de git que roda em `post-commit`
  (`hooks/peemo-git-hook.ps1`/`hooks/git-hooks/post-commit`), não de um
  monitor do Windows como os outros números. `<buildOk>`/`<buildFail>`/
  `<commits>` chegam como `-1` quando o card "Ferramentas de Dev" do Sender
  está desligado (sem monitor de build/git, um 0 ali mentiria) — o Core
  então **omite** essas três linhas, e os 6 itens restantes cabem numa
  página só, que fica na tela pelos 10s inteiros. `<minutosVideo>` (YouTube) e
  `<minutosRedeSocial>` (TikTok, Instagram e Facebook somados) são ambos
  subconjuntos de `<minutosMidia>` — não atividades separadas — mas contados
  cada um por si, não somados entre si: um é sobre vídeo com aba focada
  (ver `YouTubeTabDetector.cs`), o outro sobre redes sociais com aba focada
  (ver `SocialMediaTabDetector.cs`), e ficam separados por decisão de
  produto, não por limitação técnica. `<RATING>` é um de `PESSIMO`, `RUIM`,
  `QUESTIONAVEL`, `MEDIO`, `BOM`, `EXCELENTE` — o veredito que
  `DailyReportScoring.cs` já calculou; o Core não julga o dia, só decide
  como o veredito **aparece** na tela.

  Nove itens (`Builds OK: N`, `Builds Falha: N`, `Commits: N`,
  `Reuniao: <fmt>`, `Midia: <fmt>`, `Youtube: <fmt>`, `Rede Social: <fmt>`,
  `Jogo: <fmt>`, `Desempenho: <rótulo>`) não cabem numa tela só sem apertar
  demais — uma versão anterior tentou, com olhos espremidos e a frase final
  cabendo em só 2 linhas com quase nenhuma margem. Agora `REPORT` se espalha
  em **duas páginas**, até `NOTIF_REPORT_PAGE_ITEMS` (6) itens por página —
  hoje isso é 6 na primeira e os 3 restantes na segunda, não 6+6, já que
  nove não divide igual — cada uma na tela por `NOTIF_REPORT_PAGE_DURATION_MS`
  (5s — mais curto que os 10s de toda outra notificação, decisão de produto:
  uma página é só pra ler, não tem texto digitando igual a frase final tem),
  então `REPORT` inteiro dura `NOTIF_REPORT_TOTAL_DURATION_MS` (10s no
  total, as duas páginas somadas) — o mesmo tanto de sempre, só que dividido
  em dois. A virada acontece sozinha na metade do caminho (`reportOnSecondPage`,
  comparando o tempo decorrido contra `NOTIF_REPORT_PAGE_DURATION_MS`). Os
  itens de cada página são escritos de uma vez, sem efeito de máquina de
  escrever — são dado, não
  fala, o mesmo motivo pelo qual a xícara do `COFFEE` ou o troféu do
  `ACHIEVEMENT` nunca digitam. Só o texto livre no fim da linha (o título
  que diferencia relatório completo de parcial, mais a frase descontraída
  sorteada por `DailyReportMessages.cs`) tipa e quebra linha como em
  qualquer outra notificação — em **três** linhas de novo (a folga que as
  duas páginas abriram trouxe de volta a terceira linha que a versão de
  página única tinha cortado), começando mais embaixo na segunda página do
  que na primeira, já que a segunda tem menos itens acima dela e sobra mais
  espaço. A frase em si é a mesma nas duas páginas — como ela já termina de
  digitar bem dentro dos primeiros 5s (frases curtas, ~40ms por caractere),
  a segunda página só mostra o que já tinha sido revelado, sem retypar nada.

Toda arte de notificação recebe a **cor de fundo por parâmetro** em vez de
assumir preto. Isso não é estilo: o truque de "recortar um buraco" usado no
projeto inteiro pinta o recorte da cor do fundo, e no `P2M2` o fundo é a
chapa clara — assumindo preto, a caneca ganhava dois buracos pretos e cada
olho, quatro pontinhos escuros nos cantos. Foram dois bugs reais, corrigidos
uma vez.

`FACE`/`MSG` têm quatro prioridades independentes, decididas pelo Core (nunca
pelo app PC que envia o comando):

- **Foreground (prioridade alta)** — `THINKING`, `READING`, `FINISHED`,
  `HAPPY`, `SAD`, `ANGRY`, `SWEATING`, `SLEEPING`, `SLEEPY`, `COFFEE`, `ERROR`, `NEUTRAL`.
  É o que Pensamentos da IA usa. Sempre que ativo, cobre a tela inteira (rosto +
  mensagem), independente do que estava sendo exibido antes.
- **`SLEEPY`** também é escolhido automaticamente pelo Core (sem nenhum app
  PC precisar mandar `FACE`), a partir das 22h até as 6h — baseado na última
  hora recebida via `TIME` (Core não tem RTC próprio, ver acima). É o estado
  de "com sono" (NEUTRAL com os olhos levemente semicerrados, piscada bem
  mais lenta), diferente do `SLEEPING` (que só entra após 10 min sem nenhum
  comando `FACE`/`MSG`, com os "Z Z Z"). Nesse período o Core também
  sorteia, a cada 30 min, uma de 10 frases convidando a dormir e mostra como
  mensagem — tudo autônomo, nenhum app PC participa disso.
- **`COFFEE`** é um comando normal (não autônomo como `SLEEPY`/`SLEEPING`) —
  quem manda é o card Pausa do Brobot.Sender, nos dois horários configurados
  (manhã/tarde), sempre junto de um `MSG` sorteado entre 10 frases
  convidando a esticar as pernas/tomar um café. Visualmente os olhos ficam
  menores e presos no canto esquerdo da tela, com uma xícara de café
  fumegante no canto direito.
- **`MEETING`** (prioridade média — acima de Jogos/Mídia, abaixo do
  Foreground) — o que o `TeamsMeetingStatusMonitor` do Brobot.Sender manda
  quando detecta uma chamada do Teams realmente ao vivo (não é o mesmo uso
  de `NOTIFY MEETING`, que é o lembrete de calendário de tela cheia — ver
  acima; este `FACE MEETING` é o "estou numa reunião agora", fixo na tela
  por toda a duração da chamada). Tem tier próprio, separado de
  Jogos/Mídia, por um motivo concreto: antes de existir esse tier, `MEETING`
  dividia o mesmo slot de `MUSIC`/`WATCHING`, então dar play num vídeo no
  meio de uma reunião sobrescrevia silenciosamente o aviso de reunião, e
  pausar esse vídeo (que manda `FACE IDLE_MEDIA`) limpava a reunião também
  — sem nada pra trazê-la de volta até a chamada acabar e uma nova começar.
  Reportado direto, corrigido dando um slot próprio a `MEETING`, ranqueado
  acima de Jogos/Mídia: estar numa chamada é a coisa mais central acontecendo,
  igual ao Foreground já ser mais importante que o fundo independente da
  ordem de chegada.
- **Jogos (`PLAYING`)** e **Mídia (`MUSIC`/`WATCHING`)** são dois tiers
  próprios abaixo de Reunião, ranqueados um contra o outro (Jogos vence,
  já que tocar música no fundo de uma partida é o caso normal, e o jogo é
  o que você está realmente fazendo) em vez de compartilhar um slot só —
  cada um "guardado" (rosto + mensagem) enquanto um tier de prioridade
  maior estiver ativo, voltando a aparecer sozinho assim que esse tier
  libera a tela, sem precisar reenviar `FACE`/`MSG`.
- `FACE NEUTRAL` limpa apenas o foreground (ex.: fim de sessão da IA).
  `FACE IDLE` limpa Reunião+Jogos+Mídia de uma vez; `IDLE_MEETING`/
  `IDLE_GAME`/`IDLE_MEDIA` limpam só o próprio tier — mandar o errado pro
  que você quer encerrar deixa os outros dois presos na tela.
  `FACE IDLE` limpa apenas o background (ex.: mídia parou / jogo fechou).
  Enviar o comando errado para a intenção deixa o outro lado preso: quem
  controla mídia/jogo deve mandar `IDLE` para liberar sua própria expressão
  sticky, nunca `NEUTRAL` (que só afeta o lado da IA).

Exemplos:
```
FACE HAPPY
MSG Ola, mundo!
MSG
WEATHER 23 RAIN
TIME 14:32
```

## Comandos de desenho (Brobot Core → PC, somente quando `vscreen=1`)

O Brobot Core nunca decide o que essas linhas significam visualmente — elas
são apenas chamadas de `IDisplay` serializadas. Quem interpreta e desenha é o
Brobot Virtual Display.

| Comando                                  | Equivale a IDisplay             |
|-------------------------------------------|----------------------------------|
| `CLR r g b`                                | `Clear(color)`                   |
| `PIXEL x y r g b`                          | `DrawPixel(x, y, color)`         |
| `RECT x y w h r g b`                       | `DrawRect(...)`                  |
| `FILLRECT x y w h r g b`                   | `FillRect(...)`                  |
| `RRECT x y w h radius r g b`               | `DrawRoundedRect(...)`           |
| `TEXT x y r g b font texto...`             | `DrawText(texto, x, y, color, font)`. `font` é `LATIN` ou `AUREBESH` (só `THEME P2M2` chega a mandar `AUREBESH`, ver acima) — cada display decide por conta própria, caractere a caractere, se de fato tem um glifo Aurebesh pra esse caractere ou se cai de volta pra `LATIN`; resto da linha após o token de fonte é o texto, sem mais parsing |
| `PRESENT`                                  | `Present()` — fim do frame, atualiza a tela |

`DrawBitmap` não tem comando de protocolo ainda — não é usado nesta primeira
versão.

## Notas

- A porta Serial é full-duplex: o Arduino pode receber comandos de controle e
  enviar comandos de desenho ao mesmo tempo na mesma porta, sem conflito.
- O Brobot Core não deve imprimir nada em Serial além destas linhas quando
  `vscreen=1` (nada de `Serial.print` de debug), ou o parser do PC vai
  receber lixo. Se precisar logar algo, prefixe com `#` — o parser do PC
  ignora linhas começando com `#`.
- Baud rate: `115200`.
