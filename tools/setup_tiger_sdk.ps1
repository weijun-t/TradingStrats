# One-time setup for the Tiger read-only client (Windows, x64). Creates third_party/ (git-ignored).
#   powershell -ExecutionPolicy Bypass -File tools\setup_tiger_sdk.ps1
# Needs: git, and vcpkg on PATH (for the Boost headers the SDK's headers include).
# Uses the SDK's own prebuilt Windows libraries (output/Windows/x64/*-MD.zip), so no SDK compile is needed.
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$tp   = Join-Path $root "third_party"
$tmp  = Join-Path $env:TEMP "tiger_sdk_clone"

if (Test-Path $tmp) { Remove-Item -Recurse -Force $tmp }
git clone --depth 1 https://github.com/tigerfintech/openapi-cpp-sdk.git $tmp
if ($LASTEXITCODE -ne 0) { throw "git clone failed" }

$dst = Join-Path $tp "tiger"
New-Item -ItemType Directory -Force "$dst\lib\Debug", "$dst\lib\Release" | Out-Null
Copy-Item -Recurse -Force "$tmp\include" "$dst\include"
Expand-Archive -Force "$tmp\output\Windows\x64\Debug-MD.zip"   "$dst\lib\Debug"
Expand-Archive -Force "$tmp\output\Windows\x64\Release-MD.zip" "$dst\lib\Release"

# Boost headers only (the SDK's headers use boost::optional), installed into a private folder.
vcpkg install boost-optional boost-container --triplet x64-windows --x-install-root="$tp\vcpkg_installed"
if ($LASTEXITCODE -ne 0) { throw "vcpkg install failed" }
Write-Host "Done. Re-run cmake; tiger_check will now be built."
