$cam=$env:DCAM; $out=$env:DOUT; $wait=20; $rounds=[int]$(if($env:DROUNDS){$env:DROUNDS}else{6}); $full=$env:DFULL
$d=(Resolve-Path "$PSScriptRoot\..\..").Path
Add-Type @'
using System; using System.Runtime.InteropServices;
public class W { [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h,uint m,IntPtr w,IntPtr l);
 [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h,out R r); public struct R { public int l,t,r,b; } }
'@
$env:TTPF_FRAMES=$out; $env:TTPF_FRAMES_ALL='1'; $env:TTPF_PERF="$out.perf"
$p=Start-Process "$d\LeonidaWalker.exe" -WorkingDirectory $d -PassThru -ArgumentList '--world','--world-tile','all','--world-cam',$cam
Start-Sleep $wait; $p.Refresh(); $h=$p.MainWindowHandle
if(-not $h -or $h -eq [IntPtr]::Zero){ "no window"; exit 1 }
$r=New-Object W+R; [void][W]::GetClientRect($h,[ref]$r); "client $($r.r)x$($r.b)"
function At($x,$y){ [IntPtr](($y -shl 16) -bor $x) }
$x=[int]($r.r*0.4); $y=[int]($r.b*0.5)
for($k=0;$k -lt $rounds;$k++){
  $dir= if($full){4}elseif($k%4 -lt 2){4}else{-4}; if($full){$x=[int]($r.r*0.3)}
  [void][W]::PostMessage($h,0x200,[IntPtr]0,(At $x $y)); Start-Sleep -m 30
  [void][W]::PostMessage($h,0x201,[IntPtr]1,(At $x $y))
  for($i=0;$i -lt 40;$i++){ $x+=$dir; [void][W]::PostMessage($h,0x200,[IntPtr]1,(At $x $y)); Start-Sleep -m 15 }
  [void][W]::PostMessage($h,0x202,[IntPtr]0,(At $x $y)); Add-Content "$out.rel" ((Get-Date)-$p.StartTime).TotalSeconds
  Start-Sleep -m 2500 }
[void]$p.CloseMainWindow(); if(-not $p.WaitForExit(25000)){ 'did not close' }
