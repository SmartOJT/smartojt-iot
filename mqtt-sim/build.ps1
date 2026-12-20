# Bien dich ban MQTT: gateway + KIOSK-02 -> simA, KIOSK-03 -> simB. Chay: powershell -File build.ps1
$ErrorActionPreference = "Stop"
$root = $PSScriptRoot
$cli  = Join-Path $root "..\tools\arduino-cli\arduino-cli.exe"
$cfg  = Join-Path $root "..\tools\arduino-cli.yaml"
$fqbn = "esp32:esp32:esp32"
function Build($sketch, $out, $tmp, $flags) {
  $a = @("--config-file", $cfg, "compile", "--fqbn", $fqbn, "--output-dir", $out, "--build-path", $tmp)
  if ($flags) { $a += @("--build-property", "compiler.cpp.extra_flags=$flags") }
  & $cli @a $sketch
  if ($LASTEXITCODE) { throw "Loi bien dich $sketch" }
}
Build "$root\gateway" "$root\simA\build\gateway" "$root\.tmp\gw" $null
Build "$root\kiosk" "$root\simA\build\kiosk2" "$root\.tmp\k2" '-DKIOSK_ID_STR="\"KIOSK-02\""'
Build "$root\kiosk" "$root\simB\build\kiosk3" "$root\.tmp\k3" '-DKIOSK_ID_STR="\"KIOSK-03\""'
Write-Host "Xong: simA (gateway + KIOSK-02), simB (KIOSK-03)"
