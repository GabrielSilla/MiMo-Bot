# Instala (ou remove, com -Desinstalar) o gancho do Peemo no Claude Code e no
# Cursor deste computador. Faz copia .peemo.bak dos arquivos antes de mudar.
param(
    [switch]$Desinstalar,
    [string]$Endereco,
    [string]$Porta,
    [string]$Pasta = $env:USERPROFILE,
    [switch]$SemTeste,
    [switch]$SemTelaAcesa  # nao segura a tela acesa enquanto a IA trabalha
)
$ErrorActionPreference = 'Stop'
$utf8 = New-Object Text.UTF8Encoding($false)
$destino = Join-Path $Pasta '.peemo'
$hook = (Join-Path $destino 'peemo-hook.ps1') -replace '\\', '/'
$claude = Join-Path $Pasta '.claude\settings.json'
$cursor = Join-Path $Pasta '.cursor\hooks.json'

function Read-Json($path) {
    if (Test-Path $path) {
        if (-not (Test-Path "$path.peemo.bak")) { Copy-Item $path "$path.peemo.bak" }  # guarda o original
        $text = [IO.File]::ReadAllText($path, $utf8)
        if ($text.Trim()) { return $text | ConvertFrom-Json }
    }
    return New-Object psobject
}
function Write-Json($path, $value) {
    [IO.File]::WriteAllText($path, ($value | ConvertTo-Json -Depth 32), $utf8)
}
function Get-Command-Line($origem) {
    return "powershell -NoProfile -ExecutionPolicy Bypass -File `"$hook`" $origem"
}

# Tira as entradas do Peemo e, se for instalar, coloca as novas.
function Update-Hooks($config, $events, $newEntry) {
    if (-not $config.hooks) { $config | Add-Member -NotePropertyName hooks -NotePropertyValue (New-Object psobject) -Force }
    foreach ($name in @($config.hooks.PSObject.Properties | ForEach-Object { $_.Name })) {
        $kept = @($config.hooks.$name | Where-Object { ($_ | ConvertTo-Json -Depth 16) -notmatch 'peemo-hook' })
        if ($kept.Count) { $config.hooks.$name = $kept } else { $config.hooks.PSObject.Properties.Remove($name) }
    }
    if (-not $Desinstalar) {
        foreach ($name in $events) {
            $list = @($config.hooks.$name | Where-Object { $_ }) + (& $newEntry $name)
            $config.hooks | Add-Member -NotePropertyName $name -NotePropertyValue $list -Force
        }
    }
}

if (-not $Desinstalar) {
    if (-not $PSBoundParameters.ContainsKey('Endereco')) {
        $Endereco = Read-Host 'IP do Peemo, visto no menu REDE (recomendado; Enter = peemo.local; "-" = so USB)'
        if (-not $Endereco) { $Endereco = 'peemo.local' }
        if ($Endereco -eq '-') { $Endereco = '' }
    }
    if (-not $PSBoundParameters.ContainsKey('Porta')) {
        $found = Get-CimInstance Win32_PnPEntity -Filter "Name LIKE '%CH340%(COM%'" | Select-Object -First 1
        $Porta = if ($found) { [regex]::Match($found.Name, 'COM\d+').Value } else { '' }
        if ($Porta) { Write-Host "Placa encontrada na USB: $Porta" }
    }
    New-Item -ItemType Directory -Force $destino | Out-Null
    Copy-Item (Join-Path $PSScriptRoot 'peemo-hook.ps1') $destino -Force
    Write-Json (Join-Path $destino 'config.json') ([ordered]@{ endereco = $Endereco; porta = $Porta; telaAcesa = -not $SemTelaAcesa })
}

if (Test-Path (Split-Path $claude)) {
    $config = Read-Json $claude
    Update-Hooks $config @('SessionStart', 'UserPromptSubmit', 'PreToolUse', 'PostToolUseFailure',
        'PermissionRequest', 'Notification', 'Stop', 'SessionEnd') {
        [pscustomobject]@{ hooks = @([pscustomobject]@{ type = 'command'; command = (Get-Command-Line 'claude'); async = $true; timeout = 10 }) }
    }
    Write-Json $claude $config
    Write-Host "Claude Code: ok ($claude)"
} else { Write-Host 'Claude Code nao encontrado neste usuario.' }

if (Test-Path (Split-Path $cursor)) {
    $config = Read-Json $cursor
    if (-not $config.version) { $config | Add-Member -NotePropertyName version -NotePropertyValue 1 -Force }
    # O gancho so observa. No preToolUse ele nao responde nada (nem libera nem bloqueia):
    # serve para saber que o Cursor parou esperando aprovacao. O matcher deixa de fora
    # leituras e buscas, que nao pedem nada, para nao atrasar cada uma.
    Update-Hooks $config @('sessionStart', 'beforeSubmitPrompt', 'preToolUse', 'postToolUse', 'postToolUseFailure', 'afterAgentResponse', 'stop', 'sessionEnd') {
        param($name)
        $entry = [ordered]@{ command = (Get-Command-Line 'cursor'); timeout = 10 }
        if ($name -eq 'preToolUse') { $entry.matcher = 'Shell|Write|Edit|Replace|Delete|MCP|Web|Ask' }
        [pscustomobject]$entry
    }
    Write-Json $cursor $config
    Write-Host "Cursor: ok ($cursor)"
} else { Write-Host 'Cursor nao encontrado neste usuario.' }

if ($Desinstalar) {
    # sem a pasta acordado, o processo da tela acesa (se estiver rodando) sai sozinho
    if (Test-Path $destino) {
        Remove-Item (Join-Path $destino 'peemo-hook.ps1'), (Join-Path $destino 'config.json'), (Join-Path $destino 'peemo.log') -ErrorAction SilentlyContinue
        Remove-Item (Join-Path $destino 'acordado'), (Join-Path $destino 'espera'), (Join-Path $destino 'falas') -Recurse -ErrorAction SilentlyContinue
    }
    Write-Host 'Peemo removido.'
} elseif (-not $SemTeste) {
    & powershell -NoProfile -ExecutionPolicy Bypass -File $hook -Teste 'Peemo conectado!'
    if ($LASTEXITCODE -eq 0) { Write-Host 'Teste enviado: olhe a tela do Peemo.' }
    else { Write-Host 'Nao consegui falar com o Peemo. Confira o IP (menu REDE) ou o cabo e rode de novo.' }
    Write-Host "Registro do que a IA mandou: $(Join-Path $destino 'peemo.log')"
}
