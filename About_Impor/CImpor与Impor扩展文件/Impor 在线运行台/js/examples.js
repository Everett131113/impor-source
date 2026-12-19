/* 示例库 —— 纯数据，页面与 Node 校验脚本共用 */
(function (global) {
  'use strict';
  var EX = [];

  EX.push({
    id: 'hello', group: '入门', title: '你好，Impor',
    desc: '变量、字符串插值、print 多参数',
    code: [
      'var name = "Impor"',
      'var year = 2026',
      'print("你好，" + name + "！")',
      'print("版本年份：", year)',
      'print("插值写法：{name} 出生于 {year}")',
      'print(1 + 2 * 3, (1 + 2) * 3)'
    ].join('\n')
  });

  EX.push({
    id: 'fib', group: '入门', title: '递归与循环',
    desc: '函数隐式返回、for 区间、累加',
    code: [
      'func fib(n)',
      '    if n < 2',
      '        return n',
      '    return fib(n - 1) + fib(n - 2)',
      '',
      'var out = ""',
      'for i in 0..10',
      '    out = out + to_str(fib(i)) + " "',
      'print(out)',
      '',
      'var total = 0',
      'for i in 1..5',
      '    total += i * i',
      'print("平方和 =", total)'
    ].join('\n')
  });

  EX.push({
    id: 'struct', group: '类型', title: '结构体 Point',
    desc: 'struct 字段、new 构造、属性赋值',
    code: [
      'struct Point',
      '    var x = 0',
      '    var y = 0',
      '',
      'var p = new Point(3, 4)',
      'print("p =", p.x, p.y)',
      'set p.x = 10',
      'print("移动后：", p.x, p.y, "，和为", p.x + p.y)',
      '',
      'var q = new Point(1, 2)',
      'var arr = [p, q]',
      'var total = 0',
      'for item in arr',
      '    total = total + item.x + item.y',
      'print("所有点坐标之和 =", total)'
    ].join('\n')
  });

  EX.push({
    id: 'enum', group: '类型', title: '枚举与 match',
    desc: 'enum 常量、match 分支、变量绑定',
    code: [
      'enum Color { RED = 10, GREEN = 20, BLUE = 30 }',
      '',
      'func name_of(c)',
      '    match c',
      '        case Color.RED',
      '            return "红"',
      '        case Color.GREEN',
      '            return "绿"',
      '        else',
      '            return "蓝"',
      '',
      'print(Color.RED, Color.GREEN, Color.BLUE)',
      'print(name_of(Color.GREEN))',
      'print(Color.BLUE > Color.RED)'
    ].join('\n')
  });

  EX.push({
    id: 'class', group: '类型', title: '类与继承',
    desc: 'class、方法、self、super、字段默认值',
    code: [
      'class Animal',
      '    var name = "无名"',
      '    func __init__(n)',
      '        set self.name = n',
      '    func speak()',
      '        return self.name + " 发出声音"',
      '',
      'class Dog(Animal)',
      '    var breed = "中华田园犬"',
      '    func speak()',
      '        return self.name + "：汪！"',
      '    func info()',
      '        return self.breed',
      '',
      'var d = new Dog("旺财")',
      'print(d.speak())',
      'print(d.info())',
      'var a = new Animal("牛")',
      'print(a.speak())'
    ].join('\n')
  });

  EX.push({
    id: 'closure', group: '进阶', title: '闭包计数器',
    desc: '函数是一等值、匿名函数、nonlocal',
    code: [
      'func make_counter()',
      '    var n = 0',
      '    func next()',
      '        nonlocal set n = n + 1',
      '        return n',
      '    return next',
      '',
      'var c1 = make_counter()',
      'print(c1(), c1(), c1())',
      'var c2 = make_counter()',
      'print(c2(), c2())',
      '',
      'var double = func (x) { return x * 2 }',
      'print(double(21))'
    ].join('\n')
  });

  EX.push({
    id: 'container', group: '进阶', title: '数组与字典',
    desc: '下标、负索引、切片、字典方法',
    code: [
      'var arr = [5, 3, 9, 1, 7]',
      'print(arr[0], arr[-1], len(arr))',
      'print(arr[1:4])',
      '',
      'var d = {"name": "Impor", "stars": 5}',
      'print(d["name"], d.get("stars"))',
      'd["fork"] = 3',
      'print(keys(d))',
      'print(values(d))',
      '',
      'var s = "浏览器里也能跑"',
      'print(s[0], s[-1], s[1:3])',
      'print(len(s))'
    ].join('\n')
  });

  EX.push({
    id: 'error', group: '进阶', title: '异常处理',
    desc: 'exception / raise / catch / finally',
    code: [
      'exception AgeError',
      '',
      'func check(age)',
      '    if age < 0',
      '        raise AgeError("年龄不能为负：" + to_str(age))',
      '    return age',
      '',
      'try',
      '    print(check(18))',
      '    print(check(-3))',
      'catch AgeError e',
      '    print("捕获：", e.msg)',
      'finally',
      '    print("检查结束")'
    ].join('\n')
  });

  EX.push({
    id: 'pipe', group: '进阶', title: '管道与 C 风格循环',
    desc: '|> 管道、for(init;cond;step)、do-until',
    code: [
      'func inc(x) { return x + 1 }',
      'func dbl(x) { return x * 2 }',
      '',
      'print(3 |> inc |> dbl)',
      '',
      'var sum = 0',
      'for i = 0; i < 5; i++',
      '    sum += i',
      'print("sum =", sum)',
      '',
      'var k = 0',
      'do',
      '    k += 2',
      'until k >= 6',
      'print("k =", k)'
    ].join('\n')
  });

  EX.push({
    id: 'report', group: '综合', title: '成绩统计',
    desc: '字典遍历、字符串拼接、条件分支',
    code: [
      'var scores = {"语文": 88, "数学": 96, "英语": 79}',
      'var total = 0',
      'var best = ""',
      'var best_score = -1',
      '',
      'for k in keys(scores)',
      '    var v = scores[k]',
      '    total = total + v',
      '    if v > best_score',
      '        best_score = v',
      '        best = k',
      '',
      'print("总分：", total)',
      'print("平均：", total / len(scores))',
      'print("最高：", best, best_score)',
      '',
      'if total > 250',
      '    print("评语：稳")',
      'else',
      '    print("评语：还需努力")'
    ].join('\n')
  });

  global.IMPOR_EXAMPLES = EX;
  if (typeof module !== 'undefined' && module.exports) module.exports = EX;
})(typeof window !== 'undefined' ? window : globalThis);
