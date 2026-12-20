# Bien dich: gateway phat Wi-Fi + kiosk. Chay: powershell -File build.ps1 [-KioskId KIOSK-03]
param([string]$KioskId = "KIOSK-02")
$ErrorActionPreference = "Stop"
$root = $PSScriptRoot
$cli  = Join-Path $root "..\tools\arduino-cli\arduino-cli.exe"
$cfg  = Join-Path $root "..\tools\arduino-cli.yaml"
$fqbn = "esp32:esp32:esp32"
& $cli --config-file $cfg compile --fqbn $fqbn --output-dir "$root\build\gateway" --build-path "$root\.tmp\gw" "$root\gateway"
if ($LASTEXITCODE) { throw "Loi bien dich gateway" }
& $cli --config-file $cfg compile --fqbn $fqbn --output-dir "$root\build\kiosk" --build-path "$root\.tmp\kiosk" `
  --build-property "compiler.cpp.extra_flags=-DKIOSK_ID_STR=`"\`"$KioskId\`"`"" "$root\kiosk"
if ($LASTEXITCODE) { throw "Loi bien dich kiosk" }
Write-Host "Xong: gateway + $KioskId"
