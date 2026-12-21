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

## Se não aparecer nada no Peemo

Abra `%USERPROFILE%\.peemo\peemo.log` (as últimas 50 chamadas da IA):

- **Nenhuma linha `cursor ...` (ou `claude ...`)**: a IA não está chamando o gancho. Feche e abra de novo o
  Cursor e veja em Output > Hooks ou na aba Hooks das configurações se aparece algum erro.
- **`FALHOU (wifi ...)`**: o IP mudou ou o computador está em outra rede. Rode `instalar.cmd` de novo com o IP
  do menu REDE.
- **`placa nao encontrada na USB`**: falta o driver CH340 (site da WCH) ou o cabo é só de energia.
- **`-> wifi` ou `-> usb COM5`, mas a tela não muda**: o botão IA do menu do Peemo está desligado.

Se a placa for ligada em outra entrada USB e a porta COM mudar, o gancho procura a placa de novo sozinho.
