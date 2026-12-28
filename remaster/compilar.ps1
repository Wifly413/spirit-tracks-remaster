# Compila el remaster (Spirit Tracks Europa Rev 1) con las herramientas que dejo remaster\crear.ps1
# en C:\STRemaster (o en D:\STBuild, si existe; -Work elige otra carpeta).
#   pwsh remaster\compilar.ps1            solo recompila lo que ha cambiado
#   pwsh remaster\compilar.ps1 -Traducir  vuelve a extraer y traducir la ROM (tras cambiar recomp\)
# Para crearlo todo desde cero (herramientas, juego y texturas): remaster\crear.ps1.
# Sin -Rom, la ROM se lee de ..\rom\st-eur1.nds. Nada derivado del juego se guarda dentro del repositorio
# salvo en dist\, que git ignora. No compartas el programa resultante: lleva codigo del juego.
param([string]$Work = $(if (Test-Path 'D:\STBuild\python') { 'D:\STBuild' } else { "$env:SystemDrive\STRemaster" }), [string]$Rom, [string]$Salida, [switch]$Traducir)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\idioma.ps1"
$Repo = Split-Path -Parent $PSScriptRoot
if (-not $Rom) { $Rom = Join-Path (Split-Path -Parent $Repo) 'rom\st-eur1.nds' }
$Root = "$Work\eur1"; $Gen = "$Work\gen-eur1"; $B = "$Work\build-eur1"; $Src = "$Work\src"
if ($Work -match ' ') { throw (T 'La carpeta de trabajo no puede llevar espacios.' 'The working folder cannot contain spaces.') }
$Py = "$Work\python\python.exe"
$env:PATH = "$Work\gcc\mingw64\bin;$env:PATH"
$Sdl = "$Work\sdl\SDL2-2.32.10\x86_64-w64-mingw32"

function Invoke-Checked([string]$Que, [scriptblock]$Cmd) {
    & $Cmd
    if ($LASTEXITCODE -ne 0) { throw (T "$Que ha fallado (codigo $LASTEXITCODE)" "Failed: $Que (code $LASTEXITCODE)") }
}

if ($Traducir -or -not (Test-Path "$Gen\functable.c")) {
    $sha = (Get-FileHash -Algorithm SHA1 -LiteralPath $Rom).Hash.ToLower()
    if ($sha -notin 'dcb221a89acb894503a461c2c7d4cfdad9a06b68') { throw (T "La ROM no es Spirit Tracks Europa Rev 1 limpia: $sha" "The ROM is not a clean copy of Spirit Tracks Europe Rev 1: $sha") }
    New-Item -ItemType Directory -Force "$Root\config", "$Root\extract" | Out-Null
    $cfg = Get-ChildItem "$Work\decomp-src" -Directory | Select-Object -First 1
    if (-not (Test-Path "$Root\config\eur1")) { Copy-Item -Recurse "$($cfg.FullName)\config\eur1" "$Root\config\eur1" }
    Invoke-Checked (T 'Extraer la ROM' 'Extract the ROM') {   # va contando lo que hace por la salida de errores: solo se ensena si falla
        $ErrorActionPreference = 'Continue'; $dice = & "$Work\dl\dsd.exe" rom extract --rom $Rom --output-path "$Root\extract\eur1" 2>&1
        if ($LASTEXITCODE) { $dice | Select-Object -Last 15 | Out-Host }
    }
    Invoke-Checked (T 'Traducir el codigo' 'Translate the code') { & $Py "$Repo\recomp\recomp.py" $Root --out $Gen }
}

# las rutas del Makefile no admiten espacios: se compila desde una copia (robocopy conserva las fechas)
robocopy "$Repo\runtime" "$Src\runtime" /MIR /NFL /NDL /NJH /NJS /NP | Out-Null
if ($LASTEXITCODE -ge 8) { throw (T "robocopy ha fallado ($LASTEXITCODE)" "robocopy failed ($LASTEXITCODE)") }
New-Item -ItemType Directory -Force $B | Out-Null

$Version = (Get-Content -LiteralPath "$Repo\VERSION" -Raw).Trim()
$va, $vb, $vc = ($Version.Split('.') + '0', '0', '0')[0..2]
if (-not (Test-Path "$B\ph.ico")) { & $Py "$Repo\tools\make_icon.py" $Rom "$B\ph.ico" | Out-Null }
$rc = "#define GAME_ST 1`n#define PH_VA $va`n#define PH_VB $vb`n#define PH_VC $vc`n#define PH_VSTR `"$Version`"`n"
if (Test-Path "$B\ph.ico") { $rc += "#define PH_ICON 1`n" }
Set-Content "$B\version.rc" ($rc + "#include `"ph.rc`"`n") -Encoding ascii
Invoke-Checked (T 'El recurso de version' 'Version resource') { windres -I $B -I "$Src\runtime\include" -I "$Src\runtime\win" "$B\version.rc" -O coff -o "$B\ph_res.o" }

$W = $Work -replace '\\', '/'; $S = $Sdl -replace '\\', '/'
# GCC 16 incluye un segundo manifiesto. Mantener el de ph.rc con UTF-8 y
# dejar intactos los demás objetos de cierre y la instalación de MinGW.
$SpecFlag = ''
$Specs = gcc -dumpspecs
if ($LASTEXITCODE) { throw (T "No se pudo consultar la configuración de GCC ($LASTEXITCODE)" "Could not read the GCC configuration ($LASTEXITCODE)") }
$End = [array]::IndexOf($Specs, '*endfile:')
$DefaultManifest = '%{!shared:%:if-exists(default-manifest.o%s)}'
if ($End -ge 0 -and $Specs[$End + 1].Contains($DefaultManifest)) {
    $Tail = $Specs[$End + 1].Replace($DefaultManifest, '')
    Set-Content -LiteralPath "$B\remaster.specs" -Value "*endfile:`n$Tail`n" -Encoding ascii
    $SpecFlag = '-specs=remaster.specs'
}
@"
CC := gcc
GEN := $W/gen-eur1
RT := $W/src/runtime/src
GOBJS := `$(patsubst `$(GEN)/%.c,gen_%.o,`$(wildcard `$(GEN)/*.c))
ROBJS := `$(patsubst `$(RT)/%.c,rt_%.o,`$(wildcard `$(RT)/*.c))
INC := -I$W/src/runtime/include -I$S/include
GFLAGS := -std=gnu17 -fpermissive -O2 -fno-stack-protector -w -fno-strict-aliasing `$(INC)
RFLAGS := -std=gnu17 -fpermissive -O2 -fno-stack-protector -fno-reorder-functions -fno-reorder-blocks-and-partition -w -fno-strict-aliasing -DPH_SDL -DGAME_ST -DPH_VERSION=\"$Version\" -DPH_DLG_FILE=\"$W/src/runtime/data/dialogue.txt\" `$(INC)
include $W/src/runtime/link_order.mk
st-remaster.exe: `$(LINKOBJS) ph_res.o
	`$(CC) $SpecFlag -mwindows -o `$@ `$^ -L$S/lib -lSDL2 -lcomdlg32 -lwinhttp -Wl,-Bstatic -lwinpthread -Wl,-Bdynamic -static-libgcc -Wl,--stack,16777216 -Wl,--disable-dynamicbase,--disable-high-entropy-va -Wl,--section-alignment=0x100000 -s
gen_%.o: `$(GEN)/%.c
	`$(CC) `$(GFLAGS) -c `$< -o `$@
rt_%.o: `$(RT)/%.c `$(wildcard $W/src/runtime/include/*.h) `$(wildcard `$(RT)/*.inc)
	`$(CC) `$(RFLAGS) -c `$< -o `$@
rt_dialogue.o: $W/src/runtime/data/dialogue.txt
rt_tr.o: $W/src/runtime/data/es.inc
"@ | Set-Content "$B\Makefile" -Encoding ascii

$jobs = [Math]::Max(2, [Environment]::ProcessorCount - 2)
$t = Get-Date
Push-Location $B
try { Invoke-Checked (T 'La compilacion' 'Compile') { mingw32-make -s -j $jobs SHELL=cmd.exe } } finally { Pop-Location }

$Out = if ($Salida) { $Salida } else { "$Repo\dist\remaster" }
New-Item -ItemType Directory -Force $Out | Out-Null
Copy-Item "$B\st-remaster.exe", "$Sdl\bin\SDL2.dll", "$Repo\docs\CONTROLS.txt", "$Repo\docs\CONTROLES.txt" $Out -Force
(T 'Listo en {0:n0} s: {1}' 'Done in {0:n0} s: {1}') -f ((Get-Date) - $t).TotalSeconds, "$Out\st-remaster.exe"
