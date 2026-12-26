@echo off
rem Doble clic: abre la ventana que crea el remaster a partir de tu ROM (remaster\ventana.ps1).
rem Usa PowerShell 7. Si no esta instalado, descarga su version portatil: no instala nada.
setlocal
set "VENTANA=%~dp0remaster\ventana.ps1"
if not exist "%VENTANA%" goto incompleto
where pwsh.exe >nul 2>nul
if errorlevel 1 goto portatil
start "" pwsh.exe -NoProfile -ExecutionPolicy Bypass -STA -WindowStyle Hidden -File "%VENTANA%" %*
exit /b 0

:portatil
set "D=%SystemDrive%\STRemaster\pwsh"
if exist "%D%\pwsh.exe" goto abrir
set "Z=%SystemDrive%\STRemaster\pwsh.zip"
echo Getting ready: 110 MB, first time only...
echo Preparando el programa: 110 MB, solo la primera vez...
if not exist "%SystemDrive%\STRemaster" mkdir "%SystemDrive%\STRemaster"
"%SystemRoot%\System32\curl.exe" -L --fail --progress-bar -o "%Z%" https://github.com/PowerShell/PowerShell/releases/download/v7.7.1/PowerShell-7.7.1-win-x64.zip
if errorlevel 1 goto fallo
"%SystemRoot%\System32\certutil.exe" -hashfile "%Z%" SHA256 | "%SystemRoot%\System32\findstr.exe" /i /c:"8f4c3878c8da9a5a599c23294fd585ab3c4269a4ec140cf18b7904cdca132a48" >nul
if errorlevel 1 goto fallo
if exist "%D%.parte" rmdir /s /q "%D%.parte"
mkdir "%D%.parte"
"%SystemRoot%\System32\tar.exe" -xf "%Z%" -C "%D%.parte"
if errorlevel 1 goto fallo
move "%D%.parte" "%D%" >nul
if errorlevel 1 goto fallo
del "%Z%"
:abrir
start "" "%D%\pwsh.exe" -NoProfile -ExecutionPolicy Bypass -STA -WindowStyle Hidden -File "%VENTANA%" %*
exit /b 0

:fallo
echo.
echo The download failed. Check your internet connection and try again.
echo No se ha podido descargar. Comprueba la conexion a internet y vuelve a intentarlo.
if exist "%Z%" del "%Z%"
pause
exit /b 1

:incompleto
echo The remaster folder is missing. Unzip the whole project before opening this file.
echo Falta la carpeta remaster. Descomprime todo el proyecto antes de abrir este archivo.
pause
exit /b 1
