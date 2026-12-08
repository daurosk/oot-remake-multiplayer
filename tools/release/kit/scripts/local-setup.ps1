# The local co-op setup window (design-local-coop-layouts phase 2): before any game opens, the players choose how many
# play on this PC, a game each or split screen, the layout (with a picture of their monitors), which monitor each
# player's game goes on, the picture's shape, and each player's name and tunic colour. Start (Enter) saves every key in
# the kit's coop-options.ini (local-coop.ps1 Save-KitLocalSetup); Start alone (Esc) = 1 game, as before. Dot-sourced by
# local-coop.ps1 Invoke-KitLocalSetup when it is needed (a test may define its own Show-KitLocalSetup first). Needs
# local-coop.ps1 (Get-KitLocalPlan, Get-KitLocalMonitors, $script:KitLocalLayoutWords).

# Tunic colours a player can pick (the kit's coop.ini color names; '' = keep what that player has).
$script:KitLocalSetupColors = @('red', 'orange', 'yellow', 'green', 'cyan', 'blue', 'purple', 'pink', 'white', 'black', 'brown', 'gray')
# (the boxes' colours in the picture when a player keeps their own colour)
$script:KitLocalSetupBoxColors = @('green', 'red', 'blue', 'purple')

# The picture: every monitor and every player's window scaled into a $Width x $Height panel ($Pad pixels around).
# Pure. @{ Scale; Monitors = per monitor @{ Index; Box = [x, y, w, h] }; Players = per slot @{ Player; Monitor; Box;
# Free } }. A free slot (no place) is drawn as a small box in the middle of its monitor, marked Free.
function Get-KitLocalPreviewBoxes([object[]]$Monitors, [hashtable]$Plan, [int]$Width, [int]$Height, [int]$Pad = 8) {
    $Monitors = @($Monitors)
    $minX = ($Monitors | ForEach-Object { $_.Rect[0] } | Measure-Object -Minimum).Minimum
    $minY = ($Monitors | ForEach-Object { $_.Rect[1] } | Measure-Object -Minimum).Minimum
    $maxX = ($Monitors | ForEach-Object { $_.Rect[2] } | Measure-Object -Maximum).Maximum
    $maxY = ($Monitors | ForEach-Object { $_.Rect[3] } | Measure-Object -Maximum).Maximum
    $s = [Math]::Min(($Width - 2 * $Pad) / [double][Math]::Max(1, $maxX - $minX), ($Height - 2 * $Pad) / [double][Math]::Max(1, $maxY - $minY))
    $box = { param($x, $y, $w, $h) , @([int][Math]::Round($Pad + ($x - $minX) * $s), [int][Math]::Round($Pad + ($y - $minY) * $s), [int][Math]::Round($w * $s), [int][Math]::Round($h * $s)) }
    $mons = @(foreach ($m in $Monitors) { @{ Index = $m.Index; Box = (& $box $m.Rect[0] $m.Rect[1] ($m.Rect[2] - $m.Rect[0]) ($m.Rect[3] - $m.Rect[1])) } })
    $ps = @()
    foreach ($sl in @($Plan.Slots)) {
        if (-not $sl) { continue }
        if ($sl.Rect) { $ps += , @{ Player = $sl.Player; Monitor = $sl.Monitor; Box = (& $box $sl.Rect[0] $sl.Rect[1] $sl.Rect[2] $sl.Rect[3]); Free = $false } }
        else {
            $r = $sl.Screen
            $ps += , @{ Player = $sl.Player; Monitor = $sl.Monitor; Free = $true
                Box = (& $box ($r[0] + $r[2] * (0.1 + 0.15 * ($sl.Player - 1))) ($r[1] + $r[3] * (0.1 + 0.15 * ($sl.Player - 1))) ($r[2] * 0.4) ($r[3] * 0.4)) }
        }
    }
    return @{ Scale = $s; Monitors = $mons; Players = $ps }
}

# The window. $Start: Get-KitLocalSetupStart's choice (pre-filled). $Problems: why it opened (said at its top until a
# change). $Monitors: tests / a list instead of Windows'. Returns the chosen @{ Players; Split; Layout; Monitors (device
# names per player, '' = chosen for them); Share; Fit; Looks; Pads (per player a claimed key, keyboard or '') } on Start, $null on Start alone / closed. Throws when
# Windows.Forms cannot be loaded (the caller asks in the console instead).
function Show-KitLocalSetup([string]$Kit, [hashtable]$Start, [string[]]$Problems = @(), [object[]]$Monitors = $null) {
    Add-Type -AssemblyName System.Windows.Forms, System.Drawing -ErrorAction Stop
    if (-not [Environment]::UserInteractive) { throw 'no desktop' }
    if (-not $Monitors) { $Monitors = Get-KitLocalMonitors }
    $Monitors = @($Monitors)
    [System.Windows.Forms.Application]::EnableVisualStyles()
    $f = New-Object System.Windows.Forms.Form
    $f.Text = 'Squadala: local co-op setup'
    $f.AutoScaleMode = 'Dpi'
    $f.AutoScaleDimensions = New-Object System.Drawing.SizeF(96, 96)
    $f.ClientSize = New-Object System.Drawing.Size(720, 672)
    $f.FormBorderStyle = 'FixedDialog'; $f.MaximizeBox = $false; $f.MinimizeBox = $false
    $f.StartPosition = 'CenterScreen'
    $f.KeyPreview = $true
    $font = New-Object System.Drawing.Font('Segoe UI', 9)
    $f.Font = $font
    $y = 12
    $add = { param($c) $f.Controls.Add($c); $c }
    $label = { param([string]$t, [int]$x, [int]$yy, [int]$w = 200) $l = New-Object System.Windows.Forms.Label; $l.Text = $t; $l.AutoSize = $false; $l.SetBounds($x, $yy + 3, $w, 20); [void](& $add $l); $l }
    $combo = { param([int]$x, [int]$yy, [int]$w, [string[]]$items) $c = New-Object System.Windows.Forms.ComboBox; $c.DropDownStyle = 'DropDownList'; $c.SetBounds($x, $yy, $w, 24); foreach ($i in $items) { [void]$c.Items.Add($i) }; [void](& $add $c); $c }

    $why = & $label '' 12 $y 696
    $why.ForeColor = [System.Drawing.Color]::Firebrick
    $why.Text = if ($Problems) { "Check before starting: $(@($Problems) -join ' ')" } else { 'Choose how to play, then Start (Enter). Start alone (Esc) = just you.' }
    $why.Height = 36
    $y += 40
    [void](& $label 'Players on this PC:' 12 $y 160)
    $count = @()
    foreach ($n in 2..4) {
        $r = New-Object System.Windows.Forms.RadioButton; $r.Text = "$n"; $r.SetBounds(180 + ($n - 2) * 50, $y, 45, 24); $r.Tag = $n
        $r.Checked = ($n -eq [int]$Start.Players); [void](& $add $r); $count += $r
    }
    $y += 30
    [void](& $label 'Games:' 12 $y 160)
    $mode = & $combo 180 $y 380 @('A game for each player (recommended)', 'Split screen in one game (experimental)')
    $mode.SelectedIndex = if ($Start.Split -and -not $Start.V4) { 1 } else { 0 }
    $mode.Enabled = -not $Start.V4   # (Longshot 4 has no split screen: a game for each player; a Notes line says so)
    $y += 30
    [void](& $label 'Layout:' 12 $y 160)
    $keys = @($script:KitLocalLayoutWords.Keys)
    $layout = & $combo 180 $y 380 @($script:KitLocalLayoutWords.Values)
    $li = [Array]::IndexOf($keys, "$($Start.Layout)"); $layout.SelectedIndex = if ($li -ge 0) { $li } else { 0 }
    $y += 30
    [void](& $label 'Shared monitor:' 12 $y 160)
    $shares = @('side', 'stacked', 'quarters')
    $share = & $combo 180 $y 380 @('Side by side', 'Top and bottom', 'Quarters')
    $si = [Array]::IndexOf($shares, "$($Start.Share)"); $share.SelectedIndex = if ($si -ge 0) { $si } else { 0 }
    $y += 30
    [void](& $label 'Picture:' 12 $y 160)
    $fit = & $combo 180 $y 380 @('Fill my part', 'Keep 16:9 (black bars)')
    $fit.SelectedIndex = if ("$($Start.Fit)" -eq '16:9') { 1 } else { 0 }
    $y += 36
    [void](& $label 'Name (empty = keep)' 100 $y 150); [void](& $label 'Tunic' 260 $y 110); [void](& $label 'Monitor' 380 $y 200); [void](& $label 'Controller' 590 $y 118)
    $y += 22
    $monItems = @('Chosen for me') + @($Monitors | ForEach-Object { Get-KitLocalMonitorLabel $_ })
    $rows = @()
    # (phase 3, local-pads.ps1: each player presses A on their controller; the game folder's own SDL lists them. No
    # reader (no dll): claim by order, "controller N as plugged in". $padState.Claims: per player a hex key or '')
    $padState = @{ Claims = @('', '', '', ''); Held = @{}; Plugged = $null; Sig = $null; List = @() }
    $savedPads = @($Start.Pads)
    for ($p = 1; $p -le [Math]::Min(4, $savedPads.Count); $p++) { if ("$($savedPads[$p - 1])" -ne 'keyboard') { $padState.Claims[$p - 1] = "$($savedPads[$p - 1])" } }
    $reader = $false
    try { $reader = Open-KitLocalPadReader } catch { $reader = $false }
    if ($reader) { try { $padState.List = @(Get-KitLocalPadList 300); $padState.Plugged = @($padState.List | ForEach-Object { $_.Key }) } catch { $reader = $false } }
    for ($p = 1; $p -le 4; $p++) {
        $pl = & $label "Player $p" 12 $y 80
        $nm = New-Object System.Windows.Forms.TextBox; $nm.SetBounds(100, $y, 150, 24); $nm.MaxLength = 16
        $look = @($Start.Looks)[$p - 1]; if ($look) { $nm.Text = "$($look.Name)" }
        [void](& $add $nm)
        $co = & $combo 260 $y 110 (@('(keep)') + $script:KitLocalSetupColors)
        $ci = if ($look -and $look.Color) { [Array]::IndexOf($script:KitLocalSetupColors, "$($look.Color)") + 1 } else { 0 }; $co.SelectedIndex = [Math]::Max(0, $ci)
        $mo = & $combo 380 $y 200 $monItems
        $spec = if (@($Start.Monitors).Count -ge $p) { "$(@($Start.Monitors)[$p - 1])" } else { '' }
        $m = if ($spec) { Find-KitLocalMonitor $Monitors $spec } else { $null }
        $mo.SelectedIndex = if ($m) { [int]$m.Index } else { 0 }
        $pd = & $label 'press A' 590 $y 118; $pd.AutoEllipsis = $true
        $rows += , @{ Label = $pl; Name = $nm; Color = $co; Monitor = $mo; Pad = $pd }
        $y += 28
    }
    $kb = New-Object System.Windows.Forms.CheckBox; $kb.Text = 'Player 1 plays with keyboard + mouse (no controller)'; $kb.SetBounds(12, $y, 420, 24)
    $kb.Checked = (@($savedPads).Count -ge 1 -and "$($savedPads[0])" -eq 'keyboard'); [void](& $add $kb)
    $again = New-Object System.Windows.Forms.Button; $again.Text = 'Controllers again'; $again.SetBounds(590, $y - 1, 118, 26); [void](& $add $again)
    $y += 32
    $pic = New-Object System.Windows.Forms.Panel; $pic.SetBounds(12, $y, 696, 190); $pic.BackColor = [System.Drawing.Color]::FromArgb(32, 32, 36)
    [void](& $add $pic)
    $y += 196
    $notes = & $label '' 12 $y 696; $notes.Height = 40; $notes.ForeColor = [System.Drawing.Color]::DimGray
    $go = New-Object System.Windows.Forms.Button; $go.Text = 'Start'; $go.SetBounds(500, 628, 100, 30); [void](& $add $go)
    $alone = New-Object System.Windows.Forms.Button; $alone.Text = 'Start alone'; $alone.SetBounds(608, 628, 100, 30); [void](& $add $alone)
    $f.AcceptButton = $go; $f.CancelButton = $alone
    $go.DialogResult = 'OK'; $alone.DialogResult = 'Cancel'

    $state = @{ Plan = $null; Choice = $null; First = $true }
    $read = {
        $n = 2; foreach ($r in $count) { if ($r.Checked) { $n = [int]$r.Tag } }
        $looks = @(); $mons = @()
        for ($p = 1; $p -le 4; $p++) {
            $row = $rows[$p - 1]
            $looks += , @{ Name = $row.Name.Text.Trim(); Color = $(if ($row.Color.SelectedIndex -gt 0) { "$($row.Color.SelectedItem)" } else { '' }) }
            $mons += $(if ($row.Monitor.SelectedIndex -gt 0) { $mx = $Monitors[$row.Monitor.SelectedIndex - 1]; if ($mx.Name) { "$($mx.Name)" } else { "$($mx.Index)" } } else { '' })
        }
        $pads = @(for ($p = 1; $p -le $n; $p++) { if ($p -eq 1 -and $kb.Checked) { 'keyboard' } else { "$($padState.Claims[$p - 1])" } })
        @{ Players = $n; V4 = [bool]$Start.V4; Split = (($mode.SelectedIndex -eq 1) -and -not $Start.V4); Layout = $keys[[Math]::Max(0, $layout.SelectedIndex)]; Monitors = @($mons | Select-Object -First $n)
            Share = $shares[[Math]::Max(0, $share.SelectedIndex)]; Fit = $(if ($fit.SelectedIndex -eq 1) { '16:9' } else { 'fill' }); Looks = $looks; Pads = $pads }
    }
    # Each row's controller: its pad's name (lit while its A is held), "press A", keyboard + mouse, or not plugged in.
    $showPads = {
        $n = 2; foreach ($r in $count) { if ($r.Checked) { $n = [int]$r.Tag } }
        for ($p = 1; $p -le 4; $p++) {
            $l = $rows[$p - 1].Pad; $k = "$($padState.Claims[$p - 1])"
            $l.ForeColor = [System.Drawing.SystemColors]::ControlText; $l.BackColor = [System.Drawing.SystemColors]::Control
            if ($p -eq 1 -and $kb.Checked) { $l.Text = 'Keyboard + mouse'; continue }
            if (-not $reader) { $l.Text = "controller $p (as plugged in)"; continue }
            if (-not $k) { $l.Text = $(if ($p -le $n) { 'press A' } else { '' }); continue }
            $pad = @($padState.List | Where-Object { (ConvertTo-KitLocalPadText $_.Key) -eq $k } | Select-Object -First 1)
            if ($pad) {
                $l.Text = $(if ($pad[0].Name) { "$($pad[0].Name)" } else { "controller $($pad[0].Order)" })
                $l.BackColor = $(if ($pad[0].A) { [System.Drawing.Color]::LimeGreen } else { [System.Drawing.Color]::PaleGreen })
            } else { $l.Text = 'not plugged in'; $l.ForeColor = [System.Drawing.Color]::Firebrick }
        }
    }
    # (every 100 ms: an A pressed on a controller no player has claims it for the first player without one, player 1 first
    # unless keyboard; a row whose claimed pad is not plugged in counts as without one)
    $padTick = {
        if (-not $reader) { return }
        try { $padState.List = @($script:KitLocalPadSdl.Poll()) } catch { return }
        $padState.Plugged = @($padState.List | ForEach-Object { $_.Key })
        $plugged = @($padState.List | ForEach-Object { ConvertTo-KitLocalPadText $_.Key })
        $changed = $false
        $n = 2; foreach ($r in $count) { if ($r.Checked) { $n = [int]$r.Tag } }
        foreach ($pd in $padState.List) {
            $k = ConvertTo-KitLocalPadText $pd.Key
            $was = [bool]$padState.Held[$k]; $padState.Held[$k] = [bool]$pd.A
            if (-not $pd.A -or $was -or ($padState.Claims -contains $k) -or $mode.SelectedIndex -eq 1) { continue }
            for ($p = 1; $p -le $n; $p++) {
                if ($p -eq 1 -and $kb.Checked) { continue }
                $c = "$($padState.Claims[$p - 1])"
                if (-not $c -or $plugged -notcontains $c) { $padState.Claims[$p - 1] = $k; $changed = $true; break }
            }
        }
        $sig = $plugged -join ','
        if ($sig -ne $padState.Sig) { $padState.Sig = $sig; $changed = $true }
        if ($changed) { & $refresh } else { & $showPads }
    }
    $refresh = {
        $c = & $read
        $state.Choice = $c
        for ($p = 1; $p -le 4; $p++) { $on = $p -le $c.Players; foreach ($k in 'Label', 'Name', 'Color', 'Monitor', 'Pad') { $rows[$p - 1][$k].Enabled = $on } }
        # (split screen: one game reads every controller its own way; no claim)
        foreach ($x in $kb, $again) { $x.Enabled = -not $c.Split }
        & $showPads
        # (split screen: one game; only player 1's monitor applies, side/stacked/quarters/fit are the game's own views)
        foreach ($x in $layout, $share, $fit) { $x.Enabled = -not $c.Split }
        for ($p = 2; $p -le 4; $p++) { if ($c.Split) { $rows[$p - 1].Monitor.Enabled = $false } }
        $state.Plan = (Get-KitLocalSetupPlan $Monitors $c -V4:$c.V4).Plan   # (the start's own plan: local-coop.ps1)
        $probs = @($state.Plan.Problems)
        if ($reader -and -not $c.Split) { $probs += @((Get-KitLocalPadAssign $c.Pads $padState.Plugged $c.Players).Problems) }
        $lines = @()
        if ($c.V4) { $lines += 'Longshot 4: a game for each player (no split screen).' }
        if ($c.Split) { $lines += "Split screen: one game for $($c.Players) players, full screen on player 1's monitor." }
        $lines += @($state.Plan.Notes)
        $notes.Text = ($lines -join ' ')
        if (-not $state.First) {
            $why.Text = if ($probs) { "Check before starting: $($probs -join ' ')" } else { 'Start (Enter) opens the games as the picture shows. Start alone (Esc) = just you.' }
        }
        $state.First = $false
        $pic.Invalidate()
    }
    $pic.Add_Paint({
        param($s, $e)
        if (-not $state.Plan) { return }
        $g = $e.Graphics
        $g.SmoothingMode = 'AntiAlias'
        $pv = Get-KitLocalPreviewBoxes $Monitors $state.Plan $pic.ClientSize.Width $pic.ClientSize.Height
        $mf = New-Object System.Drawing.Font('Segoe UI', 8)
        foreach ($m in $pv.Monitors) {
            $b = $m.Box
            $g.FillRectangle([System.Drawing.Brushes]::Black, $b[0], $b[1], $b[2], $b[3])
            $g.DrawRectangle([System.Drawing.Pens]::Gray, $b[0], $b[1], $b[2], $b[3])
            $g.DrawString((Get-KitLocalMonitorLabel ($Monitors | Where-Object { $_.Index -eq $m.Index } | Select-Object -First 1)), $mf, [System.Drawing.Brushes]::Gray, $b[0] + 3, $b[1] + $b[3] - 16)
        }
        $bf = New-Object System.Drawing.Font('Segoe UI', 14, [System.Drawing.FontStyle]::Bold)
        foreach ($sl in $pv.Players) {
            $b = $sl.Box
            $look = @($state.Choice.Looks)[$sl.Player - 1]
            $cn = if ($look -and $look.Color) { "$($look.Color)" } else { $script:KitLocalSetupBoxColors[$sl.Player - 1] }
            $col = [System.Drawing.Color]::FromName($cn); if (-not $col.IsKnownColor) { $col = [System.Drawing.Color]::SeaGreen }
            $br = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(170, $col))
            $g.FillRectangle($br, $b[0] + 2, $b[1] + 2, [Math]::Max(1, $b[2] - 4), [Math]::Max(1, $b[3] - 4))
            $g.DrawRectangle([System.Drawing.Pens]::White, $b[0] + 2, $b[1] + 2, [Math]::Max(1, $b[2] - 4), [Math]::Max(1, $b[3] - 4))
            $t = if ($state.Choice.Split) { "P1-P$($state.Choice.Players)" } else { "P$($sl.Player)" }
            if ($sl.Free) { $t += ' (free)' }
            $g.DrawString($t, $bf, [System.Drawing.Brushes]::White, $b[0] + 6, $b[1] + 4)
            $br.Dispose()
        }
        $bf.Dispose(); $mf.Dispose()
    })
    foreach ($r in $count) { $r.Add_CheckedChanged($refresh) }
    foreach ($x in $mode, $layout, $share, $fit) { $x.Add_SelectedIndexChanged($refresh) }
    foreach ($row in $rows) { $row.Color.Add_SelectedIndexChanged($refresh); $row.Monitor.Add_SelectedIndexChanged($refresh) }
    $kb.Add_CheckedChanged({ if ($kb.Checked) { $padState.Claims[0] = '' }; & $refresh })
    $again.Add_Click({ $padState.Claims = @('', '', '', ''); $padState.Held = @{}; & $refresh })
    $timer = New-Object System.Windows.Forms.Timer; $timer.Interval = 100
    $timer.Add_Tick($padTick)
    if ($reader) { $timer.Start() }
    # (in front: a window from a console process otherwise opens behind the console)
    $f.Add_Shown({ $f.TopMost = $true; $f.Activate(); $f.TopMost = $false; $go.Focus() })
    & $refresh
    $state.First = $false
    try { $res = $f.ShowDialog() } finally { $timer.Stop(); $timer.Dispose(); Close-KitLocalPadReader }   # (no pad held open past the window)
    $c = $state.Choice
    $f.Dispose()
    if ("$res" -ne 'OK' -or -not $c) { return $null }
    return $c
}
