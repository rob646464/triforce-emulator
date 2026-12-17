# winshot.ps1 -Game <path> [-Slot <path>] -Out <png prefix> [-Cmds "ms:cmd,ms:cmd,..."]   cmd: menu id, or s = picture
param($Exe="build\window\snes.exe",$Game,$Slot,$Out,$Cmds="4000:s")
Add-Type -AssemblyName System.Drawing
Add-Type @'
using System;using System.Runtime.InteropServices;public class W{[DllImport("user32.dll")]public static extern bool PrintWindow(IntPtr h,IntPtr d,uint f);[DllImport("user32.dll")]public static extern bool GetWindowRect(IntPtr h,out R r);[DllImport("user32.dll")]public static extern IntPtr SendMessage(IntPtr h,uint m,IntPtr w,IntPtr l);public struct R{public int a,b,c,d;}}
'@
$a=@(); if($Game){$a+="`"$Game`""}; if($Slot){$a+="`"$Slot`""}
$p= if($a){Start-Process $Exe -ArgumentList $a -PassThru}else{Start-Process $Exe -PassThru}
$n=0
foreach($c in $Cmds.Split(',')){ $ms,$w=$c.Split(':'); Start-Sleep -Milliseconds ([int]$ms); $p.Refresh(); if($p.HasExited){"exited $($p.ExitCode)";break}; $h=$p.MainWindowHandle
 if($w -eq 's'){ $r=New-Object W+R; [void][W]::GetWindowRect($h,[ref]$r); $b=New-Object Drawing.Bitmap ($r.c-$r.a),($r.d-$r.b); $g=[Drawing.Graphics]::FromImage($b); $d=$g.GetHdc(); [void][W]::PrintWindow($h,$d,2); $g.ReleaseHdc($d); $b.Save("$Out$n.png"); "$n $($p.MainWindowTitle) cpu $([math]::Round($p.TotalProcessorTime.TotalSeconds,1))"; $n++ } else { [void][W]::SendMessage($h,0x111,[IntPtr][int]$w,[IntPtr]0) } }
if(!$p.HasExited){[void]$p.CloseMainWindow(); if(!$p.WaitForExit(5000)){"did not close"; $p.Kill()}else{"closed $($p.ExitCode)"}}
