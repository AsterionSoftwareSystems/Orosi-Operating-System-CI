param([Parameter(Mandatory)][string]$Executable,[string]$Output,[ValidateRange(3,100)][int]$Samples=15)
$ErrorActionPreference='Stop'
if(!('Probe' -as [type])){Add-Type -Path (Join-Path $PSScriptRoot 'Probe.cs')}
[void][Probe]::SetThreadDpiAwarenessContext([IntPtr](-4))
$paths=[ordered]@{Orosi=(Resolve-Path -LiteralPath $Executable).Path;Windows=(Join-Path ([Environment]::SystemDirectory) 'winver.exe')}
$results=@()
for($round=0;$round -le $Samples;$round++){
    $names=if($round%2){'Windows','Orosi'}else{'Orosi','Windows'}
    foreach($name in $names){
        $info=[Diagnostics.ProcessStartInfo]::new($paths[$name]);$info.UseShellExecute=$false
        $clock=[Diagnostics.Stopwatch]::StartNew();$p=[Diagnostics.Process]::Start($info)
        try{
            $h=[Probe]::Ready($p);$clock.Stop();Start-Sleep -Milliseconds 100;$p.Refresh()
            if($round){$results += [pscustomobject]@{program=$name;round=$round;ready_ms=[Math]::Round($clock.Elapsed.TotalMilliseconds,2);private_bytes=$p.PrivateMemorySize64;working_set_bytes=$p.WorkingSet64}}
            [void][Probe]::PostMessage($h,0x10,[IntPtr]::Zero,[IntPtr]::Zero)
            if(!$p.WaitForExit(4000) -or $p.ExitCode -ne 0){throw "Unexpected $name shutdown."}
        }finally{if(!$p.HasExited){$p.Kill();[void]$p.WaitForExit(4000)};$p.Dispose()}
    }
}
function Percentile($numbers,[double]$fraction){$sorted=@($numbers|Sort-Object);$sorted[[int][Math]::Ceiling($sorted.Count*$fraction)-1]}
$summary=foreach($name in $paths.Keys){$rows=@($results|Where-Object program -eq $name)
    [pscustomobject]@{program=$name;file_bytes=(Get-Item -LiteralPath $paths[$name]).Length;samples=$rows.Count;median_ready_ms=(Percentile $rows.ready_ms 0.5);p95_ready_ms=(Percentile $rows.ready_ms 0.95);median_private_bytes=(Percentile $rows.private_bytes 0.5);median_working_set_bytes=(Percentile $rows.working_set_bytes 0.5)}
}
$summary|Format-Table -AutoSize
if($Output){[pscustomobject]@{timestamp=[DateTimeOffset]::Now.ToString('o');os=[Environment]::OSVersion.Version.ToString();summary=$summary;samples=$results}|ConvertTo-Json -Depth 4|Set-Content -LiteralPath $Output -Encoding utf8}

