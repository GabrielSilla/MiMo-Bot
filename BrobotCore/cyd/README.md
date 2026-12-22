# Brobot Core na ESP32 CYD

Port do firmware (originalmente ESP32-C3 SuperMini + ST7735 160x128) para a
**ESP32 CYD** (ESP32-2432S028 com 2 USB, painel ST7789 240x320 usado em paisagem 320x240). Nada do código de
personalidade/rosto mudou: o canvas lógico continua 160x128 e só a saída
para o painel é diferente.

## O que mudou (tudo atrás de `BROBOT_CYD`)

| Arquivo | Mudança |
|---|---|
| `include/CydPanel.h` (novo) | Painel ST7789 via **LovyanGFX** (SPI2: SCLK14 MOSI13 MISO12 DC2 CS15, backlight 21+27, rotação 1 = paisagem, invert desligado; validado na placa com 2 USB). |
| `include/ST7735PhysicalDisplay.h` / `src/ST7735PhysicalDisplay.cpp` | Com `BROBOT_CYD`, `_tft` vira `CydPanel` e `present()` escala o canvas 160x128 por 15/8 (= 300x240, mesma proporção, centralizado). Texto/fontes/efeito CRT inalterados. |
| `include/Config.h` | Macro `BROBOT_CYD`; `BUZZER_PIN` = 26 (amplificador do alto-falante da CYD). |
| `src/UsbLink.cpp` | O caminho USB nativo do ESP32-C3 fica desligado; a CYD usa `Serial` (UART via CH340). |
| `cyd/build-cyd.ps1` (novo) | Build/upload com `arduino-cli`, sem PlatformIO. |

## Compilar e enviar

```powershell
.\cyd\build-cyd.ps1                # só compila
.\cyd\build-cyd.ps1 -Porta COM4    # compila e envia
```

Em outro computador basta ter o **Arduino IDE 2** (`winget install ArduinoSA.IDE.stable` ou o instalador
do site) ou só o **arduino-cli** (`winget install ArduinoSA.CLI`), além do driver CH340 para a porta COM
(o Windows 11 costuma instalar sozinho). O script acha o arduino-cli no PATH, dentro do Arduino IDE
(winget, instalação por usuário ou em Arquivos de Programas), na variável `ARDUINO_CLI` ou em
`-Cli <caminho>`. Na primeira vez ele instala o core `esp32:esp32` **4.0.0** e as bibliotecas
`Adafruit GFX Library` 2.0.1 e `LovyanGFX` 1.3.1, as versões testadas. Se já houver outras versões,
ele só avisa e não troca. A porta COM pode ter outro número; veja no Gerenciador de Dispositivos.

## Armadilhas já encontradas

- **Não use TFT_eSPI**: tela branca com core ESP32 3.x/4.x. Por isso LovyanGFX.
- **Não passe `build.extra_flags`**: ele contém o `-DESP32=ESP32` do core, e sem
  isso `#if defined(ESP32)` (Adafruit BusIO, main.cpp, UsbLink) falha. Use
  `compiler.cpp.extra_flags`, como o script faz.
- A flash está em ~91%. Se faltar espaço, use um esquema de partição maior
  (`--fqbn esp32:esp32:esp32:PartitionScheme=huge_app`).
- Sem sensores/botões da CYD ainda: toque (XPT2046), LDR (GPIO34), LED RGB
  (GPIO 4/16/17, ativo em LOW) e SD não foram ligados ao firmware.

## Ajustes feitos depois de testar na placa

- **Toque**: o XPT2046 desta CYD (2 USB) fica no SPI **compartilhado** com o display
  (CLK14 MOSI13 MISO12, CS33) e o pino de interrupção (36) nunca cai. O driver
  embutido da LovyanGFX não serve (reinicializa o SPI e a fórmula de pressão não
  bate), então `include/CydTouch.h` mede a pressão `z1 + 4095 - z2`
  (parado ~5, com dedo ~2000-2800). O Peemo só usa "houve toque", não a posição.
- **LED RGB e toque** vivem em `include/CydExtras.h` (LED espelha a expressão; toque
  faz o Peemo ficar feliz e dizer "Hihi!" por 3 s). Só ativos com um PC conectado.
  Exceção: quando a IA para esperando você (`ask`), o LED fica **vermelho** em qualquer tela até a mensagem trocar (no máximo 30 s) (`CydDev::alerting`).
- **Filtro CRT desligado por padrão** (`DeviceSettings.h`): ampliado em 320x240 ele
  cria franja colorida e piora a imagem. `SCANLINES ON` ainda liga.
- **A tela apaga quando o cliente desconecta** (de propósito, ver `main.cpp`): para
  testar a mão, mantenha a conexão TCP aberta; depois de regravar a placa, reinicie
  o Brobot.Sender para ele reconectar.
- **Sem alto-falante** nesta placa: o buzzer (GPIO 26) não foi testado.
- **Brilho**: `BRIGHTNESS 0-100` (PWM 5 kHz nos backlights GPIO 21/27, curva quadrática,
  mínimo 3%). Padrão 100 a cada boot; não é gravado. Testado: degraus visíveis, sem tremor.
- **Sem LDR**: GPIO 34 (e 35/36/39/32) não variam com luz nesta placa, então não há
  brilho automático.
- **Menu na tela** (`CydExtras.h`): toque no ícone de menu na base, ao centro. Segue a cor escolhida em COR. Grade de botões: Tema, Cor,
  Brilho, Filtro CRT, Jogos (Pong/RPG) e Rede. Funciona sem PC; fecha após 15 s.
- **Ordem dos bytes das cores**: o `pushImage` da LovyanGFX com `uint16_t*` assume bytes
  invertidos. `CydPanel::pushRow` converte para `lgfx::rgb565_t*`; sem isso todas as cores
  saem trocadas (o fundo cinza do tema P2M2 aparecia verde).
- **Partição `huge_app`** (3 MB para o app, sem OTA) no `build-cyd.ps1`. O firmware não usa
  OTA nem sistema de arquivos; o WiFi salvo (NVS) é preservado.
- **Modo independente** (`CydStandalone.h`): cidade fixa Assis-SP (constantes em `CydStandalone.h`), clima e fuso
  (open-meteo.com), hora por NTP, página REDE no menu, pausa a cada 60 min, frases a cada
  12 min (silêncio 23h–7h) e ajustes do menu salvos na NVS. A tela não apaga sem PC.
- **Página REDE**: TESTAR (4 downloads paralelos de speed.cloudflare.com por até 7 s), TROCAR (reinicia no portal
  Peemo-Setup; toque cancela), DESLIG/LIGAR o Wi-Fi (não é salvo) e VOLTAR.
- **MUSICA (Spotify)**: controle pela Web API, sem PC. Exige Premium e um app em developer.spotify.com
  com retorno `http://127.0.0.1:8888/callback`. Login em `http://<IP da placa>` (PKCE; expira em ~6 meses).
- O Spotify so e consultado com a tela MUSICA aberta (a cada 3 s); enquanto ela esta aberta e algo toca, o Peemo danca. Fora dela a conexao fica fechada para sobrar memoria.
- **IA sem o Sender**: `peemo-mini/` envia o que o Claude Code e o Cursor fazem (Wi-Fi `/ai?s=&k=&t=&p=` ou USB `@AI|origem|tipo|texto|projeto`), com o nome da pasta do projeto e o começo da resposta da IA (`afterAgentResponse` do Cursor, `last_assistant_message` do Claude Code). A tela mostra "Projeto: texto". O botão IA do menu abre a página **IA**: registro das últimas 16 atividades (uma linha viva por projeto enquanto trabalha, uma por fala/fim/erro/pedido), SOBE/DESCE/LIMPAR, toque num item para ler inteiro, e o botão do canto liga/desliga a IA na tela inicial. O Cursor não tem evento de "esperando aprovação": o gancho anota o `preToolUse`, e se o `postToolUse` não vem e nenhum programa do comando está rodando, o ajudante escondido (`-Segurar`) manda `ask`. Durante o alerta, avisos de outros projetos esperam (o último aparece no fim). Se o programa do comando começa a rodar depois do alerta (você aprovou), o ajudante manda `work`.

- **FOCO (Pomodoro)**: foco, pausa e pausa longa a cada quatro (padrao 25/5/15), ajustaveis em AJUSTAR; AUTO inicia a fase seguinte sozinha. O tempo restante fica ao lado do icone de menu. CLIMA > TELA mostra/esconde o tempo na tela inicial; AVISOS > NOITE liga/desliga o silencio das 23h as 7h.
- **CLIMA**: agora e os proximos dias (open-meteo, Assis-SP).
- **AVISOS**: agua e pausa (desligado, 30, 45, 60 ou 90 min) e frases aleatorias. Sem avisos das 23h as 7h.
- **FOTOS**: fotos da memoria da placa (~6) e do cartao SD (pasta /fotos, FAT32), em pixels crus RGB565 320x240 (150 KB cada). Envio e exclusao em http://<IP da placa>/fotos, escolhendo placa ou cartao (sem senha, so na rede local). Na foto: esquerda/direita troca, meio sai. QUADRO mostra uma foto com moldura na tela inicial a cada 5/15/30/60 min, por 20 s (nao das 23h as 7h); um toque fecha. MOLD (canto superior) liga/desliga a moldura tambem na galeria.
- **CHAT**: perguntas para uma IA na nuvem pelo teclado na tela ou por http://<IP da placa>/chat, sem precisar do notebook. Padrao: Groq (openai/gpt-oss-20b), gratis com limite diario (chave em console.groq.com). Opcional: Claude Haiku 5.5 (console.anthropic.com, pago por uso). O Gemini foi testado e nao funciona nesta placa: o core 4.0.0 nao valida cadeias de certificado ECC (Google, Groq, Anthropic), so RSA. Por isso o Groq vai com setInsecure (cifrado, sem verificar o certificado), por escolha do usuario; o Claude fica com a raiz GlobalSign embutida e, pelo mesmo motivo, provavelmente tambem falha. As chaves sao gravadas nessa pagina e ficam so na placa. Respostas curtas em portugues; a ultima pergunta vai junto para dar contexto.
- **Tema GATINHO = Biruta em 320x240** (`include/CydCat.h`): a tela inicial do tema é desenhada na resolução real do painel,
  em 4 faixas de 320x64 sobre a memória do canvas (sem RAM extra). As artes de `cyd/art/` viram imagens fixas da tela
  inteira (`include/CydBirutaArt.h`, ~1,2 MB de flash) e por cima o firmware anima olhos (piscar, olhar em volta,
  olhos felizes/fechados/tristes/X), brilhos, ícones de atividade, clima, relógio grande no centro, **5 corações = bateria
  social** (ficam cinza ao longo do dia: 5 até 12h, 4 até 16h, 3 até 19h, 2 até 22h, 1 pulsando de madrugada), botão de
  menu em pílula e balão de fala com fonte lisa (Open Sans, com acentos).
  - **Fundo pelo clima e pela hora**: cenários sem a gata (`fundo_*.jpeg`) com a Biruta recortada de `biruta.jpeg` por
    cima: de dia (6h às 18h) `fundo_sol` ou, com chuva/tempestade, `fundo_chuva`; de noite `fundo_noite` (com estrelinhas
    piscando no céu) ou `fundo_noite_chuva` (à noite a gata fica um pouco mais escura e azulada). Com chuva, riscos animados
    caem em volta da gata (nunca por cima dela). O cenário quadrado é esticado só nas bordas; a gata fica sempre no mesmo lugar.
  - **Expressões em arte**: HAPPY (o "Hihi!" do toque) e ACHIEVEMENT usam `biruta_muito_feliz`; ANGRY usa `biruta_brava`
    (com os bufinhos); SLEEPING usa `biruta_dormindo` (sem o Zzz da arte: o firmware anima o dele). Boca fechada = `biruta_boca_fechada`; falando, a boca passa por fechada, meio aberta
    (`biruta_boca_meio_aberta`) e aberta (a da `biruta.jpeg`). Brava fala sem abrir a boca.
    IA esperando você (`CydDev::alerting`) usa `biruta_surpresa`, com o "!" e os risquinhos da arte, no lugar da notificação em tela cheia; sai junto com o LED.
  - **Menu com orelhinhas**: no tema GATINHO as páginas do menu são gravadas (`CydMenuRecorder`) e redesenhadas em
    320x240 por `include/CydCatMenu.h`: fundo azul-marinho, botões de vidro com orelhinhas de gato, textos com acentos e
    título com ícone de gatinho. Os botões ficam onde o toque espera; só redesenha quando a página muda.
  Notificações, jogos e fotos continuam no desenho normal. Os outros temas não mudaram.
- **Regerar a arte/fonte** (PowerShell, nada a instalar): `.\cyd\tools\gera-biruta.ps1` (recorta a gata do fundo preto,
  monta os 4 fundos, pálpebras e os remendos das expressões/bocas; prévias em `cyd\build\previa-*.png`) e
  `.\cyd\tools\gera-fonte.ps1` (`include/CydBirutaFont.h`, a partir de `cyd/art/open-sans-600.woff`, Apache 2.0).
  Artes novas precisam da gata exatamente na mesma pose e posição da `biruta.jpeg` (1600x1600, fundo preto).
- **Captura da tela pela USB**: `.\cyd\tools\captura.ps1 -Porta COM4 [-Comandos 'FACE HAPPY','MSG Oi']` manda `@SHOT` e
  salva a próxima tela do tema GATINHO (tela inicial ou menu) em PNG (`cyd\build\captura.png`). A placa manda linha a linha com cabeçalho; linhas atingidas por logs de outras tasks são pedidas de novo (se a tela mudou, ficam pretas com aviso). `@TAP x y` simula um
  toque de 150 ms em (x, y) da tela 320x240 (por exemplo `@TAP 160 223` abre o menu). `@ART n` fixa o cenário (0 noite,
  1 sol, 2 chuva, 3 noite de chuva) para conferir sem esperar a hora ou o clima; `@ART -1` (ou reiniciar) volta ao automático.
