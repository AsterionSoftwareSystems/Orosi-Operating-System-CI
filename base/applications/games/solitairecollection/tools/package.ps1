# Run in an interactive Windows 11 desktop with the collection closed.
param([switch]$Measure)
$ErrorActionPreference='Stop'
$root=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$locator=Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$cm=& $locator -products '*' -version '[17.0,18.0)' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -find 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe' | Select-Object -First 1
if(!$cm){throw 'Install the C++ and CMake tools for Visual Studio 2022'}
$ct=Join-Path (Split-Path $cm) ctest.exe
Push-Location $root
try {
    [void][IO.Directory]::CreateDirectory("$root/evidence")
    if($Measure){
        & py -B tests/sound_assets.py | Tee-Object evidence/sound-assets.txt
        if($LASTEXITCODE){throw 'Sound asset validation failed'}
    }
    foreach($arch in 'amd64','x86'){
        $platform=if($arch -eq 'amd64'){'x64'}else{'Win32'}
        & $cm -S . -B "build/$arch" -G 'Visual Studio 17 2022' -A $platform -T v143
        if($LASTEXITCODE){throw "Configure failed: $arch"}
        & $cm --build "build/$arch" --config Release 2>&1 | Tee-Object "evidence/$arch-build.txt"
        if($LASTEXITCODE){throw "Build failed: $arch"}
        & $ct --test-dir "build/$arch" -C Release -V 2>&1 | Tee-Object "evidence/$arch-tests.txt"
        if($LASTEXITCODE){throw "Tests failed: $arch"}
        & $cm --install "build/$arch" --config Release --prefix "$root/bin/$arch"
        if($LASTEXITCODE){throw "Install failed: $arch"}
        if($Measure){
            & py -B -u tools/experience.py "$root/bin/$arch/SolitaireCollection.exe" 2>&1 | Tee-Object "evidence/$arch-experience.txt"
            if($LASTEXITCODE){throw "Experience validation failed: $arch"}
            & py -B -u tools/benchmark.py "$root/bin/$arch/SolitaireCollection.exe" --selection 2>&1 | Tee-Object "evidence/$arch-selection-current.txt"
            if($LASTEXITCODE){throw "Selection benchmark failed: $arch"}
        }
        $qa=[IO.Directory]::CreateDirectory("$root/bin/$arch/qualification").FullName
        foreach($name in 'desktop_tests.exe','engine_tests.exe','audio_tests.exe'){Copy-Item -LiteralPath "build/$arch/Release/$name" -Destination $qa -Force}
        $bytes=[IO.File]::ReadAllBytes("$root/bin/$arch/SolitaireCollection.exe")
        $machine=[BitConverter]::ToUInt16($bytes,[BitConverter]::ToInt32($bytes,60)+4)
        $expected=if($arch -eq 'amd64'){0x8664}else{0x14c}
        if($machine -ne $expected){throw "PE architecture mismatch: $arch"}
    }
    Get-ChildItem bin -File -Recurse | Sort-Object FullName | ForEach-Object {
        (Get-FileHash $_.FullName).Hash+'  '+[IO.Path]::GetRelativePath($root,$_.FullName).Replace('\','/')
    } | Set-Content evidence/SHA256.txt
    $os=Get-ItemProperty 'HKLM:/SOFTWARE/Microsoft/Windows NT/CurrentVersion'
    "Windows build $($os.CurrentBuildNumber).$($os.UBR)" | Set-Content evidence/windows.txt
    & git bundle create SolitaireCollection-source.bundle HEAD
    if($LASTEXITCODE){throw 'Source history bundling failed'}
    & git bundle verify SolitaireCollection-source.bundle
    if($LASTEXITCODE){throw 'Source history verification failed'}
    $items=@('SolitaireCollection-source.bundle','ASSET-INVENTORY.md','AGENTS.md','PROGRESS.md','FEATURE-PARITY.md','INTEGRATION.md','ASSET-MAP.md','CMakeLists.txt','Assets','Sounds','app','engine','tests','tools','bin','evidence')
    $stage=Join-Path $root ('build/'+[guid]::NewGuid()+'.zip')
    & tar.exe -a -c -f $stage @items
    if($LASTEXITCODE){throw 'Archive creation failed'}
    $manifest=@{}
    foreach($item in $items){foreach($f in (Get-ChildItem -LiteralPath $item -File -Recurse)){
        $manifest[[IO.Path]::GetRelativePath($root,$f.FullName).Replace('\','/')]=$f.FullName
    }}
    $zip=[IO.Compression.ZipFile]::OpenRead($stage)
    try{
        foreach($entry in $zip.Entries){
            if(!$entry.Name){continue}
            $path=$manifest[$entry.FullName]
            if(!$path){throw "Unexpected entry $($entry.FullName)"}
            $stream=$entry.Open()
            try{$digest=[Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($stream))}finally{$stream.Dispose()}
            if($digest -ne (Get-FileHash $path).Hash){throw "Verification failed: $path"}
            $manifest.Remove($entry.FullName)
        }
    }finally{$zip.Dispose()}
    if($manifest.Count){throw 'Archive missing files'}
    $final=Join-Path $root 'SolitaireCollection-MSPC.zip'
    if(Test-Path $final){[IO.File]::Replace($stage,$final,(Join-Path $root ('build/prior-'+[guid]::NewGuid()+'.zip')))}else{[IO.File]::Move($stage,$final)}
    Get-FileHash $final
}finally{Pop-Location}

