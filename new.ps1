Add-Type -AssemblyName System.Windows.Forms,System.Drawing
$f = New-Object Windows.Forms.Form -Property @{Text='Arduino Nano Complete Hardware & Pin Diagnostic Multimeter';Size='1050,160';StartPosition='CenterScreen';TopMost=$true;BackColor='Black'}
$lbl = New-Object Windows.Forms.Label -Property @{Dock='Fill';ForeColor='Yellow';Font=New-Object Drawing.Font('Consolas',12,[Drawing.FontStyle]::Bold);TextAlign='MiddleCenter';Text='Searching for COM5...'}
$f.Controls.Add($lbl)

$script:p = $null

$t = New-Object Windows.Forms.Timer -Property @{Interval=100}
$t.Add_Tick({
    if ($null -eq $script:p -or -not $script:p.IsOpen) {
        $lbl.ForeColor = 'Yellow'
        $lbl.Text = 'Disconnected - Waiting for Nano on COM5...'
        try {
            if ($null -ne $script:p) { $script:p.Dispose() }
            $script:p = New-Object IO.Ports.SerialPort COM5,115200,None,8,one
            $script:p.DtrEnable = $true
            $script:p.ReadTimeout = 50
            $script:p.Open()
            $lbl.ForeColor = 'Lime'
            $lbl.Text = 'Connected! Running diagnostics...'
        } catch {
            $script:p = $null
        }
        return
    }

    try {
        while ($script:p.BytesToRead -gt 0) {
            $l = $script:p.ReadLine().Trim()
            if ($l.StartsWith("Pin:")) {
                $lbl.ForeColor = 'Lime'
                $lbl.Text = $l
            }
        }
    } catch [TimeoutException] {
    } catch {
        try { $script:p.Close(); $script:p.Dispose() } catch {}
        $script:p = $null
    }
})

$f.Add_FormClosing({
    $t.Stop()
    if ($null -ne $script:p) {
        try { if ($script:p.IsOpen) { $script:p.Close() }; $script:p.Dispose() } catch {}
    }
})

$t.Start()
[void]$f.ShowDialog()
