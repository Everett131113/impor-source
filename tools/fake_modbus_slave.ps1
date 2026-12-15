# fake_modbus_slave.ps1 —— 假 Modbus TCP 从站，用来在没有真设备时验证采集器
# ---------------------------------------------------------------------------
# 为什么需要它：ethernet 设备不是随身带的。没有从站就没法证明采集器真的能读到
# 数据，"能连上"和"能读对"是两件事。
#
# 用法：
#   pwsh -File tools\fake_modbus_slave.ps1                       # 端口 15020，10 个寄存器
#   pwsh -File tools\fake_modbus_slave.ps1 -Port 502 -Registers 20
#   pwsh -File tools\fake_modbus_slave.ps1 -Serve 3               # 连续服务 3 次请求
#
# 验证：
#   另开一个窗口： apps\modbus_poll\modbus_poll.exe 127.0.0.1 15020 1 0 10 3
#
# 回的寄存器值（固定，方便核对）：
#   0=100  1=200  2=1000  3=-5(0xFFFB)  4..5=23.5 的 IEEE754(0x41BC 0x0000)
#   6=7    7=8    8=9     9=10
# 所以采集器输出里 地址4 的 f32(ABCD) 必须是 23.500。
# ---------------------------------------------------------------------------

param(
    [int]$Port = 15020,
    [int]$Registers = 10,
    [int]$Serve = 1,
    [int]$Unit = 1
)

$ErrorActionPreference = 'Stop'

function Build-RegisterBytes([int]$n) {
    $known = @(100, 200, 1000, 65531, 0x41BC, 0x0000, 7, 8, 9, 10)
    $bytes = New-Object System.Collections.Generic.List[byte]
    for ($i = 0; $i -lt $n; $i++) {
        $v = if ($i -lt $known.Count) { $known[$i] } else { $i * 10 }
        $bytes.Add([byte](($v -shr 8) -band 0xFF))
        $bytes.Add([byte]($v -band 0xFF))
    }
    return $bytes.ToArray()
}

$listener = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Any, $Port)
$listener.Start()
Write-Host "假 Modbus 从站已启动：0.0.0.0:$Port  寄存器 $Registers  单元 $Unit  服务 $Serve 次"
Write-Host "另开窗口运行： apps\modbus_poll\modbus_poll.exe 127.0.0.1 $Port $Unit 0 $Registers 3"

$served = 0
while ($served -lt $Serve) {
    $client = $listener.AcceptTcpClient()
    try {
        $stream = $client.GetStream()
        $stream.ReadTimeout = 5000

        # 读 12 字节请求：MBAP(7) + 功能码(1) + 起始(2) + 数量(2)
        $req = New-Object byte[] 12
        $got = 0
        while ($got -lt 12) {
            $k = $stream.Read($req, $got, 12 - $got)
            if ($k -le 0) { break }
            $got += $k
        }
        if ($got -lt 12) { continue }

        $fc = $req[7]
        $start = ($req[8] -shl 8) -bor $req[9]
        $count = ($req[10] -shl 8) -bor $req[11]
        $hex = ($req | ForEach-Object { $_.ToString('X2') }) -join ' '
        Write-Host "收到请求：$hex   (fc=$fc start=$start count=$count)"

        if ($fc -ne 3 -and $fc -ne 4) {
            # 异常响应：fc | 0x80, 异常码 01
            $resp = [byte[]](0x00, 0x01, 0x00, 0x00, 0x00, 0x03, [byte]$req[6], [byte]($fc -bor 0x80), 0x01)
        }
        elseif ($start + $count -gt $Registers) {
            # 异常码 02：非法数据地址
            $resp = [byte[]](0x00, 0x01, 0x00, 0x00, 0x00, 0x03, [byte]$req[6], [byte]($fc -bor 0x80), 0x02)
        }
        else {
            $all = Build-RegisterBytes $Registers
            $slice = New-Object byte[] ($count * 2)
            [Array]::Copy($all, $start * 2, $slice, 0, $count * 2)
            $len = 3 + $slice.Length
            $resp = New-Object byte[] (6 + $len)
            $resp[0] = 0x00; $resp[1] = 0x01
            $resp[2] = 0x00; $resp[3] = 0x00
            $resp[4] = [byte](($len -shr 8) -band 0xFF)
            $resp[5] = [byte]($len -band 0xFF)
            $resp[6] = [byte]$req[6]
            $resp[7] = [byte]$fc
            $resp[8] = [byte]($slice.Length)
            [Array]::Copy($slice, 0, $resp, 9, $slice.Length)
        }

        $stream.Write($resp, 0, $resp.Length)
        $stream.Flush()
        Start-Sleep -Milliseconds 50
        $served++
    }
    finally {
        $client.Close()
    }
}

$listener.Stop()
Write-Host "假从站退出，共服务 $served 次请求。"
