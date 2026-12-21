# Compila (e opcionalmente envia) o BrobotCore para a ESP32 CYD usando arduino-cli,
# sem PlatformIO. Monta uma pasta de sketch temporaria (cyd/build/BrobotCyd) com
# src/*.cpp + include/*.h do firmware e compila com -DVSCREEN=0 -DBROBOT_CYD=1.
#
# Uso:  .\cyd\build-cyd.ps1                 # so compila
#       .\cyd\build-cyd.ps1 -Porta COM4     # compila e envia
#       .\cyd\build-cyd.ps1 -Cli C:\caminho\arduino-cli.exe   # arduino-cli em outro lugar
#
# Em outro computador: basta o Arduino IDE 2 (winget install ArduinoSA.IDE.stable, ou o
# instalador do site) ou so o arduino-cli (winget install ArduinoSA.CLI). Na primeira vez o
# script instala o core esp32 e as bibliotecas nas versoes testadas.
param([string]$Porta, [switch]$Debug, [string]$Cli)

$ErrorActionPreference = 'Continue'  # o arduino-cli escreve avisos em stderr; nao tratar como erro

# Versoes com que o firmware foi testado (o core 4.0.0 importa: TLS do chat/clima, LovyanGFX).
$CORE_VERSION = '4.0.0'
$CORE_URL = 'https://espressif.github.io/arduino-esp32/package_esp32_index.json'
$LIBS = [ordered]@{ 'Adafruit GFX Library' = '2.0.1'; 'LovyanGFX' = '1.3.1' }

# Acha o arduino-cli: -Cli, variavel ARDUINO_CLI, PATH, ou o que vem dentro do Arduino IDE 2
# (winget, instalador por usuario ou para todos).
function Find-ArduinoCli([string]$given) {
    if ($given) {
        if (Test-Path -LiteralPath $given -PathType Leaf) { return (Resolve-Path -LiteralPath $given).Path }
        throw "arduino-cli nao encontrado em '$given'."
    }
    if ($env:ARDUINO_CLI -and (Test-Path -LiteralPath $env:ARDUINO_CLI -PathType Leaf)) { return $env:ARDUINO_CLI }
    $onPath = Get-Command arduino-cli -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($onPath) { return $onPath.Source }
    $inIde = 'resources\app\lib\backend\resources\arduino-cli.exe'
    $ideDirs = @()
    if ($env:LOCALAPPDATA) {
        $ideDirs += Get-ChildItem (Join-Path $env:LOCALAPPDATA 'Microsoft\WinGet\Packages') -Directory -Filter 'ArduinoSA.IDE*' -ErrorAction SilentlyContinue | ForEach-Object FullName
        $ideDirs += Join-Path $env:LOCALAPPDATA 'Programs\Arduino IDE'
    }
    foreach ($pf in $env:ProgramFiles, ${env:ProgramFiles(x86)}) { if ($pf) { $ideDirs += Join-Path $pf 'Arduino IDE' } }
    foreach ($d in $ideDirs) {
        $exe = Join-Path $d $inIde
        if (Test-Path -LiteralPath $exe -PathType Leaf) { return $exe }
    }
    throw ("arduino-cli nao encontrado. Instale o Arduino IDE 2 (winget install ArduinoSA.IDE.stable) " +
        "ou so o arduino-cli (winget install ArduinoSA.CLI) e abra um terminal novo; ou passe -Cli <caminho do arduino-cli.exe>.")
}

try { $cli = Find-ArduinoCli $Cli } catch { Write-Host $_.Exception.Message -ForegroundColor Red; exit 1 }
Write-Host "arduino-cli: $cli"

# Core esp32: instala a versao testada se nao houver nenhum; se houver outra, so avisa
# (trocar de versao pode afetar outros projetos do Arduino neste computador).
$coreLine = (& $cli core list 2>$null | Out-String) -split "`r?`n" | Where-Object { $_ -match '^esp32:esp32\s+(\S+)' } | Select-Object -First 1
if (-not $coreLine) {
    Write-Host "Instalando o core esp32 $CORE_VERSION (primeira vez, alguns minutos)..."
    & $cli core update-index --additional-urls $CORE_URL
    & $cli core install "esp32:esp32@$CORE_VERSION" --additional-urls $CORE_URL
    if ($LASTEXITCODE -ne 0) { Write-Host "Falhou ao instalar o core esp32." -ForegroundColor Red; exit 1 }
} elseif ($coreLine -match '^esp32:esp32\s+(\S+)' -and $Matches[1] -ne $CORE_VERSION) {
    Write-Warning "core esp32 $($Matches[1]) instalado; o firmware foi testado com $CORE_VERSION. Para trocar: & '$cli' core install esp32:esp32@$CORE_VERSION --additional-urls $CORE_URL"
}

# Bibliotecas: instala na versao testada as que faltarem; avisa se houver outra versao.
$libList = (& $cli lib list 2>$null | Out-String) -split "`r?`n"
foreach ($name in $LIBS.Keys) {
    $want = $LIBS[$name]
    $line = $libList | Where-Object { $_ -match ('^' + [regex]::Escape($name) + '\s+(\S+)') } | Select-Object -First 1
    if (-not $line) {
        & $cli lib install "$name@$want"
        if ($LASTEXITCODE -ne 0) { Write-Host "Falhou ao instalar a biblioteca $name." -ForegroundColor Red; exit 1 }
    } elseif ($line -match ('^' + [regex]::Escape($name) + '\s+(\S+)') -and $Matches[1] -ne $want) {
        Write-Warning "$name $($Matches[1]) instalada; testado com $want."
    }
}

$core = Split-Path -Parent $PSScriptRoot
$sketch = Join-Path $PSScriptRoot 'build\BrobotCyd'
if (Test-Path $sketch) { Remove-Item $sketch -Recurse -Force }
New-Item -ItemType Directory -Force $sketch | Out-Null
Set-Content (Join-Path $sketch 'BrobotCyd.ino') '// Arquivo vazio: o firmware esta em main.cpp (copiado de ../../../src).' -Encoding utf8
Copy-Item (Join-Path $core 'src\*.cpp') $sketch
Copy-Item (Join-Path $core 'include\*.h') $sketch

$flags = "-DVSCREEN=0 -DBROBOT_CYD=1" + $(if ($Debug) { " -DCYD_DEBUG_BORDER=1" } else { "" })
$cliArgs = @('compile', '--fqbn', 'esp32:esp32:esp32:PartitionScheme=huge_app', '--build-property', "compiler.cpp.extra_flags=$flags")
if ($Porta) { $cliArgs += @('--upload', '-p', $Porta) }
& $cli @cliArgs $sketch
exit $LASTEXITCODE
