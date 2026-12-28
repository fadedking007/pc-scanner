# Sends pretend messages from the BeamNG mod and checks what goes on to the Flipper. Works on Linux too.
$code = [IO.File]::ReadAllText((Join-Path $PSScriptRoot '../Files/PC_Scanner.ps1')) -replace "`r", ''
$a = $code.IndexOf('# The g-forces go along ten times a second'); $b = $code.IndexOf('# While driving, the slow readings', $a)
function Read-Extra { }; function Add-Speed { }
$script:driveClock = [Diagnostics.Stopwatch]::StartNew(); $script:modSeen = $script:driveSeen = [datetime]::MinValue; $script:driveCount = 0
. ([scriptblock]::Create($code.Substring($a, $b - $a)))
$script:gauge = New-Object Net.Sockets.UdpClient (New-Object Net.IPEndPoint ([Net.IPAddress]::Loopback), 44442)
$from = New-Object Net.Sockets.UdpClient
function Tell($t) { $x = [Text.Encoding]::ASCII.GetBytes($t); [void]$from.Send($x, $x.Length, '127.0.0.1', 44442) }
$bad = 0
function Check($name, $ok, $got) { "{0}: {1} -> {2}" -f $(if ($ok) { 'ok  ' } else { $script:bad++; 'FAIL' }), $name, $got }
$drive = 'PCSCANDRIVE|3|2682|6512|62|91|50|99|32|100|25|0'
Tell $drive; Start-Sleep -Milliseconds 120; $d = Read-Gauge; $g = Get-ForceLine
Check 'a mod without g-forces still works' ($d -match '^D,\d+,0,3,2682,6512,62,91,50,99,32,100,25,0$' -and -not $g) "$d $g"
Tell "$drive|120|-50|3|0"; Start-Sleep -Milliseconds 120; $d = Read-Gauge; $g = Get-ForceLine
Check 'g-forces go along' ($d -match ',25,0$' -and $g -eq 'P,120,-50,3,0') $g
Tell "$drive|1|2|3|0"; Start-Sleep -Milliseconds 30; $d = Read-Gauge; $g = Get-ForceLine
Check 'not more than ten times a second' ($d -and -not $g) "'$g'"
Tell "$drive|1|2|3|900"; Tell "$drive|4|5|6|1850"; Tell "$drive|7|8|9|0"; Start-Sleep -Milliseconds 30; $d = Read-Gauge; $g = Get-ForceLine
Check 'a crash goes right away and is never lost' ($g -eq 'P,7,8,9,1850') $g
Tell "$drive|1|1|1|0"; Start-Sleep -Milliseconds 120; [void](Read-Gauge); $g = Get-ForceLine
Check 'and only once' ($g -eq 'P,1,1,1,0') $g
if ($bad) { exit 1 }
