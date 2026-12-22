Frozen Lakes 1.1.0 desktop and VR patch
Building the SKSE plugin

Use Visual Studio 2022 with the x64 C++ tools and CMake 3.25 or later. Install CommonLibSSE-NG's vcpkg dependencies for x64-windows-static-md. The vcpkg prefix must contain the DirectXTK and spdlog CMake packages. Both plugins use the dynamic MSVC runtime (/MD).

Run the following PowerShell commands from runtime/.

Desktop

Use alandtse/CommonLibSSE-NG v6.7.1 built with ENABLE_SKYRIM_SE and ENABLE_SKYRIM_AE enabled and ENABLE_SKYRIM_VR disabled.

  $sdkPrefix = Read-Host 'CommonLibSSE-NG installation prefix'
  $vcpkgPrefix = Read-Host 'vcpkg x64-windows-static-md installation prefix'
  .\Build.ps1 -CommonLibPrefix $sdkPrefix -DependencyPrefix $vcpkgPrefix

The desktop plugin is written to Data/SKSE/Plugins/FrozenLakes.dll.

Desktop shaders

The source includes six compiled pixel shaders and five DDS files in Data/SKSE/Plugins/FrozenWater. CMake builds the DLL. To check the supplied shaders against the HLSL, pass --fxc with the full path to the x64 Windows SDK 10.0.26100.0 fxc.exe when packaging. That check compiles into a temporary directory and compares every byte.

To rebuild after editing the HLSL, run this PowerShell block from runtime/. It writes to build/shaders so you can compare the results before replacing the six .cso files under Data/SKSE/Plugins/FrozenWater.

  $fxc = Read-Host 'Full path to x64 fxc.exe'
  $shaderOut = Join-Path $PWD 'build/shaders'
  New-Item -ItemType Directory -Force -Path $shaderOut | Out-Null
  function Build-LakeShader($name, $inputFile) {
      $dest = Join-Path $shaderOut "$name.cso"
      & $fxc /nologo /O3 /T ps_5_0 /E main @args /I shaders /Fo $dest "shaders/$inputFile.hlsl"
      if ($LASTEXITCODE) { throw "Shader build failed for $name" }
  }
  Build-LakeShader 'IcePiece' IcePiece
  Build-LakeShader 'IcePiece Spec' IcePiece /D SPEC=1
  Build-LakeShader 'IcePiece Opaque' IcePiece /D OPAQUE=1
  Build-LakeShader 'IcePiece Opaque Spec' IcePiece /D SPEC=1 /D OPAQUE=1
  Build-LakeShader 'IceShore' IceShore
  Build-LakeShader 'IceShore Spec' IceShore /D SPEC=1

Skyrim VR

Use alandtse/CommonLibSSE-NG v6.7.0 with VR support. To build from source, clone the SDK with its submodules and pass its directory to Build.ps1.

  git clone --branch v6.7.0 --recurse-submodules https://github.com/alandtse/CommonLibSSE-NG.git CommonLibSSE-NG-VR
  $vcpkgPrefix = Read-Host 'vcpkg x64-windows-static-md installation prefix'
  .\Build.ps1 -VR -CommonLibSource .\CommonLibSSE-NG-VR -DependencyPrefix $vcpkgPrefix

For an installed VR-enabled SDK, use -VR -CommonLibPrefix in place of -VR -CommonLibSource and supply its installation prefix. The VR plugin is written to build/vr/VR/SKSE/Plugins/FrozenLakes.dll. VR omits the desktop ice shader, its lighting hooks and the NPC navigation hooks.

Tests

Build.ps1 runs CTest after compiling. If ../build/release-data/SKSE/Plugins/FrozenLakes.tsv exists at configure time, the tests include the map and both Lake Ilinalta routes. To run those checks manually for desktop from runtime/, use

  .\build\Release\LakeMapSmoke.exe ..\build\release-data\SKSE\Plugins\FrozenLakes.tsv
  .\build\Release\IlinaltaTests.exe ..\build\release-data\SKSE\Plugins\FrozenLakes.tsv

Seasonal play uses Skyrim's calendar or Seasons of Skyrim. While Survival Mode is active, its outdoor cold level adjusts the nearby lake. If no Survival Mode reading is available, the plugin uses active Frostfall temperatures or the seasonal baseline. AlwaysFrozen overrides seasonal play.

See ../Compatibility.txt for supported Skyrim editions and ../licenses/Native dependency sources.txt for the dependency revisions and vcpkg overlay.
