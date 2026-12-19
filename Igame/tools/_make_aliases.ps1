$ErrorActionPreference = 'Stop'
$root = 'C:\Users\41482\Desktop\Impor_Master_Files\Igame'
$enc = New-Object System.Text.UTF8Encoding($false)

# id, 目录/别名名, 入口脚本, bat 文件名
$TABLE = @(
  @('menu','游戏大厅','games/menu/game.impor','玩《游戏大厅》.bat'),
  @('night','Impor的午夜后宫','games/night/night.impor','玩《Impor的午夜后宫》.bat'),
  @('lex2048','词法2048','games/lex2048/game.impor','玩《词法2048》.bat'),
  @('lexrain','词法雨躲袭','games/lexrain/game.impor','玩《词法雨躲袭》.bat'),
  @('rush','狂奔','games/rush/game.impor','玩《狂奔》.bat'),
  @('lastdef','最后的防线','games/lastdef/game.impor','玩《最后的防线》.bat'),
  @('lifetree','点亮生命树','games/lifetree/native.impor','玩《点亮生命树》.bat'),
  @('lifeline','抢救生命线','games/lifeline/game.impor','玩《抢救生命线》.bat'),
  @('biocomp','生化公司','games/biocomp/game.impor','玩《生化公司》.bat'),
  @('netduel','联机对决','games/netduel/game.impor','玩《联机对决》.bat'),
  @('coopdef','协作守防线','games/coopdef/game.impor','玩《协作守防线》.bat'),
  @('rogue','地牢远征','games/rogue/game.impor','玩《地牢远征》.bat'),
  @('xiangqi','中国象棋','games/xiangqi/game.impor','玩《中国象棋》.bat'),
  @('lexmelon','词法大西瓜','games/lexmelon/game.impor','玩《词法大西瓜》.bat'),
  @('dawn','当朝阳穿过地平线','games/dawn/game.impor','玩《当朝阳穿过地平线》.bat'),
  @('radio','雨夜电台','games/radio/game.impor','玩《雨夜电台》.bat'),
  @('lasttrain','末班车','games/lasttrain/lasttrain.impor','玩《末班车》.bat'),
  @('twentyfive','二万五千里','games/twentyfive/game.impor','玩《二万五千里》.bat'),
  @('lms3d','二万五千里3D','games/lms3d/game.impor','玩《二万五千里》3D.bat'),
  @('longmarch','伟大的长征','games/longmarch/game.impor','玩《伟大的长征》.bat'),
  @('jademaster','解玉','games/jademaster/game.impor','玩《解玉》.bat'),
  @('civ','万世','games/civ/game.impor','玩《万世》.bat'),
  @('moba','雨夜峡谷','games/moba/game.impor','玩《雨夜峡谷》.bat'),
  @('ring','雨夜擂台','games/ring/game.impor','玩《雨夜擂台》.bat'),
  @('delta','雨夜行动','games/delta/game.impor','玩《雨夜行动》.bat'),
  @('blackout','跳闸','games/blackout/game.impor','玩《跳闸》.bat'),
  @('lastwater','涨潮线','games/lastwater/game.impor','玩《涨潮线》.bat'),
  @('rainwalk','雨夜漫游','games/rainwalk/game.impor','玩《雨夜漫游》.bat'),
  @('lamp','灯','games/lamp/game.impor','玩《灯》.bat'),
  @('demolish','拆','games/demolish/game.impor','玩《拆》.bat'),
  @('codecity','指令之城','games/codecity/game.impor','玩《指令之城》.bat'),
  @('tianwen','观星','games/tianwen/game.impor','玩《观星》.bat')
)

$made = 0; $bad = @()
foreach ($item in $TABLE) {
  $id = $item[0]; $alias = $item[1]; $entry = $item[2]; $bat = $item[3]

  # 1) 入口脚本必须在
  $entryFull = Join-Path $root ($entry -replace '/', '\')
  if (-not (Test-Path -LiteralPath $entryFull)) { $bad += "缺入口: $id -> $entry"; continue }

  # 2) 中文别名包 games\<别名>\__pkg__.impor
  $dir = Join-Path $root "games\$alias"
  if (-not (Test-Path -LiteralPath $dir)) { New-Item -ItemType Directory -Path $dir | Out-Null }
  $pkg = "// 别名包：`"$alias`" -> $id`n// 用法：import $alias  或者双击同名的 玩《$alias》.bat`nimport launcher as lch`n`nlch.play_game(`"$id`")`n"
  [System.IO.File]::WriteAllText((Join-Path $dir '__pkg__.impor'), $pkg, $enc)

  # 3) 根目录 玩《…》.bat
  $batText = "@echo off`r`nchcp 65001 >nul`r`ncd /d `"%~dp0`"`r`npy -3.11 -X utf8 `"$root\launch_game.py`" `"$($entry -replace '/', '\')`"`r`nif errorlevel 2 pause`r`nexit /b 0`r`n"
  [System.IO.File]::WriteAllText((Join-Path $root $bat), $batText, $enc)
  $made++
}

Write-Output "生成完成: $made / $($TABLE.Count)"
if ($bad.Count -gt 0) { Write-Output '--- 问题 ---'; $bad | ForEach-Object { Write-Output $_ } }