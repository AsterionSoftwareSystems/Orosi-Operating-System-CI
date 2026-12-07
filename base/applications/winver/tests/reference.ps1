param([Parameter(Mandatory)][string]$Executable,[string]$Output)
$ErrorActionPreference='Stop'
if(!('Probe' -as [type])){Add-Type -Path (Join-Path $PSScriptRoot 'Probe.cs')}

[void][Probe]::SetThreadDpiAwarenessContext([IntPtr](-4))
function Inspect-Window([string]$File,[bool]$ours){
    $p=Start-Process -FilePath $File -ArgumentList '/compatibility-probe' -PassThru
    try{
        $h=[Probe]::Ready($p)
        $link=[Probe]::Accessible([Probe]::GetDlgItem($h,$(if($ours){28}else{13586})))
        if($link.accChildCount -lt 1 -or $link.accRole(1) -ne 30 -or !$link.accName(1)){throw 'Missing accessible hyperlink.'}
        $lines=[Probe]::Describe($h)
        if($lines[0] -notmatch 'Dialog (\d+)x(\d+) DPI (\d+)'){throw 'Missing dialog bounds.'}
        $result=[ordered]@{width=[int]$Matches[1];height=[int]$Matches[2];dpi=[int]$Matches[3]}
        foreach($pair in @(@('body',$(if($ours){22}else{13568})),@('divider',$(if($ours){21}else{13095})),@('ok',1))){
            $line=$lines|Where-Object {$_ -match ('^'+$pair[1]+' ')}|Select-Object -First 1
            if($line -notmatch '^\d+ \w+ (-?\d+),(-?\d+) (\d+)x(\d+)'){throw "Missing $($pair[0])"}
            $result[$pair[0]]=@([int]$Matches[1],[int]$Matches[2],[int]$Matches[3],[int]$Matches[4])
        }
        $result.version=[Probe]::Text([Probe]::GetDlgItem($h,$(if($ours){23}else{13579})))
        $result.license_accessible=$true
        if($ours){
            $button=[Probe]::Accessible([Probe]::GetDlgItem($h,33))
            if($button.accRole(0) -ne 43 -or !$button.accName(0)){throw 'Missing named push button.'}
            $button.accDoDefaultAction(0)
            $list=[Probe]::GetDlgItem($h,32)
            for($i=0;$i -lt 40 -and ![Probe]::IsWindowVisible($list);$i++){Start-Sleep -Milliseconds 25}
            if(![Probe]::IsWindowVisible($list)){throw 'Authors list inaccessible.'}
            $button.accDoDefaultAction(0)
            [void][Probe]::PostMessage([Probe]::GetDlgItem($h,1),0x100,[IntPtr]27,[IntPtr]::Zero)
        }else{[void]$p.CloseMainWindow()}
        if(!$p.WaitForExit(4000) -or $p.ExitCode -ne 0){throw 'Unexpected dialog exit.'}
        return $result
    }finally{if(!$p.HasExited){$p.Kill();[void]$p.WaitForExit(4000)};$p.Dispose()}
}
$metadata=(Get-Item -LiteralPath $Executable).VersionInfo
if($metadata.OriginalFilename -ne 'winver.exe' -or $metadata.InternalName -ne 'winver' -or !$metadata.FileDescription){throw 'Missing Winver PE compatibility metadata.'}
$reference=Inspect-Window (Join-Path ([Environment]::SystemDirectory) 'winver.exe') $false
$native=Inspect-Window (Resolve-Path $Executable).Path $true
$reg=Get-ItemProperty 'HKLM:/SOFTWARE/Microsoft/Windows NT/CurrentVersion'
$build="$($reg.CurrentBuildNumber).$($reg.UBR)"
if(!$native.version.Contains($build) -or !$reference.version.Contains($build)){throw 'Reported build differs from installed system.'}
foreach($key in 'width','height'){if([Math]::Abs($native[$key]-$reference[$key]) -gt 3){throw "Dialog $key differs."}}
foreach($key in 'body','divider','ok'){foreach($axis in 0,1){if([Math]::Abs($native[$key][$axis]-$reference[$key][$axis]) -gt 3){throw "Reference mismatch at $key."}}}
$extra=Start-Process -FilePath (Resolve-Path $Executable).Path -PassThru
try{$h=[Probe]::Ready($extra);[void][Probe]::PostMessage([Probe]::GetDlgItem($h,1),0x100,[IntPtr]13,[IntPtr]::Zero)
    [void][Probe]::PostMessage([Probe]::GetDlgItem($h,1),0x101,[IntPtr]13,[IntPtr]::Zero)
    if(!$extra.WaitForExit(4000) -or $extra.ExitCode){throw 'Default Enter failed.'}}
finally{if(!$extra.HasExited){$extra.Kill();[void]$extra.WaitForExit(4000)};$extra.Dispose()}
if($Output){[ordered]@{reference=$reference;orosi=$native}|ConvertTo-Json -Depth 5|Set-Content -LiteralPath $Output -Encoding utf8}
"Reference geometry, OS build, accessible controls, Authors, Escape and ignored arguments verified."
