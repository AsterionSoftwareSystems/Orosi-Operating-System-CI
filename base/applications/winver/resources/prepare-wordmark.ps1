param([Parameter(Mandatory)][string]$OrosiMun,[Parameter(Mandatory)][string]$Output)
$ErrorActionPreference='Stop'
$path=(Resolve-Path -LiteralPath $OrosiMun).Path
if((Get-FileHash -LiteralPath $path).Hash -ne 'B2769BC41FF7D484017841405C7B55010E723D71574D7A413D87A4A4BDB5998F'){throw 'Expected the Orosi wv-cb9c0162ad7 amd64 resource pack.'}
if(!('OrosiArt' -as [type])){
Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public static class OrosiArt {
    [DllImport("kernel32",CharSet=CharSet.Unicode)] static extern IntPtr LoadLibraryEx(string name,IntPtr f,uint flags);
    [DllImport("kernel32")] static extern IntPtr FindResource(IntPtr h,IntPtr id,IntPtr type);
    [DllImport("kernel32")] static extern uint SizeofResource(IntPtr h,IntPtr r);
    [DllImport("kernel32")] static extern IntPtr LoadResource(IntPtr h,IntPtr r);
    [DllImport("kernel32")] static extern IntPtr LockResource(IntPtr r);
    [DllImport("kernel32")] static extern bool FreeLibrary(IntPtr h);
    public static byte[] Read(string path){
        IntPtr h=LoadLibraryEx(path,IntPtr.Zero,34);
        if(h==IntPtr.Zero)throw new Exception("Unable to map resource pack.");
        try {
            var r=FindResource(h,(IntPtr)135,(IntPtr)2);
            if(r==IntPtr.Zero||SizeofResource(h,r)!=40+522*96*4)throw new Exception("Wrong bitmap resource.");
            var bytes=new byte[40+522*96*4];
            Marshal.Copy(LockResource(LoadResource(h,r)),bytes,0,bytes.Length);
            return bytes;
        } finally {FreeLibrary(h);}
    }
}
"@
}
$data=[OrosiArt]::Read($path)
$packed=[byte[]]::new(261)
$encoded=[Collections.Generic.List[byte]]::new()
for($y=0;$y -lt 96;$y++){
    for($x=0;$x -lt 522;$x+=2){
        $i=40+4*($y*522+$x)
        $packed[$x/2]=16*[int][Math]::Round($data[$i+3]/17)+[int][Math]::Round($data[$i+7]/17)
    }
    for($p=0;$p -lt $packed.Length;){
        $value=$packed[$p];$n=1
        while($n -lt 127 -and $p+$n -lt $packed.Length -and $packed[$p+$n] -eq $value){$n++}
        $encoded.Add([byte](2*$n));$encoded.Add($value);$p+=$n
    }
    $encoded.Add(0);$encoded.Add(0)
}
$encoded.Add(0);$encoded.Add(1)
[IO.File]::WriteAllBytes([IO.Path]::GetFullPath($Output),$encoded.ToArray())

