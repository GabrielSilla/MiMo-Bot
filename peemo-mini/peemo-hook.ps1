# Gancho do Peemo mini: recebe o evento do Claude Code ou do Cursor (JSON na
# entrada) e avisa a placa por Wi-Fi ou USB. Nunca bloqueia nem responde nada
# que mude o que a IA faz; qualquer falha e ignorada em silencio.
# Vai para a placa: a acao ("Editando main.cpp"), o nome da pasta do projeto e o
# comeco do que a IA respondeu (ate 150 letras, sem blocos de codigo). Nenhum
# codigo, comando ou o que voce escreveu.
# Com -Segurar e o ajudante escondido que vive enquanto a IA trabalha: segura a tela
# do computador acesa (config.json "telaAcesa": false desliga) e avisa quando o
# Cursor parou esperando voce aprovar algo.
param([string]$Origem = 'claude', [string]$Teste = '', [switch]$Segurar)

$ErrorActionPreference = 'Stop'
$logPath = Join-Path $PSScriptRoot 'peemo.log'
$eventName = "$Origem (entrada ilegivel)"
$answered = $false

# Tela acesa: cada conversa trabalhando tem um arquivo em .peemo\acordado,
# renovado a cada aviso e apagado quando ela termina. Sem aviso por 30 min
# (a IA fechou sem avisar), a conversa deixa de contar.
$awakeDir = Join-Path $PSScriptRoot 'acordado'
$awakeMutex = 'Local\PeemoAjudante'
$awakeMinutes = 30

# Cursor esperando aprovacao: ele nao tem um evento para isso, so avisa antes
# (preToolUse) e depois (postToolUse) de cada ferramenta. O "antes" cria um arquivo
# em .peemo\espera e o "depois" apaga; se ele fica la e nada comecou a rodar, o
# Cursor esta parado esperando o seu OK.
$waitDir = Join-Path $PSScriptRoot 'espera'
$waitChecks = @{}  # arquivo -> conferencias seguidas sem nada rodando (-1 = avisou; -2 = avisou e ja voltou a rodar)
$waitNext = @{}    # arquivo -> quando conferir de novo

# Registro curto (ultimas 50 linhas) em .peemo\peemo.log para conferir se a IA chamou
# o gancho e por onde o aviso foi. So o nome do evento, o projeto e o resultado.
function Write-PeemoLog([string]$message) {
    if (-not (Test-Path $PSCommandPath)) { return }  # desinstalado enquanto rodava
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

function Read-Config { Get-Content -Raw -Path (Join-Path $PSScriptRoot 'config.json') | ConvertFrom-Json }

# Alguma conversa avisou ha menos de 30 min? Apaga as esquecidas.
function Test-Working {
    $limit = (Get-Date).AddMinutes(-$awakeMinutes)
    $working = $false
    foreach ($file in @(Get-ChildItem $awakeDir -Filter *.txt -ErrorAction SilentlyContinue)) {
        if ($file.LastWriteTime -gt $limit) { $working = $true }
        else { Remove-Item $file.FullName -ErrorAction SilentlyContinue }
    }
    return $working
}

# Programas de um comando ("cd x; npm run build" -> npm), para saber se ele ja esta
# rodando. So os nomes vao para o arquivo da espera, nao o comando.
function Get-Programs([string]$command) {
    $names = foreach ($part in ($command -split '&&|\|\||[;|\r\n]')) {
        $part = $part.Trim() -replace '^(&\s*|\w+=\S+\s+)+', ''
        if ($part -notmatch '^(?:"([^"]+)"|''([^'']+)''|(\S+))') { continue }
        $name = (@($Matches[1], $Matches[2], $Matches[3]) | Where-Object { $_ } | Select-Object -First 1)
        $name = ($name -split '[\\/]')[-1] -replace '\.(exe|cmd|bat|ps1)$', ''
        if ($name -match '^[A-Za-z0-9_][\w.-]+$' -and $name -notmatch '^(cd|echo|set|export|pushd|popd)$') { $name }
    }
    return @($names | Select-Object -Unique -First 8)
}

# Algum desses programas comecou depois do pedido e ainda roda? (comando demorado, nao espera)
function Test-Running($programs, [datetime]$since) {
    if (-not $programs) { return $false }
    $new = @(Get-CimInstance Win32_Process -ErrorAction SilentlyContinue |
        Where-Object { $_.CreationDate -ge $since.AddSeconds(-1) -and $_.CommandLine -notmatch 'peemo-hook' })
    foreach ($program in $programs) {
        $pattern = '(^|[\\/\s"''=(])' + [regex]::Escape($program) + '(\.(exe|cmd|bat|js|ps1)|-cli|[\s"'')]|$)'
        if ($new | Where-Object { $_.Name -match $pattern -or $_.CommandLine -match $pattern }) { return $true }
    }
    return $false
}

# Uma volta do ajudante: avisa (uma vez so) cada ferramenta do Cursor parada, e segura
# a conversa viva (tela acesa) enquanto um comando demorado dele roda.
function Watch-Waiting {
    foreach ($file in @(Get-ChildItem $waitDir -Filter *.txt -ErrorAction SilentlyContinue)) {
        $id = "$($file.Name) $($file.LastWriteTime.Ticks)"
        $now = Get-Date
        if ($waitNext[$id] -and $now -lt $waitNext[$id]) { continue }
        try { $wait = Get-Content -Raw $file.FullName -Encoding UTF8 | ConvertFrom-Json } catch { continue }  # acabou de sair
        # MCP e web demoram a responder mesmo sem pedir nada
        $patience = if ($wait.tool -match 'MCP|Web') { 15 } else { 6 }
        $age = $now - $file.LastWriteTime
        if ($age.TotalSeconds -lt $patience) { continue }
        $checks = [int]$waitChecks[$id]
        if (Test-Running $wait.programs $file.LastWriteTime) {
            # nenhum aviso chega ate o comando terminar: renova a conversa por aqui
            $talk = Join-Path $awakeDir "$(($file.Name -split '\.')[0]).txt"
            if (Test-Path $talk) { [IO.File]::SetLastWriteTime($talk, $now) }
            if ($checks -eq -1) {  # tinha avisado que parou e voce aprovou: tira o "parado" da tela
                $config = Read-Config
                Write-PeemoLog "cursor voltou a rodar [$($wait.project)] -> $(Send-Peemo 'Cursor' 'work' 'Rodando um comando' $wait.project)"
            }
            $waitChecks[$id] = if ($checks -lt 0) { -2 } else { 0 }
            $waitNext[$id] = $now.AddSeconds(10)  # listar processos pesa
            continue
        }
        if ($age.TotalMinutes -gt $awakeMinutes) { Remove-Item $file.FullName -ErrorAction SilentlyContinue; continue }
        if ($checks -lt 0) { $waitNext[$id] = $now.AddSeconds(6); continue }
        $waitChecks[$id] = $checks + 1
        # duas conferencias seguidas: o aviso de "terminou" pode estar chegando
        if ($checks -lt 1 -or -not (Test-Path $file.FullName)) { continue }
        $waitChecks[$id] = -1
        # o nome vai dentro da frase (o Send-Peemo corta em 23 letras o que vai a parte)
        $where = [string]$wait.project
        if ($where.Length -gt 40) { $where = $where.Substring(0, 37) + '...' }
        $text = if ($where) { "Cursor parado no projeto $where! " } else { 'Cursor parado! ' }
        $text += if ($wait.tool -cmatch 'Ask|Question') { 'Preciso da sua resposta.' } else { 'Preciso do seu OK.' }
        $config = Read-Config
        Write-PeemoLog "cursor parado em $($wait.tool) [$($wait.project)] -> $(Send-Peemo 'Cursor' 'ask' $text $wait.project)"
    }
}

# Modo -Segurar: pede ao Windows tela e computador acordados enquanto houver
# conversa trabalhando. O pedido vale enquanto este processo vive; um so por vez.
function Invoke-Hold {
    # flags como int: no PowerShell 5.1, 0x80000003 e um int negativo (mesmos bits)
    Add-Type -Namespace Peemo -Name Power -MemberDefinition '[DllImport("kernel32.dll")] public static extern uint SetThreadExecutionState(int flags);'
    while ($true) {
        $created = $false
        $mutex = New-Object Threading.Mutex($true, $awakeMutex, [ref]$created)
        if (-not $created) { $mutex.Dispose(); return }  # outro processo ja segura
        $held = $false
        while ($true) {
            $working = Test-Working
            $want = $working
            if ($working) { try { $want = (Read-Config).telaAcesa -ne $false } catch {} }
            if ($want -and -not $held) {
                # ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED
                if ([Peemo.Power]::SetThreadExecutionState(0x80000003) -ne 0) { Write-PeemoLog 'tela acesa: ligada' }
                else { Write-PeemoLog 'tela acesa: o Windows recusou o pedido' }
            } elseif ($held -and -not $want) {
                [Peemo.Power]::SetThreadExecutionState(0x80000000) | Out-Null
                Write-PeemoLog 'tela acesa: liberada'
            }
            $held = $want
            if (-not $working) { break }
            try { Watch-Waiting } catch { Write-PeemoLog "cursor parado ERRO: $($_.Exception.Message)" }
            Start-Sleep -Seconds 2
        }
        $mutex.ReleaseMutex()
        $mutex.Dispose()
        # um aviso que chegou bem na saida achou este processo ainda vivo: volta a segurar
        if (-not (Test-Working)) { return }
    }
}

# Renova (ou apaga, no fim) o arquivo da conversa e liga o -Segurar se ele nao estiver rodando.
function Set-Awake([string]$key, [bool]$working) {
    $file = Join-Path $awakeDir "$key.txt"
    if (-not $working) { Remove-Item $file -ErrorAction SilentlyContinue; return }
    New-Item -ItemType Directory -Force $awakeDir | Out-Null
    [IO.File]::WriteAllText($file, "$source $project")
    $mutex = $null
    if ([Threading.Mutex]::TryOpenExisting($awakeMutex, [ref]$mutex)) { $mutex.Dispose(); return }
    Start-Process powershell -WindowStyle Hidden -ArgumentList @('-NoProfile', '-ExecutionPolicy', 'Bypass',
        '-File', "`"$PSCommandPath`"", '-Segurar')
}

# Antes da ferramenta: cria o arquivo da espera; depois dela (ou no fim da conversa): apaga.
# Nao escreve nada na saida: quem decide se precisa de aprovacao continua sendo o Cursor.
function Set-Waiting($data, [string]$conversation, [string]$project) {
    $tool = [string]$data.tool_name
    $call = ([string]$data.tool_use_id) -replace '[^A-Za-z0-9_-]', ''
    if ($call.Length -gt 80) { $call = $call.Substring(0, 80) }
    if ($data.hook_event_name -cne 'preToolUse') {
        $which = if ($call) { "$conversation.$call.txt" } else { "$conversation.*.txt" }
        Remove-Item (Join-Path $waitDir $which) -ErrorAction SilentlyContinue
        return
    }
    if ($tool -cnotmatch 'Shell|Bash|Terminal|Write|Edit|Replace|Delete|MCP|Web|Ask|Question') { return }
    if (-not $call) { $call = $tool -replace '[^A-Za-z0-9_-]', '' }
    New-Item -ItemType Directory -Force $waitDir | Out-Null
    $wait = @{ tool = $tool; project = $project; programs = @(Get-Programs ([string]$data.tool_input.command)) }
    [IO.File]::WriteAllText((Join-Path $waitDir "$conversation.$call.txt"), ($wait | ConvertTo-Json -Compress))
}

try {
    $config = Read-Config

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

    if ($Segurar) {
        $eventName = 'tela acesa'
        Invoke-Hold
        exit 0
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

    # $awake: true = a conversa esta trabalhando (tela acesa), false = terminou
    $kind = $null; $text = ''; $awake = $null
    switch -Regex -CaseSensitive ($data.hook_event_name) {
        '^(SessionStart|sessionStart)$' { $kind = 'done'; $text = 'Sessao iniciada' }
        '^(UserPromptSubmit|beforeSubmitPrompt)$' { $kind = 'think'; $text = 'Pensando...'; $awake = $true }
        '^preToolUse$' { $awake = $true }  # Cursor: so marca a espera (Set-Waiting)
        '^(PreToolUse|postToolUse)$' {
            $awake = $true
            switch -Regex ($data.tool_name) {
                'Read|Grep|Glob|LS|Search' { $kind = 'read'; $text = "Lendo $file" }
                'Edit|Write|Notebook|Delete' { $kind = 'work'; $text = "Editando $file" }
                'Bash|PowerShell|Shell' { $kind = 'work'; $text = 'Rodando um comando' }
                'Web' { $kind = 'read'; $text = 'Pesquisando na web' }
                'Task|Agent' { $kind = 'think'; $text = 'Chamando um ajudante' }
                default { $kind = 'think'; $text = 'Usando uma ferramenta' }
            }
        }
        '^(PostToolUseFailure|postToolUseFailure)$' { $kind = 'error'; $text = 'Algo falhou'; $awake = $true }
        '^PermissionRequest$' { $kind = 'ask'; $text = 'Preciso da sua permissao!' }
        '^Notification$' { if ($data.message -match 'waiting|input|idle') { $kind = 'ask'; $text = 'Esperando voce' } }
        '^afterAgentResponse$' {
            $awake = $true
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
            $kind = 'done'; $text = 'Terminei!'; $awake = $false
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
        '^(SessionEnd|sessionEnd)$' { $kind = 'idle'; $awake = $false }
    }
    if ($data.hook_event_name -ceq 'beforeSubmitPrompt') { '{"continue":true}'; $answered = $true }

    # Espera e tela acesa (antes do envio, que pode demorar uns segundos sem Wi-Fi)
    if ($Origem -eq 'cursor' -and $data.hook_event_name -cmatch '^(preToolUse|postToolUse|postToolUseFailure|beforeSubmitPrompt|stop|sessionEnd)$') {
        try { Set-Waiting $data $conversation $project }
        catch { Write-PeemoLog "espera ERRO: $($_.Exception.Message)" }
    }
    # o ajudante (-Segurar) tambem vigia a espera do Cursor, mesmo com a tela acesa desligada
    if ($null -ne $awake -and ($config.telaAcesa -ne $false -or $Origem -eq 'cursor' -or -not $awake)) {
        $awakeKey = [string]$data.conversation_id
        if (-not $awakeKey) { $awakeKey = [string]$data.session_id }
        if (-not $awakeKey) { $awakeKey = "$Origem-$project" }
        try { Set-Awake ($awakeKey -replace '[^A-Za-z0-9_-]', '') $awake }
        catch { Write-PeemoLog "tela acesa ERRO: $($_.Exception.Message)" }
    }
    if ($kind) { Write-PeemoLog "$eventName [$project] -> $(Send-Peemo $source $kind $text $project)" }
    elseif ($data.hook_event_name -cne 'preToolUse') { Write-PeemoLog "$eventName (nada a mostrar)" }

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
