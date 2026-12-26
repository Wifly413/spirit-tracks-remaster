# La ventana que crea el remaster: elegir la ROM, ver como va y jugar. El trabajo lo hace crear.ps1, en otro proceso.
# Se abre con CREAR-REMASTER.bat.
param([string]$Rom, [string]$Salida, [string]$Work = "$env:SystemDrive\STRemaster")
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\idioma.ps1"
Add-Type -AssemblyName PresentationFramework, PresentationCore, WindowsBase
Add-Type -Namespace ST -Name Sistema -MemberDefinition '[DllImport("kernel32.dll")] public static extern uint SetThreadExecutionState(uint f);'
$Repo = Split-Path -Parent $PSScriptRoot
if (-not $Salida) { $Salida = "$Repo\dist\remaster" }
$ROMS = @{ 'dcb221a89acb894503a461c2c7d4cfdad9a06b68' = (T 'Europa, Rev 1' 'Europe (Rev 1)') }

# lo que tardo cada parte en el PC de pruebas, en segundos: solo sirve para repartir la barra
$PASOS = @(
    @('1/5', (T 'Preparando las herramientas' 'Getting the tools ready'), 60), @('2/5', (T 'Compilando el juego' 'Compiling the game'), 80), @('1/9', (T 'Leyendo tu juego' 'Reading your game'), 2), @('2/9', (T 'Sacando las texturas originales' 'Extracting the original textures'), 12),
    @('3/9', (T 'Ampliando las texturas' 'Enlarging the textures'), 117), @('4/9', (T 'Pueblos, campo y vías' 'Towns, countryside and tracks'), 60), @('5/9', (T 'Personajes y tren' 'Characters and train'), 81), @('6/9', (T 'Mazmorras, casas y enemigos' 'Dungeons, houses and enemies'), 295),
    @('7/9', (T 'Rupias, corazones y efectos' 'Rupees, hearts and effects'), 49), @('8/9', (T 'Suavizando los modelos' 'Rounding the models'), 74), @('9/9', (T 'Menús, mapas e iconos' 'Menus, maps and icons'), 20), @('4/5', (T 'Juntándolo todo' 'Putting it all together'), 15), @('5/5', (T 'Últimas comprobaciones' 'Final checks'), 2))
$TOTAL = ($PASOS | ForEach-Object { $_[2] } | Measure-Object -Sum).Sum

$XAML = @'
<Window xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation" xmlns:x="http://schemas.microsoft.com/winfx/2006/xaml"
        Title="Spirit Tracks Remaster" Width="640" SizeToContent="Height" ResizeMode="CanMinimize" WindowStartupLocation="CenterScreen" AllowDrop="True" FontSize="14">
  <StackPanel Margin="28,24,28,24">
    <TextBlock Text="Spirit Tracks Remaster" FontSize="26" FontWeight="SemiBold"/>
    <TextBlock Text="Elige tu copia del juego y este programa crea la versión mejorada en tu PC." TextWrapping="Wrap" Margin="0,4,0,0" Opacity="0.8"/>

    <StackPanel x:Name="Elegir" Margin="0,24,0,0">
      <TextBlock Text="Tu juego (archivo .nds)" FontWeight="SemiBold"/>
      <DockPanel Margin="0,8,0,0">
        <Button x:Name="BotonRom" Content="Elegir…" MinWidth="104" DockPanel.Dock="Right" Margin="8,0,0,0" AutomationProperties.Name="Elegir el juego"/>
        <TextBox x:Name="CajaRom" IsReadOnly="True" VerticalContentAlignment="Center" AutomationProperties.Name="Tu juego"/>
      </DockPanel>
      <TextBlock x:Name="EstadoRom" Text="Tiene que ser la versión europea (Rev 1), sin modificar. También puedes arrastrarla a esta ventana." TextWrapping="Wrap" Margin="0,8,0,0" AutomationProperties.LiveSetting="Polite"/>

      <TextBlock Text="Dónde guardarlo" FontWeight="SemiBold" Margin="0,20,0,0"/>
      <DockPanel Margin="0,8,0,0">
        <Button x:Name="BotonSalida" Content="Cambiar…" MinWidth="104" DockPanel.Dock="Right" Margin="8,0,0,0" AutomationProperties.Name="Cambiar la carpeta del juego"/>
        <TextBox x:Name="CajaSalida" IsReadOnly="True" VerticalContentAlignment="Center" AutomationProperties.Name="Dónde guardarlo"/>
      </DockPanel>
      <TextBlock x:Name="Nota" TextWrapping="Wrap" Margin="0,20,0,0" Opacity="0.8"/>
    </StackPanel>

    <StackPanel x:Name="Marcha" Margin="0,24,0,0" Visibility="Collapsed">
      <TextBlock x:Name="Paso" FontSize="18" FontWeight="SemiBold" TextWrapping="Wrap" AutomationProperties.LiveSetting="Polite"/>
      <ProgressBar x:Name="Barra" Height="8" Maximum="1000" Margin="0,14,0,0" AutomationProperties.Name="Progreso"/>
      <TextBlock x:Name="Tiempo" TextWrapping="Wrap" Margin="0,10,0,0" Opacity="0.8"/>
      <Expander x:Name="Detalles" Header="Detalles" Margin="0,16,0,0">
        <TextBox x:Name="Registro" IsReadOnly="True" Height="180" FontFamily="Consolas" FontSize="12" TextWrapping="Wrap" VerticalScrollBarVisibility="Auto" Margin="0,8,0,0" AutomationProperties.Name="Detalles"/>
      </Expander>
    </StackPanel>

    <DockPanel Margin="0,28,0,0" LastChildFill="False">
      <Button x:Name="Principal" MinWidth="150" DockPanel.Dock="Right" IsDefault="True"/>
      <Button x:Name="Segundo" MinWidth="120" DockPanel.Dock="Right" Margin="0,0,8,0"/>
    </DockPanel>
  </StackPanel>
</Window>
'@
if ($env:ST_IDIOMA -eq 'en') {
    foreach ($p in @(
        @('Elige tu copia del juego y este programa crea la versión mejorada en tu PC.', 'Choose your copy of the game and this program builds the remaster on your PC.'),
        @('Tu juego (archivo .nds)', 'Your game (.nds file)'),
        @('Elegir…', 'Browse…'),
        @('Elegir el juego', 'Choose the game'),
        @('Tu juego', 'Your game'),
        @('Tiene que ser la versión europea (Rev 1), sin modificar. También puedes arrastrarla a esta ventana.', 'It has to be the European version (Rev 1), unmodified. You can also drag it onto this window.'),
        @('Dónde guardarlo', 'Where to save it'),
        @('Cambiar…', 'Change…'),
        @('Cambiar la carpeta del juego', 'Change the game folder'),
        @('Progreso', 'Progress'),
        @('Detalles', 'Details')
    )) { $XAML = $XAML.Replace('="' + $p[0] + '"', '="' + $p[1] + '"') }
}
[xml]$X = $XAML
$V = [Windows.Markup.XamlReader]::Load((New-Object System.Xml.XmlNodeReader $X)); $U = @{}
foreach ($n in $X.SelectNodes('//*[@*[local-name()="Name"]]')) { $k = $n.GetAttribute('Name', 'http://schemas.microsoft.com/winfx/2006/xaml'); if ($k) { $U[$k] = $V.FindName($k) } }
if ($V.PSObject.Properties['ThemeMode']) {   # el aspecto de Windows 11, claro u oscuro; en un PowerShell mas viejo se queda el clasico
    $V.ThemeMode = [Windows.ThemeMode]::System
    $U.Principal.SetResourceReference([Windows.FrameworkElement]::StyleProperty, 'AccentButtonStyle')
    $c = $V.TryFindResource('AccentButtonBackground').Color   # con un color de Windows oscuro, el tema deja la letra negra: que se lea
    if ($c -and (0.2126 * [Math]::Pow($c.R / 255, 2.2) + 0.7152 * [Math]::Pow($c.G / 255, 2.2) + 0.0722 * [Math]::Pow($c.B / 255, 2.2)) -lt 0.18) {
        foreach ($k in '', 'PointerOver', 'Pressed') { $V.Resources["AccentButtonForeground$k"] = [Windows.Media.Brushes]::White }
    }
}

$E = @{ Fase = 'elegir'; Rom = $null; Proceso = $null; Leido = 0; Resto = ''; Paso = -1; Hecho = 0.0; Inicio = $null; InicioPaso = $null; Error = $null }
$Log = "$env:TEMP\spirit-tracks-remaster-$PID.log"
function Get-Exe { Join-Path $E.Salida 'st-remaster.exe' }
function Set-Fase([string]$F) {
    $E.Fase = $F; $hecho = (Test-Path -LiteralPath (Get-Exe)) -and (Test-Path -LiteralPath (Join-Path $E.Salida 'textures\ui2d.pak'))
    $U.Elegir.Visibility = if ($F -eq 'elegir') { 'Visible' } else { 'Collapsed' }; $U.Marcha.Visibility = if ($F -eq 'elegir') { 'Collapsed' } else { 'Visible' }
    $U.Barra.Visibility = if ($F -eq 'error') { 'Collapsed' } else { 'Visible' }
    $U.Principal.Visibility = if ($F -eq 'marcha') { 'Collapsed' } else { 'Visible' }; $U.Principal.IsEnabled = $true; $U.Segundo.Visibility = 'Visible'; $U.Segundo.IsEnabled = $true
    switch ($F) {
        'elegir' {
            $U.Principal.Content = if ($hecho) { (T 'Volver a crear' 'Build again') } else { (T 'Crear remaster' 'Build remaster') }; $U.Principal.IsEnabled = [bool]$E.Rom
            $U.Segundo.Content = (T 'Jugar' 'Play'); if (-not $hecho) { $U.Segundo.Visibility = 'Collapsed' }
            $U.Nota.Text = if ($hecho) { (T 'El remaster ya está creado en esa carpeta.' 'The remaster is already in that folder.') } else { $d = [IO.Path]::GetPathRoot($Work).TrimEnd('\'); T "La primera vez descarga unos 260 MB. Hacen falta 7 GB libres en $d mientras se crea; el juego terminado ocupa 1,7 GB. También una tarjeta gráfica con Vulkan. En el PC de pruebas tardó unos 15 minutos." "The first time, it downloads about 260 MB. You need 7 GB free on $d while it builds; the finished game takes 1.7 GB. You also need a graphics card with Vulkan. It took about 15 minutes on the test PC." }
        }
        'marcha' { $U.Segundo.Content = (T 'Cancelar' 'Cancel') }
        'listo' { $U.Principal.Content = (T 'Jugar' 'Play'); $U.Segundo.Content = (T 'Abrir carpeta' 'Open folder') }
        'error' { $U.Principal.Content = (T 'Reintentar' 'Try again'); $U.Segundo.Content = (T 'Volver' 'Back') }
    }
}
function Set-Rom([string]$F) {
    $E.Rom = $null; $U.CajaRom.Text = $F
    try {
        $V.Cursor = [Windows.Input.Cursors]::Wait
        $h = (Get-FileHash -Algorithm SHA1 -LiteralPath $F).Hash.ToLower()
        if ($ROMS.ContainsKey($h)) { $E.Rom = $F; $U.EstadoRom.Text = (T "✓ Es la versión correcta: $($ROMS[$h])." "✓ This is the right version: $($ROMS[$h]).") }
        else { $U.EstadoRom.Text = (T "Este archivo no sirve. Hace falta Spirit Tracks sin modificar, versión $($ROMS.Values -join ' o ')." "This file won't work. You need an unmodified copy of Spirit Tracks: $($ROMS.Values -join ' or ').") }
    } catch { $U.EstadoRom.Text = (T "No se puede leer el archivo: $($_.Exception.Message)" "Can't read the file: $($_.Exception.Message)") } finally { $V.Cursor = $null }
    Set-Fase 'elegir'
}
function Set-Salida([string]$F) { $E.Salida = [IO.Path]::GetFullPath($F).TrimEnd('\'); $U.CajaSalida.Text = $E.Salida }
function Start-Crear {
    Remove-Item -LiteralPath $Log, "$Log.err" -ErrorAction SilentlyContinue
    $E.Leido = 0; $E.Resto = ''; $E.Paso = -1; $E.Hecho = 0.0; $E.Error = $null; $E.Inicio = $E.InicioPaso = Get-Date; $E.Medido = 0.0; $E.Previsto = 0.0
    $U.Registro.Clear(); $U.Barra.Value = 0; $U.Paso.Text = (T 'Empezando' 'Starting'); $U.Tiempo.Text = (T 'Puedes seguir usando el PC mientras tanto.' 'You can keep using your PC in the meantime.')
    $a = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$PSScriptRoot\crear.ps1`"", '-Rom', "`"$($E.Rom)`"", '-Salida', "`"$($E.Salida)`"", '-Work', "`"$Work`"")
    $E.Proceso = Start-Process -FilePath (Get-Process -Id $PID).Path -ArgumentList $a -WindowStyle Hidden -PassThru -RedirectStandardOutput $Log -RedirectStandardError "$Log.err"
    $null = $E.Proceso.Handle   # sin guardarlo, luego no da el codigo de salida
    $null = [ST.Sistema]::SetThreadExecutionState([uint32]'0x80000001')   # que el PC no se suspenda a medias
    Set-Fase 'marcha'; $Reloj.Start()
}
function Stop-Crear {
    $Reloj.Stop(); $null = [ST.Sistema]::SetThreadExecutionState([uint32]'0x80000000')
    if ($E.Proceso -and -not $E.Proceso.HasExited) { try { $E.Proceso.Kill($true); $null = $E.Proceso.WaitForExit(5000) } catch { } }
    foreach ($i in 1..10) {   # los procesos recien parados tardan un momento en soltarlos
        Remove-Item -LiteralPath $Log, "$Log.err" -ErrorAction SilentlyContinue
        if (-not (Test-Path -LiteralPath $Log) -and -not (Test-Path -LiteralPath "$Log.err")) { break }; Start-Sleep -Milliseconds 100
    }
}
function Read-Log {
    if (-not (Test-Path -LiteralPath $Log)) { return }
    $f = [IO.File]::Open($Log, 'Open', 'Read', 'ReadWrite, Delete')
    try {
        $null = $f.Seek($E.Leido, 'Begin'); $b = New-Object byte[] ($f.Length - $E.Leido); $n = $f.Read($b, 0, $b.Length)
        $fin = if ($n) { [Array]::LastIndexOf($b, [byte]10, $n - 1) } else { -1 }   # solo lineas enteras
        if ($fin -lt 0) { return }
        $E.Leido += $fin + 1; $t = [Text.Encoding]::UTF8.GetString($b, 0, $fin + 1) -replace "\x1b\[[0-9;]*m", '' -replace "`r", ''
    } finally { $f.Dispose() }
    $U.Registro.AppendText($t); $U.Registro.ScrollToEnd()
    foreach ($l in $t.Split("`n")) {
        if ($l -match '^ERROR: (.+)') { $E.Error = $Matches[1] }
        if ($l -match 'con poca memoria|low on memory') { ($PASOS | Where-Object { $_[0] -eq '9/9' })[2] = 400; $script:TOTAL = ($PASOS | ForEach-Object { $_[2] } | Measure-Object -Sum).Sum }   # crear.py los hace de uno en uno
        if ($l -notmatch '^\[(\d/\d)\] ') { continue }
        $i = [Array]::FindIndex($PASOS, [Predicate[object]] { param($p) $p[0] -eq $Matches[1] }.GetNewClosure()); if ($i -lt 0) { continue }
        $ahora = Get-Date
        if ($E.Paso -ge 2) { $E.Medido += ($ahora - $E.InicioPaso).TotalSeconds; $E.Previsto += $PASOS[$E.Paso][2] }   # descargar depende de la red: no cuenta para calcular lo que falta
        $E.Paso = $i; $E.InicioPaso = $ahora; $E.Hecho = [double]($PASOS[0..$i] | ForEach-Object { $_[2] } | Measure-Object -Sum).Sum - $PASOS[$i][2]; $U.Paso.Text = $PASOS[$i][1]
    }
}
function Update-Marcha {
    Read-Log
    if ($E.Proceso.HasExited) {
        Read-Log; $c = $E.Proceso.ExitCode; $err = if (Test-Path -LiteralPath "$Log.err") { (Get-Content -LiteralPath "$Log.err" -Raw) }
        if ($err) { $U.Registro.AppendText($err) }
        Stop-Crear; $min = [Math]::Max(1, [Math]::Round(((Get-Date) - $E.Inicio).TotalMinutes))
        if ($c -eq 0) {
            $U.Barra.Value = 1000; $U.Paso.Text = (T 'El remaster está listo' 'The remaster is ready')
            $U.Tiempo.Text = T "Ha tardado $min min. El juego ocupa 1,7 GB. La carpeta de trabajo, $Work, ya no hace falta: puedes borrarla.`n`nEl juego creado es solo para ti: lleva código e imágenes de tu copia." "It took $min min. The game takes up 1.7 GB. The working folder, $Work, is no longer needed: you can delete it.`n`nThe finished game is only for you: it contains code and images from your copy."; Set-Fase 'listo'
        } else {
            $U.Paso.Text = (T 'No se ha podido crear el remaster' 'The remaster could not be built'); $U.Tiempo.Text = if ($E.Error) { $E.Error } else { T "Ha fallado un paso (código $c). Mira los detalles." "A step failed (code $c). Check the details." }
            if (-not $E.Error) { $U.Detalles.IsExpanded = $true }; Set-Fase 'error'
        }
        $V.Activate() | Out-Null; return
    }
    if ($E.Paso -lt 0) { return }
    $d = [double]$PASOS[$E.Paso][2]; $s = ((Get-Date) - $E.InicioPaso).TotalSeconds; $k = if ($E.Previsto -ge 100) { $E.Medido / $E.Previsto } else { 1.0 }
    $U.Barra.Value = 1000 * ($E.Hecho + $d * (1 - [Math]::Exp(-1.6 * $s / ($d * $k)))) / $TOTAL   # dentro de un paso avanza cada vez mas despacio, sin pasarse
    if ($E.Previsto -ge 100) {
        $q = [Math]::Ceiling((($TOTAL - $E.Hecho - $d) * $k + [Math]::Max($d * $k - $s, $d * $k * .1)) / 60)
        $U.Tiempo.Text = if ($q -le 1) { T 'Queda alrededor de 1 minuto.' 'About 1 minute left.' } else { T "Quedan unos $q minutos. Puedes seguir usando el PC mientras tanto." "About $q minutes left. You can keep using your PC in the meantime." }
    }
}
$Reloj = New-Object Windows.Threading.DispatcherTimer; $Reloj.Interval = [TimeSpan]::FromMilliseconds(400)
$Reloj.Add_Tick({ try { Update-Marcha } catch { $U.Registro.AppendText("$($_.Exception.Message)`n") } })
function Confirm-Parar {
    if ($E.Pregunta) { return $false }
    $E.Pregunta = $true
    try { [Windows.MessageBox]::Show($V, (T "¿Parar la creación del remaster?`n`nLas herramientas descargadas se conservan, pero las texturas empezarán de nuevo." "Stop building the remaster?`n`nThe downloaded tools are kept, but the textures will start over."), 'Spirit Tracks Remaster', 'YesNo', 'Question', 'No') -eq 'Yes' } finally { $E.Pregunta = $false }
}
function Start-Juego { Start-Process -FilePath (Get-Exe) -WorkingDirectory $E.Salida; $V.Close() }

$U.BotonRom.Add_Click({ $d = New-Object Microsoft.Win32.OpenFileDialog; $d.Title = T 'Elige tu copia de Spirit Tracks' 'Choose your copy of Spirit Tracks'; $d.Filter = T 'Juego de DS (*.nds)|*.nds|Todos los archivos|*.*' 'DS game (*.nds)|*.nds|All files|*.*'; if ($d.ShowDialog($V)) { Set-Rom $d.FileName } })
$U.BotonSalida.Add_Click({
    $d = New-Object Microsoft.Win32.OpenFolderDialog; $d.Title = T 'Elige dónde guardar el remaster' 'Choose where to save the remaster'
    if ($d.ShowDialog($V)) {   # en una carpeta con otras cosas dentro, el juego va en una suya
        $f = $d.FolderName; if ((Get-ChildItem -LiteralPath $f -Force | Select-Object -First 1) -and -not (Test-Path -LiteralPath "$f\st-remaster.exe")) { $f = Join-Path $f 'Spirit Tracks Remaster' }
        Set-Salida $f; Set-Fase 'elegir'
    }
})
$V.Add_PreviewDragOver({ param($o, $a) $a.Effects = if ($E.Fase -eq 'elegir' -and $a.Data.GetDataPresent('FileDrop')) { 'Copy' } else { 'None' }; $a.Handled = $true })
$V.Add_PreviewDrop({ param($o, $a) if ($E.Fase -eq 'elegir' -and $a.Data.GetDataPresent('FileDrop')) { Set-Rom $a.Data.GetData('FileDrop')[0] } })
$U.Principal.Add_Click({ switch ($E.Fase) { 'elegir' { Start-Crear } 'error' { Start-Crear } 'listo' { Start-Juego } } })
$U.Segundo.Add_Click({
    switch ($E.Fase) {
        'elegir' { Start-Juego } 'listo' { Start-Process explorer.exe "`"$($E.Salida)`"" } 'error' { Set-Fase 'elegir' }
        'marcha' { if ((Confirm-Parar) -and $E.Fase -eq 'marcha') { Stop-Crear; Set-Fase 'elegir' } }
    }
})
$V.Add_Closing({ param($o, $a) if ($E.Fase -eq 'marcha') { if (Confirm-Parar) { if ($E.Fase -eq 'marcha') { Stop-Crear } } else { $a.Cancel = $true } } })

Set-Salida $Salida; Set-Fase 'elegir'
if ($Rom) { Set-Rom $Rom }
$null = $V.ShowDialog()
