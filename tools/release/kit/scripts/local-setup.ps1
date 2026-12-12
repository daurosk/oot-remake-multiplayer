# The local co-op setup window (design-local-coop-layouts phase 2): before any game opens, the players choose how many
# play on this PC, a game each or split screen, the layout (with a picture of their monitors), which monitor each
# player's game goes on, the picture's shape, and each player's name and tunic colour. Start (Enter) saves every key in
# the kit's coop-options.ini (local-coop.ps1 Save-KitLocalSetup); Start alone (Esc) = 1 game, as before. Saved setups (row
# R4): up to 3 named setups to pick, Save as or Delete (local_preset_N, local-coop.ps1 Save-KitLocalPreset). Dot-sourced by
# local-coop.ps1 Invoke-KitLocalSetup when it is needed (a test may define its own Show-KitLocalSetup first). Needs
# local-coop.ps1 (Get-KitLocalPlan, Get-KitLocalMonitors, $script:KitLocalLayoutWords).

# Tunic colours a player can pick (the kit's coop.ini color names; '' = keep what that player has).
$script:KitLocalSetupColors = @('red', 'orange', 'yellow', 'green', 'cyan', 'blue', 'purple', 'pink', 'white', 'black', 'brown', 'gray')
# (the boxes' colours in the picture when a player keeps their own colour)
$script:KitLocalSetupBoxColors = @('green', 'red', 'blue', 'purple')

# The picture: every monitor and every player's window scaled into a $Width x $Height panel ($Pad pixels around).
# Pure. @{ Scale; Monitors = per monitor @{ Index; Box = [x, y, w, h] }; Players = per slot @{ Player; Monitor; Box;
# Free; Full (the plan's: full screen); Alone (the only game on its monitor) } }. A free slot (no place) is drawn as a small box in the middle of its monitor, marked Free.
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
        $alone = @(@($Plan.Slots) | Where-Object { $_ -and $_.Monitor -eq $sl.Monitor }).Count -eq 1
        if ($sl.Rect) { $ps += , @{ Player = $sl.Player; Monitor = $sl.Monitor; Box = (& $box $sl.Rect[0] $sl.Rect[1] $sl.Rect[2] $sl.Rect[3]); Free = $false; Full = [bool]$sl.Full; Alone = $alone } }
        else {
            $r = $sl.Screen
            $ps += , @{ Player = $sl.Player; Monitor = $sl.Monitor; Free = $true; Full = $false; Alone = $alone
                Box = (& $box ($r[0] + $r[2] * (0.1 + 0.15 * ($sl.Player - 1))) ($r[1] + $r[3] * (0.1 + 0.15 * ($sl.Player - 1))) ($r[2] * 0.4) ($r[3] * 0.4)) }
        }
    }
    return @{ Scale = $s; Monitors = $mons; Players = $ps }
}

# The window. $Start: Get-KitLocalSetupStart's choice (pre-filled). $Problems: why it opened (said at its top until a
# change). $Monitors: tests / a list instead of Windows'. Returns the chosen @{ Players; Split; Layout; Monitors (device
# names per player, '' = chosen for them); Full (per player full | window | '' = auto: local_full); Share; Fit; Looks; Pads (local-pads.ps1) } on Start, $null on Start alone / closed. Throws when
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
    $f.ClientSize = New-Object System.Drawing.Size(832, 640)
    $f.FormBorderStyle = 'FixedDialog'; $f.MaximizeBox = $false; $f.MinimizeBox = $false
    $f.StartPosition = 'CenterScreen'
    $f.KeyPreview = $true
    $font = New-Object System.Drawing.Font('Segoe UI', 9)
    $f.Font = $font
    $y = 12
    $add = { param($c) $f.Controls.Add($c); $c }
    $label = { param([string]$t, [int]$x, [int]$yy, [int]$w = 200) $l = New-Object System.Windows.Forms.Label; $l.Text = $t; $l.AutoSize = $false; $l.SetBounds($x, $yy + 3, $w, 20); [void](& $add $l); $l }
    $combo = { param([int]$x, [int]$yy, [int]$w, [string[]]$items) $c = New-Object System.Windows.Forms.ComboBox; $c.DropDownStyle = 'DropDownList'; $c.SetBounds($x, $yy, $w, 24); foreach ($i in $items) { [void]$c.Items.Add($i) }; [void](& $add $c); $c }

    $why = & $label '' 12 $y 808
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
    [void](& $label 'Name (empty = keep)' 100 $y 124); [void](& $label 'Tunic' 228 $y 90); [void](& $label 'Monitor' 326 $y 200)
    [void](& $label 'Screen' 534 $y 104)   # (local_full: when alone on a monitor; a shared monitor is always windows)
    [void](& $label 'Controller' 646 $y 174)
    $y += 22
    $monItems = @('Chosen for me') + @($Monitors | ForEach-Object { Get-KitLocalMonitorLabel $_ })
    # (phase 3, local-pads.ps1: each row's controller. Values: '' = press A (else the next free one at the start),
    # 'keyboard' (player 1), a pad's key; no list (no SDL in the game folder): controller 1-4 by number, claim by order)
    # (Longshot 4: the keys as its builder hands the pads to each game, no path: local-pads.ps1 KitPads.BuilderBase)
    $pads = Get-KitLocalPads $Kit
    $padState = @{ Pads = $pads; Values = @(); Held = @{}; Count = $(if ($null -ne $pads) { @($pads).Count } else { -1 }); Tick = 0 }
    $padItems = {
        param([int]$p)
        $items = @('Press A or B on your controller'); $vals = @('')
        if ($p -eq 1) { $items += 'Keyboard + mouse'; $vals += 'keyboard' }
        if ($null -ne $padState.Pads) {
            $k = 0
            foreach ($pd in @($padState.Pads)) { $k++; $items += "Controller ${k}: $(if ($pd.Name) { $pd.Name } else { 'controller' })"; $vals += "$($pd.Key)" }
        } else {
            foreach ($k in 1..4) { $items += "Controller $k (as plugged in)"; $vals += "$k" }
        }
        @{ Items = $items; Values = $vals }
    }
    $fillPad = {
        param($row, [int]$p, [string]$want)
        $pi = & $padItems $p
        $row.Pad.Items.Clear(); foreach ($i in $pi.Items) { [void]$row.Pad.Items.Add($i) }
        $row.PadValues = $pi.Values
        $at = [Array]::IndexOf([string[]]$pi.Values, "$want".ToLowerInvariant())
        if ($at -lt 0 -and "$want" -match '^[1-8]$' -and $null -ne $padState.Pads -and [int]$want -le @($padState.Pads).Count) { $at = [Array]::IndexOf([string[]]$pi.Values, "$(@($padState.Pads)[[int]$want - 1].Key)") }
        $row.Pad.SelectedIndex = [Math]::Max(0, $at)
    }
    $screenValues = @('', 'full', 'window')
    $rows = @()
    for ($p = 1; $p -le 4; $p++) {
        $pl = & $label "Player $p" 12 $y 80
        $nm = New-Object System.Windows.Forms.TextBox; $nm.SetBounds(100, $y, 120, 24); $nm.MaxLength = 16
        $look = @($Start.Looks)[$p - 1]; if ($look) { $nm.Text = "$($look.Name)" }
        [void](& $add $nm)
        $co = & $combo 228 $y 90 (@('(keep)') + $script:KitLocalSetupColors)
        $ci = if ($look -and $look.Color) { [Array]::IndexOf($script:KitLocalSetupColors, "$($look.Color)") + 1 } else { 0 }; $co.SelectedIndex = [Math]::Max(0, $ci)
        $mo = & $combo 326 $y 200 $monItems
        $spec = if (@($Start.Monitors).Count -ge $p) { "$(@($Start.Monitors)[$p - 1])" } else { '' }
        $m = if ($spec) { Find-KitLocalMonitor $Monitors $spec } else { $null }
        $mo.SelectedIndex = if ($m) { [int]$m.Index } else { 0 }
        $sc = & $combo 534 $y 104 @('Auto', 'Full screen', 'Window')
        $sv = if (@($Start.Full).Count -ge $p) { "$(@($Start.Full)[$p - 1])".Trim().ToLowerInvariant() } else { '' }
        $sc.SelectedIndex = [Math]::Max(0, [Array]::IndexOf([string[]]$screenValues, $sv))
        $pa = & $combo 646 $y 174 @()
        $row = @{ Label = $pl; Name = $nm; Color = $co; Monitor = $mo; Screen = $sc; ScreenValues = $screenValues; Pad = $pa; PadValues = @() }
        & $fillPad $row $p $(if (@($Start.Pads).Count -ge $p) { "$(@($Start.Pads)[$p - 1])" } else { '' })
        $rows += , $row
        $y += 28
    }
    $y += 6
    $pic = New-Object System.Windows.Forms.Panel; $pic.SetBounds(12, $y, 808, 190); $pic.BackColor = [System.Drawing.Color]::FromArgb(32, 32, 36)
    [void](& $add $pic)
    $y += 196
    $notes = & $label '' 12 $y 808; $notes.Height = 40; $notes.ForeColor = [System.Drawing.Color]::DimGray
    $go = New-Object System.Windows.Forms.Button; $go.Text = 'Start'; $go.SetBounds(612, 596, 100, 30); [void](& $add $go)
    $alone = New-Object System.Windows.Forms.Button; $alone.Text = 'Start alone'; $alone.SetBounds(720, 596, 100, 30); [void](& $add $alone)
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
        @{ Players = $n; V4 = [bool]$Start.V4; Split = (($mode.SelectedIndex -eq 1) -and -not $Start.V4); Layout = $keys[[Math]::Max(0, $layout.SelectedIndex)]; Monitors = @($mons | Select-Object -First $n)
            Full = @(for ($p = 1; $p -le $n; $p++) { $rw = $rows[$p - 1]; "$(@($rw.ScreenValues)[[Math]::Max(0, $rw.Screen.SelectedIndex)])" })
            Share = $shares[[Math]::Max(0, $share.SelectedIndex)]; Fit = $(if ($fit.SelectedIndex -eq 1) { '16:9' } else { 'fill' }); Looks = $looks
            Pads = @(for ($p = 1; $p -le $n; $p++) { $rw = $rows[$p - 1]; "$(@($rw.PadValues)[[Math]::Max(0, $rw.Pad.SelectedIndex)])" }) }
    }
    $refresh = {
        $c = & $read
        $state.Choice = $c
        for ($p = 1; $p -le 4; $p++) { $on = $p -le $c.Players; foreach ($k in 'Label', 'Name', 'Color', 'Monitor', 'Screen', 'Pad') { $rows[$p - 1][$k].Enabled = $on } }
        # (split screen: one game; only player 1's monitor applies, side/stacked/quarters/fit are the game's own views)
        foreach ($x in $layout, $share, $fit) { $x.Enabled = -not $c.Split }
        for ($p = 2; $p -le 4; $p++) { if ($c.Split) { $rows[$p - 1].Monitor.Enabled = $false } }
        # (Screen: split screen is one game with its own full screen; free: F11 in the game)
        if ($c.Split -or $c.Layout -eq 'free') { foreach ($rw in $rows) { $rw.Screen.Enabled = $false } }
        $state.Plan = (Get-KitLocalSetupPlan $Monitors $c -V4:$c.V4).Plan   # (the start's own plan: local-coop.ps1)
        $lines = @()
        if ($c.V4) { $lines += 'Longshot 4: a game for each player (no split screen).' }
        if ($c.Split) { $lines += "Split screen: one game for $($c.Players) players, full screen on player 1's monitor." }
        $lines += @($state.Plan.Notes)
        $notes.Text = ($lines -join ' ')
        if (-not $state.First) {
            $all = @(@($state.Plan.Problems) + @(Get-KitLocalPadProblems $c.Players @($c.Pads) $padState.Pads))
            $why.Text = if ($all) { "Check before starting: $($all -join ' ')" } else { 'Start (Enter) opens the games as the picture shows. Start alone (Esc) = just you.' }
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
            if ($sl.Free) { $t += ' (free)' } elseif ($sl.Full) { $t += ' full screen' } elseif ($sl.Alone -and -not $state.Choice.Split) { $t += ' window' }
            $g.DrawString($t, $bf, [System.Drawing.Brushes]::White, $b[0] + 6, $b[1] + 4)
            $br.Dispose()
        }
        $bf.Dispose(); $mf.Dispose()
    })
    foreach ($r in $count) { $r.Add_CheckedChanged($refresh) }
    foreach ($x in $mode, $layout, $share, $fit) { $x.Add_SelectedIndexChanged($refresh) }
    foreach ($row in $rows) { $row.Color.Add_SelectedIndexChanged($refresh); $row.Monitor.Add_SelectedIndexChanged($refresh); $row.Screen.Add_SelectedIndexChanged($refresh); $row.Pad.Add_SelectedIndexChanged($refresh) }
    # (phase 3: A or B (South or East) on a controller. A controller nobody has goes to the first row still on "Press A or B"; a row whose
    # controller's A is held lights up. Plugged in or out: the lists again, each row keeping its controller.)
    $timer = New-Object System.Windows.Forms.Timer
    $timer.Interval = 100
    $timer.Add_Tick({
        if ($null -eq $padState.Pads) { return }
        $now = Get-KitLocalPads $Kit
        if ($null -eq $now) { return }
        if (@($now).Count -ne $padState.Count) {
            $keep = @(foreach ($rw in $rows) { "$(@($rw.PadValues)[[Math]::Max(0, $rw.Pad.SelectedIndex)])" })
            $padState.Pads = $now; $padState.Count = @($now).Count
            for ($p = 1; $p -le 4; $p++) { & $fillPad $rows[$p - 1] $p $keep[$p - 1] }
            & $refresh
        }
        $c = $state.Choice
        foreach ($pd in @($now)) {
            $k = "$($pd.Key)"
            $was = [bool]$padState.Held[$k]; $padState.Held[$k] = [bool]$pd.A
            if (-not $pd.A -or $was) { continue }
            $mine = $false
            for ($p = 1; $p -le $c.Players; $p++) { if ("$(@($rows[$p - 1].PadValues)[$rows[$p - 1].Pad.SelectedIndex])" -eq $k) { $mine = $true } }
            if ($mine) { continue }
            for ($p = 1; $p -le $c.Players; $p++) {
                $rw = $rows[$p - 1]
                if ($rw.Pad.SelectedIndex -eq 0) { $rw.Pad.SelectedIndex = [Array]::IndexOf([string[]]$rw.PadValues, $k); break }
            }
        }
        for ($p = 1; $p -le 4; $p++) {
            $rw = $rows[$p - 1]; $v = "$(@($rw.PadValues)[[Math]::Max(0, $rw.Pad.SelectedIndex)])"
            $lit = $v -and [bool]$padState.Held[$v]
            $rw.Label.BackColor = if ($lit) { [System.Drawing.Color]::LightGreen } else { [System.Drawing.Color]::Transparent }
        }
    })
    if ($null -ne $padState.Pads) { $timer.Start() }
    # (row R4, issue #361: named setups, coop-options.ini local_preset_1..3 (local-coop.ps1 Get-KitLocalPresets,
    # Save-KitLocalPreset, Remove-KitLocalPreset). Picking one fills the window; Save as keeps the window's setup under the
    # typed name (the same name: replaced); Delete takes it out. Only Save as and Delete write; Start saves the last setup as before.)
    [void](& $label 'Saved setups:' 12 598 86)
    $presetBox = New-Object System.Windows.Forms.ComboBox; $presetBox.DropDownStyle = 'DropDown'; $presetBox.MaxLength = 20
    $presetBox.SetBounds(100, 600, 170, 24); [void](& $add $presetBox)
    $saveAs = New-Object System.Windows.Forms.Button; $saveAs.Text = 'Save as'; $saveAs.SetBounds(276, 596, 80, 30); [void](& $add $saveAs)
    $del = New-Object System.Windows.Forms.Button; $del.Text = 'Delete'; $del.SetBounds(362, 596, 70, 30); [void](& $add $del)
    $tip = New-Object System.Windows.Forms.ToolTip
    $tip.SetToolTip($presetBox, "Pick a saved setup to fill this window with it, or type a name and press Save as (up to $($script:KitLocalPresetMax) setups).")
    $presetState = @{ Loading = $false }
    $fillPresets = {
        param([string]$Text)
        $presetState.Loading = $true
        $presetBox.Items.Clear(); foreach ($p in @(Get-KitLocalPresets $Kit)) { [void]$presetBox.Items.Add($p.Name) }
        $presetBox.Text = $Text
        $presetState.Loading = $false
    }
    $presetBox.Add_SelectedIndexChanged({
        if ($presetState.Loading -or $presetBox.SelectedIndex -lt 0) { return }
        $p = Find-KitLocalPreset $Kit "$($presetBox.SelectedItem)"
        if (-not $p) { return }
        $c = $p.Choice
        foreach ($r in $count) { if ([int]$r.Tag -eq [int]$c.Players) { $r.Checked = $true } }
        if (-not $Start.V4) { $mode.SelectedIndex = if ($c.Split) { 1 } else { 0 } }
        $layout.SelectedIndex = [Math]::Max(0, [Array]::IndexOf($keys, "$($c.Layout)"))
        $share.SelectedIndex = [Math]::Max(0, [Array]::IndexOf($shares, "$($c.Share)"))
        $fit.SelectedIndex = if ("$($c.Fit)" -eq '16:9') { 1 } else { 0 }
        for ($q = 1; $q -le 4; $q++) {
            $spec = if (@($c.Monitors).Count -ge $q) { "$(@($c.Monitors)[$q - 1])" } else { '' }
            $m = if ($spec) { Find-KitLocalMonitor $Monitors $spec } else { $null }
            $rows[$q - 1].Monitor.SelectedIndex = if ($m) { [int]$m.Index } else { 0 }
            $rows[$q - 1].Screen.SelectedIndex = [Math]::Max(0, [Array]::IndexOf([string[]]$screenValues, $(if (@($c.Full).Count -ge $q) { "$(@($c.Full)[$q - 1])" } else { '' })))
            if (-not $Start.V4 -and $c.ContainsKey('Pads')) { & $fillPad $rows[$q - 1] $q $(if (@($c.Pads).Count -ge $q) { "$(@($c.Pads)[$q - 1])" } else { '' }) }
        }
        & $refresh
        $why.Text = "Setup '$($p.Name)' loaded. $($why.Text)"
    })
    $saveAs.Add_Click({
        $r = Save-KitLocalPreset $Kit $presetBox.Text $state.Choice
        if ($r.Error) { $why.Text = $r.Error; return }
        & $fillPresets $r.Name
        $why.Text = "Saved as '$($r.Name)'. Next time pick it in Saved setups. Start (Enter) opens the games as the picture shows."
    })
    $del.Add_Click({
        $n = "$($presetBox.Text)"
        $r = Remove-KitLocalPreset $Kit $n
        if ($r.Error) { $why.Text = $r.Error }
        elseif ($r.Removed) { & $fillPresets ''; $why.Text = "Setup '$($r.Name)' deleted. To keep it after all: type '$($r.Name)' and Save as (the window still shows it)." }
        else { $why.Text = 'Pick a saved setup in the list to delete it.' }
    })
    # (Enter while typing a name = Save as, not Start)
    $presetBox.Add_Enter({ $f.AcceptButton = $saveAs })
    $presetBox.Add_Leave({ $f.AcceptButton = $go })
    & $fillPresets ''
    # (in front: a window from a console process otherwise opens behind the console)
    $f.Add_Shown({ $f.TopMost = $true; $f.Activate(); $f.TopMost = $false; $go.Focus() })
    & $refresh
    $state.First = $false
    $res = $f.ShowDialog()
    $timer.Stop(); $timer.Dispose()
    Close-KitLocalPadSdl   # (the games open the controllers next)
    $c = $state.Choice
    $f.Dispose()
    if ("$res" -ne 'OK' -or -not $c) { return $null }
    return $c
}
