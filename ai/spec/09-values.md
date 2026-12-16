## 7. 值与真值

- 类型只有：`int`（int64）`float` `bool` `str` `none` `list` `dict` `obj` `function`
- 真值：`0` `0.0` `""` `none` `[]` `{}` 为假，其余为真
- `and` / `or` **返回操作数本身**：`1 and 2` → `2`，`0 or "x"` → `"x"`
- `==` 永不抛错，跨类型返回 `false`：`1 == true` 是 `true`，`"1" == 1` 是 `false`
- 整数溢出抛 E1012，不回绕
- 递归上限 3200 层
- 字典遍历顺序 = **插入顺序**
- `arrsort` 原地排序，返回 `none`

---
