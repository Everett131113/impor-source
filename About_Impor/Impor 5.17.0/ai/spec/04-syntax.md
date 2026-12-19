## 3. 语法骨架（照抄改）

<!--compact:start-->
```impor
// 注释用 // 或 #；## 是文档注释

var a = 1          // 声明
set a = 2          // 赋值（也可直接 a = 3）
const LIMIT = 10   // 常量

if a > 0 {
    print("正")
} elif a == 0 {
    print("零")
} else {
    print("负")
}

while a < 3 {
    a += 1
}

for i in range(0, 5) {      // 0 1 2 3 4，右开
    print(i)
}

for x in [10, 20] { print(x) }
for ch in "ab" { print(ch) }
for k in {"a": 1} { print(k) }   // 遍历的是键

def add(x, y) -> int {
    return x + y
}

class Animal {
    def __init__(self, name) {
        self.name = name
    }
    def speak(self) -> str {
        return self.name + " 叫"
    }
}

class Dog(Animal) {
    def speak(self) -> str {
        return super.speak() + "：汪"    // super 后面不带括号！
    }
}

var d = new Dog("旺财")

exception 业务错误

try {
    raise 业务错误("出事了")
} catch 业务错误 e {
    print(e.msg)          // 消息字段是 .msg，不是 .message
} finally {
    print("收尾")
}
```

缩进块和 `{}` 块都行，**同一文件别混用**。单行块也合法：`if x > 0 print("正")`。
<!--compact:end-->

---
