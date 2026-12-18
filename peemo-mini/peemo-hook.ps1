# Gancho do Peemo mini: recebe o evento do Claude Code ou do Cursor (JSON na
# entrada) e avisa a placa por Wi-Fi ou USB. Nunca bloqueia nem responde nada
# que mude o que a IA faz; qualquer falha e ignorada em silencio.
# Nao envia codigo, comandos nem o texto das conversas: so a acao e o nome do arquivo.
param([string]$Origem = 'claude', [string]$Teste = '')

$ErrorActionPreference = 'Stop'
try {
    $config = Get-Content -Raw -Path (Join-Path $PSScriptRoot 'config.json') | ConvertFrom-Json

    function Send-Peemo($source, $kind, $text) {
        $text = ($text -replace '[\r\n|]+', ' ').Trim()
        if ($text.Length -gt 60) { $text = $text.Substring(0, 57) + '...' }
        if ($config.endereco) {
            try {
                $url = 'http://{0}/ai?s={1}&k={2}&t={3}' -f $config.endereco, $source, $kind, [Uri]::EscapeDataString($text)
                $request = [Net.WebRequest]::Create($url)
                $request.Proxy = $null
                $request.Timeout = 3000
                $request.GetResponse().Close()
                return $true
            } catch {}
        }
        if ($config.porta) {
            for ($try = 0; $try -lt 3; $try++) {
                try {
                    $port = New-Object IO.Ports.SerialPort $config.porta, 115200
                    $port.DtrEnable = $false
                    $port.RtsEnable = $false
                    $port.Encoding = [Text.Encoding]::UTF8
                    $port.WriteTimeout = 1000
                    $port.Open()
                    try { $port.Write("@AI|$source|$kind|$text`n") } finally { $port.Close() }
                    return $true
                } catch { Start-Sleep -Milliseconds 150 }
            }
        }
        return $false
    }

    if ($Teste) { if (Send-Peemo 'Peemo' 'done' $Teste) { exit 0 } else { exit 1 } }

    $raw = [Console]::In.ReadToEnd()
    if (-not $raw) { $raw = @($input) -join "`n" }
    $data = $raw | ConvertFrom-Json

    # O Cursor tambem pode rodar os ganchos do Claude Code: nesse caso quem
    # fala e o gancho do proprio Cursor, para nao duplicar.
    if ($Origem -eq 'claude' -and $data.cursor_version) { exit 0 }

    $source = 'Claude'
    if ($Origem -eq 'cursor') { $source = 'Cursor' }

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
        '^(Stop|stop)$' {
            $kind = 'done'; $text = 'Terminei!'
            if ($data.status -and $data.status -ne 'completed') { $kind = 'error'; $text = 'Parei antes de terminar' }
        }
        '^(SessionEnd|sessionEnd)$' { $kind = 'idle' }
    }
    if ($kind) { [void](Send-Peemo $source $kind $text) }
    if ($data.hook_event_name -ceq 'beforeSubmitPrompt') { '{"continue":true}' }
} catch {}
exit 0
