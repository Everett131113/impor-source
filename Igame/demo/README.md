# demo —— 库演示脚本

跑法（cwd = 库根）：

```
py -3.11 D:\ImporWork\impor471\Impor.py run demo\demoaudio.impor
```

| 脚本 | 内容 | 操作 |
| --- | --- | --- |
| `demo3d.impor` | 3D 旋转神殿 | 自动旋转，右上角显示面数与 ms/帧 |
| `demoaudio.impor` | 8 键合成器 | 数字键 1~8 弹琴 · 空格 胜利音 · S 升阶 |
| `demophys.impor` | 弹球盒子 | 点击踢球 · 空格 随机踢 · R 重置 |
| `demognet.impor` | 联机回环聊天 | 自起主机 + 客机，自动收发与回声 |
| `demoinet.impor` | 原生 socket 演示 | 回环收发 |
| `示例-一行启动.impor` | 一行启动示例 | 读代码即可 |

这些脚本都支持 `--smoke`（无人值守跑完自动退出，回归用）。它们跟 `games\` 下的正式游戏没有依赖关系，可以随意改动或删掉。