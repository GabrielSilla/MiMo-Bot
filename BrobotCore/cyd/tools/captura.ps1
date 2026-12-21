# Captura a tela do tema GATINHO pela USB e salva como PNG (2x).
#
# Manda (opcionalmente) comandos do protocolo, espera, pede "@SHOT" e le os
# 320x240 pixels RGB565 que a placa devolve logo apos a linha "@SHOT 320 240", linha a linha.
#
# Exemplos:
#   .\cyd\tools\captura.ps1 -Porta COM4
#   .\cyd\tools\captura.ps1 -Porta COM4 -Comandos 'FACE HAPPY','MSG Oi!' -Saida feliz.png
param(
    [string]$Porta = 'COM4',
    [string[]]$Comandos = @(),
    [int]$EsperaMs = 1200,
    [string]$Saida = (Join-Path $PSScriptRoot '..\build\captura.png')
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

# Cada linha vem como 0xA5, y (2 bytes, little-endian) e 640 bytes de pixels. Outras
# tasks da placa escrevem logs na mesma serial no meio do envio: uma linha so vale se
# o cabecalho da seguinte vem logo depois dela; as que faltarem sao pedidas de novo.
$ROW = 643
function Read-Shot($sp) {
    $sp.DiscardInBuffer()
    $sp.Write("@SHOT`n")
    $ms = New-Object System.IO.MemoryStream
    $tmp = New-Object byte[] 8192
    $marker = [Text.Encoding]::ASCII.GetBytes("@SHOT 320 240`n")
    $deadline = (Get-Date).AddSeconds(30)
    $quietSince = Get-Date
    while ((Get-Date) -lt $deadline) {
        if ($sp.BytesToRead -gt 0) {
            $n = $sp.Read($tmp, 0, [Math]::Min($tmp.Length, $sp.BytesToRead))
            $ms.Write($tmp, 0, $n); $quietSince = Get-Date
        } else {
            # para depois de 600 ms sem nada, se ja chegou o bastante
            if ($ms.Length -ge 240 * $ROW -and ((Get-Date) - $quietSince).TotalMilliseconds -gt 600) { break }
            Start-Sleep -Milliseconds 20
        }
    }
    $b = $ms.ToArray()
    $start = -1
    for ($i = 0; $i -le $b.Length - $marker.Length; $i++) {
        $ok = $true
        for ($k = 0; $k -lt $marker.Length; $k++) { if ($b[$i + $k] -ne $marker[$k]) { $ok = $false; break } }
        if ($ok) { $start = $i + $marker.Length; break }
    }
    if ($start -lt 0) { throw "a placa nao respondeu ao @SHOT (tema GATINHO ativo, tela inicial ou menu?)" }
    $rows = @{}
    $i = $start
    while ($i + $ROW -le $b.Length) {
        if ($b[$i] -ne 0xA5) { $i++; continue }
        $y = [int]$b[$i + 1] -bor ([int]$b[$i + 2] -shl 8)
        if ($y -gt 239) { $i++; continue }
        $j = $i + $ROW
        $next = ($y -eq 239) -or ($j + 2 -lt $b.Length -and $b[$j] -eq 0xA5 -and ([int]$b[$j + 1] -bor ([int]$b[$j + 2] -shl 8)) -eq $y + 1)
        if (-not $next) { $i++; continue }
        $px = New-Object byte[] 640
        [Array]::Copy($b, $i + 3, $px, 0, 640)
        $rows[$y] = $px
        $i = $j
    }
    return $rows
}

$sp = New-Object System.IO.Ports.SerialPort $Porta, 115200
$sp.DtrEnable = $false
$sp.RtsEnable = $false
$sp.ReadBufferSize = 262144
$sp.Open()
$have = @{}
try {
    Start-Sleep -Milliseconds 300
    $sp.DiscardInBuffer()
    foreach ($c in $Comandos) { $sp.Write("$c`n"); Start-Sleep -Milliseconds 150 }
    Start-Sleep -Milliseconds $EsperaMs
    for ($try = 1; $try -le 4 -and $have.Count -lt 240; $try++) {
        $got = Read-Shot $sp
        # a tela mudou entre as tentativas (animacao, menu fechou)? nao mistura
        if ($have.Count) {
            $same = 0; $both = 0
            foreach ($y in $got.Keys) { if ($have.ContainsKey($y)) { $both++; if ([Linq.Enumerable]::SequenceEqual([byte[]]$have[$y], [byte[]]$got[$y])) { $same++ } } }
            if ($both -and $same -lt $both * 0.9) { Write-Host ("tentativa {0}: a tela mudou ({1} de {2} linhas iguais); fica so a primeira" -f $try, $same, $both); break }
        }
        foreach ($y in $got.Keys) { if (-not $have.ContainsKey($y)) { $have[$y] = $got[$y] } }
        if ($have.Count -lt 240) { Write-Host ("tentativa {0}: faltam {1} linhas" -f $try, (240 - $have.Count)) }
    }
} finally {
    $sp.Close()
}
if ($have.Count -lt 240) { Write-Host ("aviso: {0} linhas nao chegaram (ficam pretas)" -f (240 - $have.Count)) }
$buf = New-Object byte[] (320 * 240 * 2)
foreach ($y in $have.Keys) { [Array]::Copy($have[$y], 0, $buf, $y * 640, 640) }
$bmp = New-Object System.Drawing.Bitmap 640, 480
for ($y = 0; $y -lt 240; $y++) {
    for ($x = 0; $x -lt 320; $x++) {
        $i = ($y * 320 + $x) * 2
        $v = [int]$buf[$i] -bor ([int]$buf[$i + 1] -shl 8)
        $r = (($v -shr 11) -band 31) * 255 / 31
        $g = (($v -shr 5) -band 63) * 255 / 63
        $bb = ($v -band 31) * 255 / 31
        $c = [System.Drawing.Color]::FromArgb([int]$r, [int]$g, [int]$bb)
        $bmp.SetPixel(2 * $x, 2 * $y, $c); $bmp.SetPixel(2 * $x + 1, 2 * $y, $c)
        $bmp.SetPixel(2 * $x, 2 * $y + 1, $c); $bmp.SetPixel(2 * $x + 1, 2 * $y + 1, $c)
    }
}
$Saida = [IO.Path]::GetFullPath($Saida)
$bmp.Save($Saida, [System.Drawing.Imaging.ImageFormat]::Png)
"ok: $Saida"
