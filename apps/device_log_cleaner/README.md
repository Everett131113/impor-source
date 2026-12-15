# device_log_cleaner —— 设备日志清洗器

把 PLC / HMI / 上位机 / 变频器 各吐各的日志，统一成一份能排序、能过滤、能统计的 CSV。

**为什么需要**：现场排故时手里通常是一堆 `.log`，时间格式各不相同，级别写法五花八门（`[ERROR]` / `WARN:` / `E` / `错误` / `Alarm`）。想回答「这台设备一晚上报了多少次通讯超时」这种问题，现在的做法是记事本里 Ctrl+F 一条条数。

## 用法

```powershell
apps\device_log_cleaner\device_log_cleaner.exe                      # 扫当前目录所有 .log/.txt
apps\device_log_cleaner\device_log_cleaner.exe a.log b.log          # 指定文件
apps\device_log_cleaner\device_log_cleaner.exe samples\             # 一个目录
apps\device_log_cleaner\device_log_cleaner.exe a.log -o 结果.csv
```

## 输出

**`clean.csv`**

```csv
时间,级别,来源,消息
2026-12-15 08:00:01,ERROR,plc-mixed.log,[ERROR] PLC comm timeout addr=40001
2026-12-15 08:00:09,WARN,plc-mixed.log,WARN: Modbus CRC error (unit 3)
```

**`summary.txt`**：级别计数 + 重复出现最多的消息模式 Top 15。

## 两个关键设计

**1. 级别只认「行首前缀」，不扫全文。**

第一版用 `has(整行, "ERROR")`，结果 `WARN: Modbus CRC error (unit 3)` 被判成 ERROR——正文里那个 error 是消息的一部分，不是级别。按级别过滤时会凭空多出一批不存在的错误，排故方向直接跑偏。

现在的规则：先看行首是不是 `[ERROR` / `ERROR` / `WARN` / `ALARM` / `E ` / `W ` 这类前缀，认不出才退回到全文关键词。

**2. 消息聚类时把数字归一成 `#`。**

`timeout addr=40001` 和 `timeout addr=40002` 算同一类，否则摘要里全是只出现一次的条目，等于没摘要。

## 时间格式识别

| 格式 | 例子 | 支持 |
|---|---|---|
| `YYYY-MM-DD HH:MM:SS` | `2026-12-15 08:00:01` | ✅ |
| `YYYY/MM/DD HH:MM:SS` | `2026/12/15 08:00:09` | ✅ |
| `[YYYY-MM-DD HH:MM:SS]` | `[2026-12-15 08:00:18]` | ✅ |
| 带毫秒 | `08:00:18.123` | ✅（毫秒丢弃） |
| `MM-DD HH:MM:SS` | `12-15 08:00:05` | ✅（年份补 `????`） |
| `YYYYMMDD HHMMSS` | `20261215 080039` | ❌ 无分隔符，会丢弃并计数 |

没有时间戳的非空行**丢弃并计数**，不猜它属于上一条——猜错比丢掉更糟：排故时看到一条被拼错设备号的记录，会往完全错误的方向查。

## 实测（2026-12-16）

输入 `samples/plc-mixed.log`（17 行，混 4 种时间格式 + 1 行续行）+ `samples/inverter.log`（8 行）：

```
plc-mixed.log ： 16 条
inverter.log ： 8 条
已写入 clean.csv（24 条记录，1539 字节）

级别分布：FATAL 1  ERROR 6  ALARM 1  WARN 5  INFO 7  DEBUG 4

重复出现最多的消息模式
  3 次  [ERROR] PLC comm timeout addr=#
  3 次  [DEBUG] 温度采样 #.#C
  2 次  WARN: Modbus CRC error (unit #)
  2 次  E 温度超限 CH#=#.# 上限=#
  2 次  [WARN] 变频器# 电流偏高 #.#A
```

16 + 8 = 24，`plc-mixed.log` 的 17 行里有 1 行是无时间戳续行（被丢弃）。
级别计数合计 1+6+1+5+7+4 = 24，与记录数一致。

## 限制

1. **不做正则**。现场日志格式就那么几种，字符级扫描写死反而更稳，也更容易看出为什么没匹配上。遇到新格式加一段识别代码即可。
2. **不认 UTF-16 / GBK 日志**。`fileread` 按 UTF-8 读，Windows 老设备用 GBK 写的日志会出现乱码（不报错，只是显示乱）。
3. **聚类是 O(n²) 两层循环**。几千行完全够用；十万行以上会明显变慢。用字典能降到 O(n)，但要处理键顺序问题，暂时没换。
4. **CSV 里逗号被替换成中文逗号**，避免列错位。代价是原始消息不能逐字还原。

## 重新编译

```powershell
impor\imporc.exe build apps\device_log_cleaner\device_log_cleaner.impor -o apps\device_log_cleaner\device_log_cleaner.exe
```
