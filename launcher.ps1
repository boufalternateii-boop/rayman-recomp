# The build window. The release brings ready-made parts in "kit" and builds with RaymanRecomp.exe; a copy of
# the source alone has neither, and builds everything with build.ps1.
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
[System.Windows.Forms.Application]::EnableVisualStyles()
$root = $PSScriptRoot
$game = Join-Path $root 'game\Rayman.exe'
$builder = Join-Path $root 'RaymanRecomp.exe'
$ready = (Test-Path $builder) -and (Test-Path (Join-Path $root 'kit'))
$remember = Join-Path $root 'tools\disc.txt'
$logOut = Join-Path $root 'tools\build.log'
$logErr = Join-Path $root 'tools\build-errors.log'
$script:job = $null; $script:stopped = $false

. (Join-Path $root 'launcher-art.ps1')
function Color([string]$Hex) { [System.Drawing.ColorTranslator]::FromHtml($Hex) }
function Rect([int]$X, [int]$Y, [int]$W, [int]$H) { New-Object System.Drawing.Rectangle($X, $Y, $W, $H) }

$form = New-Object System.Windows.Forms.Form
$form.Text = 'Rayman Recompiled - Build'
$form.AutoScaleMode = 'None'
$form.ClientSize = New-Object System.Drawing.Size(760, 640)
$form.FormBorderStyle = 'FixedSingle'; $form.MaximizeBox = $false; $form.StartPosition = 'CenterScreen'
$form.ForeColor = Color '#FFF4E0'; $form.AllowDrop = $true
$scene = [Art]::Background(760, 640, (Rect 42 164 520 40), (Rect 42 400 676 148), (Join-Path $root 'launcher\text\title.png'))
$form.BackgroundImage = $scene; $form.BackgroundImageLayout = 'None'

function Get-Name([string]$Text) { ($Text.ToLowerInvariant() -replace '[^a-z0-9]+', '-').Trim('-') }
function Add-Line([int]$Y, [int]$H) {
    $l = New-Object System.Windows.Forms.Label
    $l.SetBounds(20, $Y, 720, $H); $l.TextAlign = $l.ImageAlign = 'MiddleCenter'
    $l.Font = New-Object System.Drawing.Font('Segoe UI', 10.5, [System.Drawing.FontStyle]::Bold)
    $l.BackColor = [System.Drawing.Color]::Transparent
    $form.Controls.Add($l); $l
}
# The lettering is pictures, made by launcher\make-text.ps1. " / " starts a new line.
$script:said = ''; $script:lines = @{}
function Say([string]$Text, $On = $status) {
    if ($On -eq $status) { if ($script:said -eq $Text) { return }; $script:said = $Text }
    $On.AccessibleName = $Text.Replace(' / ', ' ')
    if (-not $script:lines[$Text]) {
        $file = Join-Path $root "launcher\text\say-$(Get-Name $Text).png"
        if (Test-Path $file) { $script:lines[$Text] = [System.Drawing.Image]::FromFile($file) }
    }
    $On.Image = $script:lines[$Text]
    $On.Text = if ($On.Image) { '' } else { $Text.Replace(' / ', "`n") }
}
# A real button wearing drawn pictures, so Tab, Space and Enter still work.
function Show-Button($Button) {
    $look = $Button.Tag
    $state = if (-not $Button.Enabled) { 3 } elseif ($look.Down) { 2 } elseif ($look.Over -or $Button.Focused) { 1 } else { 0 }
    $key = "$state $($Button.AccessibleName)"
    if (-not $look.Pictures[$key]) { 
        $file = "button-$(Get-Name $Button.AccessibleName)$(if ($state -eq 3) { '-off' }).png"
        $look.Pictures[$key] = [Art]::Button($scene, $Button.Bounds, (Join-Path $root "launcher\text\$file"), $look.Light, $look.Dark, $state)
    }
    $Button.BackgroundImage = $look.Pictures[$key]
}
function Add-Button([string]$Text, $Bounds, [string]$Light, [string]$Dark) {
    $b = New-Object System.Windows.Forms.Button
    $b.Bounds = $Bounds; $b.AccessibleName = $Text; $b.FlatStyle = 'Flat'; $b.FlatAppearance.BorderSize = 0; $b.Cursor = 'Hand'
    $b.FlatAppearance.MouseOverBackColor = $b.FlatAppearance.MouseDownBackColor = $b.BackColor = [System.Drawing.Color]::Transparent
    $b.BackgroundImageLayout = 'None'
    $b.Tag = @{ Light = $Light; Dark = $Dark; Over = $false; Down = $false; Pictures = @{} }
    $b.Add_MouseEnter({ $this.Tag.Over = $true; Show-Button $this }); $b.Add_MouseLeave({ $this.Tag.Over = $false; Show-Button $this })
    $b.Add_MouseDown({ $this.Tag.Down = $true; Show-Button $this }); $b.Add_MouseUp({ $this.Tag.Down = $false; Show-Button $this })
    $b.Add_GotFocus({ Show-Button $this }); $b.Add_LostFocus({ Show-Button $this }); $b.Add_EnabledChanged({ Show-Button $this })
    $form.Controls.Add($b); Show-Button $b; $b
}

Say 'Choose the .cue file of your own Rayman (USA) disc, or drop it here!' (Add-Line 124 30)
$disc = New-Object System.Windows.Forms.TextBox
$disc.SetBounds(58, 174, 488, 22); $disc.ReadOnly = $true; $disc.TabStop = $false; $disc.BorderStyle = 'None'
$disc.Font = New-Object System.Drawing.Font('Segoe UI', 10.5)
$disc.BackColor = Color '#1C0629'; $disc.ForeColor = Color '#FFF4E0'
$form.Controls.Add($disc)
$browse = Add-Button 'Choose' (Rect 576 156 148 58) '#E07BFF' '#7A1FB0'
$build = Add-Button 'BUILD!' (Rect 36 218 340 80) '#FFD24A' '#E0561A'
$play = Add-Button 'PLAY!' (Rect 384 218 340 80) '#B9EE5A' '#2E8B1E'
$status = Add-Line 299 46
$bar = New-Object System.Windows.Forms.PictureBox
$bar.Bounds = Rect 36 344 688 48; $form.Controls.Add($bar)
$script:progress = 0; $script:tick = 0
function Set-Progress([int]$Value) {      # 0 to 100; -1 while there is nothing to count
    if ($Value -ge 0 -and $Value -eq $script:progress -and $bar.Image) { return }
    $script:progress = $Value; $script:tick++
    $old = $bar.Image; $bar.Image = [Art]::Progress($scene, $bar.Bounds, $Value, $script:tick)
    if ($old) { $old.Dispose() }
}
Set-Progress 0
$log = New-Object System.Windows.Forms.TextBox
$log.SetBounds(56, 412, 650, 124); $log.Multiline = $true; $log.ReadOnly = $true; $log.ScrollBars = 'Vertical'; $log.TabStop = $false
$log.Font = New-Object System.Drawing.Font('Consolas', 8.5); $log.BorderStyle = 'None'
$log.BackColor = Color '#1C0629'; $log.ForeColor = Color '#D3AEDA'
$form.Controls.Add($log)

function Update-Buttons {
    $busy = $null -ne $script:job
    $build.AccessibleName = if ($busy) { 'STOP' } elseif (Test-Path $game) { 'BUILD AGAIN' } else { 'BUILD!' }
    $build.Enabled = $busy -or $disc.Text -ne ''
    $browse.Enabled = -not $busy
    $play.Enabled = -not $busy -and (Test-Path $game)
    Show-Button $build
}

function Set-Disc([string]$Path) {
    if ($Path -notmatch '\.cue$') {
        $cue = [IO.Path]::ChangeExtension($Path, '.cue')
        if (Test-Path -LiteralPath $cue) { $Path = $cue }
        else { Say 'Please choose the .cue file that belongs to your disc'; return }
    }
    $disc.Text = $Path
    if ($ready) { Say 'Ready! Press Build' } else { Say 'Ready! / The first build gets its tools and can take a long time' }
    Update-Buttons
}

# Returns an explanation and a download page when something is missing.
function Get-Missing {
    if ($ready) { return }
    if (-not (Get-Command git -ErrorAction SilentlyContinue)) {
        return @('Git is needed to fetch the engine. Install it, keeping the suggested options, then open this window again.', 'https://git-scm.com/download/win')
    }
    $ok = $false
    if (Get-Command python -ErrorAction SilentlyContinue) {
        try { & python -c 'import sys; sys.exit(sys.version_info < (3, 11))' | Out-Null; $ok = $LASTEXITCODE -eq 0 } catch { }
    }
    if (-not $ok) {
        return @('Python 3.11 or newer is needed. When installing it, tick "Add python.exe to PATH", then open this window again.', 'https://www.python.org/downloads/')
    }
}

# Reads a log that the build still has open.
function Read-Tail([string]$Path, [int]$Bytes) {
    if (-not (Test-Path $Path)) { return '' }
    $f = New-Object IO.FileStream($Path, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
    try {
        $null = $f.Seek([Math]::Max(0, $f.Length - $Bytes), [IO.SeekOrigin]::Begin)
        (New-Object IO.StreamReader($f)).ReadToEnd()
    } finally { $f.Dispose() }
}

# The compiler keeps a list of finished parts; -1 until there is one.
function Get-Percent {
    if ($ready) { return $script:percent }
    $folder = Join-Path $root 'build\release'
    $plan = Join-Path $folder 'build.ninja'; $finished = Join-Path $folder '.ninja_log'
    if ($script:step -notlike 'Build*' -or -not (Test-Path $plan) -or -not (Test-Path $finished)) { return -1 }
    if ((Get-Item $finished).LastWriteTime -lt $script:started) { return -1 }     # left by an earlier build
    if (-not $script:parts) { $script:parts = 1.15 * [regex]::Matches((Read-Tail $plan 100MB), '(?m)^build [^:\r\n]*: (?!phony)').Count }
    $lines = ((Read-Tail $finished 20MB) -split "`n").Count - 2
    [Math]::Max(1, [Math]::Min(99, [int](100 * $lines / [Math]::Max(1, $script:parts))))
}

function Start-Build {
    $script:started = Get-Date; $script:parts = 0; $script:percent = -1
    $script:step = $null
    $missing = Get-Missing
    if ($missing) {
        $answer = [System.Windows.Forms.MessageBox]::Show($form, $missing[0] + "`n`nOpen the download page now?", 'Something is missing', 'YesNo', 'Information')
        if ($answer -eq 'Yes') { Start-Process $missing[1] }
        return
    }
    New-Item -ItemType Directory -Force (Join-Path $root 'tools') | Out-Null
    [IO.File]::WriteAllText($remember, $disc.Text)
    $env:PYTHONUNBUFFERED = '1'
    $script:stopped = $false
    if ($ready) {
        $program = $builder; $arguments = '--prepare "--game={0}" --data "{1}"' -f $disc.Text, $root
        # Pressing BUILD AGAIN means it.
        Remove-Item (Join-Path $root 'game\build-version.txt') -ErrorAction SilentlyContinue
    } else {
        $program = 'powershell'; $arguments = '-NoProfile -ExecutionPolicy Bypass -File "{0}" -Disc "{1}"' -f (Join-Path $root 'build.ps1'), $disc.Text
    }
    $script:job = Start-Process $program -ArgumentList $arguments -WindowStyle Hidden -PassThru -RedirectStandardOutput $logOut -RedirectStandardError $logErr
    $null = $script:job.Handle            # keeps the exit code readable
    $log.Clear(); Set-Progress 0
    $timer.Start(); Update-Buttons
}

function Stop-Build {
    $script:stopped = $true
    # On its own, so a part that has just ended by itself is not an error here.
    Start-Process taskkill -ArgumentList "/PID $($script:job.Id) /T /F" -WindowStyle Hidden -Wait
}

function Update-Progress {
    $text = Read-Tail $logOut 6000
    $errors = Read-Tail $logErr 3000
    $lines = @(($text -split "\r?\n") | Where-Object { $_.Trim() })
    if ($ready) {
        # "progress 0.4 Text"; anything else is the reason it stopped.
        $at = @($lines | Where-Object { $_ -match '^progress ' })[-1]
        if ($at -match '^progress ([\d.]+) ') { $script:percent = [Math]::Max(1, [int](100 * [double]::Parse($Matches[1], [Globalization.CultureInfo]::InvariantCulture))); $script:step = 'Build' }
        $lines = @($lines | ForEach-Object { $_ -replace '^progress [\d.]+ ', '' -replace '^wrong-input game ', '' })
    }
    $step = @($lines | Where-Object { $_ -like '== *' })[-1]
    if ($step) { $script:step = $step.Substring(3) }
    $shown = ($lines | Select-Object -Last 40) -join "`r`n"
    $done = $script:job.HasExited
    if ($done -and $script:job.ExitCode -ne 0) { $shown += "`r`n" + (($errors -split "\r?\n") -join "`r`n") }
    if ($log.Text -ne $shown) { $log.Text = $shown; $log.SelectionStart = $log.Text.Length; $log.ScrollToCaret() }
    if (-not $done) {
        $percent = Get-Percent
        Set-Progress $percent
    }
    if ($ready) { Say 'Building the game' }
    elseif ($script:step -like 'Build*') { Say 'Building the game. This takes a while!' }
    elseif ($script:step -like 'Download*') { Say 'Getting the tools' }
    else { Say 'Getting the engine ready' }
    if (-not $done) { return }
    $timer.Stop()
    if ($script:stopped) { Say 'Stopped. Press Build to carry on'; Set-Progress 0 }
    elseif ($script:job.ExitCode -eq 0) { Say 'Done! Press Play / It is made from your disc, so keep it for yourself'; Set-Progress 100 }
    else { Say 'The build did not finish / The reason is at the end of the text below'; Set-Progress 0 }
    $script:job = $null; $script:step = $null
    Update-Buttons
}

$timer = New-Object System.Windows.Forms.Timer
$timer.Interval = 400
$timer.Add_Tick({ Update-Progress })
$browse.Add_Click({
    $d = New-Object System.Windows.Forms.OpenFileDialog
    $d.Title = 'Choose your Rayman (USA) disc image'; $d.Filter = 'Disc image (*.cue)|*.cue'
    if ($d.ShowDialog($form) -eq 'OK') { Set-Disc $d.FileName }
})
$build.Add_Click({ if ($script:job) { Stop-Build } else { Start-Build } })
$play.Add_Click({
    if (Test-Path $builder) { Start-Process $builder -ArgumentList ('--play --data "{0}"' -f $root) -WorkingDirectory $root }
    else { Start-Process $game -WorkingDirectory (Split-Path $game) }
})
$form.Add_DragEnter({ if (-not $script:job -and $_.Data.GetDataPresent('FileDrop')) { $_.Effect = 'Copy' } })
$form.Add_DragDrop({ Set-Disc ($_.Data.GetData('FileDrop')[0]) })
$form.Add_FormClosing({
    if (-not $script:job) { return }
    $answer = [System.Windows.Forms.MessageBox]::Show($form, 'The game is still being built. Stop and close?', 'Rayman Recompiled', 'YesNo', 'Question')
    if ($answer -eq 'Yes') { Stop-Build } else { $_.Cancel = $true }
})

Say 'Choose your disc to begin'
if (Test-Path $remember) { $last = [IO.File]::ReadAllText($remember).Trim(); if ($last -and (Test-Path -LiteralPath $last)) { Set-Disc $last } }
if (Test-Path $game) { Say 'The game is built. Press Play to start it' }
Update-Buttons
# By the time a disc is chosen, the tools are in memory.
if ($ready -and -not (Test-Path $game)) { Start-Process $builder -ArgumentList '--warm' -WindowStyle Hidden }
[void]$form.ShowDialog()
