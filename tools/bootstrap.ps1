# Walker bootstrap: gets everything needed to build the port, builds the launcher and starts it.
# Run it through Walker.bat. Nothing is installed into Windows: all tools go into the toolchain\ folder
# next to this repository, and deleting that folder removes them.
#
# Downloads (once, about 300 MB; each file is checked against a fixed SHA-256 before it is used):
#   WinLibs gcc 16.2.0   github.com/brechtsanders/winlibs_mingw   - the C compiler
#   SDL2 2.32.10 MinGW   github.com/libsdl-org/SDL                - the window / sound / input library
#   Python 3.12.10       python.org (embeddable package)          - runs the recompiler and the disk reader
param([switch]$Yes, [switch]$NoStart)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$tc = Join-Path $root 'toolchain'
$dl = Join-Path $tc 'downloads'
$game = Join-Path $root 'game'
$launcher = Join-Path $game 'Walker Launcher.exe'
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
Add-Type -AssemblyName System.IO.Compression.FileSystem
Add-Type -AssemblyName System.Windows.Forms

$items = @(
    @{ Name = 'WinLibs gcc 16.2.0 (C compiler)'; File = 'winlibs.zip'; Mb = 276; Check = 'mingw64\bin\gcc.exe'; Dest = $tc
       Url = 'https://github.com/brechtsanders/winlibs_mingw/releases/download/16.2.0posix-23.1.3-14.0.0-ucrt-r3/winlibs-x86_64-posix-seh-gcc-16.2.0-mingw-w64ucrt-14.0.0-r3.zip'
       Sha = '3c69305081e4a647144339a936244fcf7d3d9e558319e1ad7be2cd2886d4b6a1' },
    @{ Name = 'SDL2 2.32.10 (MinGW development files)'; File = 'sdl2.zip'; Mb = 14; Check = 'SDL2-2.32.10\x86_64-w64-mingw32\lib\libSDL2.a'; Dest = $tc
       Url = 'https://github.com/libsdl-org/SDL/releases/download/release-2.32.10/SDL2-devel-2.32.10-mingw.zip'
       Sha = 'f15cff5fca62ec9381a016ef1d42a95c638cd72d2f226ba5781c76fe43dbd1ac' },
    @{ Name = 'Python 3.12.10 (embeddable)'; File = 'python.zip'; Mb = 11; Check = 'python\python.exe'; Dest = (Join-Path $tc 'python')
       Url = 'https://www.python.org/ftp/python/3.12.10/python-3.12.10-embed-amd64.zip'
       Sha = '4acbed6dd1c744b0376e3b1cf57ce906f9dc9e95e68824584c8099a63025a3c3' }
)

function Fail($msg) {
    [Windows.Forms.MessageBox]::Show($msg, 'Walker', 'OK', 'Error') | Out-Null
    Write-Host "error: $msg" -ForegroundColor Red
    exit 1
}

# A finished game needs none of the build tools: just open the launcher (delete game\walker.exe to rebuild).
if ((Test-Path $launcher) -and (Test-Path (Join-Path $game 'walker.exe')) -and (Test-Path (Join-Path $game 'data\gmanager.ppp')) -and
    ((Get-Item $launcher).LastWriteTime -ge (Get-Item (Join-Path $root 'src\launcher.c')).LastWriteTime)) {
    if (-not $NoStart) { Start-Process -FilePath $launcher -WorkingDirectory $game }
    exit 0
}

$todo = $items | Where-Object { -not (Test-Path (Join-Path $tc $_.Check)) }
if ($todo) {
    $mb = 0; foreach ($t in $todo) { $mb += $t.Mb }
    $list = ($todo | ForEach-Object { "  - $($_.Name), $($_.Mb) MB" }) -join "`n"
    if (-not $Yes) {
        $a = [Windows.Forms.MessageBox]::Show("To build Walker from your own disks, these tools have to be downloaded (about $mb MB, once):`n`n$list`n`nThey go into:`n$tc`n(nothing is installed into Windows; deleting that folder removes them).`n`nDownload now?", 'Walker', 'YesNo', 'Question')
        if ($a -ne 'Yes') { exit 2 }
    }
    New-Item -ItemType Directory -Force $dl | Out-Null
    foreach ($it in $todo) {
        $zip = Join-Path $dl $it.File
        $ok = (Test-Path $zip) -and ((Get-FileHash $zip -Algorithm SHA256).Hash -eq $it.Sha)
        if (-not $ok) {
            Write-Host "downloading $($it.Name) ..."
            try { (New-Object Net.WebClient).DownloadFile($it.Url, $zip) } catch { Fail "Download failed: $($it.Url)`n$_" }
            if ((Get-FileHash $zip -Algorithm SHA256).Hash -ne $it.Sha) {
                Remove-Item $zip -Force
                Fail "The downloaded file does not match its expected checksum, so it was thrown away: $($it.File)"
            }
        }
        Write-Host "unpacking $($it.Name) ..."
        New-Item -ItemType Directory -Force $it.Dest | Out-Null
        try { [IO.Compression.ZipFile]::ExtractToDirectory($zip, $it.Dest) } catch { Fail "Unpacking failed: $($it.File)`n$_" }
        if (-not (Test-Path (Join-Path $tc $it.Check))) { Fail "Unexpected package layout: $($it.File)" }
    }
    Remove-Item $dl -Recurse -Force
}

$py = Join-Path $tc 'python\python.exe'
if (-not (Test-Path $launcher) -or ((Get-Item $launcher).LastWriteTime -lt (Get-Item (Join-Path $root 'src\launcher.c')).LastWriteTime)) {
    Write-Host 'building the launcher ...'
    & $py (Join-Path $root 'tools\build.py') --launcher-only --out $game --toolchain $tc
    if ($LASTEXITCODE -ne 0) { Fail 'The launcher could not be built (see the console).' }
}
if (-not $NoStart) { Start-Process -FilePath $launcher -WorkingDirectory $game }
