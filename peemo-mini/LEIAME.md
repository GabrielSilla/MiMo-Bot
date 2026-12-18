# Peemo mini

Avisa o Peemo (placa CYD) sobre o que o Claude Code e o Cursor estão fazendo, sem o Brobot.Sender.
Não instala programa nenhum: só um script em `%USERPROFILE%\.peemo` chamado pelos ganchos (hooks).

1. Copie esta pasta para o computador.
2. Dê dois cliques em `instalar.cmd` e informe o IP do Peemo (menu REDE).
3. Reinicie o Claude Code e o Cursor.

Envia por Wi-Fi (mesma rede) e, se falhar, pela USB (placa ligada no computador).
Só vai a ação ("Editando main.cpp", "Terminei!"): nenhum código, comando ou conversa.
`desinstalar.cmd` remove. Os arquivos alterados ganham cópia `.peemo.bak`.
O liga/desliga fica no Peemo: menu > IA.
