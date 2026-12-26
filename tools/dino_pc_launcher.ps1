# SPDX-License-Identifier: GPL-3.0-only
param(
    [string]$Root = ''
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

Add-Type -AssemblyName System.Windows.Forms
Add-Type -AssemblyName System.Drawing
[System.Windows.Forms.Application]::EnableVisualStyles()

if ([string]::IsNullOrWhiteSpace($Root)) {
    $rootDir = Split-Path -Parent $PSScriptRoot
} else {
    $rootDir = $Root.Trim('"', ' ', '\', '/')
}
$exePath = Join-Path $rootDir 'build\dino\dino.exe'
$romZip1 = Join-Path $rootDir 'rom\dino_zipdir\dino.zip'
$romZip2 = Join-Path $rootDir 'rom\dino.zip'
$romRel = if (Test-Path $romZip1) { 'rom\dino_zipdir\dino.zip' } elseif (Test-Path $romZip2) { 'rom\dino.zip' } else { 'rom\dino' }
$workDir = Join-Path $rootDir 'work\dino'
if (-not (Test-Path $workDir)) { New-Item -ItemType Directory -Path $workDir -Force | Out-Null }
$prefsPath = Join-Path $workDir 'pc_online_launcher.json'

# Load saved preferences
$script:rosterDD = $true
$script:delayIdx = 1  # 1 frame default for online smoothness
$script:relayIdx = 0  # Auto punch + TURN fallback
$script:lastCode = ''
if (Test-Path $prefsPath) {
    try {
        $saved = Get-Content -Path $prefsPath -Raw -Encoding UTF8 | ConvertFrom-Json
        if ($null -ne $saved.rosterDD) { $script:rosterDD = [bool]$saved.rosterDD }
        if ($null -ne $saved.delayIdx) { $script:delayIdx = [Math]::Max(0, [Math]::Min(5, [int]$saved.delayIdx)) }
        if ($null -ne $saved.relayIdx) { $script:relayIdx = [Math]::Max(0, [Math]::Min(2, [int]$saved.relayIdx)) }
        if ($null -ne $saved.lastCode) { $script:lastCode = [string]$saved.lastCode }
    } catch {}
}

function Save-Prefs {
    try {
        $obj = @{
            rosterDD = $script:rosterDD
            delayIdx = $script:delayIdx
            relayIdx = $script:relayIdx
            lastCode = $script:lastCode
        }
        $obj | ConvertTo-Json | Set-Content -Path $prefsPath -Encoding UTF8
    } catch {}
}

function Get-LanIp {
    try {
        $all = @([System.Net.Dns]::GetHostAddresses([System.Net.Dns]::GetHostName()) |
            Where-Object {
                if ($_.AddressFamily -ne [System.Net.Sockets.AddressFamily]::InterNetwork) { return $false }
                $b = $_.GetAddressBytes()
                if ($b[0] -eq 127) { return $false }
                if ($b[0] -eq 169 -and $b[1] -eq 254) { return $false }
                if ($b[0] -eq 198 -and $b[1] -eq 18) { return $false }
                return $true
            })
        $homeIps = @($all | Where-Object {
            $b = $_.GetAddressBytes()
            ($b[0] -eq 192 -and $b[1] -eq 168) -or ($b[0] -eq 10)
        })
        if ($homeIps.Count -gt 0) { return $homeIps[0].IPAddressToString }
        if ($all.Count -gt 0) { return $all[0].IPAddressToString }
    } catch {}
    return '127.0.0.1'
}

function Normalize-Target([string]$raw) {
    $s = ($raw -replace '\s+', '').Trim()
    if ([string]::IsNullOrEmpty($s)) { return @{ ok = $false; err = '请输入六位房间码或局域网 IP 地址。' } }
    if ($s.Contains('.') -or $s.Contains(':')) {
        return @{ ok = $true; value = $s }
    }
    $code = ($s -replace '-', '').ToUpperInvariant()
    if ($code -notmatch '^[23456789ABCDEFGHJKMNPQRSTUVWXYZ]{6}$') {
        return @{ ok = $false; err = '房间码应为 6 位有效字母/数字（不含 0/1/I/L/O），或直接输入局域网 IP。' }
    }
    return @{ ok = $true; value = ($code.Substring(0, 3) + '-' + $code.Substring(3)) }
}

function Quote-Arg([string]$a) {
    if ($a -match '[\s"]') {
        return '"' + ($a -replace '"', '\"') + '"'
    }
    return $a
}

function Launch-Dino([int]$hostSize, [string]$joinTarget) {
    if (-not (Test-Path $exePath)) {
        [System.Windows.Forms.MessageBox]::Show(
            "未找到游戏程序：`n$exePath",
            '恐龙快打联机启动器',
            [System.Windows.Forms.MessageBoxButtons]::OK,
            [System.Windows.Forms.MessageBoxIcon]::Error
        ) | Out-Null
        return
    }
    $features = if ($script:rosterDD) { 'jimmy_dd,free_play,skip_intro' } else { '-jimmy_dd,free_play,skip_intro' }
    if ($hostSize -eq 2 -or $hostSize -eq 3) {
        $features += ",online_match_players=$($hostSize - 2)"
    }
    $argsList = New-Object System.Collections.Generic.List[string]
    $argsList.Add('--rom');      $argsList.Add($romRel)
    $argsList.Add('--eeprom');   $argsList.Add('work\dino\eeprom.bin')
    $argsList.Add('--settings'); $argsList.Add('work\dino\settings.ini')
    $argsList.Add('--features'); $argsList.Add($features)
    $argsList.Add('--scale');    $argsList.Add('3')

    if ($hostSize -gt 0 -or -not [string]::IsNullOrEmpty($joinTarget)) {
        $argsList.Add('--net-people'); $argsList.Add('1')
        $argsList.Add('--net-delay');  $argsList.Add([string]$script:delayIdx)
        $relayVal = switch ($script:relayIdx) {
            1 { 'only' }
            2 { 'off' }
            default { 'on' }
        }
        $argsList.Add('--net-relay'); $argsList.Add($relayVal)
        if ($hostSize -gt 0) {
            $argsList.Add('--host')
        } else {
            $argsList.Add('--join')
            $argsList.Add($joinTarget)
        }
    }

    Save-Prefs
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $exePath
    $psi.WorkingDirectory = $rootDir
    $psi.Arguments = (($argsList | ForEach-Object { Quote-Arg $_ }) -join ' ')
    $psi.UseShellExecute = $false
    $psi.EnvironmentVariables['RECOMP_LANGUAGE'] = 'zh-CN'
    $psi.EnvironmentVariables['RECOMP_LOG'] = 'work\dino\netplay_last.log'

    try {
        [System.Diagnostics.Process]::Start($psi) | Out-Null
        $statusLabel.Text = if ($hostSize -gt 0) {
            "已启动 ${hostSize} 人房，窗口内将显示并自动复制六位房间码…"
        } elseif (-not [string]::IsNullOrEmpty($joinTarget)) {
            "正在连接房间：$joinTarget …"
        } else {
            '已启动单人游戏（游戏内按 Esc → 联机 也可随时开房 / 加入）'
        }
        $statusLabel.ForeColor = [System.Drawing.Color]::FromArgb(128, 232, 186)
    } catch {
        [System.Windows.Forms.MessageBox]::Show(
            "启动失败：$($_.Exception.Message)",
            '恐龙快打联机启动器',
            [System.Windows.Forms.MessageBoxButtons]::OK,
            [System.Windows.Forms.MessageBoxIcon]::Error
        ) | Out-Null
    }
}

# Colors matching DinoHome dark-arcade palette
$bgDark    = [System.Drawing.Color]::FromArgb(16, 22, 36)
$cardBg    = [System.Drawing.Color]::FromArgb(24, 33, 52)
$inputBg   = [System.Drawing.Color]::FromArgb(12, 16, 26)
$gold      = [System.Drawing.Color]::FromArgb(255, 206, 85)
$mint      = [System.Drawing.Color]::FromArgb(100, 226, 206)
$sky       = [System.Drawing.Color]::FromArgb(116, 196, 255)
$inkDark   = [System.Drawing.Color]::FromArgb(17, 24, 42)
$textMain  = [System.Drawing.Color]::FromArgb(242, 246, 255)
$textMuted = [System.Drawing.Color]::FromArgb(156, 174, 198)
$btnSlate  = [System.Drawing.Color]::FromArgb(40, 56, 86)

$form = New-Object System.Windows.Forms.Form
$form.Text = '恐龙快打 × 双截龙 — 电脑跨平台联机启动器'
$form.ClientSize = New-Object System.Drawing.Size(640, 448)
$form.StartPosition = 'CenterScreen'
$form.FormBorderStyle = 'FixedSingle'
$form.MaximizeBox = $false
$form.BackColor = $bgDark
$form.ForeColor = $textMain
$form.Font = New-Object System.Drawing.Font('Microsoft YaHei UI', 9.5)

function Make-Button([string]$text, [int]$x, [int]$y, [int]$w, [int]$h, [System.Drawing.Color]$bg, [System.Drawing.Color]$fg, [float]$fontSize = 11.0) {
    $b = New-Object System.Windows.Forms.Button
    $b.Text = $text
    $b.Location = New-Object System.Drawing.Point($x, $y)
    $b.Size = New-Object System.Drawing.Size($w, $h)
    $b.FlatStyle = 'Flat'
    $b.FlatAppearance.BorderSize = 1
    $b.FlatAppearance.BorderColor = [System.Drawing.Color]::FromArgb(74, 96, 134)
    $b.BackColor = $bg
    $b.ForeColor = $fg
    $b.Font = New-Object System.Drawing.Font('Microsoft YaHei UI', $fontSize, [System.Drawing.FontStyle]::Bold)
    $b.Cursor = [System.Windows.Forms.Cursors]::Hand
    return $b
}

# Header
$subTitle = New-Object System.Windows.Forms.Label
$subTitle.Text = '街 机 经 典  ·  P C  ↔  安 卓  跨 平 台 联 机'
$subTitle.Location = New-Object System.Drawing.Point(28, 18)
$subTitle.AutoSize = $true
$subTitle.ForeColor = $gold
$subTitle.Font = New-Object System.Drawing.Font('Microsoft YaHei UI', 9.5, [System.Drawing.FontStyle]::Bold)
$form.Controls.Add($subTitle)

$mainTitle = New-Object System.Windows.Forms.Label
$mainTitle.Text = '恐龙快打 × 双截龙'
$mainTitle.Location = New-Object System.Drawing.Point(24, 40)
$mainTitle.AutoSize = $true
$mainTitle.ForeColor = $textMain
$mainTitle.Font = New-Object System.Drawing.Font('Microsoft YaHei UI', 22, [System.Drawing.FontStyle]::Bold)
$form.Controls.Add($mainTitle)

# Roster toggle button (top right)
$rosterBtn = Make-Button '' 376 38 236 44 $btnSlate $textMain 10.5
$updateRosterBtn = {
    if ($script:rosterDD) {
        $rosterBtn.Text = '双截龙阵容 · 12 人  ⇄'
        $rosterBtn.BackColor = [System.Drawing.Color]::FromArgb(38, 72, 118)
        $rosterBtn.ForeColor = [System.Drawing.Color]::FromArgb(200, 234, 255)
    } else {
        $rosterBtn.Text = '原版阵容 · 4 人  ⇄'
        $rosterBtn.BackColor = [System.Drawing.Color]::FromArgb(52, 60, 78)
        $rosterBtn.ForeColor = $textMain
    }
}
& $updateRosterBtn
$rosterBtn.Add_Click({
    $script:rosterDD = -not $script:rosterDD
    & $updateRosterBtn
    Save-Prefs
})
$form.Controls.Add($rosterBtn)

# Primary action buttons card
$hostCard = New-Object System.Windows.Forms.Panel
$hostCard.Location = New-Object System.Drawing.Point(28, 102)
$hostCard.Size = New-Object System.Drawing.Size(584, 108)
$hostCard.BackColor = $cardBg
$form.Controls.Add($hostCard)

$hostLbl = New-Object System.Windows.Forms.Label
$hostLbl.Text = '快速开局 / 创建房间（每台设备一人，自动生成六位房间码并复制到剪贴板）'
$hostLbl.Location = New-Object System.Drawing.Point(16, 12)
$hostLbl.AutoSize = $true
$hostLbl.ForeColor = $textMuted
$hostCard.Controls.Add($hostLbl)

$btnSolo = Make-Button '单人游戏' 16 42 174 48 $gold $inkDark 12.0
$btnHost2 = Make-Button '创建双人房间' 205 42 174 48 $mint $inkDark 12.0
$btnHost3 = Make-Button '创建三人房间' 394 42 174 48 $sky $inkDark 12.0
$btnSolo.Add_Click({ Launch-Dino 0 '' })
$btnHost2.Add_Click({ Launch-Dino 2 '' })
$btnHost3.Add_Click({ Launch-Dino 3 '' })
$hostCard.Controls.AddRange(@($btnSolo, $btnHost2, $btnHost3))

# Join room card
$joinCard = New-Object System.Windows.Forms.Panel
$joinCard.Location = New-Object System.Drawing.Point(28, 224)
$joinCard.Size = New-Object System.Drawing.Size(584, 108)
$joinCard.BackColor = $cardBg
$form.Controls.Add($joinCard)

$joinLbl = New-Object System.Windows.Forms.Label
$joinLbl.Text = '加入好友房间（输入手机或电脑房主的 6 位房间码，或局域网 IP 地址，双方阵容需一致）'
$joinLbl.Location = New-Object System.Drawing.Point(16, 12)
$joinLbl.AutoSize = $true
$joinLbl.ForeColor = $textMuted
$joinCard.Controls.Add($joinLbl)

$codeBox = New-Object System.Windows.Forms.TextBox
$codeBox.Location = New-Object System.Drawing.Point(16, 44)
$codeBox.Size = New-Object System.Drawing.Size(316, 36)
$codeBox.BackColor = $inputBg
$codeBox.ForeColor = $gold
$codeBox.Font = New-Object System.Drawing.Font('Consolas', 15, [System.Drawing.FontStyle]::Bold)
$codeBox.BorderStyle = 'FixedSingle'
$codeBox.Text = $script:lastCode
$joinCard.Controls.Add($codeBox)

$btnPaste = Make-Button '粘贴' 344 42 84 40 $btnSlate $textMain 10.5
$btnPaste.Add_Click({
    try {
        $clip = [System.Windows.Forms.Clipboard]::GetText()
        if (-not [string]::IsNullOrWhiteSpace($clip)) {
            $codeBox.Text = ($clip -replace '\s+', '').Trim()
        }
    } catch {}
})
$joinCard.Controls.Add($btnPaste)

$btnJoin = Make-Button '加入房间' 438 42 130 40 ([System.Drawing.Color]::FromArgb(44, 152, 118)) $textMain 11.5
$doJoin = {
    $res = Normalize-Target $codeBox.Text
    if (-not $res.ok) {
        $statusLabel.Text = $res.err
        $statusLabel.ForeColor = [System.Drawing.Color]::FromArgb(255, 138, 128)
        return
    }
    $codeBox.Text = $res.value
    $script:lastCode = $res.value
    Launch-Dino 0 $res.value
}
$btnJoin.Add_Click($doJoin)
$codeBox.Add_KeyDown({
    if ($_.KeyCode -eq [System.Windows.Forms.Keys]::Enter) {
        $_.SuppressKeyPress = $true
        & $doJoin
    }
})
$joinCard.Controls.Add($btnJoin)

# Options row (input delay + relay mode + LAN IP)
$optY = 348
$delayLbl = New-Object System.Windows.Forms.Label
$delayLbl.Text = '输入延迟：'
$delayLbl.Location = New-Object System.Drawing.Point(28, ($optY + 4))
$delayLbl.AutoSize = $true
$delayLbl.ForeColor = $textMuted
$form.Controls.Add($delayLbl)

$delayCombo = New-Object System.Windows.Forms.ComboBox
$delayCombo.Location = New-Object System.Drawing.Point(100, $optY)
$delayCombo.Size = New-Object System.Drawing.Size(148, 28)
$delayCombo.DropDownStyle = 'DropDownList'
$delayCombo.BackColor = $cardBg
$delayCombo.ForeColor = $textMain
[void]$delayCombo.Items.AddRange(@('0 帧（极速/局域网）', '1 帧（推荐）', '2 帧（跨网稳）', '3 帧（高延迟）', '4 帧', '5 帧'))
$delayCombo.SelectedIndex = $script:delayIdx
$delayCombo.Add_SelectedIndexChanged({
    $script:delayIdx = $delayCombo.SelectedIndex
    Save-Prefs
})
$form.Controls.Add($delayCombo)

$relayLbl = New-Object System.Windows.Forms.Label
$relayLbl.Text = '穿透模式：'
$relayLbl.Location = New-Object System.Drawing.Point(268, ($optY + 4))
$relayLbl.AutoSize = $true
$relayLbl.ForeColor = $textMuted
$form.Controls.Add($relayLbl)

$relayCombo = New-Object System.Windows.Forms.ComboBox
$relayCombo.Location = New-Object System.Drawing.Point(340, $optY)
$relayCombo.Size = New-Object System.Drawing.Size(272, 28)
$relayCombo.DropDownStyle = 'DropDownList'
$relayCombo.BackColor = $cardBg
$relayCombo.ForeColor = $textMain
[void]$relayCombo.Items.AddRange(@('自动 UDP 穿透 + 中继备用（推荐）', '强制中继（复杂网络 / 严格 NAT）', '仅直连（禁用中继）'))
$relayCombo.SelectedIndex = $script:relayIdx
$relayCombo.Add_SelectedIndexChanged({
    $script:relayIdx = $relayCombo.SelectedIndex
    Save-Prefs
})
$form.Controls.Add($relayCombo)

# Footer LAN IP + status
$lanIp = Get-LanIp
$lanLabel = New-Object System.Windows.Forms.Label
$lanLabel.Text = "本机局域网 IP：$lanIp   |   提示：直接运行游戏后按 Esc → 联机 也可随时开房或加入"
$lanLabel.Location = New-Object System.Drawing.Point(28, 390)
$lanLabel.AutoSize = $true
$lanLabel.ForeColor = $textMuted
$lanLabel.Font = New-Object System.Drawing.Font('Microsoft YaHei UI', 8.5)
$form.Controls.Add($lanLabel)

$statusLabel = New-Object System.Windows.Forms.Label
$statusLabel.Text = '就绪：支持电脑 ↔ 手机（Dino-Mobile-CN-private.apk）2P / 3P 跨平台联机'
$statusLabel.Location = New-Object System.Drawing.Point(28, 414)
$statusLabel.Size = New-Object System.Drawing.Size(584, 24)
$statusLabel.ForeColor = $sky
$statusLabel.Font = New-Object System.Drawing.Font('Microsoft YaHei UI', 9.0)
$form.Controls.Add($statusLabel)

[void]$form.ShowDialog()
