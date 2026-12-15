# Build g3hook.so and g3pad for the Goggles 3 (arm64, Android 9 / API 28) with the Android NDK.
# Neither links any DJI library: g3hook finds the real functions at run time with dlsym(RTLD_NEXT).
$ErrorActionPreference = 'Stop'
$ndkRoot = if ($env:ANDROID_NDK_HOME) { $env:ANDROID_NDK_HOME } else {
    (Get-ChildItem "$env:LOCALAPPDATA\Android\Sdk\ndk" -Directory | Sort-Object Name -Descending | Select-Object -First 1).FullName }
$cc = Join-Path $ndkRoot 'toolchains\llvm\prebuilt\windows-x86_64\bin\aarch64-linux-android28-clang.cmd'
if (-not (Test-Path $cc)) { throw "NDK clang not found: $cc (set ANDROID_NDK_HOME)" }
$here = $PSScriptRoot
New-Item -ItemType Directory -Force "$here\out" | Out-Null
& $cc -O2 -Wall -Wextra -std=c11 -D_GNU_SOURCE -shared -fPIC -o "$here\out\g3hook.so" "$here\g3hook.c" -ldl -pthread
if ($LASTEXITCODE) { throw "g3hook build failed" }
& $cc -O2 -Wall -Wextra -std=c11 -D_GNU_SOURCE -o "$here\out\g3pad" "$here\g3pad.c" -pthread
if ($LASTEXITCODE) { throw "g3pad build failed" }
$t = [IO.File]::ReadAllText("$here\g3pad.sh").Replace("`r`n", "`n")
[IO.File]::WriteAllText("$here\out\g3pad.sh", $t)
Get-Item "$here\out\*" | Select-Object Name, Length
