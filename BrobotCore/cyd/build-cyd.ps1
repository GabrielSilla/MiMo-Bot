# Compila (e opcionalmente envia) o BrobotCore para a ESP32 CYD usando arduino-cli,
# sem PlatformIO. Monta uma pasta de sketch temporaria (cyd/build/BrobotCyd) com
# src/*.cpp + include/*.h do firmware e compila com -DVSCREEN=0 -DBROBOT_CYD=1.
#
# Uso:  .\cyd\build-cyd.ps1                 # so compila
#       .\cyd\build-cyd.ps1 -Porta COM4     # compila e envia
param([string]$Porta, [switch]$Debug)

$ErrorActionPreference = 'Continue'  # o arduino-cli escreve avisos em stderr; nao tratar como erro
$cli = "$env:LOCALAPPDATA\Microsoft\WinGet\Packages\ArduinoSA.IDE.stable_Microsoft.Winget.Source_8wekyb3d8bbwe\resources\app\lib\backend\resources\arduino-cli.exe"
$core = Split-Path -Parent $PSScriptRoot
$sketch = Join-Path $PSScriptRoot 'build\BrobotCyd'

# Bibliotecas necessarias (instala so se faltar).
$libs = & $cli lib list 2>$null | Out-String
foreach ($l in 'Adafruit GFX Library', 'LovyanGFX') {
    if ($libs -notmatch [regex]::Escape($l)) { & $cli lib install $l }
}

if (Test-Path $sketch) { Remove-Item $sketch -Recurse -Force }
New-Item -ItemType Directory -Force $sketch | Out-Null
Set-Content (Join-Path $sketch 'BrobotCyd.ino') '// Arquivo vazio: o firmware esta em main.cpp (copiado de ../../../src).' -Encoding utf8
Copy-Item (Join-Path $core 'src\*.cpp') $sketch
Copy-Item (Join-Path $core 'include\*.h') $sketch

$flags = "-DVSCREEN=0 -DBROBOT_CYD=1" + $(if ($Debug) { " -DCYD_DEBUG_BORDER=1" } else { "" })
$args = @('compile', '--fqbn', 'esp32:esp32:esp32:PartitionScheme=huge_app', '--build-property', "compiler.cpp.extra_flags=$flags")
if ($Porta) { $args += @('--upload', '-p', $Porta) }
& $cli @args $sketch
