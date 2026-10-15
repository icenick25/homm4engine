# Downloads the FFmpeg shared development package (LGPL build, checked against its SHA-256) and lays it out
# as the MSBuild project expects in upstream\engine4heroes-master\VisualStudio\packages\ffmpeg (see
# VisualStudio\FFmpeg.props):
#   include\libavcodec, libavformat, libavutil, libswscale, libswresample
#   lib\x64\*.lib and the runtime *.dll
# The engine uses it only to decode the original game's Bink cut scenes (movies.h4r).
# BtbN's "latest" release is replaced as new builds come out; if the hash below no longer matches, take the
# archive from the dated release instead and update the pin.

$ErrorActionPreference = 'Stop'

$package = @{ Url = 'https://github.com/BtbN/FFmpeg-Builds/releases/download/latest/ffmpeg-n8.1-latest-win64-lgpl-shared-8.1.zip'
              Sha256 = '1689DA96399F372CFEE985B3F2B9D74685892078059BC37764388F49E3118BDB'
              Folder = 'ffmpeg-n8.1-latest-win64-lgpl-shared-8.1' }

$packagesDir = Join-Path $PSScriptRoot '..\upstream\engine4heroes-master\VisualStudio\packages'
$destination = Join-Path $packagesDir 'ffmpeg'
$work = Join-Path ([System.IO.Path]::GetTempPath()) 'homm4engine-ffmpeg-package'

New-Item -ItemType Directory -Force $work, (Join-Path $destination 'include'), (Join-Path $destination 'lib\x64') | Out-Null
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12

$zip = Join-Path $work ([System.IO.Path]::GetFileName($package.Url))
Write-Host "Downloading $($package.Url)"
Invoke-WebRequest -Uri $package.Url -OutFile $zip -UseBasicParsing

$hash = (Get-FileHash -Algorithm SHA256 $zip).Hash
if ($hash -ne $package.Sha256) {
    throw "Invalid hash for $zip`: expected $($package.Sha256), got $hash"
}

Expand-Archive -LiteralPath $zip -DestinationPath $work -Force
$root = Join-Path $work $package.Folder
Copy-Item -Recurse -Force (Join-Path $root 'include\*') (Join-Path $destination 'include')
Copy-Item -Force (Join-Path $root 'lib\*.lib') (Join-Path $destination 'lib\x64')
foreach ($name in 'avcodec', 'avformat', 'avutil', 'swscale', 'swresample') {
    Copy-Item -Force (Join-Path $root "bin\$name-*.dll") (Join-Path $destination 'lib\x64')
}
Copy-Item -Force (Join-Path $root 'LICENSE.txt') (Join-Path $destination 'LICENSE.txt')

Remove-Item -Recurse -Force $work
Write-Host "FFmpeg packages are in $destination"
