# T 'texto' 'text': en espanol si Windows esta en espanol, y si no en ingles. $env:ST_IDIOMA ('es' o 'en') lo cambia.
if ($env:ST_IDIOMA -notin 'es', 'en') { $env:ST_IDIOMA = if ((Get-UICulture).TwoLetterISOLanguageName -eq 'es') { 'es' } else { 'en' } }
function T([string]$Es, [string]$En) { if ($env:ST_IDIOMA -eq 'en') { $En } else { $Es } }
