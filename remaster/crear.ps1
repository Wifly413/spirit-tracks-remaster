# Crea el remaster entero a partir de TU ROM: descarga las herramientas, compila el juego y hace las texturas.
# Con ventana: CREAR-REMASTER.bat, en la carpeta de arriba. Desde la consola:
#   crear.ps1 -Rom "juego.nds" [-Salida carpeta] [-Work carpeta] [-Materiales carpeta]
# Todo se descarga de la pagina oficial de cada proyecto, con su huella comprobada, a la carpeta de trabajo: no
# instala nada. Se puede volver a lanzar: lo que ya esta hecho no se repite. El resultado lleva codigo e imagenes
# de tu juego: es solo para ti.
param(
    [Parameter(Mandatory)][string]$Rom,
    [string]$Salida,
    [string]$Work = "$env:SystemDrive\STRemaster",
    [string]$Materiales,
    [switch]$SoloHerramientas
)
$ErrorActionPreference = 'Stop'; $ProgressPreference = 'SilentlyContinue'
. "$PSScriptRoot\idioma.ps1"
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
trap { Write-Host "ERROR: $($_.Exception.Message)" -ForegroundColor Red; exit 1 }
try { [Console]::OutputEncoding = New-Object Text.UTF8Encoding $false } catch { }   # las rutas con acentos, bien escritas
$Repo = Split-Path -Parent $PSScriptRoot
if (-not $Salida) { $Salida = "$Repo\dist\remaster" }
if (-not $Materiales) { $Materiales = "$PSScriptRoot\materiales" }
$LAMINAS = 'anden bosque castillo_marmol ladrillos madera nieve_suelo prado talud tejas tren_pradera' -split ' '
$ROMS = @{ 'dcb221a89acb894503a461c2c7d4cfdad9a06b68' = (T 'Europa, Rev 1' 'Europe (Rev 1)') }

function Paso([int]$N, [string]$Texto) { Write-Host "[$N/5] $Texto" -ForegroundColor Cyan }
function Descarga([string]$Url, [string]$Nombre, [string]$Huella) {
    $f = "$Work\dl\$Nombre"
    if (-not (Test-Path -LiteralPath $f)) {
        Write-Host (T "      descargando $Nombre" "      downloading $Nombre")
        Invoke-WebRequest -Uri $Url -OutFile "$f.parte" -UseBasicParsing
        if ($Huella -and (Get-FileHash -Algorithm SHA256 -LiteralPath "$f.parte").Hash -ne $Huella) { Remove-Item -LiteralPath "$f.parte"; throw (T "La descarga de $Nombre no es la esperada. Vuelve a intentarlo." "The download of $Nombre is not what was expected. Try again.") }
        Move-Item -LiteralPath "$f.parte" $f
    }
    $f
}
function Herramienta([string]$Url, [string]$Nombre, [string]$Huella, [string]$Destino) {   # en otra carpeta y al final se renombra: si se corta, no queda a medias
    if (Test-Path -LiteralPath $Destino) { return }
    $Zip = Descarga $Url $Nombre $Huella
    Write-Host (T "      extrayendo $(Split-Path -Leaf $Zip)" "      extracting $(Split-Path -Leaf $Zip)")
    if (Test-Path -LiteralPath "$Destino.parte") { Remove-Item -Recurse -Force -LiteralPath "$Destino.parte" }
    New-Item -ItemType Directory -Force "$Destino.parte" | Out-Null
    & "$env:SystemRoot\System32\tar.exe" -xf $Zip -C "$Destino.parte"
    if ($LASTEXITCODE) { throw (T "No se ha podido extraer $Zip" "Could not extract $Zip") }
    Move-Item -LiteralPath "$Destino.parte" $Destino; Remove-Item -LiteralPath $Zip   # ya extraido, solo ocupa sitio
}

# --- antes de empezar: lo que haria fallar todo al final
if (-not (Test-Path -LiteralPath $Rom)) { throw (T "No encuentro la ROM: $Rom" "ROM not found: $Rom") }
$Rom = (Resolve-Path -LiteralPath $Rom).ProviderPath
$sha = (Get-FileHash -Algorithm SHA1 -LiteralPath $Rom).Hash.ToLower()
if (-not $ROMS.ContainsKey($sha)) { throw (T "Esta ROM no sirve. Hace falta Spirit Tracks sin modificar: $($ROMS.Values -join ', ')." "This ROM won't work. You need an unmodified copy of Spirit Tracks: $($ROMS.Values -join ', ').") }
if ($Work -match '[^\x21-\x7e]') { throw (T "La carpeta de trabajo no puede llevar espacios ni acentos: $Work" "The working folder cannot contain spaces or accented letters: $Work") }
$faltan = @($LAMINAS | Where-Object { -not (Test-Path -LiteralPath "$Materiales\$_.png") })
if ($faltan -and -not $SoloHerramientas) { throw (T "Faltan laminas en ${Materiales}: $($faltan -join ', ')" "Missing images in ${Materiales}: $($faltan -join ', ')") }
if (-not (Test-Path -LiteralPath "$env:SystemRoot\System32\vulkan-1.dll")) { throw (T 'Falta Vulkan. Actualiza el controlador de la tarjeta grafica y vuelve a intentarlo.' 'Vulkan is missing. Update your graphics driver and try again.') }
if ((Test-Path -LiteralPath "$Salida\textures") -and -not (Test-Path -LiteralPath "$Salida\st-remaster.exe")) { throw (T "En $Salida ya hay una carpeta textures que no es del remaster. Elige otra carpeta." "$Salida already has a textures folder that is not from the remaster. Choose another folder.") }
New-Item -ItemType Directory -Force $Work, "$Work\dl" | Out-Null
$libre = (Get-Item -LiteralPath $Work).PSDrive.Free
if ($libre -lt 7GB) { throw (T "Hacen falta 7 GB libres en $Work y hay $([Math]::Round($libre / 1GB, 1))." "You need 7 GB free in $Work and only $([Math]::Round($libre / 1GB, 1)) GB are left.") }
New-Item -ItemType Directory -Force $Salida | Out-Null
$libre = (Get-Item -LiteralPath $Salida).PSDrive.Free
if ($libre -lt 2GB) { throw (T "Hacen falta 2 GB libres en $Salida y hay $([Math]::Round($libre / 1GB, 1))." "You need 2 GB free in $Salida and only $([Math]::Round($libre / 1GB, 1)) GB are left.") }
Write-Host "ROM: $($ROMS[$sha])"
# dos a la vez en la misma carpeta de trabajo se borrarian lo hecho una a la otra (Windows lo suelta solo al terminar)
try { $Cerrojo = [IO.File]::Open("$Work\en-uso", 'OpenOrCreate', 'ReadWrite', 'None') } catch { throw (T "Ya se esta creando el remaster en $Work. Espera a que termine esa ventana." "The remaster is already being built in $Work. Wait for that window to finish.") }

Paso 1 (T 'Herramientas' 'Tools')
$gh = 'https://github.com'; $py = 'https://files.pythonhosted.org/packages'
Herramienta 'https://www.python.org/ftp/python/3.12.7/python-3.12.7-embed-amd64.zip' 'python.zip' '0d57bb6cb078b74d23dbfe91f77d6780d45bed328911609f1f7ee2ba1606bf44' "$Work\python"
Get-ChildItem -LiteralPath "$Work\python" -Filter 'python*._pth' | Remove-Item   # con el, Python no encuentra los programas que estan al lado
$libs = "$Work\python\Lib\site-packages"; New-Item -ItemType Directory -Force $libs | Out-Null
foreach ($w in @(
    @('numpy-2.5.5', 'd1/71/b1ce51834c21020d189332979d38ba7350eb6cd7ca8c8ec424a663b0ca6f/numpy-2.5.5-cp312-cp312-win_amd64.whl', '919eb420662b0b4ba34889df503f3d5329775b0c1d5f7e5f5af4fba8315b1e30'),
    @('scipy-1.18.1', '39/e7/979fd14e75008623df31ba70d6bb144700f68feadcea042021c06a05bf82/scipy-1.18.1-cp312-cp312-win_amd64.whl', '5e4d44984abc0020154ea81b247adeddcc3ac5527b975ff798bd1ba0adc513c2'),
    @('pillow-13.0.0', 'ff/cd/73a79ecdc822076002eb24b5e1e4a530b0bb5310fcb6d239abbec877110b/pillow-13.0.0-cp312-cp312-win_amd64.whl', 'ff3fe9eb621fbb9db4c4be33ab946f6bac5f98ab50ca8d3260503653656c961b'),
    @('pyyaml-6.0.5', '53/e8/1f393fa258c0f26d284e8d511b928106754871d2b62a1bb3365aaf220540/pyyaml-6.0.5-cp312-cp312-win_amd64.whl', 'f570b8a68c24563f835c398a63114daabc93edac6d96500018bf944ebe6b3e17'),
    @('resvg_py-0.5.0', 'fe/53/aa8f92ce6eb2f97095d8b6359a1613c5a5ee0aa9b1a33434df9294362979/resvg_py-0.5.0-cp310-abi3-win_amd64.whl', '1f6b8956c4143dbfe107bcd35799d0dfd778a40a8cd537893c0bf489898a6c3c'))) {
    if (Test-Path -LiteralPath "$libs\$($w[0]).dist-info\RECORD") { continue }
    $z = Descarga "$py/$($w[1])" "$($w[0]).whl" $w[2]
    & "$env:SystemRoot\System32\tar.exe" -xf $z -C $libs
    if ($LASTEXITCODE) { throw (T "No se ha podido extraer $($w[0])" "Could not extract $($w[0])") }
    Remove-Item -LiteralPath $z
}
# el mismo compilador en 7z ocupa 110 MB y en zip 274: el zip, solo si el tar de este Windows no sabe abrir el otro
$gcc = "$gh/brechtsanders/winlibs_mingw/releases/download/16.2.0posix-14.0.0-ucrt-r1/winlibs-x86_64-posix-seh-gcc-16.2.0-mingw-w64ucrt-14.0.0-r1"
if ("$(& "$env:SystemRoot\System32\tar.exe" --version)" -match 'liblzma') {
    try { Herramienta "$gcc.7z" 'gcc.7z' '9714f9e55905000ec2a066ae033abdfe8c93083a925e3fe015d3c7cc4bb1c918' "$Work\gcc" }
    catch { if ($_.Exception.Message -notlike (T 'No se ha podido extraer*' 'Could not extract*')) { throw }; Remove-Item -LiteralPath "$Work\dl\gcc.7z" }
}
Herramienta "$gcc.zip" 'gcc.zip' 'c1f52294597c0b73786b2a78eb5d176d89226d2f21875eab75e783a8b1cefcc4' "$Work\gcc"
Herramienta "$gh/libsdl-org/SDL/releases/download/release-2.32.10/SDL2-devel-2.32.10-mingw.zip" 'sdl.zip' 'f15cff5fca62ec9381a016ef1d42a95c638cd72d2f226ba5781c76fe43dbd1ac' "$Work\sdl"
$null = Descarga "$gh/AetiasHax/ds-decomp/releases/download/v0.12.0/dsd-windows-x86_64.exe" 'dsd.exe' 'ec7f482844b3265d37b73140b75a53f0bf5f9289bc60ef14d6eb27fa47fec622'
Herramienta "$gh/zeldaret/st/archive/00c6fc7e5799b0f5cafeca1a2313c13e292f00b4.zip" 'decomp.zip' '' "$Work\decomp-src"   # sin huella: GitHub lo comprime al pedirlo; la version la fija el nombre
New-Item -ItemType Directory -Force "$Work\esrgan" | Out-Null
Herramienta "$gh/xinntao/Real-ESRGAN/releases/download/v0.2.5.0/realesrgan-ncnn-vulkan-20220424-windows.zip" 'esrgan.zip' 'abc02804e17982a3be33675e4d471e91ea374e65b70167abc09e31acb412802d' "$Work\esrgan\x"
$env:PYTHONNOUSERSITE = '1'; $env:PYTHONDONTWRITEBYTECODE = '1'; $env:PYTHONIOENCODING = 'utf-8'; $env:PYTHONPATH = $null; $env:PYTHONHOME = $null
$Python = "$Work\python\python.exe"
& $Python -c 'import numpy, scipy.ndimage, PIL.Image, yaml, resvg_py'
if ($LASTEXITCODE) { throw (T 'Python no ha quedado bien preparado.' 'Python was not set up correctly.') }
if ($SoloHerramientas) { Write-Host (T 'Herramientas listas.' 'Tools ready.'); return }

Paso 2 (T 'Traducir y compilar el juego' 'Translate and compile the game')
& "$PSScriptRoot\compilar.ps1" -Work $Work -Rom $Rom -Salida "$Work\juego" -Traducir

Paso 3 (T 'Texturas, modelos, menus e iconos' 'Textures, models, menus and icons')
# la marca dice con que receta y con que ROM se hicieron
$todo = @(Get-ChildItem -Recurse -File -LiteralPath $PSScriptRoot -Include *.py, *.c, *.json, *.txt | Where-Object { $_.FullName -notmatch '\\(tandas|__pycache__)\\' }) + @(Get-ChildItem -File -LiteralPath $Materiales -Filter *.png)
$suma = ($todo | Sort-Object FullName | ForEach-Object { (Get-FileHash -Algorithm SHA256 -LiteralPath $_.FullName).Hash }) -join ''
$marca = "$sha " + [BitConverter]::ToString([Security.Cryptography.SHA256]::Create().ComputeHash([Text.Encoding]::ASCII.GetBytes($suma))).Replace('-', '')
$T = "$Work\trabajo"; $Lista = "$Work\texturas-hechas.txt"
if (-not ((Test-Path -LiteralPath $Lista) -and "$(Get-Content -LiteralPath $Lista -Raw)".Trim() -eq $marca -and (Test-Path -LiteralPath "$T\textures\ui2d.pak"))) {
    if (Test-Path -LiteralPath $Lista) { Remove-Item -LiteralPath $Lista }
    if (Test-Path -LiteralPath $T) { Remove-Item -Recurse -Force -LiteralPath $T }
    & $Python -u "$PSScriptRoot\receta\crear.py" --rom $Rom --trabajo $T --herramientas $Work --materiales $Materiales
    if ($LASTEXITCODE) { throw (T "Las texturas han fallado (codigo $LASTEXITCODE)." "The textures failed (code $LASTEXITCODE).") }
    Set-Content -LiteralPath $Lista $marca -Encoding ascii
} else { Write-Host (T '      ya estaban hechas' '      already done') }

Paso 4 (T 'Juntarlo todo' 'Put it all together')
New-Item -ItemType Directory -Force $Salida | Out-Null
robocopy "$Work\juego" $Salida /E /NFL /NDL /NJH /NJS /NP | Out-Null
if ($LASTEXITCODE -ge 8) { throw (T "No se ha podido copiar el juego ($LASTEXITCODE)" "Could not copy the game ($LASTEXITCODE)") }
robocopy "$T\textures" "$Salida\textures" /E /MT:8 /NFL /NDL /NJH /NJS /NP | Out-Null
if ($LASTEXITCODE -ge 8) { throw (T "No se han podido copiar las texturas ($LASTEXITCODE)" "Could not copy the textures ($LASTEXITCODE)") }
# de una version anterior se quita solo lo que puso ella: lo que alguien haya anadido a textures se queda
$Puestas = "$Salida\texturas-del-remaster.txt"; $raiz = (Resolve-Path -LiteralPath "$T\textures").ProviderPath.TrimEnd('\').Length + 1
$ahora = @(Get-ChildItem -Recurse -File -LiteralPath "$T\textures" | ForEach-Object { $_.FullName.Substring($raiz) })
if (Test-Path -LiteralPath $Puestas) {
    $quedan = New-Object 'Collections.Generic.HashSet[string]' ([string[]]$ahora, [StringComparer]::OrdinalIgnoreCase)
    foreach ($r in Get-Content -LiteralPath $Puestas -Encoding UTF8) {
        if ($r -and $r -notmatch '\.\.|:|^\\' -and -not $quedan.Contains($r) -and (Test-Path -LiteralPath "$Salida\textures\$r" -PathType Leaf)) { Remove-Item -LiteralPath "$Salida\textures\$r" }
    }
}
Set-Content -LiteralPath $Puestas $ahora -Encoding UTF8
$global:LASTEXITCODE = 0

Paso 5 (T 'Comprobar' 'Check')
$n = @(Get-ChildItem -LiteralPath "$Salida\textures" -Filter *.png).Count; $m = @(Get-ChildItem -LiteralPath "$Salida\textures\terreno" -Filter *.png).Count
foreach ($f in 'st-remaster.exe', 'SDL2.dll', 'textures\ui2d.pak', 'textures\bg2d.pak', 'textures\fx\modelos.bin') { if (-not (Test-Path -LiteralPath "$Salida\$f")) { throw (T "Falta $f en $Salida" "$f is missing from $Salida") } }
if ($n -lt 3511 -or $m -lt 2647) { throw (T "Faltan texturas: $n de 3511 y $m de 2647." "Missing textures: $n of 3511 and $m of 2647.") }
if (-not (Test-Path -LiteralPath "$Salida\settings.ini")) {   # la primera vez: que no vuelva a preguntar por la ROM, y en el idioma de Windows
    $ini = "rom = $Rom`n"; $l = (Get-UICulture).TwoLetterISOLanguageName; if ($l -in 'es', 'fr', 'de', 'it', 'en') { $ini += "language = $l`n" }
    [IO.File]::WriteAllText("$((Resolve-Path -LiteralPath $Salida).ProviderPath)\settings.ini", $ini, (New-Object Text.UTF8Encoding $false))
}
Write-Host (T "Listo: $Salida\st-remaster.exe" "Done: $Salida\st-remaster.exe") -ForegroundColor Green
