# Gancho do Peemo mini: recebe o evento do Claude Code ou do Cursor (JSON na
# entrada) e avisa a placa por Wi-Fi ou USB. Nunca bloqueia nem responde nada
# que mude o que a IA faz; qualquer falha e ignorada em silencio.
# Vai para a placa: a acao ("Editando main.cpp"), o nome da pasta do projeto e o
# comeco do que a IA respondeu (ate 150 letras, sem blocos de codigo). Nenhum
# codigo, comando ou o que voce escreveu.
param([string]$Origem = 'claude', [string]$Teste = '')

$ErrorActionPreference = 'Stop'
$logPath = Join-Path $PSScriptRoot 'peemo.log'
$eventName = "$Origem (entrada ilegivel)"
$answered = $false

# Registro curto (ultimas 50 linhas) em .peemo\peemo.log para conferir se a IA chamou
# o gancho e por onde o aviso foi. So o nome do evento, o projeto e o resultado.
function Write-PeemoLog([string]$message) {
    try {
        $lines = @()
        if (Test-Path $logPath) { $lines = @(Get-Content $logPath -Tail 49 -Encoding UTF8) }
        $lines += ('{0:yyyy-MM-dd HH:mm:ss} {1}' -f (Get-Date), $message)
        Set-Content $logPath $lines -Encoding UTF8
    } catch {}
}

# Nome da pasta do projeto (o mesmo que aparece no titulo da janela do Cursor).
function Get-Project($data) {
    # variavel de ambiente primeiro: nao passa pelo pipe, entao os acentos chegam inteiros
    $dirs = @()
    if ($Origem -eq 'cursor') { $dirs += @($env:CURSOR_PROJECT_DIR) + @($data.workspace_roots) + @($data.cwd) }
    else { $dirs += $env:CLAUDE_PROJECT_DIR, $data.cwd }
    $dir = $dirs | Where-Object { $_ } | Select-Object -First 1
    if (-not $dir) { return '' }
    $dir = ([string]$dir) -replace '[\\/]+$', ''
    # worktree do Claude Code (...\projeto\.claude\worktrees\nome): vale o projeto
    if ($dir -match '^(.*)[\\/]\.claude[\\/]worktrees[\\/]') { $dir = $Matches[1] }
    return ($dir -split '[\\/]')[-1]
}

# O PowerShell que roda o gancho pode ler o JSON (UTF-8) na pagina de codigo do
# Windows: "ja" com acento vira "j" + 2 simbolos. Desfaz isso quando o texto volta
# a ser UTF-8 valido; texto certo (ou com simbolos fora da pagina) fica como esta.
function Repair-Text([string]$s) {
    if ($s -notmatch '[^\x00-\x7F]') { return $s }
    $strict = New-Object Text.UTF8Encoding($false, $true)
    $info = [Globalization.CultureInfo]::CurrentCulture.TextInfo
    foreach ($cp in $info.OEMCodePage, $info.ANSICodePage) {
        try {
            $page = [Text.Encoding]::GetEncoding($cp, [Text.EncoderFallback]::ExceptionFallback, [Text.DecoderFallback]::ExceptionFallback)
            return $strict.GetString($page.GetBytes($s))
        } catch {}
    }
    return $s
}

# Comeco da resposta da IA, em texto corrido: sem blocos de codigo nem markdown.
function Get-Speech([string]$s, [int]$max = 150) {
    if (-not $s) { return '' }
    $s = $s -replace '```[\s\S]*?(```|$)', ' '
    $s = $s -replace '(?m)^\s*(#+|[-*>]|\d+\.)\s+', ''
    $s = $s -replace '\[([^\]]*)\]\([^)]*\)', '$1'
    $s = $s -replace '\*\*|__|`', ''
    $s = ($s -replace '\s+', ' ').Trim()
    if ($s.Length -gt $max) {
        $cut = $s.Substring(0, $max - 3)
        $space = $cut.LastIndexOf(' ')
        if ($space -gt $max / 2) { $cut = $cut.Substring(0, $space) }
        $s = $cut.TrimEnd(' ', ',', '.', ';', ':') + '...'
    }
    return $s
}

try {
    $config = Get-Content -Raw -Path (Join-Path $PSScriptRoot 'config.json') | ConvertFrom-Json

    function Send-Usb([string]$portName, [string]$line) {
        for ($try = 0; $try -lt 3; $try++) {
            try {
                $port = New-Object IO.Ports.SerialPort $portName, 115200
                $port.DtrEnable = $false  # sem isso a placa reinicia ao abrir a porta
                $port.RtsEnable = $false
                $port.Encoding = [Text.Encoding]::UTF8
                $port.WriteTimeout = 1000
                $port.Open()
                try { $port.Write($line) } finally { $port.Close() }
                return $true
            } catch { Start-Sleep -Milliseconds 150 }
        }
        return $false
    }

    # Devolve por onde foi ("wifi", "usb COM5") ou o motivo da falha.
    function Send-Peemo($source, $kind, $text, $project = '') {
        $text = ($text -replace '[\r\n|]+', ' ').Trim()
        if ($text.Length -gt 150) { $text = $text.Substring(0, 147) + '...' }
        $project = ($project -replace '[\r\n|]+', ' ').Trim()
        if ($project.Length -gt 23) { $project = $project.Substring(0, 23) }
        $why = @()
        if ($config.endereco) {
            try {
                $url = 'http://{0}/ai?s={1}&k={2}&t={3}&p={4}' -f $config.endereco, $source, $kind,
                    [Uri]::EscapeDataString($text), [Uri]::EscapeDataString($project)
                $request = [Net.WebRequest]::Create($url)
                $request.Proxy = $null
                $request.Timeout = 3000
                $request.GetResponse().Close()
                return 'wifi'
            } catch { $why += "wifi $($config.endereco): $($_.Exception.Message)" }
        }
        $line = "@AI|$source|$kind|$text|$project`n"
        if ($config.porta -and (Send-Usb $config.porta $line)) { return "usb $($config.porta)" }
        # A porta COM muda se a placa for ligada em outra entrada USB: procura de novo.
        $found = Get-CimInstance Win32_PnPEntity -Filter "Name LIKE '%CH340%(COM%'" -ErrorAction SilentlyContinue | Select-Object -First 1
        $now = if ($found) { [regex]::Match($found.Name, 'COM\d+').Value } else { '' }
        if ($now -and $now -ne $config.porta -and (Send-Usb $now $line)) { return "usb $now" }
        if ($config.porta) { $why += "usb $($config.porta): nao abriu" }
        if (-not $now) { $why += 'placa nao encontrada na USB' }
        return 'FALHOU (' + ($why -join '; ') + ')'
    }

    if ($Teste) {
        $result = Send-Peemo 'Peemo' 'done' $Teste
        Write-PeemoLog "teste -> $result"
        if ($result -notlike 'FALHOU*') { exit 0 } else { Write-Host $result; exit 1 }
    }

    # Le a entrada como bytes UTF-8 (respostas com acento); sem nada, tenta o $input.
    $raw = ''
    try {
        $buffer = New-Object IO.MemoryStream
        [Console]::OpenStandardInput().CopyTo($buffer)
        $raw = [Text.Encoding]::UTF8.GetString($buffer.ToArray())
    } catch {}
    if (-not $raw.Trim()) { $raw = @($input) -join "`n" }
    $data = (Repair-Text $raw) | ConvertFrom-Json
    $eventName = "$Origem $($data.hook_event_name)"

    # O Cursor tambem pode rodar os ganchos do Claude Code: nesse caso quem
    # fala e o gancho do proprio Cursor, para nao duplicar.
    if ($Origem -eq 'claude' -and $data.cursor_version) { exit 0 }

    $source = 'Claude'
    if ($Origem -eq 'cursor') { $source = 'Cursor' }
    $project = Get-Project $data

    # Ultima fala do Cursor por conversa, para o "Terminei" mostrar o que ela disse.
    $falas = Join-Path $PSScriptRoot 'falas'
    $conversation = ([string]$data.conversation_id) -replace '[^A-Za-z0-9_-]', ''
    $falaFile = if ($conversation) { Join-Path $falas "$conversation.txt" } else { $null }

    $file = ''
    $path = $data.tool_input.file_path
    if (-not $path) { $path = $data.tool_input.path }
    if (-not $path) { $path = $data.file_path }
    if ($path) { $file = Split-Path -Leaf $path }

    $kind = $null; $text = ''
    switch -Regex -CaseSensitive ($data.hook_event_name) {
        '^(SessionStart|sessionStart)$' { $kind = 'done'; $text = 'Sessao iniciada' }
        '^(UserPromptSubmit|beforeSubmitPrompt)$' { $kind = 'think'; $text = 'Pensando...' }
        '^(PreToolUse|postToolUse)$' {
            switch -Regex ($data.tool_name) {
                'Read|Grep|Glob|LS|Search' { $kind = 'read'; $text = "Lendo $file" }
                'Edit|Write|Notebook|Delete' { $kind = 'work'; $text = "Editando $file" }
                'Bash|PowerShell|Shell' { $kind = 'work'; $text = 'Rodando um comando' }
                'Web' { $kind = 'read'; $text = 'Pesquisando na web' }
                'Task|Agent' { $kind = 'think'; $text = 'Chamando um ajudante' }
                default { $kind = 'think'; $text = 'Usando uma ferramenta' }
            }
        }
        '^(PostToolUseFailure|postToolUseFailure)$' { $kind = 'error'; $text = 'Algo falhou' }
        '^PermissionRequest$' { $kind = 'ask'; $text = 'Preciso da sua permissao!' }
        '^Notification$' { if ($data.message -match 'waiting|input|idle') { $kind = 'ask'; $text = 'Esperando voce' } }
        '^afterAgentResponse$' {
            $text = Get-Speech $data.text
            if ($text) {
                $kind = 'say'
                if ($falaFile) {
                    New-Item -ItemType Directory -Force $falas | Out-Null
                    [IO.File]::WriteAllText($falaFile, $text, (New-Object Text.UTF8Encoding $false))
                }
            }
        }
        '^(Stop|stop)$' {
            $kind = 'done'; $text = 'Terminei!'
            if ($data.status -and $data.status -ne 'completed') { $kind = 'error'; $text = 'Parei antes de terminar' }
            elseif ($data.last_assistant_message) {
                $said = Get-Speech $data.last_assistant_message
                if ($said) { $text = $said }
            } elseif ($falaFile -and (Test-Path $falaFile)) {
                $said = [IO.File]::ReadAllText($falaFile, [Text.Encoding]::UTF8)
                if ($said) { $text = $said }
            }
            if ($falaFile -and (Test-Path $falaFile)) { Remove-Item $falaFile -ErrorAction SilentlyContinue }
        }
        '^(SessionEnd|sessionEnd)$' { $kind = 'idle' }
    }
    if ($data.hook_event_name -ceq 'beforeSubmitPrompt') { '{"continue":true}'; $answered = $true }
    if ($kind) { Write-PeemoLog "$eventName [$project] -> $(Send-Peemo $source $kind $text $project)" }
    else { Write-PeemoLog "$eventName (nada a mostrar)" }

    # falas esquecidas (conversa fechada sem o stop) somem depois de um dia
    if (Test-Path $falas) {
        Get-ChildItem $falas -Filter *.txt | Where-Object { $_.LastWriteTime -lt (Get-Date).AddDays(-1) } |
            Remove-Item -ErrorAction SilentlyContinue
    }
} catch {
    Write-PeemoLog "$eventName ERRO: $($_.Exception.Message)"
    if (-not $answered -and $eventName -clike '* beforeSubmitPrompt') { '{"continue":true}' }
}
exit 0
