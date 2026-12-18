# 把不可信判单逻辑下沉给 Impor

宿主（Flask / 标准库 HTTP）持有订单库和黑名单，判单逻辑本身由模型生成或用户提交，
跑在 Impor 里。主程序一行不改，改的只是"跑那段逻辑"的方式。

```
rule.impor          不可信：判单逻辑
server_stdlib.py    零依赖 HTTP 服务（本机实测用这个）
app.py              同样的逻辑写成 Flask（需要 pip install flask）
templates/index.html
```

跑零依赖版：

```powershell
python server_stdlib.py 8077
curl.exe -X POST --data-binary "A100,2,99.5" http://127.0.0.1:8077/judge
curl.exe -X POST --data-binary "A100,abc,1"   http://127.0.0.1:8077/judge
curl.exe -X POST --data-binary ""             http://127.0.0.1:8077/run/spin
```

跑 Flask 版：

```powershell
pip install flask
python app.py
```

前置条件：先构建 DLL。

```powershell
cd ..\..\..\imporc_core
.\build.ps1 -NoTest
.\build_embed.ps1
```

实测结果与说明见 `docs/宿主嵌入.md`。
