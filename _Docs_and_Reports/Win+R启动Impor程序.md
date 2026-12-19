# NO.1
Win+R
cmd
impor repl                             进交互式解释器
# No.2
Win+R
cmd
impor-ide                              打开图形编辑器

## 若要运行.impor程序
impor check 脚本.impor                  只做语法检查
impor compile 脚本.impor --exe          打包成 exe
imporc build 脚本.impor -o 脚本.exe      原生编译（不需要 Python）
impor --help                           全部子命令
将"脚本"替换为真实文件名
注意事项：⚠️ 别在 Win+R 里写 impor run xxx.impor：能跑，但执行完窗口立刻关闭，你看不到结果（真要这样用，写成 `cmd /k impor run xxx.impor）
## 或
在impor-ide/Impor编辑器中直接运行