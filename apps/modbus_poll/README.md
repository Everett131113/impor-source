# modbus_poll —— Modbus TCP 采集器

连一台支持 Modbus TCP 的设备（PLC / 仪表 / 变频器 / 电表），读一段寄存器，打印成表并存 CSV。

**它为什么存在**：这是 Impor「能在工控现场干活」最硬的一条证据。它不是调一个封装好的库，而是用 `ffi_call` 直接连 `ws2_32.dll`，自己拼 MBAP 报文、自己做 TCP 收发循环、自己按 IEEE754 解 32 位浮点。产出的 exe 不依赖 Python、不依赖 .NET、不依赖任何第三方组件。

## 快速验证（没有真设备也能跑）

```powershell
# 窗口 1：起一个假从站（回的寄存器值固定，方便核对）
pwsh -File tools\fake_modbus_slave.ps1 -Port 15020

# 窗口 2：采集
apps\modbus_poll\modbus_poll.exe 127.0.0.1 15020 1 0 10 3
```

预期输出里 **地址 4 的 `f32(ABCD)` 必须是 `23.500`**。假从站把 23.5 的 IEEE754 放在寄存器 4-5，如果这里不是 23.5，说明解码或字节序处理坏了，不是设备的问题。

## 用法

```
modbus_poll.exe                              读默认 127.0.0.1:502 单元1 起始0 数量10 功能码3
modbus_poll.exe 192.168.1.10                 只改 IP
modbus_poll.exe 192.168.1.10 502 1 0 10       host port unit start count
modbus_poll.exe 192.168.1.10 502 1 0 10 4     最后一个参数换功能码
```

| 参数 | 默认 | 说明 |
|---|---|---|
| host | 127.0.0.1 | 设备 IPv4 地址（必须点分十进制） |
| port | 502 | Modbus TCP 标准端口 |
| unit | 1 | 从站单元号 / 站地址 |
| start | 0 | 起始寄存器地址 |
| count | 10 | 数量，1~125（协议上限） |
| fc | 3 | 3=保持寄存器 4=输入寄存器 1=线圈 2=离散输入 |

## 输出

控制台表格 + 当前目录下 `modbus_result.csv`：

```csv
时间,地址,原始u16,有符号,f32_abcd,f32_cdab
2026-12-16 06:54:44,0,100,100,0.000,0.000
2026-12-16 06:54:44,4,16828,16828,23.500,0.000
```

`f32_abcd` 和 `f32_cdab` 是同一对寄存器的两种解字节序方式：

- **ABCD**：高字在前，标准大端。多数仪表的默认。
- **CDAB**：两个字交换后再解。

仪表厂家的手册经常只写「32 位浮点」而不说字序。两列都打出来，哪个像正常工程量（比如 23.5、4.8）就用哪个——比翻手册快。

## 实测记录（2026-12-16）

| 项 | 结果 |
|---|---|
| `ffi_call` 在 C 后端产物里可用 | ✅ `kernel32.GetTickCount` 返回正常值，产物 395,776 字节 |
| WSAStartup / socket / connect | ✅ `socket=468`，connect 到无服务端口正确返回 `-1` |
| 完整 MBAP 往返 | ✅ 假从站收到 `00 01 00 00 00 06 01 03 00 00 00 0A` |
| IEEE754 解码 | ✅ 寄存器 4-5 = `41 BC 00 00` → `23.500` |
| 有符号解释 | ✅ `FF FB` → 原始 65531、有符号 -5 |
| CSV 落盘 | ✅ 456 字节，表头独立一行，时间 ISO 格式 |

## 现场已知限制

1. **没有超时参数**。connect 走系统默认（约 20 秒）；recv 是阻塞的，设备半死时可能挂住。Ctrl+C 能退出。要加超时得用 `setsockopt(SO_RCVTIMEO)`，涉及 timeval 结构，目前未做。
2. **只支持 Modbus TCP**，不支持 RTU（串口）。RTU 要开 COM 口 + CRC16，是另一套。
3. **不写寄存器**。只读。写操作一旦发错地址会动设备，现场工具不该随手有这个能力。
4. **FFI 允许清单是编译期烘焙的**。源码目录必须带 `.impor/ffi_allow.json` 且含 `ws2_32.dll`、`msvcrt.dll`，否则编译期就被拒。这是设计如此——防止产物在运行时偷偷加载别的库。
5. **单次采集**。不做定时轮询。要连续采就外面套个循环（`for /l` 或计划任务），一次一个 CSV 反而好归档。

## 怎么改

源码 `modbus_poll.impor` 全部注释都在关键决策点：

- `mem_set8`：Impor 没有 `ffi_write_i32`，socket 结构体只能逐字节写
- `ip_pack`：不用 `inet_addr`，因为它在失败时返回 `0xFFFFFFFF`，和合法地址 `255.255.255.255` 撞车
- `send_all` / `recv_exact`：TCP 是字节流，不循环就会在慢设备上偶发截断
- `f32_parts`：手写 IEEE754 解码，因为原生后端没有 `float` 内建

重新编译：

```powershell
impor\imporc.exe build apps\modbus_poll\modbus_poll.impor -o apps\modbus_poll\modbus_poll.exe
```
