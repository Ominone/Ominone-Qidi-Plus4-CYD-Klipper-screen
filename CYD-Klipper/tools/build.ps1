# Builds the CrowPanel Advance 7" firmware with arduino-cli and ESP32 core 3.x, and optionally uploads it.
#
#   tools\build.ps1                         build only
#   tools\build.ps1 -Upload -Port COM48     build and upload (saved Wi-Fi and printer settings are kept)
#   tools\build.ps1 -Define PANEL_PCLK_HZ=14000000    try another setting
#   tools\build.ps1 -StockCore            use the normal esp32 core (80 MHz memory; glitches while the camera is on)
#
# Uses ESP32 core 3.0.2 with Elecrow's libraries, which run the PSRAM at 120 MHz (own arduino-cli setup in $Core).
#
# The sources are copied to $Work first, because arduino-cli needs a sketch folder and OneDrive slows builds down.
param([switch]$Upload, [switch]$StockCore, [string]$Port, [string[]]$Define = @(), [string]$Work = "$env:USERPROFILE\arduino-klipper",
    [string]$Core = "$env:USERPROFILE\arduino-crowpanel\arduino-cli.yaml")

$ErrorActionPreference = 'Stop'
$project = Split-Path $PSScriptRoot
$sketch = "$Work\CydKlipper"
$fqbn = 'esp32:esp32:esp32s3:FlashSize=16M,PSRAM=opi,FlashMode=qio,PartitionScheme=custom'
$buildPath = if ($StockCore) { "$Work\build" } else { "$Work\build120" }
$cli = @('--libraries', "$Work\libraries")
if (-not $StockCore) {
    if (-not (Test-Path $Core)) { throw "120 MHz toolchain not found: $Core" }
    $cli = @('--config-file', $Core, '--libraries', "$Work\libraries", '--libraries', "$env:USERPROFILE\OneDrive\Documents\Arduino\libraries")
}
if ($Upload -and -not $Port) { throw 'Give the port too, for example -Port COM48 (arduino-cli board list shows it)' }

# Libraries that are not in the Arduino library manager
foreach ($lib in @(@('lvgl', 'https://github.com/suchmememanyskill/lvgl'), @('UrlEncode', 'https://github.com/plageoj/urlencode'))) {
    if (-not (Test-Path "$Work\libraries\$($lib[0])")) { git clone -q --depth 1 $lib[1] "$Work\libraries\$($lib[0])" }
}

New-Item -ItemType Directory -Force $sketch, "$Work\jpeg" | Out-Null
robocopy "$project\src" "$sketch\src" /MIR /NJH /NJS /NDL /NFL /NP | Out-Null
if ($LASTEXITCODE -ge 8) { throw 'Copying the sources failed' }
robocopy "$project\lib\esp_new_jpeg" "$Work\jpeg" /MIR /NJH /NJS /NDL /NFL /NP | Out-Null
if ($LASTEXITCODE -ge 8) { throw 'Copying the JPEG library failed' }

function Write-IfChanged($path, $text) {
    if (-not (Test-Path $path) -or [IO.File]::ReadAllText($path) -cne $text) { [IO.File]::WriteAllText($path, $text) }
}

# Same layout as PlatformIO's default_16MB.csv, so the saved settings stay where they are
Write-IfChanged "$sketch\partitions.csv" @'
nvs,      data, nvs,     0x9000,  0x5000,
otadata,  data, ota,     0xe000,  0x2000,
app0,     app,  ota_0,   0x10000, 0x640000,
app1,     app,  ota_1,   0x650000,0x640000,
spiffs,   data, spiffs,  0xc90000,0x360000,
coredump, data, coredump,0xFF0000,0x10000,
'@
Write-IfChanged "$sketch\CydKlipper.ino" "// setup() and loop() are in src/main.cpp`n"

# Board settings come from the same file PlatformIO uses. The ARDUINO_ ones are set by arduino-cli itself.
$board = Get-Content "$project\boards\esp32-CROWPANEL-ADV-70.json" -Raw | ConvertFrom-Json
$flags = @($board.build.extra_flags | Where-Object { $_ -like '-DCYD_*' })
$flags += $Define | ForEach-Object { "-D$_" }
$workSlash = $Work -replace '\\', '/'
$flags += "-DLV_CONF_PATH=$workSlash/CydKlipper/src/conf/lv_conf.h"
$flags += "-I$workSlash/jpeg/include"
$flags += "-I$workSlash/CydKlipper/src"

$version = 'Unknown'
$parts = "$(git -C $project describe --tags)" -split '-'
if ($parts.Count -ge 3) { $version = "$($parts[0]) ($($parts[2].Substring(1)))"; $flags += '-DREPO_DEVELOPMENT=1' }
elseif ($parts[0]) { $version = $parts[0] }
$flags += "`"-DREPO_VERSION=\`"$version\`"`""
Write-IfChanged "$sketch\build_opt.h" (($flags -join "`n") + "`n")

$ErrorActionPreference = 'Continue' # compiler messages are not script errors
arduino-cli compile @cli --fqbn $fqbn --build-path $buildPath `
    --build-property "compiler.libraries.ldflags=$workSlash/jpeg/lib/esp32s3/libesp_new_jpeg.a" `
    --build-property 'upload.maximum_size=6553600' $sketch
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

if ($Upload) {
    $config = if ($StockCore) { @() } else { @('--config-file', $Core) }
    arduino-cli upload @config --fqbn $fqbn -p $Port --input-dir $buildPath $sketch
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

