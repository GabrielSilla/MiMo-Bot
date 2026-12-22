# Peemo mini

Avisa o Peemo (placa CYD) sobre o que o Claude Code e o Cursor estão fazendo, sem o Brobot.Sender.
Não instala programa nenhum: só um script em `%USERPROFILE%\.peemo` chamado pelos ganchos (hooks).

1. Copie esta pasta para o computador.
2. Dê dois cliques em `instalar.cmd` e informe o IP do Peemo (menu REDE).
3. Reinicie o Claude Code e o Cursor.

Envia por Wi-Fi (mesma rede) e, se falhar, pela USB (placa ligada no computador).
Vai a ação ("Editando main.cpp"), o nome da pasta do projeto (o mesmo do título da janela) e o
começo do que a IA respondeu (até 150 letras, sem blocos de código). Não vai código, comando nem o que
você escreveu. No Peemo a mensagem aparece como "Projeto: texto", e o botão IA do menu abre o
registro das últimas atividades (toque num item para ler inteiro).
`desinstalar.cmd` remove. Os arquivos alterados ganham cópia `.peemo.bak`.
O liga/desliga fica no Peemo: menu > IA.

## Tela acesa enquanto a IA trabalha

Do momento em que você manda uma mensagem até a IA terminar, a tela do computador não apaga sozinha nem o
computador dorme. Quando a IA termina (ou você cancela), volta o tempo normal do Windows.
Se a IA fechar sem avisar, a tela é liberada depois de 30 minutos sem atividade. Um comando demorado do Cursor
(compilar, instalar pacotes, testes) conta como atividade enquanto o programa dele estiver rodando.
Vale para várias conversas ao mesmo tempo: a tela só é liberada quando todas terminarem.

- Não impede bloquear a tela com Win+L, nem a proteção de tela, nem o bloqueio que algumas empresas configuram.
- Para desligar: abra `%USERPROFILE%\.peemo\config.json` e troque `"telaAcesa": true` por `false`
  (ou instale com `instalar.ps1 -SemTelaAcesa`).
- No `peemo.log` aparecem as linhas `tela acesa: ligada` e `tela acesa: liberada`.

## Alerta quando a IA para esperando você

Se o Cursor para pedindo sua aprovação, em uns 10 segundos o Peemo mostra "Cursor parado no projeto
Loja Online! Preciso do seu OK.". O LED da placa fica vermelho e a Biruta faz cara de surpresa até a mensagem
trocar (no máximo 30 segundos). O recado fica no balão até o Cursor voltar a andar. No Claude Code o pedido de
permissão faz o mesmo, na hora.

- O Cursor não avisa que está esperando; o gancho deduz: ele ia usar uma ferramenta, ela não terminou e nada
  começou a rodar. Um comando demorado que não abre nenhum programa pode dar um alerta falso.
- O gancho não aprova nem bloqueia nada: a decisão continua sendo sua, no Cursor.
- No `peemo.log` aparece `cursor parado em Shell [Projeto] -> wifi`.
- O LED e a cara de surpresa precisam do firmware atualizado na placa.

## Se não aparecer nada no Peemo

Abra `%USERPROFILE%\.peemo\peemo.log` (as últimas 50 chamadas da IA):

- **Nenhuma linha `cursor ...` (ou `claude ...`)**: a IA não está chamando o gancho. Feche e abra de novo o
  Cursor e veja em Output > Hooks ou na aba Hooks das configurações se aparece algum erro.
- **`FALHOU (wifi ...)`**: o IP mudou ou o computador está em outra rede. Rode `instalar.cmd` de novo com o IP
  do menu REDE.
- **`placa nao encontrada na USB`**: falta o driver CH340 (site da WCH) ou o cabo é só de energia.
- **`-> wifi` ou `-> usb COM5`, mas a tela não muda**: o botão IA do menu do Peemo está desligado.

Se a placa for ligada em outra entrada USB e a porta COM mudar, o gancho procura a placa de novo sozinho.
