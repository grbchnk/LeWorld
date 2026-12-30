param(
    [string]$Game = "build\LeWorld.exe",
    [string]$Output = "results\stage",
    [switch]$Pile
)
$ErrorActionPreference = 'Stop'
Push-Location (Split-Path -Parent $PSScriptRoot)
try {
    New-Item -ItemType Directory -Force -Path $Output | Out-Null
    $Game = (Resolve-Path -LiteralPath $Game).Path
    function Invoke-LeWorldCheck([string]$Name, [string]$Options) {
        $report = Join-Path $Output "$Name.txt"
        $arguments = "--seed 742 --width 1280 --height 720 --report `"$report`" $Options"
        Write-Output "Running $Name"
        $p = Start-Process -FilePath $Game -ArgumentList $arguments -WindowStyle Hidden -Wait -PassThru
        if ($p.ExitCode -ne 0) {throw "$Name failed ($($p.ExitCode)). See $report"}
    }
    function Measure-LeWorldView([string]$Name, [int]$View, [string]$Options) {
        $image = Join-Path $Output "$Name.png"
        Invoke-LeWorldCheck $Name "--view $View --fixed --bench 90 --no-hud --shot `"$image`" $Options"
    }
    foreach ($view in 2,3,4,8) {Measure-LeWorldView "new$view" $view ""}
    foreach ($range in 960,3072) {Measure-LeWorldView "range$range" 4 "--view-distance $range"}
    Measure-LeWorldView "max" 4 "--view-distance 3072 --quality 3 --terrain-range 250 --brick-range 384 --stud-range 352"
    Measure-LeWorldView "plain" 3 "--view-distance 1800 --msaa 1 --far-scale 50"
    Invoke-LeWorldCheck "carry" "--edit-view 12 --fixed --bench 90 --shot `"$Output\carry.png`""
    Invoke-LeWorldCheck "menu" "--menu --shot `"$Output\menu.png`""
    Invoke-LeWorldCheck "physics" "--physics-check"
    foreach ($test in "smoke","test","quick","caves","stream-check","flight-check") {
        Invoke-LeWorldCheck ($test -replace '-check$','') "--$test --view-distance 3072"
    }
    if ($Pile) {Invoke-LeWorldCheck "pile" "--pile-check"}
    Write-Output "Passed. See $Output"
} finally {
    Pop-Location
}
