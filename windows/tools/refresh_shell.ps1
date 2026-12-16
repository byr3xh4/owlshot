# After build.cmd copies Owlshot.exe: make Explorer drop its cached icon for the exe and repaint,
# so the Desktop file icon (and anything derived from it) shows the new embedded icon.
param([string]$Exe)
Add-Type -Namespace Owl -Name Shell -MemberDefinition @'
[DllImport("shell32.dll", CharSet = CharSet.Unicode)]
public static extern void SHChangeNotify(int eventId, uint flags, string item1, IntPtr item2);
'@
$ie4 = Join-Path $env:SystemRoot 'System32\ie4uinit.exe'
if (Test-Path $ie4) { & $ie4 -show }                                  # rebuilds the per-user icon cache
if ($Exe) { [Owl.Shell]::SHChangeNotify(0x00002000, 0x0005 -bor 0x1000, $Exe, [IntPtr]::Zero) }  # SHCNE_UPDATEITEM, SHCNF_PATHW|FLUSH
[Owl.Shell]::SHChangeNotify(0x08000000, 0x0000 -bor 0x1000, $null, [IntPtr]::Zero)                  # SHCNE_ASSOCCHANGED, SHCNF_IDLIST|FLUSH
