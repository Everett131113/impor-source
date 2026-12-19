# Igame · Impor 游戏库

桌面上的 Impor（I++）游戏库。每个游戏是 `games\` 下的一个独立小包：既能双击 `.bat` 玩，也能在别的 Impor 程序里写一行就启动。

## 一行启动

在任意 `.impor` 文件里写下面任意一行，按运行就直接开玩（下面每种写法都实测通过）：

```
import night           // 《Impor的午夜后宫》英文包
import Impor的午夜后宫   // 中文包名
use(Impor的午夜后宫)
use night

import Igame           // 库入口 → 《生化公司》
use Igame              // use 关键字（括号可省）
import 点亮生命树        // 中文包名
use(点亮生命树)          // use + 括号

import lifeline        // 《抢救生命线》英文包名
import 抢救生命线        // 中文包名
use(抢救生命线)
use 抢救生命线

import biocomp          // 《生化公司》英文包名
import 生化公司          // 中文包名
use(生化公司)
use 生化公司

import menu            // 《游戏大厅》图形菜单
import 游戏大厅
import netduel         // 《联机对决》局域网 1v1
import 联机对决
import coopdef         // 《协作守防线》双人协作
import 协作守防线
```

现成例子在 `示例-一行启动.impor`，把注释切到想试的那一行即可。

## 目录结构

```
Igame\
├─ impor.toml                   库配置（模块搜索路径 .\games、..、.\）
├─ README.md                    这份说明
├─ launcher.impor               启动器：按游戏名起独立进程，立即返回
├─ launch_game.py               真正拉起游戏窗口的 Python 侧胶水
├─ __pkg__.impor                库入口 → import Igame（默认《生化公司》）
├─ 示例-一行启动.impor           一行启动的示例文件（已随演示脚本一起放进 demo\）
├─ 玩《…》.bat                   32 个双击启动器，文件名就是中文游戏名（编码统一 UTF-8 无 BOM + chcp 65001）
├─ 打包游戏.bat / IgamePack.ps1   一键打包（原生 exe，失败回落解释器启动脚本）
├─ igames.impor                游戏清单与帮助表（大厅 / 帮助 / 排行榜共用一份元数据）
├─ g3d.impor                   3D 渲染库（纯 Impor，tkinter 后端）
├─ gaudio.impor                音频合成库（纯 Impor，wave + winsound）
├─ gphys.impor                 2D 刚体物理库（纯 Impor）
├─ gnet.impor                  局域网联机库（行协议/多席位/广播，底层挂 inet 的 ws2_32 FFI）
├─ demo\                       演示脚本（不属于引擎，跑法：run demo\xxx.impor）
│   ├─ demo3d.impor            3D 演示（自动旋转神殿）
│   ├─ demoaudio.impor         音频演示（8 键合成器）
│   ├─ demophys.impor          物理演示（弹球盒子）
│   ├─ demognet.impor          联机演示（本机回环聊天）
│   ├─ demoinet.impor          原生 socket 演示
│   └─ 示例-一行启动.impor       一行启动示例
├─ tests\                      探针 / 微基准 / 绘图核对（改引擎前后手动跑）
│   ├─ _probe_*.impor          子系统探针（音频混音、DPI、键盘、MCI…）
│   ├─ _bench_*.impor          微基准（单次绘制、FFI、粒子、主循环…）
│   ├─ _engine_drawtest.impor  绘图覆盖测试
│   ├─ _net_loopback.impor     inet 回环
│   ├─ _gnet_loopback.impor    gnet 回环
│   └─ _verify_draw.impor      截图核对
├─ _engine_selftest.impor      引擎自检 69 项（含性能门禁，不开窗口）
├─ _regression_matrix.impor    每游戏回归矩阵 160 项（含目录结构门禁）
├─ 性能与显示笔记.md            实测数据：sleep 精度、静态层缓存、文字成本、imath、高分屏做法
├─ tools\                      辅助脚本（shot.ps1 截图 / smoke.ps1 冒烟 / 别名包生成 / 清理）
├─ games\
│   ├─ (英文包)      games\<id>\   入口一般是 game.impor；三处例外：lasttrain\lasttrain.impor、lifetree\native.impor、night\night.impor
│   └─ (中文别名包)  games\<中文名>\__pkg__.impor → import launcher as lch + lch.play_game("id")
│                    31 款游戏各一对，完整清单见下面「库里的游戏」总表
└─ screenshots\          三款游戏的四态截图 + 四个库演示截图（库-*.png）
```

## 库里的游戏

31 款，`games\` 下每个 id 一个英文包、一个中文别名包、根目录一个 `玩《中文名》.bat`。全部登记在 `igames.impor` 的 `GAMES` 表里：大厅一行一款、按 `H` 出操作说明、`Tab` 看排行榜，三处共用同一份元数据。

大厅一页 9 行、共 4 页：`↑↓` 移动（跨页自动跟随）、`PgUp` / `PgDn` 整页翻、`回车` 启动。

| id | 中文名 | 玩法 | 一句话 |
| --- | --- | --- | --- |
| night | Impor的午夜后宫 | 生存 | 守夜生存 · 盯紧摄像头与门口 |
| lex2048 | 词法2048 | 益智 | 网格合成 · 数字叠叠乐 |
| lexrain | 词法雨躲袭 | 躲避 | 弹幕躲避 · 左右闪避弹雨 |
| rush | 狂奔 3D | 跑酷 | 伪 3D 跑酷 · 跳跃越障 |
| lastdef | 最后的防线 | 塔防 | 炮塔防守 · 拦截三路敌军 |
| lifetree | 点亮生命树 | 点击 | 点灭光苞 · 点亮枝条 |
| lifeline | 抢救生命线 | 节奏 | 抓准除颤时机 · 心电监护 |
| biocomp | 生化公司 | 策略 | 经营进化 · 策略推演 |
| netduel | 联机对决 | 联机 | 局域网 1v1 · 乒乓对战 |
| coopdef | 协作守防线 | 协作 | 双人共享防线 · 局域网协作 |
| rogue | 地牢远征 | Roguelite | 逐层下探的地牢 |
| xiangqi | 中国象棋 | 棋类 | 楚河汉界 · 点子走棋 |
| lexmelon | 词法大西瓜 | 益智 | 合成判定 · 一路合到程序 |
| dawn | 当朝阳穿过地平线 | 叙事 | 心与弹幕 · 叙事回合 |
| radio | 雨夜电台 | 叙事 | 接七通电话 · 电池六格 |
| lasttrain | 末班车 | 叙事 | 地铁一站 · 下车抉择 |
| twentyfive | 二万五千里 | 叙事 | 按住就走 · 一段路 |
| lms3d | 二万五千里 3D | 叙事 | 第一人称行军 · 二十三站 |
| longmarch | 伟大的长征 | 模拟 | 历史行军 · 取舍博弈 |
| jademaster | 解玉 | 模拟 | 赌石看皮 · 一刀下去 |
| civ | 万世 | 策略 | 文明式 4X · 回合经营 |
| moba | 雨夜峡谷 · 三路 | 对战 | 三线推塔 · 类 MOBA |
| ring | 雨夜擂台 | 格斗 | 格斗三局 · 巷战 |
| delta | 雨夜行动 | 射击 | 潜入搜刮 · 撤走才算你的 |
| blackout | 跳闸 | 节奏 | 跟鼓点推闸 · 别让街区黑掉 |
| lastwater | 涨潮线 | 生存 | 水一直在涨 · 找高处 |
| rainwalk | 雨夜漫游 | 漫游 | 旧城散步 · 没有任务 |
| lamp | 灯 | 解谜 | 镜子折光 · 把光递进窗 |
| demolish | 拆 | 解谜 | 铁球拆楼 · 自己选塌点 |
| codecity | 指令之城 | 编程 | 写指令走路 · 元游戏 |
| tianwen | 观星 | 观赏 | 天文台观测 · 星位流转 |

下面 11 款是早期就有的，写得更细；2026-12-12 收编的 20 款，操作说明都放在游戏内按 `H` 看（`igames.HELP`）。

### 点亮生命树

枝头会冒出光苞，趁它熄灭前点一下，枝条就亮起来；点亮 32 根枝头即通关。

- 操作：点击光苞；`R` 重开；`Esc` 退出
- 规则：连续点亮叠连击、分数成倍长；金色光苞更值钱但熄灭更快；漏苞掉「生命之息」，漏光即败
- 画面：1440×900 物理像素、DPI 感知、46 级夜空渐变、四点枝条曲线、四层光晕、收缩倒计时环
- 性能：逻辑按 1/60 秒固定步长推进，增量渲染，实测约 14 ms/帧（≈74 fps）

### 抢救生命线

心电监护仪视角的除颤时机游戏：心搏峰值从右往左压过来，在它穿过「除颤窗口」的那一下按下。

- 操作：`空格` 或点击屏幕除颤；`R` 重开；`Esc` 退出
- 规则：命中窗口内最近峰值才算有效（窗口半宽 62 px，波形穿过窗口约 0.15–0.31 秒的时机）；越靠窗口中心越「精准」（±26 px）；峰值漏过窗口 → 漏拍扣生命线并清连击；窗口内乱按 → 无效除颤扣分
- 三种心搏：青绿普通、金色高分、红色危急（第 3 波起出现，漏掉扣更多）
- 波次：窦性心律 → 心动过速 → 房颤 → 室性早搏 → 室颤·危急，波次越深心搏越密、越快
- 胜负：抢救进度满 100% 抢救成功；生命线归零抢救失败
- 画面：ICU 监护仪面板 + 44 段渐变、双层辉光心电折线（22 采样点）、除颤窗口竖带与三角标、命中粒子/扩散环/浮动文字、HUD 脏检查增量刷新
- 性能：逻辑 1/60 固定步长（`STEP=1/60`，单帧最多补 3 步，卡顿超 0.30 s 截断防雪崩），实测 7 ms/帧（≈137 fps），脚本侧计算约 1–2 ms/帧；每帧先排下一帧再干活，单帧异常不会把主循环 after 链断掉（不会卡死）


### 生化公司

经营类：把一株芽孢养到「X-13 致死病毒」，同时把累计营收做到 600 万，还不能把监管警戒玩到 100%。

- 操作：**按住**培养舱连续培养菌株（每 0.24 秒一跳，有 12% 概率暴击双倍）；`1 / 2 / 3 / 4` 投放市场；点科技树节点买科技；`E` 或点「诱导进化」升级形态；`R` 重开，`P / Esc` 暂停退出
- 进化链 6 形态：芽孢 Ⅰ → 双球菌 Ⅱ → 变异杆菌 Ⅲ → 耐药菌 Ⅳ → 嵌合体 Ⅴ → **X-13 病毒 Ⅵ**。每升一级，点击/自动产出、市场收入都成倍涨，警戒增幅也跟着涨；每次进化要「菌株 + 资金 + 警戒」三样代价，越到后面越贵
- 科技树 9 节点，生产 / 商业 / 合规三支各 Ⅲ 级：培养皿、培养机、发酵罐、诊所渠道、冷链物流、跨境并表、法务顾问、舆情公关、政府关系（后两支负责压警戒、让警戒自己往下掉）
- 市场 4 张：社区诊所、城市三甲、跨境冷链、病毒空投（只有进化到 X-13 才解锁）
- 突发事件 5 种：监管抽检 / 实习生感染 / 风投约见 / 媒体爆料 / 订单暴涨，12 秒内从两个选项里挑一个（`1 / 2`），超时按默认项结算
- 胜负：营收 ≥ 600 万 **且** 形态到 X-13 → 上市成功；警戒到 100% → 查封
- 画面：1440×900、igfx 即时模式重绘，渐变底 + 面板 + 培养舱棘刺/环绕菌点随形态变色，进化全屏闪光 + 双色粒子爆发、飘字与顶部 Toast 播报
- 性能：逻辑 1/60 固定步长，粒子 / 飘字对象复用，外壳自带帧率自适应降级

### Impor的午夜后宫

FNAF 式 2D 夜勤生存：你在 Impor 机房值夜班，五个流水线怪（词法 Token、语法 AST、回收幽灵 GC、递归栈怪 Recur、空指针 Null）沿九个摄像头房间游走，摸到左右门就扑进来。撑到 6AM 即通关，共 5 夜，夜数越高怪越多越快。

- 操作：`Q / E` 左右卷帘门，`A / D` 左右门灯，`C` 监视器，`1~9` 切摄像头，`R` 重来，`Esc` 退出；空格开始
- 规则：关门 / 开灯 / 看监控都耗电；电耗尽后门自动打开；门口有怪必须关门顶住，顶不住就被扑
- 提示与平衡：怪摸到门口时，对应一侧控制面板的红灯脉冲闪烁并响一步提示音，不用开灯也能判断哪边来了怪；门口敞开宽限 3.5 秒，关门顶住 1 秒即可把它挡回去；耗电再下调（基础 / 门 / 监控 / 灯），自动驾驶回归五夜全部通关，余电约 79%–85%
- Impor 主题：办公室公告板贴 `import igfx / def main() / while alive / power -= drain`；监视器绿屏日志 `tok → ast → ir → codegen`、栈帧、tokens 计数；标题屏有关键词装饰条与流水线标签 `lex → parse → sym → type → opt → codegen → gc`；九个房间分别画词法 Tokens、语法树 AST、符号表架子、控制流走廊、汇编清单、GC 通风口漩涡、类型检查框（int/bool/str）、优化器三趟（常量折叠 / 内联展开 / 死码消除）、链接装载 `.impor` 木箱
- 画面：960×560、GDI 双缓冲；办公室 / 九个房间 / 门洞 / HUD / 九宫格监控地图全部烤进离屏位图，动态帧只做 blit + 门口与画面内怪物；标题屏离屏缓存后实测 300+ fps，办公室 / 监控 70–100 fps
- 音频：`iwav` 逐样本合成，BGM 走低采样率音乐接口（11025 Hz，样本量减半），低 drone + A 小调琶音循环重播；音效按键 / 门 / 监控 / 脚步 / 惊吓 / 警报 / 胜利 / 失败
- 性能要点：静态层全部离屏，HUD 与地图按签名缓存（签名没变不重画）；同名单段 wav 已落盘就直接复用，不在解释器里重复跑大采样循环

### 词法2048

2048 式合成解谜：6×6 词法棋盘，方向键 / WASD 滑动，两个同级词法碰到一起就合成下一级，一路合到最高优先级的「根表达式 expr」即通关；棋盘填满且无同级可合即编译失败。

- 词法阶梯（低 → 高）：`sep 分隔符 → ident 标识符 → lit 字面量 → kw 关键字 → op 运算符 → punct 标点 → // 注释 → type 类型 → annot 注解 → stmt 语句 → expr 根表达式`
- 规则：每次有效滑动后按权重随机补一块——`sep` 30、`ident` 40、`lit / kw / op / punct / //` 各 10、`type` 5、`annot` 5、`stmt` 3、`expr` 1（权重按总和归一化抽选）；合成得分按 `2^level` 累计，本局最高分会保留到重开；无论合并出还是随机刷出 `expr` 都弹通关页，按 R 再来一局
- 操作：方向键 / WASD 滑动，空格开始，R 重来，ESC 退出
- 画面：600×660、GDI 双缓冲；棋盘槽位烤进离屏位图，词法块每帧重绘；每级词法独立配色，块上标短码、中文名和等级
- 音频：`iwav` 合成滑动 / 合并 / 生成 / 胜利 / 失败音效，`isnd` 异步播放
- 纯原生：只 import `igfx / iwav / isnd`，不碰 tkinter / math / wave / winsound / socket

### 词法雨躲袭

弹幕躲避：词法 token 像雨点一样从头顶砸落，操控编译光标上下左右闪避；躲开一块记一分，被砸中掉一条命，三条命耗尽即编译失败。撑得越久 token 越密、下落越快。

- 操作：方向键 / WASD 移动，空格开始，R 重来，ESC 退出
- 规则：三条生命；被撞后 1.6 秒无敌闪烁；每躲开 25 块播一次提示音；生成间隔从 0.85 秒压到 0.32 秒，下落速度随存活时间从 130 px/s 提到 340 px/s 封顶
- 词法配色：掉落 token 随机落在 11 级词法阶梯上（sep → ident → lit → kw → op → punct → // → type → annot → stmt → expr），各级独立配色与短码
- 画面：600×660、GDI 双缓冲；背景渐变与 HUD 每帧重绘，玩家无敌期按帧闪烁
- 音频：`iwav` 合成受击 / 里程碑 / 失败音效，`isnd` 异步播放
- 纯原生：只 import `igfx / iwav / isnd`，不碰 tkinter / math / wave / winsound / socket

### 狂奔

固定视角伪 3D 跑酷：相机在玩家后上方直视跑道，空格 / 上 / W 跳跃越过障碍；被撞上掉一条命，三条命耗尽即停下。跑得越远，速度越快、障碍越密。

- 操作：空格 / 上 / W 跳跃，空格开始，R 重来，ESC 退出
- 规则：三条生命；被撞后 1.6 秒无敌闪烁；起跳速度 -560、重力 1800；速度从 240 爬到 420 封顶；障碍生成间隔从 0.75 秒压到 0.45 秒；每跑 100 米播一次提示音
- 计分：按奔跑距离（米）累计，本局最高距离保留到重开
- 画面：600×660、GDI 双缓冲；固定相机透视投影（无每帧三角/旋转），盒体 8 角只发可见 4 面、背面与近远裁剪，按深度远→近绘制；天空渐变烤进离屏位图；面数封顶（地面 1 + 每障碍 4 + 玩家 4）
- 音频：`iwav` 合成跳跃 / 受击 / 里程碑 / 失败音效，`isnd` 异步播放
- 纯原生：只 import `igfx / iwav / isnd`，不碰 tkinter / math / wave / winsound / socket

### 最后的防线

战争防守：炮塔守在左侧防线，沿三条车道上下移动、开火拦截从右侧压来的敌军；漏过防线的敌人会撕咬耐久，耐久归零即告破。波次越高，敌人越密、越快、越硬。

- 操作：上 / W、下 / S 移动炮塔，空格按住自动开火，空格 / 回车开始，R 重来，ESC 退出
- 规则：步兵（1 血、慢速、漏线扣 10）、装甲车（2 血、中速、扣 15，第 2 波起）、坦克（4 血、慢速、扣 25，第 3 波起）；生成间隔随波次从 1.1 秒压到 0.42 秒；基础速度随时长爬升并封顶 120
- 计分：步兵 10 / 装甲车 25 / 坦克 50；每满 100 分播一次提示音；本局最高分保留到重开
- 画面：600×660、GDI 双缓冲；背景渐变烤进离屏位图；敌人带头血条；命中爆炸 / 漏线红圈特效；HUD 显示波次、得分、最高分与耐久条
- 音频：`iwav` 合成开火 / 命中 / 爆炸 / 漏线 / 波次 / 里程碑 / 失败音效，`isnd` 异步播放
- 纯原生：只 import `igfx / iwav / isnd`，不碰 tkinter / math / wave / winsound / socket

### 游戏大厅（menu）

图形启动菜单：全部游戏一屏列出，鼠标点或键盘选中即开局，不用记 `.bat` 或 import 名字。

- 操作：`↑↓` 选择、回车启动；鼠标点也行；`H` 看当前游戏操作说明；`Tab` 看当前游戏排行榜；`Esc` 关面板 / 退出
- 内置：设置面板（音量滑条、静音、画质档位、窗口档位、键位自定义）、按游戏的帮助页（折行分页）、最近游玩标记、`F3` 帧率面板、大厅循环 BGM
- 启动顺序：优先跑 `dist\<id>.exe`（imporc 原生产物），没有才回落到解释器启动脚本
- 元数据统一来自 `igames.impor`：大厅、帮助页、排行榜共用同一份游戏清单，避免三处各写一遍

### 联机对决（netduel）

局域网 1v1 Ping-Pong 演示：一台按 `H` 建主（监听 50606），另一台按 `J` 加入（默认 `127.0.0.1` 同机演示，跨机把主机 IP 填进 `HOST_IP`）。

- 操作：主机 `W / S` 控制左拍，客机 `↑ / ↓` 控制右拍；先到 5 分胜
- 组网：`isession` 在 `gnet` 之上封装建主 / 加入 / 收发 / 断线；消息走一行一条的 TCP 行协议，非阻塞不卡界面
- 结算：双方收到终局消息后各自记本地排行榜，分数一致

### 协作守防线（coopdef）

双人协作守防线：5 条横向车道，敌军从右侧压向左侧共享防线；两位玩家各守一条车道，漏过一只掉 6 点耐久。主机跑全部逻辑，每 60ms 广播一帧局面快照，客机只做输入上行 + 画面渲染。

- 操作：`H` 建主，`J` 加入（默认 `127.0.0.1:50607`，跨机改主机 IP）；`W / S` 或 `↑ / ↓` 换道，`空格 / 回车` 开火；`R` 重开（主机），`P / Esc` 暂停，`F3` 帧率
- 规则：两人共享同一面防线耐久；波次越高敌军越密越快；结算双方都入本地榜
- 组网：与《联机对决》同走 `isession`，主机权威 + 快照同步，客机不跑模拟

## 怎么玩

双击 `玩《Impor的午夜后宫》.bat` / `玩《词法2048》.bat` / `玩《词法雨躲袭》.bat` / `玩《狂奔》.bat` / `玩《最后的防线》.bat` / `玩《生化公司》.bat` / `玩《抢救生命线》.bat` / `玩《点亮生命树》.bat` / `玩《游戏大厅》.bat` / `玩《联机对决》.bat` / `玩《协作守防线》.bat`，或在命令行：

```
cd /d "C:\Users\41482\Desktop\Impor_Master_Files\Igame"
py -3.11 -X utf8 launch_game.py "games\rush\game.impor"
```

`launch_game.py` 会按 `IMPOR_ENTRY` 环境变量 → `D:\ImporWork\impor471`（5.14.0）→ `About_Impor\Impor 5.17.0` 的顺序自动找解释器，所以 Impor 升级后不用再改 bat。

换成 `"games\lastdef\game.impor"` 即启动《最后的防线》。

> 为什么必须用系统 Python 3.11：本项目自带的精简 Python 缺 Tcl，一开窗口就报 `Can't find a usable init.tcl`。

## 实现说明

包入口不直接 `import` 游戏源码，而是调 `launcher.impor` 起一个独立进程：

```
import launcher as lch
lch.play_game("lifeline")     // 或 lch.play()（默认《点亮生命树》）
```

`launcher.impor` 里 `proc.run("py -3.11 -X utf8 launch_game.py <游戏相对路径>")`，`launch_game.py` 用 `subprocess.Popen(DETACHED_PROCESS)` 拉起游戏，实测约 0.2 秒返回，0.8 秒后窗口弹出。

两个原因不能同进程直接导：一是游戏整套状态放在模块级变量里，模块导入的作用域规则会让 `global set` 与 `var` 互相看不见，直接导会跑歪；二是游戏有 `mainloop()`，同进程导入会把调用方永久卡住。

> 早期的 `launch.bat` 方案（`start` 起窗口）在本机实测完全无效，已删掉。

## 语言侧的一处小改动

`use` 本来就是关键字（`use 模块名`），但原本不接受括号。为了支持 `use(点亮生命树)`，在

```
C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 5.6.0\impor\parser.py
```

的 `use` 分支加了几行：`use` 后面若跟着 `(`，就按括号内的模块名解析。旧写法 `use std.text` 行为不变（已回归）。

- 备份：`parser.py.bak-use-paren`（同目录），想回滚直接覆盖回去。

## 往库里加新游戏

1. 在 `games\` 下建英文名文件夹，放 `game.impor`；
2. 在 `launcher.impor` 的 `game_path()` 里加一行分支（游戏名 → 相对路径）；
3. 在 `igames.impor` 的 `GAMES` 加一行元数据（id、中文名、简介、脚本路径、可执行名、标签），并在 `HELP` 里补操作说明；
4. 加 `__pkg__.impor`：`import launcher as lch` + `lch.play_game("你的游戏名")`，中文别名包同理；
5. 复制一个 `玩《…》.bat` 改脚本路径；要打包再把 id 加进 `IgamePack.ps1` 的 `$Games`。

可直接照抄的最小骨架（含存档 / 排行榜 / 等级 / 统计接线、纯 Impor 禁令与验收步骤）见根目录 `新游戏模板.md`；旧 Python 后端依赖与迁移顺序见 `依赖收口清单.md`。

## 在编辑器里运行

桌面上的 `Impor 编辑器.lnk` 实际指向 `Impor_Master_Files\ImporWorkAI\Impor 5.2.0`（不是 `About_Impor\Impor 5.6.0`）。这个版本的编辑器运行时**不读 impor.toml**，所以早期在编辑器里按 ▶ 会报 `模块 Igame 未找到`。

已给两个安装都打了补丁，现在编辑器里按 ▶ 也能直接用 `import Igame` / `use(点亮生命树)` / `use(抢救生命线)`：

- `impor\editor_runtime.py`：在 `_run_worker_inner` 与 `_run_sync` 创建解释器后，按脚本所在目录 `apply_config(...)`（与 CLI 同口径），搜索路径里就会出现 `Desktop`（因为 `Igame\impor.toml` 的 `paths` 含 `..`）
- `impor\parser.py`：`use` 分支支持括号写法

备份文件（想回滚直接覆盖回去）：`editor_runtime.py.bak-igame`、`parser.py.bak-igame`（5.2.0 安装）、`parser.py.bak-use-paren`（5.6.0 安装）。

> 打完补丁要**重启编辑器**才会生效（文件是启动时读进内存的）。

## 常用命令

`...` 指 `py -3.11 -X utf8 "C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 5.17.0\Impor.py"`。

| 用途 | 命令 |
| --- | --- |
| 语法 / 类型检查 | `... check games\lifeline\game.impor` |
| 引擎共用层回归 | `... run _engine_selftest.impor`（暂停 / 帮助 / 键名 / HUD / 粒子 / 动画 / 缓动补间 / 碰撞 / 存档回滚 / 键位冲突 / 榜 / 性能门禁，共 69 项） |
| 每游戏回归矩阵 | `... run _regression_matrix.impor`（逐款核对脚本存在、启动器映射、最高分可读、联机清单一致 / 目录结构，共 160 项） |
| 联机 FFI 回环 | `... run _gnet_loopback.impor`（经 gnet→inet ws2_32 FFI 验证 TCP 收发 / 广播 / UDP 房间宣告，共 9 项） |

> `lifeline` / `lifetree-native` / `biocomp` 迁入 `iscene` 外壳后已不再挂 `--smoke/--probe/--perf/--view-*` 命令行探针；无界面回归靠 `_engine_selftest.impor`，界面验收靠限时启动存活 + 截图。

调试/抓图参数（旧 tkinter 演示脚本 `demo*` 与归档版可能保留）：`--demo`（展示态）、`--shot`（冻结输入，便于截图）、`--view-win`（胜利页）、`--view-lose`（失败页）、`--view-evo`（进化到 X-13 的经营态）、`--view-ev`（弹出突发事件）。


## 引擎级扩展库（3D / 音频 / 物理 / 联机）

四个库都放在 Igame 根目录，**不需要改 `impor.toml`**，在任何 Igame 脚本里直接 `import` 就能用：

```impor
import g3d       // 3D 渲染
import gaudio    // 程序化合成音频
import gphys     // 2D 刚体物理
import gnet      // 局域网联机
```

**这四个库是纯 Impor 实现，不依赖 numpy / pygame**：`g3d / gaudio / gphys` 仍借 Python 标准库 `tkinter / wave / array / winsound / math`；`gnet` 联机已改走 `inet` 的 ws2_32.dll FFI（TCP/UDP + WSAPoll），不再 `import socket / select`。所以换台只装了 Python 的电脑也能直接跑。

### g3d · 伪 3D / 低多边形渲染

- 单后端：`draw(cv, cam, meshes, 宽, 高, 图层tag)` 直接在 tkinter Canvas 上画（和现有 Tk 游戏自由混用）。
- 网格：`mesh_box / mesh_grid / mesh_checker / mesh_sphere / mesh_cyl`；地面用 `mesh_checker` 棋盘格，`fc` 逐面颜色自带明暗变化。
- 变换：`mesh_place(m, x, y, z)`、`mesh_move`、`mesh_center`；相机 `cam(x,y,z,yaw,pitch,fov,near)`、`cam_look(相机, 目标x,y,z)`、`orbit`。
- 管线自带背面剔除、近平面裁剪、屏幕包围盒裁剪、按深度排序、平涂光照、距离雾；面朝向按「离网格重心向外」自动修正，顶点顺序写反也不会黑。
- 图元池复用：同 tag 的四边形不会每帧新建，只 `coords` + `itemconfigure` 更新，切场景用 `g3d.clear(cv, tag)`。
- 面数就是帧率：**纯 Impor 每面约 0.55 ms**，实测 48 面 ≈ 27~39 ms/帧。做游戏建议 ≤ 60 面（约 30 fps），静态展台可以到 120 面。

```impor
var cam = g3d.cam(0.0, 130.0, 300.0, 180.0, 12.0, 64.0, 4.0)
var ground = g3d.mesh_checker(880.0, 10, 0.0, [22, 56, 56], [27, 68, 66])
var cube = g3d.mesh_box(90.0, 90.0, 90.0, [90, 220, 200])
g3d.mesh_place(cube, 0.0, 45.0, 0.0)
g3d.cam_look(cam, 0.0, 45.0, 0.0)
var n = g3d.draw(cv, cam, [ground, cube], 1440, 900, "m3d")      // 每帧调用
var st = g3d.stats("m3d")                                        // {"faces":…, "ms":…}
```

### gaudio · 程序化音频（不依赖任何音频文件）

- `init()` 建临时目录并置 ready（不需要装任何音频库）；`is_ready()`、`last_err()`、`backend()`（返回 `"winsound"`）。
- `make(名字, 波形, 频率, 时长, 音量)`：波形有 `sine / square / tri / noise / sweep`，带 0.05 s 淡入 + 尾部淡出包络，逐样本合成后写成 16 bit / 22050 Hz 单声道 wav，存 `%TEMP%\igame_audio`，同名第二次直接命中缓存。
- `make_seq(名字, 段列表)`：把多段音拼成一个 wav 一次播完（`[["tri",523.0,0.16,0.7], …]`），用来做连音/琶音，绕开「同时只能放一个音」。
- `play(名字)` 用 `winsound` 异步播放（不阻塞界面）、`stop_all()` 停掉；`play_note(频率)`、`scale(基频, 个数)`；成品音效 `beep / hit / coin / win / lose`。
- `file_list()` 列出已合成音频名。

```impor
import gaudio as snd
snd.init()
snd.beep(880)                                  // 一声提示音
snd.coin()                                     // 金币：叮—叮（两段拼成一个 wav）
snd.make("boom", "noise", 300.0, 0.30, 1.0)    // 自定义爆炸声
snd.play("boom")
```

### gphys · 2D 刚体物理

- `world(重力x, 重力y, 边界x0, y0, x1, y1)` → `ball(w, x, y, r, 质量)`、`box(w, x, y, 半宽, 半高, 质量)`、`wall(w, x, y, 半宽, 半高, 弹性)`。
- `step(w, dt)` 内部两子步：积分 → 边界 → 静态 AABB → 圆-圆（质量加权位置修正 + 弹性冲量 + 切向摩擦）。
- 其它：`kick(body, vx, vy)`、`rand_kick(w, 最大速度)`、`teleport`、`count(w)`、`energy(w)`；body 是普通 dict（`x/y/vx/vy/r/on_ground/bounce/fric/fixed` …），可以直接改字段调参。

### gnet · 局域网联机（TCP 行协议）

- 主机：`server(端口)` → 每帧 `accept(sv)` 拿连接；客机：`connect(主机IP, 端口)`。
- `poll(对象)` 非阻塞取「一行一条」的消息列表，`send(对象, 文本)` 自动补 `
`，`broadcast(sv, 文本)` 群发，`close`、`is_open`、`local_ip()`。
- 底层走 `inet` 的 ws2_32.dll FFI（非阻塞 ioctlsocket + WSAPoll），不会卡界面；行协议自带粘包处理（半行缓存到 `buf`）。
- UDP 房间发现（非阻塞，回环 / 同网段广播 `255.255.255.255`，端口 `UDP_PORT=50998`）：`udp_listen(端口)` 建监听套接字，`udp_announce(消息, 目标, 端口)` 宣告房间，`udp_poll(监听)` 一次轮询返回 `[{ip, port, msg}]`，`udp_close(监听)` 关闭。

```impor
var sv = gnet.server(50612)
var cl = gnet.connect("127.0.0.1", 50612)      // 联机改 gnet.local_ip() 那个地址
var c = gnet.accept(sv)
var lines = gnet.poll(c)
gnet.send(c, "move 120 300")
```

### 四个演示脚本

| 演示 | 命令 | 操作 |
| --- | --- | --- |
| 3D 旋转神殿 | `... run demo\demo3d.impor` | 自动绕场景旋转，右上角实时显示面数与 ms/帧 |
| 音频合成器 | `... run demo\demoaudio.impor` | 键盘 1~8 弹琴 · 空格 胜利音 · S 升阶 |
| 物理弹球 | `... run demo\demophys.impor` | 点击踢球 · 空格 随机踢 · R 重置 |
| 联机聊天 | `... run demo\demognet.impor` | 回环主机 + 客机，自动演示收发与回声 |

四个演示都支持 `--smoke`（无人值守自动跑完退出，回归用）。截图在 `screenshots\库-*.png`。

### 写这些库踩到的 Impor 语法坑（重要，别再踩）

- **不支持**：`class` 实例化、`**` 幂运算、`float()`、`str2()`、元组字面量 `(a, b)`、方法调用挂在字面量/括号表达式上（`"abc".split()`、`(a+b).method()` 都不行 —— 必须先赋给变量）、函数关键字实参（`np.stack(a, axis=1)` 要写成位置参数 `np.stack(a, 1)`）、`//` 整除、`array[:, 1]` 这种冒号切片。
- **多行 dict 字面量会让作用域错乱**（报「变量未定义」），压成单行就正常。
- **被 import 的模块里 `global set` 写不回模块变量**，所有模块状态要么放 dict（`ST["k"] = v`）要么靠返回值。
- **一元负号后面接 `+`** 会被解析成 `-(a + b)`：`-half + i*step` 实际是 `-(half + i*step)`，写成 `var base = 0.0 - half` 再 `base + i*step`。
- `sind / cosd / dabs / abs` 这些**不是内建**，用 `math.sin(math.radians(x))`、`math.fabs(x)`。
- 联机已退役 Python `socket/select`：地址打包走 inet 的 `_addr`（sockaddr_in 16 字节 sockaddr_in），不要再用 `getaddrinfo` 取 tuple；非阻塞靠 `ioctlsocket(FIONBIO)`，等可读靠 `WSAPoll`。
- tkinter：`Canvas(root, {"width":…})` 位置参数传 dict；字体不能写 tuple，写 `"font": "{Microsoft YaHei} 24 bold"`；`itemconfigure(项, {"fill": …})` 用 dict 位置参数。
- **`|` 位运算符不支持**：`winsound.SND_FILENAME | winsound.SND_ASYNC` 会被当成解析错误，用 `+` 相加（131073 正好等于两个 flag 之和）。
- **int64 不会静默回绕**：`GetKeyboardState` 的按键字节按下时是 `0x80`，把那 8 个字节当 int64 读出来是**负数**；再想「加回 2^64 转无符号」会直接 `OverflowError`（int64 装不下 1.8e19）。正确做法是读 `ffi_read_i64(buf, vk)` 后只取 `q % 256`，负值加 256 —— 2^64 本来就是 256 的整数倍，补完就是真字节值。这个坑的表现是「一按键游戏就崩」。
---

# 原生层（v2）· 连 Python 都不用了

上一节那四个库虽然写起来是 Impor，`g3d / gaudio / gphys` 底层还借了 Python 的 `tkinter / wave / array / winsound / math`；联机 `gnet` 已改走原生 `inet` FFI，不再借 `socket / select`。

现在整套换掉：**窗口、画布、字体、音频合成、放音、网络、三角数学，全部由 Impor 自己实现**，靠的是语言内建的 FFI 直接调系统 DLL。游戏源码里 `import` 到的只有 Impor 模块。

## 五个原生模块

```
imath.impor   数学：sin / cos / tan / sqrt / ln / exp / pow / atan / atan2 / hypot / lerp …
iwav.impor    音频合成：逐样本手写 16bit / 22050Hz 波形，手拼 RIFF-WAVE 头写盘
isnd.impor    放音：winmm.dll 的 PlaySoundA（异步，不卡主循环）
igfx.impor    窗口与画布：Win32 真窗口 + GDI 双缓冲，含矩形/圆/渐变/线/多边形/中文文字
inet.impor    网络：ws2_32.dll 的 socket / bind / listen / connect / send / recv / WSAPoll
```

每个都自带 `import` 自测脚本（`demoinet.impor` 就是 `inet` 的回环回声测试）。

### imath · 不用 math 的三角函数

`sin/cos` 走「周期归约 → 折到 ±π/2 → 泰勒到 x¹³」，`atan` 用半角恒等式压到 0.2 以下再展级数，`sqrt` 牛顿迭代，`ln` 二分规约 + atanh 级数，`exp` 用 2^k 缩放，`pow = exp(b·ln a)`。实测 `sin30° = 0.49999999999996`、`sqrt2 = 1.41421356237`、`atan2(1,1) = 0.7853981`。

### iwav · 自己拼 WAV 文件

`make(名字, 波形, 频率, 时长, 音量)`，波形 `sine / square / tri / noise / sweep`，带淡入淡出包络；`make_seq` 把几段音拼成一个文件一次播完（绕开「同时只能响一个」）。`make_music / make_seq_music` 走低采样率 11025 Hz，样本量减半，适合环境音 / 背景音乐；同名 wav 已落盘就直接复用，不在解释器里重复跑大采样循环。写盘用 `filewritebytes`，产物经 Python 的 `wave` 回读验证是合法 1 声道 / 16 bit。

### isnd · 一行 PlaySoundA

```impor
import isnd
isnd.init()
isnd.play("pick")      // 播 wav\pick.wav
```

底层 `ffi_call(winmm, "PlaySoundA", [路径, 0, 131073])`，131073 = `SND_FILENAME + SND_ASYNC`（Impor 没有 `|`）。

### igfx · 真窗口 + GDI 双缓冲

```impor
import igfx
igfx.init(1000, 620, "点亮生命树")
while igfx.quit() == false
    igfx.clear([10, 16, 34])
    igfx.circle(500, 300, 120, [60, 200, 180])
    igfx.text_c(500, 300, "原生 GDI 渲染", 28, [255, 255, 255], true)
    igfx.present()
```

- 建窗：`SetProcessDPIAware` → `AdjustWindowRectEx` 按客户区反算外框 → `CreateWindowExA`（12 参数，`WS_CAPTION + WS_SYSMENU + WS_MINIMIZEBOX`，标题栏可拖拽、可最小化 / 关闭）→ `ShowWindow` → `SetWindowPos` 置顶；中文标题单独用 `SetWindowTextW` + 自拼 UTF-16 缓冲写。
- 绘制：内存位图 `CreateCompatibleBitmap` + `CreateCompatibleDC` 双缓冲，`present()` 一次 `BitBlt` 贴屏，实测 0–1.5 ms/帧。
- 图元：`clear / rect / circle / vgrad / line / linew / poly / text / text_c / measure`。
- 离屏：`sub(宽, 高)` 建一张同构内存位图（静态层先烤进去），`blit(目标, 源, x, y)` 贴回主画布；标题、办公室、房间、门洞、HUD、地图都走这条路径，动态帧只做 blit。
- 抠色贴图：`blit_key(目标, 源, x, y, 色值)`（msimg32 的 `TransparentBlt`）—— 把圆形 / 异形精灵烤成小图后贴出来，黑底自动镂空。比每帧三次 `circle + rect` 便宜一个数量级，地牢里的敌人 / 玩家 / 药水 / 金币都走这条。
- 脏值缓存：数值化的 HUD（血条 / 金币 / 深度）拼成一个 key，只有 key 变了才重排中文文本，否则整条 HUD 只贴一层 —— 中文字每帧重排是真实存在的开销，地牢 HUD 改成这样后帧率从 35 抬到 65+。
- 输入：`quit() / key(vk) / pressed(vk) / mouse() / down() / click()`。
- 定时器：`init` 里 `timeBeginPeriod(1)`、`close` 里 `timeEndPeriod(1)`。不加这一行时 `sleep(0.001)` 会睡满 15.6ms 的 tick，所有"每帧睡 1ms"的游戏被硬压到 30fps；加了之后实测 1.78ms。
- 高分屏：`init` 按 `GetDpiForWindow` 算出 `sc`（125% → 1.25），画布做成 `w*sc × h*sc`，再用 `GetSystemMetrics` 量边框 + `SetWindowPos` 把窗口撑到同样大；窗口刚建好时系统会用 `WM_DPICHANGED` 改回去，所以 `present()` 在前 256 帧里补几次。屏幕装不下时下调 `sc` 而不是切内容。
- 中文字体用 `CreateFontA`（14 参数）+ `Microsoft YaHei`，参数上限靠给解释器打的补丁（8 → 16）。
- 实测数字（单次调用，600×660）：`blit` 全屏 0.8~0.9ms、`rect` ~0.17ms、`text` ~0.19ms（其中 GDI 字形约 33us/字），`text` 的 Impor 侧开销已用"上次字号"快路压掉。详见 `性能与显示笔记.md`。

### inet · WSAPoll 代替 select

```impor
import inet
inet.init()
var ls = inet.listen(50999)
var cl = inet.connect("127.0.0.1", 50999)
var ready = inet.wait_read([ls], 3000)     // 有事件才 accept，不会卡
var sv = inet.accept(ls)
inet.send(cl, "hi")
print(inet.recv(sv, 512))
```

`wait_read(连接列表, 超时毫秒)` 返回可读的连接列表，底层是 `WSAPoll`（pollfd 每项 8 字节：fd / events / revents，`POLLRDNORM = 256`）。实测回环双向收发通过。

### 解释器的一处补丁（FFI 参数上限）

`CreateWindowExA` 要 12 个参数、`CreateFontA` 要 14 个，原版 FFI 上限是 8。已改成 16：

- `...\Impor 5.6.0\impor\builtins.py`：`len(vals) > 8` → `> 16`
- `...\Impor 5.6.0\impor\ctrans.py`：`len(args) > 8` → `> 16`，错误文案同步

## 原生版《点亮生命树》

`games\lifetree\native.impor`（约 700 行，只依赖上面四个原生模块）：

```
py -3.11 -X utf8 "...\Impor 5.6.0\Impor.py" run "games\lifetree\native.impor"
```

- 夜空 34 条渐变 + 月亮三层光晕 + 90 颗闪烁星 + 两层山影 + 菱形湖面
- 树：主干 3 段 + 5 对镜像主枝 + 每节点小枝 + 220 片叶，153 段；生长值到哪、枝条就亮到哪
- 鼠标提灯（光晕 + 十字）、光点（十字星芒 + 呼吸缩放）、灰雾（暗眼 + 漂浮）、粒子、飘字、连击倍率
- HUD：能量 / 连击 / 生长% / 倒计时 + 底部生长条；100 秒限时，胜/负结算幕布，`R` 重开、`Esc` 退出
- 音效在启动时用 `iwav` 合成 5 个 wav，运行时只 `isnd.play(名字)`

## 写原生层踩的新坑

- **FFI 传 token 必须写 `ptr`**，漏了就 access violation 直接崩。
- **`CreateFontIndirectA` 会把字宽写成 -1（文字被压成一根竖线）**，改用 `CreateFontA`（14 参数）就好。
- **颜色不是 RGB**：GDI 的 COLORREF 是 `r + g*256 + b*65536`，别按 #RRGGBB 传。
- **`CreateWindowExA` 传中文标题会乱码**，标题必须走 `SetWindowTextW` + UTF-16LE 缓冲。
- **判退出用 `IsWindow(hwnd)`**，别用 `MSG.hwnd == 0`（本机会莫名收到 hwnd=0 的消息，主循环秒退）。
- **`sockaddr_in` 的地址必须写在偏移 4**（不是 8），而且**不能把地址拼进第一个 i64 的高 32 位**——数值超过 double 的整数精度（2⁵³），写进去就错位，`connect` 会卡死或报 10049。
- **IP 要按「内存字节」算**：`127.0.0.1` 写成 `127 + 0*256 + 0*65536 + 1*16777216 = 16777343`，这才是 `7F 00 00 01`；按大端数值算出来是 `0x7F000001`，落到内存里变成 `1.0.0.127`。
- `int()` 不一定在，别用它做 IP 解析，字符自己算：`ord(ch) - 48`。

## 引擎共用外壳层（第二批：做一次，所有游戏复用）

这批模块放在库根，任何游戏 `import` 即可，把原先每款各写一遍的状态机、持久化、特效、配置、动画、BGM、排行榜、联机会话抽成共用模板。

### 接入方式：iscene 统一外壳

```impor
var S = iscene.create({"w":600,"h":660,"title":"最后的防线","id":"lastdef",
                       "name":"最后的防线","help":HELP,
                       "bgm":{"name":"def_bgm","kind":"tri","freq":180.0,"dur":2.0,"amp":0.16}})
while iscene.begin(S)
    var act = iscene.input(S)        // "start" / "restart" / ""
    if act == "start" or act == "restart"
        new_match()
    if iscene.playing(S)
        update(iscene.dt(S))
        draw_field(iscene.cv(S))
    else
        if iscene.title(S)
            draw_title(iscene.cv(S))
        if iscene.over(S)
            draw_over(iscene.cv(S))
    iscene.render(S)
iscene.finish(S)
iscene.commit(S, score)              // 写最高分 + 入本地榜
iscene.end(S, score)                 // 结算停 BGM
```

ESC 语义：对战中 = 暂停，暂停中 = 继续，标题 / 结算 = 退出。

### 旧作外壳迁移进度

- 已接入 `iscene` 外壳：`lastdef`、`netduel`、`night`（午夜后宫）、`lifetree/native.impor`（点亮生命树原生版）、`lifeline`（抢救生命线）、`biocomp`（生化公司，均已由 tkinter 保留模式重写为 igfx 即时模式）。
- 归档：`lifetree` 废弃 tkinter 旧版在 `games/lifetree/_archive/`，`biocomp` 旧 tkinter 版在 `games/biocomp/_archive/`；活动入口分别为 `native.impor`、`game.impor`。

### 模块一览

| 模块 | 职责 | 主要接口 |
| --- | --- | --- |
| iscene | 统一场景外壳：四态机 / 暂停 / 设置 / 帮助 / 键位 / HUD / 存档榜 / BGM / 擦除转场 / 帧率自适应降级 | create / cv / dt / title / playing / over / begin / input / render / finish / start / commit / end / play_fade / degrade_level / quality_tier |
| istate | 标题 / 对战 / 暂停 / 结算四态机 | create / to / is / start / pause / resume / toggle_pause / is_paused / game_over / restart |
| igfx | Win32 真窗口 + GDI 双缓冲；DPI 感知 1:1；矩形 / 圆 / 渐变 / 线 / 多边形 / 中文文字；文本 / 度量 / 渐变缓存命中率统计 | 见源码导出；cache_stats / cache_stats_reset |
| ipause | 暂停菜单五项：继续 / 重开 / 设置 / 帮助 / 退出 | create / layout / draw / handle |
| ihelp | 帮助页折行分页 | create / draw / handle / reset |
| ikeys | 键位自定义 + 键名表；同键冲突自动互换并提示 | create / draw / handle / key_name / conflict_for |
| isetting | 设置面板：音量 / 静音 / 画质 / 窗口 / 键位 | create / open_panel / close_panel / is_open / draw / handle |
| ihud | FPS、平均帧耗 ms、峰值帧；F3 开关 | create / tick / hotkey / draw / toggle / show / hide |
| ipart | 常驻粒子池：爆炸 / 碎片 / 火花 / 命中闪光 / 烟 / 扩散环 / 金币 / 治疗 / 爆发；雨雪天气；画质档位限流 | new_pool / set_weather / set_tier / boom / debris / spark / flash / smoke / ring / coin / heal / burst / update / draw / count / clear |
| ianim | 精灵表切帧、动画推进、定帧；动画状态机（待机 / 移动 / 受击 / 死亡）；缓动曲线与数值补间；离屏资源缓存 | make / update / draw / draw_index / reset / set_index / frame_count / create_sm / set_state / state / update_sm / draw_sm / ease / tween / tween_update / tween_value / tween_done / tween_reset |
| icollide | 纯 Impor 2D 碰撞：矩形 `[x,y,w,h]` / 圆 `[x,y,r]` / 旋转矩形 `[cx,cy,w,h,ang°]` / 多边形 / 线段相交 / 射线-圆 | rects_hit / circles_hit / point_rect / point_circle / circle_rect / circle_hit_rect / rect_center / rect_overlap_area / point_rotrect / circle_rotrect / point_poly / segments_hit / ray_circle |
| ipool | 通用实体对象池（子弹 / 敌人 / 飘字复用槽位，避免每帧新建 dict） | create / obtain / recycle / alive / recycle_all / count / capacity |
| isave | 本地持久化（扁平 ini：`save/igame.ini`）：最高分 / 进度 / 解锁 / 多档存档槽（带一步回滚点 `.bak.ini`）/ 游玩次数 / 最近时间；坏行跳过、坏档可修复或还原备份 | get_str / get_int / get_float / get_bool / put / set_float / set_bool / best / set_best / is_unlocked / unlock / level_max / mark_level / touch / plays / last_played / last_num / save_slot / load_slot / slot_exists / restore_slot / clear_slot / set_max / stat / keys / reload / repair / restore_backup / reset_game |
| iconfig | 键位 / 音量 / 静音 / 画质 / 窗口档位配置；支持整体导出 / 导入（dict 或 ini 文本，换机备份键位设置） | load / save / get / put / volume / muted / quality / window_label / binding / set_binding / volume_gain / export_dict / import_dict / export_str / import_str |
| irank | 本地 Top10 排行榜（按 id 分组，降序）；可序列化 / 线上合并（同名取最高分） | add / list_rows / best / clear / encode / merge |
| ibgm | 背景循环音乐；音量 / 静音读 iconfig | init / play_loop / play_seq_loop / stop / current |
| isession | gnet 之上联机会话：建主 / 加入 / 收发 / 断线判断 / 断线重连 / 多连接广播；UDP 同网段房间发现 | host(port) / join(ip,port) / update / send / drain / is_open / dropped / retries / reconnect_ready / reconnect / broadcast / clients / close / local_ip / announce_room / discover / discover_close |
| isync | 联机排行榜同步：骑 TCP 行协议 `rank <game> <payload>`，终局发榜、对端按同名取最高分合并 | apply_message / send_rank / broadcast_rank |
| igames | 游戏清单 + 帮助表元数据（大厅 / 帮助 / 排行榜共用） | count / get / path_of / id_of / exe_of / help_of / index_of |

### 持久化与配置落盘位置

- `save/igame.ini`：扁平 `game.field = value` 键值；最高分、关卡进度、解锁内容、存档槽、游玩次数、最近时间都在这里，关掉程序长期保留。
- 配置（键位、音量、静音、画质、窗口档位）与存档同走 `isave`，`iconfig` 负责读写与归一化（布尔存 `1/0`，音量按 0..1 增益）。

### 打包

`打包游戏.bat`（调 `IgamePack.ps1`）：交互选 / 指定 id / `--all` 全部打包。产物在 `dist\`：优先 imporc 原生编译出 `<id>.exe`；当前 imporc 子集模式不支持 FFI 与部分标准模块，含窗口 / 音频 / 网络的游戏原生编译会失败，脚本自动回落到 `dist\<id>.run.bat`（解释器启动兜底：cd 库根 → `Impor.py run` 绝对脚本路径 → pause）。

### 联机方向

- 共用层 `isession` 只做 1v1 会话；`netduel` 是 1v1 乒乓对战演示，`coopdef` 是双人协作守防线演示（主机权威 + 60ms 快照广播，客机只上行输入 + 渲染）。
- 同机回环演示用 `127.0.0.1`；跨机把客机 `HOST_IP` 改成主机 `isession.local_ip()` 那个地址。
- 排行榜同步：终局双方把本地 Top10 经 `isync` 互发，对端按「同名取最高分」合并；联机房间内的实时分数由主机快照广播。
- 房间发现：主机在 UDP 50998 广播 `room <game> <tcpport> <name>`，客机 `isession.discover()` 非阻塞轮询列出同网段主机房间；发现监听懒创建、进程内复用，退出大厅 `discover_close()` 释放。

### 引擎自检

`_engine_selftest.impor` 覆盖暂停菜单五项与越界、帮助分页、键名表、HUD 切换、粒子四象限 / 碎片 / 雨雪常驻 / 回收、精灵表切帧 / 推进 / 定帧、缓动曲线与数值补间、矩形 / 圆 / 旋转矩形 / 多边形 / 线段 / 射线判定、存档进度 / 解锁 / 多档槽位 / 回滚还原 / 键位设置导入导出、同键冲突互换、排行榜降序排序，以及一段固定工作量的耗时门禁（超时直接 FAIL）。


## 性能：按需重画 + 图元层优化（第二轮）

一句话（第三轮已修正）：**瓶颈不在 GDI，在 Impor 解释层** —— 原生 `ffi_call` 本身只有 3us，但解释器执行一条语句要 5~8us，一个图元函数体内十几条语句，于是 0.1~0.2ms/次成了硬下限；全屏 BitBlt 才 0.8ms，而一个 2×2 的小方块也要 0.1ms。省语句数才有效，省 FFI 调用数没用。

| 项目 | 改动前 | 改动后 | 做法 |
| --- | --- | --- | --- |
| 万世（civ）帧时间 | 43.9ms | 4.4ms 静止 / ≈10ms 有变化 | 脏帧跳过 + 静态 UI 层 + 数字条缓存 |
| 观星（tianwen）帧时间 | 42.6ms | 36.9ms | `circle` 去画笔 |
| 雨夜峡谷（moba）帧时间 | 34.9ms | 28.6ms | 同上 |
| `igfx.circle` 单次 | 0.9~1.6ms | 0.17ms | `NULL_PEN` 只填充，不走描边路径 |
| `igfx.rect` 单次（每块换色） | 0.19~0.20ms | 0.14ms | 系统 `DC_BRUSH` + 同色连画不重设 |

可复用的三招（`games/civ/game.impor` 里有完整实现）：

1. **静态 UI 层**：把不动的侧栏 / 顶条画进一张 `ui_build()` 建的离屏画布，每帧只 `blit_part` 两块（离屏画布不透明，不能整张贴）。
2. **数字条缓存**：点阵数字按 `(缩放, 颜色, 数值)` 缓存成小画布，热路径一次 `blit_key`（品红当抠色）。
3. **脏帧跳过**：`scene_key()` 把影响画面的全部状态串成签名，签名没变就不重画、也不 `present`；另加"连续 40 帧没变强制重画一次"兜底。逐帧动画的游戏（观星、雨夜峡谷）用不上这招。

细节、踩坑（stock 句柄不能手写 `-18`/`-8`）和复现命令见 `性能与显示笔记.md` 第八节。

## 性能：热图元瘦身（第三轮）

上一轮末尾留的"做批处理接口"被实测否掉了，这一轮把结论钉死并顺手做了能做的。

**为什么批处理不划算**：原生调用只要 3us，而解释器跑一条语句要 5~8us。`PolyPolygon` 一次画 100 个矩形确实只要 0~1ms（逐个 `rect` 要 15~19ms），但把 100 个矩形的坐标写进原生缓冲区本身就要 5 次 `ffi_write_i64` + 4 次取值/缩放，折合每个 60us —— 封装成 `igfx.rects()` 后实测 0.19ms/个，比单个 `rect` 还慢，接口已删。

**这一轮真正做的**：把 `rect` / `circle` 里的 4 次 `_px()` 函数调用内联、把 `DC_BRUSH` / `NULL_PEN` 句柄提到模块变量。同进程 A/B（新旧交替 5 轮）：`rect` 353 → 213us，**1.65 倍**。`_engine_selftest` 69、`_regression_matrix` 160、`launcher` 31、`gnet` 9 全过，五款游戏冒烟存活，万世/观星/雨夜峡谷/大厅截图颜色正常。

**下一步只剩两条路**（都需要动 Igame 以外的代码）：① 给 `zxwin64.dll` 加"场景级"原生函数（把整圈星星、整排血条这类固定图案的循环搬进 C）；② 修 `Impor.py compile` 的产物——它生成的是真 Python（理论上 5~10 倍），但 `ffi_*` 没有被 `impor.runtime` 暴露出来，一跑就 `NameError`。详见 `性能与显示笔记.md` 第九节。

## 性能：编译成 Python 跑（第四轮）

改了语言运行时的四处坑，现在 `Impor.py compile` 的产物真能跑 Igame 了，被 import 的库（igfx / imath / igames / iscene）也会一起转译成 Python——否则只有主脚本提速，热函数还在解释执行。

| 项目 | 解释执行 | 编译执行 |
| --- | --- | --- |
| 观星 tianwen | 39.7~44.7 ms | 16.6~17.7 ms（2.3×） |
| 雨夜峡谷 moba | 38.6~39.2 ms | 9.8~10.0 ms（4.0×） |
| 游戏大厅 | 6.7 ms · 149fps | 2.9 ms · 339fps（2.3×） |
| 单轮 rect+circle+text | 1476 us | 294 us（5.0×） |

```powershell
pwsh -File tools\build_py.ps1        # 32 个入口编到 build\py
pwsh -File tools\run_py.ps1 moba     # 跑编译版（内部设 IMPOR_COMPILED=1）
```

- **失败即回退**：转译不了、产物语法错、执行期抛异常，都退回解释执行，游戏不会打不开。
- **启动缓存**：转译结果落在 `.impor\compiled\`，键带 mtime+大小，源码一改自动换新。
- **帧率观测**：放一个空文件 `.impor\perf_on`，每 60 帧打一行 `FPS xx · 帧 yy ms`（真实帧间隔）。

万世（civ）是脏帧跳过，静止时不 `present`，所以帧率统计对它无意义；它本来就是 4.4ms。

原生 DLL 那条路（`zxwin64.dll` 批处理）这轮动不了：DLL 是 x64，本机没有 gcc / cl / clang / zig，随包 tcc 只有 libtcc 没有 exe。细节和踩坑见 `性能与显示笔记.md` 第十节。
