param(
    [Parameter(Mandatory=$true,ParameterSetName='Installed')][string]$CommonLibPrefix,
    [Parameter(Mandatory=$true,ParameterSetName='Source')][string]$CommonLibSource,
    [Parameter(Mandatory=$true)][string]$DependencyPrefix,
    [switch]$VR
)
$ErrorActionPreference='Stop'
$build=Join-Path $PSScriptRoot $(if($VR){ 'build/vr' }else{ 'build' })
$flavor=if($VR){ 'ON' }else{ 'OFF' }
$options=@("-DFROZEN_LAKES_VR_ONLY=$flavor")
if($CommonLibSource){
    $options+=@("-DFROZEN_LAKES_COMMONLIB_SOURCE=$CommonLibSource","-DCMAKE_PREFIX_PATH=$DependencyPrefix",
                "-DRAPIDCSV_INCLUDE_DIRS=$DependencyPrefix/include",'-DBUILD_TESTS=OFF','-DCOMMONLIB_ENABLE_IPO=OFF',
                "-DENABLE_SKYRIM_VR=$flavor",'-DENABLE_SKYRIM_SE=ON','-DENABLE_SKYRIM_AE=ON')
} else {
    $options+=@('-DFROZEN_LAKES_COMMONLIB_SOURCE=',"-DCMAKE_PREFIX_PATH=$CommonLibPrefix;$DependencyPrefix")
}
& cmake -S $PSScriptRoot -B $build -G 'Visual Studio 17 2022' -A x64 @options
if($LASTEXITCODE){throw 'Lake runtime configure failed'}
& cmake --build $build --config Release --parallel 1
if($LASTEXITCODE){throw 'Lake runtime compilation failed'}
& ctest --test-dir $build -C Release --output-on-failure
if($LASTEXITCODE){throw 'Lake runtime tests failed'}
