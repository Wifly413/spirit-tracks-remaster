# La ventana que crea el remaster: elegir la ROM, ver como va y jugar. El trabajo lo hace crear.ps1, en otro proceso.
# Se abre con CREAR-REMASTER.bat.
param([string]$Rom, [string]$Salida, [string]$Work = "$env:SystemDrive\STRemaster")
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName PresentationFramework, PresentationCore, WindowsBase
Add-Type -Namespace ST -Name Sistema -MemberDefinition '[DllImport("kernel32.dll")] public static extern uint SetThreadExecutionState(uint f);'
$Repo = Split-Path -Parent $PSScriptRoot
if (-not $Salida) { $Salida = "$Repo\dist\remaster" }
$ROMS = @{ 'dcb221a89acb894503a461c2c7d4cfdad9a06b68' = 'Europa, Rev 1' }

# lo que tardo cada parte en el PC de pruebas, en segundos: solo sirve para repartir la barra
$PASOS = @(
    @('1/5', 'Preparando las herramientas', 60), @('2/5', 'Compilando el juego', 80), @('1/9', 'Leyendo tu juego', 2), @('2/9', 'Sacando las texturas originales', 12),
    @('3/9', 'Ampliando las texturas', 117), @('4/9', 'Pueblos, campo y vías', 60), @('5/9', 'Personajes y tren', 81), @('6/9', 'Mazmorras, casas y enemigos', 295),
    @('7/9', 'Rupias, corazones y efectos', 49), @('8/9', 'Suavizando los modelos', 74), @('9/9', 'Menús, mapas e iconos', 20), @('4/5', 'Juntándolo todo', 15), @('5/5', 'Últimas comprobaciones', 2))
$TOTAL = ($PASOS | ForEach-Object { $_[2] } | Measure-Object -Sum).Sum

[xml]$X = @'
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
$V = [Windows.Markup.XamlReader]::Load((New-Object System.Xml.XmlNodeReader $X)); $U = @{}
foreach ($n in $X.SelectNodes('//*[@*[local-name()="Name"]]')) { $k = $n.GetAttribute('Name', 'http://schemas.microsoft.com/winfx/2006/xaml'); if ($k) { $U[$k] = $V.FindName($k) } }
if ($V.PSObject.Properties['ThemeMode']) {   # el aspecto de Windows 11, claro u oscuro; en un PowerShell mas viejo se queda el clasico
    $V.ThemeMode = [Windows.ThemeMode]::System
    $U.Principal.SetResourceReference([Windows.FrameworkElement]::StyleProperty, 'AccentButtonStyle')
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
            $U.Principal.Content = if ($hecho) { 'Volver a crear' } else { 'Crear remaster' }; $U.Principal.IsEnabled = [bool]$E.Rom
            $U.Segundo.Content = 'Jugar'; if (-not $hecho) { $U.Segundo.Visibility = 'Collapsed' }
            $U.Nota.Text = if ($hecho) { 'El remaster ya está creado en esa carpeta.' } else { "La primera vez descarga unos 260 MB. Hacen falta 7 GB libres en $([IO.Path]::GetPathRoot($Work).TrimEnd('\')) mientras se crea; el juego terminado ocupa 1,7 GB. También una tarjeta gráfica con Vulkan. En el PC de pruebas tardó unos 25 minutos." }
        }
        'marcha' { $U.Segundo.Content = 'Cancelar' }
        'listo' { $U.Principal.Content = 'Jugar'; $U.Segundo.Content = 'Abrir carpeta' }
        'error' { $U.Principal.Content = 'Reintentar'; $U.Segundo.Content = 'Volver' }
    }
}
function Set-Rom([string]$F) {
    $E.Rom = $null; $U.CajaRom.Text = $F
    try {
        $V.Cursor = [Windows.Input.Cursors]::Wait
        $h = (Get-FileHash -Algorithm SHA1 -LiteralPath $F).Hash.ToLower()
        if ($ROMS.ContainsKey($h)) { $E.Rom = $F; $U.EstadoRom.Text = "✓ Es la versión correcta: $($ROMS[$h])." }
        else { $U.EstadoRom.Text = "Este archivo no sirve. Hace falta Spirit Tracks sin modificar, versión $($ROMS.Values -join ' o ')." }
    } catch { $U.EstadoRom.Text = "No se puede leer el archivo: $($_.Exception.Message)" } finally { $V.Cursor = $null }
    Set-Fase 'elegir'
}
function Set-Salida([string]$F) { $E.Salida = [IO.Path]::GetFullPath($F).TrimEnd('\'); $U.CajaSalida.Text = $E.Salida }
function Start-Crear {
    Remove-Item -LiteralPath $Log, "$Log.err" -ErrorAction SilentlyContinue
    $E.Leido = 0; $E.Resto = ''; $E.Paso = -1; $E.Hecho = 0.0; $E.Error = $null; $E.Inicio = $E.InicioPaso = Get-Date; $E.Medido = 0.0; $E.Previsto = 0.0
    $U.Registro.Clear(); $U.Barra.Value = 0; $U.Paso.Text = 'Empezando'; $U.Tiempo.Text = 'Puedes seguir usando el PC mientras tanto.'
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
        if ($l -match 'con poca memoria') { ($PASOS | Where-Object { $_[0] -eq '9/9' })[2] = 400; $script:TOTAL = ($PASOS | ForEach-Object { $_[2] } | Measure-Object -Sum).Sum }   # crear.py los hace de uno en uno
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
            $U.Barra.Value = 1000; $U.Paso.Text = 'El remaster está listo'
            $U.Tiempo.Text = "Ha tardado $min min. El juego ocupa 1,7 GB. La carpeta de trabajo, $Work, ya no hace falta: puedes borrarla.`n`nEl juego creado es solo para ti: lleva código e imágenes de tu copia."; Set-Fase 'listo'
        } else {
            $U.Paso.Text = 'No se ha podido crear el remaster'; $U.Tiempo.Text = if ($E.Error) { $E.Error } else { "Ha fallado un paso (código $c). Mira los detalles." }
            if (-not $E.Error) { $U.Detalles.IsExpanded = $true }; Set-Fase 'error'
        }
        $V.Activate() | Out-Null; return
    }
    if ($E.Paso -lt 0) { return }
    $d = [double]$PASOS[$E.Paso][2]; $s = ((Get-Date) - $E.InicioPaso).TotalSeconds; $k = if ($E.Previsto -ge 100) { $E.Medido / $E.Previsto } else { 1.0 }
    $U.Barra.Value = 1000 * ($E.Hecho + $d * (1 - [Math]::Exp(-1.6 * $s / ($d * $k)))) / $TOTAL   # dentro de un paso avanza cada vez mas despacio, sin pasarse
    if ($E.Previsto -ge 100) {
        $q = [Math]::Ceiling((($TOTAL - $E.Hecho - $d) * $k + [Math]::Max($d * $k - $s, $d * $k * .1)) / 60)
        $U.Tiempo.Text = if ($q -le 1) { 'Queda alrededor de 1 minuto.' } else { "Quedan unos $q minutos. Puedes seguir usando el PC mientras tanto." }
    }
}
$Reloj = New-Object Windows.Threading.DispatcherTimer; $Reloj.Interval = [TimeSpan]::FromMilliseconds(400)
$Reloj.Add_Tick({ try { Update-Marcha } catch { $U.Registro.AppendText("$($_.Exception.Message)`n") } })
function Confirm-Parar {
    if ($E.Pregunta) { return $false }
    $E.Pregunta = $true
    try { [Windows.MessageBox]::Show($V, "¿Parar la creación del remaster?`n`nLas herramientas descargadas se conservan, pero las texturas empezarán de nuevo.", 'Spirit Tracks Remaster', 'YesNo', 'Question', 'No') -eq 'Yes' } finally { $E.Pregunta = $false }
}
function Start-Juego { Start-Process -FilePath (Get-Exe) -WorkingDirectory $E.Salida; $V.Close() }

$U.BotonRom.Add_Click({ $d = New-Object Microsoft.Win32.OpenFileDialog; $d.Title = 'Elige tu copia de Spirit Tracks'; $d.Filter = 'Juego de DS (*.nds)|*.nds|Todos los archivos|*.*'; if ($d.ShowDialog($V)) { Set-Rom $d.FileName } })
$U.BotonSalida.Add_Click({
    $d = New-Object Microsoft.Win32.OpenFolderDialog; $d.Title = 'Elige dónde guardar el remaster'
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
