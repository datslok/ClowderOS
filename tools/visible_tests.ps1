# Runs the whole suite (make test) in a window of its own, so the run shows on the screen while someone else starts
# it (an AI's shell has no visible console): builds tests.exe, runs the suite in a new window that draws the progress
# bar and closes when it ends, then prints what it wrote and exits with its code. On a failure the window shows what
# failed and stays open until closed or a minute passes (never forever: a run started by an AI would hang).
#   powershell -File tools/visible_tests.ps1 [-Arguments "--times name ..."]
# -InWindow and -Log are this script's own, for the part that runs inside the window.
param(
    [string]$Arguments = "",
    [switch]$InWindow,
    [string]$Log = ""
)

$env:PATH = "C:\msys64\ucrt64\bin;C:\msys64\usr\bin;" + $env:PATH
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

# How long the window stays open on a failure. No key closes it: the window takes the keyboard when it opens, so
# someone typing elsewhere would close it by accident. Its close button ends it early.
$failureSeconds = 60

if ($InWindow) {
    $host.UI.RawUI.WindowTitle = "ClowderOS tests"
    # make test runs tests.exe, then the format check and the tools' tests: one list, in the makefile.
    & make test "TEST_ARGUMENTS=$Arguments" *> $Log
    $code = $LASTEXITCODE
    # Written before waiting: a window closed with its button reports its own exit code, not the tests'.
    Set-Content -Path "$Log.code" -Value $code
    if ($code -ne 0) {
        Get-Content $Log | Write-Host
        Write-Host ""
        Write-Host "Tests failed. Close this window, or it closes by itself in $failureSeconds s."
        Start-Sleep -Seconds $failureSeconds
    }
    exit $code
}

make tests
if ($LASTEXITCODE -ne 0) {
    exit $LASTEXITCODE
}

# Start-Process joins its arguments with spaces, so each value is quoted.
$log = Join-Path $env:TEMP "clowderos_tests.log"
$windowArguments = @("-NoProfile", "-File", ('"{0}"' -f $PSCommandPath), "-InWindow",
    "-Log", ('"{0}"' -f $log), "-Arguments", ('"{0}"' -f $Arguments))
Remove-Item "$log.code" -ErrorAction SilentlyContinue
Start-Process powershell -ArgumentList $windowArguments -Wait
Get-Content $log
# No code file: the window was closed before the tests finished.
if (-not (Test-Path "$log.code")) {
    Write-Host "The test window was closed before the tests finished."
    exit 1
}
exit [int](Get-Content "$log.code")
