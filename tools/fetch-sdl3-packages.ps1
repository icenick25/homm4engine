# Downloads the official SDL3, SDL3_mixer and SDL3_image Visual C++ development packages
# (pinned versions, checked against their SHA-256) and lays them out as the MSBuild project
# expects in upstream\engine4heroes-master\VisualStudio\packages\sdl3 (see VisualStudio\SDL3.props):
#   include\SDL3, include\SDL3_mixer, include\SDL3_image, include\zlib.h + zconf.h
#   lib\x64\*.lib, *.dll, *.pdb (with the optional codec DLLs)
# zlib is not part of SDL3; it is taken from the SDL2-era bundle in packages\sdl2
# (upstream\engine4heroes-master\script\windows\install_packages.bat) when that is present.

$ErrorActionPreference = 'Stop'

$packages = @(
    @{ Url = 'https://github.com/libsdl-org/SDL/releases/download/release-3.4.16/SDL3-devel-3.4.16-VC.zip'
       Sha256 = '1A784CB2A5C64D56FE7A62090FE9D242D9865F235E4EA9678F1A6BA4E693E7DE'; Folder = 'SDL3-3.4.16' },
    @{ Url = 'https://github.com/libsdl-org/SDL_mixer/releases/download/release-3.2.4/SDL3_mixer-devel-3.2.4-VC.zip'
       Sha256 = 'F4263ED5082FB7018059D64952017534E26821E9E878CE6B8C924B77CB17C4FB'; Folder = 'SDL3_mixer-3.2.4' },
    @{ Url = 'https://github.com/libsdl-org/SDL_image/releases/download/release-3.4.6/SDL3_image-devel-3.4.6-VC.zip'
       Sha256 = '03C6B313623EDADF707A7C187E2036A5BE5F12E693025C0697833379970BB4C0'; Folder = 'SDL3_image-3.4.6' }
)

$packagesDir = Join-Path $PSScriptRoot '..\upstream\engine4heroes-master\VisualStudio\packages'
$destination = Join-Path $packagesDir 'sdl3'
$work = Join-Path ([System.IO.Path]::GetTempPath()) 'homm4engine-sdl3-packages'

New-Item -ItemType Directory -Force $work, (Join-Path $destination 'include'), (Join-Path $destination 'lib\x64') | Out-Null
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12

foreach ($package in $packages) {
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
    Copy-Item -Force (Join-Path $root 'lib\x64\*.*') (Join-Path $destination 'lib\x64')
    $optional = Join-Path $root 'lib\x64\optional'
    if (Test-Path $optional) {
        Copy-Item -Force (Join-Path $optional '*.dll') (Join-Path $destination 'lib\x64')
    }
}

# The test library is not used.
Remove-Item -Force -ErrorAction SilentlyContinue (Join-Path $destination 'lib\x64\SDL3_test.lib')

$sdl2 = Join-Path $packagesDir 'sdl2'
if (Test-Path (Join-Path $sdl2 'include\zlib.h')) {
    Copy-Item -Force (Join-Path $sdl2 'include\z*.h') (Join-Path $destination 'include')
    Copy-Item -Force (Join-Path $sdl2 'lib\x64\zlib*') (Join-Path $destination 'lib\x64')
}
else {
    Write-Warning "zlib was not found in $sdl2; run upstream\engine4heroes-master\script\windows\install_packages.bat first, then this script again."
}

Remove-Item -Recurse -Force $work
Write-Host "SDL3 packages are in $destination"
