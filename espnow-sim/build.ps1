# Bien dich firmware: 1 gateway + 2 kiosk (KIOSK-02, KIOSK-03). Chay: powershell -File build.ps1
param([string[]]$KioskIds = @("KIOSK-02", "KIOSK-03"))
$ErrorActionPreference = "Stop"
$root = $PSScriptRoot
$cli  = Join-Path $root "..\tools\arduino-cli\arduino-cli.exe"
$cfg  = Join-Path $root "..\tools\arduino-cli.yaml"
$fqbn = "esp32:esp32:esp32"

& $cli --config-file $cfg compile --fqbn $fqbn --output-dir "$root\build\gateway" "$root\gateway"
if ($LASTEXITCODE) { throw "Loi bien dich gateway" }

foreach ($id in $KioskIds) {
  $n = $id.Substring($id.Length - 1)                  # KIOSK-02 -> build\kiosk2
  & $cli --config-file $cfg compile --fqbn $fqbn --output-dir "$root\build\kiosk$n" `
    --build-path "$root\build\.tmp-kiosk$n" `
    --build-property "compiler.cpp.extra_flags=-DKIOSK_ID_STR=`"\`"$id\`"`"" "$root\kiosk"
  if ($LASTEXITCODE) { throw "Loi bien dich $id" }
}
Write-Host "Xong: gateway + $($KioskIds -join ', ')"
