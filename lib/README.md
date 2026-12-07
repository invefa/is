# islang 源码库

每个 `.is` 文件的顶层内容组成一个模块 `space`。库函数和泛式从文件顶层直接导出。仓库根目录下的脚本可以用 `use Math = mod "lib/math.is";` 为模块取名，再调用 `Math::gcd(12, 18)`。也可以写 `use mod "lib/math.is"::gcd;` 单独引入 `gcd`。模块路径相对于引用处的源文件。

[类别库](kinds.is) 通过预导入的 `::Kinds` 提供，可直接使用 `::Kinds::Type`、`::Kinds::Region` 等类别模式。

标准库以零成本抽象为设计原则。类型构造、模式和泛式在编译期完成的工作，不为程序留下额外的运行时状态或检查。需要检查、分配或复制的接口应在契约中说明这些行为，避免把运行时成本藏在看似只做描述的接口里。

## 整数 `math.is`

| 接口 | 行为 |
| --- | --- |
| `Math::min(a,b)`、`Math::max(a,b)` | 取两个 `i32` 的较小值或较大值 |
| `Math::abs(value)` | 取 `i32` 的绝对值。最小 `i32` 的绝对值超出范围，报告溢出 |
| `Math::clamp(value,lower,upper)` | 把 `i32` 限在闭区间内。若 `lower > upper`，断言失败 |
| `Math::gcd(a,b)` | 计算两个非负 `i32` 的最大公约数。`gcd(0,0)` 返回 `0` |
| `Math::lcm(a,b)` | 计算两个非负 `i32` 的最小公倍数。任一实参为零时返回 `0`，结果超出 `i32` 范围时报告溢出 |
| `Math::ceil_div(value,divisor)` | 对非负 `i32` 被除数和正 `i32` 除数做向上取整除法 |
| `Math::pow(base,exponent)` | 计算整数幂。底数是 `i32`，指数是非负 `i32`。指数为零返回 `1`，溢出由 isc 报告 |

`gcd`、`lcm`、`ceil_div` 和 `pow` 会对超出所列参数范围的输入报告断言失败。

## 文本 `text.is`

| 接口 | 行为 |
| --- | --- |
| `Text::is_empty(value)` | 判断 `str` 是否为空 |
| `Text::or_else(value,fallback)` | 字符串为空时返回备用值。两个实参按普通函数调用规则求值 |
| `Text::is_ascii_digit(value)` | 判断 `char` 是否为 `'0'` 至 `'9'` |
| `Text::is_ascii_alpha(value)` | 判断 `char` 是否为 ASCII 大写或小写字母 |
| `Text::is_ascii_alphanumeric(value)` | 判断 `char` 是否为 ASCII 字母或数字 |
| `Text::is_ascii_whitespace(value)` | 判断 `char` 是否为空格或 U+0009 至 U+000D 的 ASCII 空白字符 |

## 类型 `types.is`

| 接口 | 行为 |
| --- | --- |
| `Types::Pair<A,B>` | 构造带 `first`、`second` 字段的结构类型 |
| `Types::ArrayOf<T,N>` | 构造分量类型为 `T`、长度为 `N` 的数组类型。`N` 是非负整数字面量 |
| `Types::Option<T>` | 构造枚举，可用 `none()` 表示无值，用 `some(value)` 携带一个 `T` |
| `Types::Result<T,E>` | 构造枚举，用 `ok(value)` 携带 `T`，用 `err(error)` 携带 `E`。即使 `T` 和 `E` 相同，两个变体仍可分别匹配 |

例如 `let data: Types::ArrayOf<i32,3> = [1, 2, 3];` 用数组值初始化相应类型的 region。

## 切片 `slice.is`

| 接口 | 行为 |
| --- | --- |
| `Slice::get<T>(values,index)` | 按从零开始的 `usize` 下标返回 `Option<T>`。越界时返回 `none()` |
| `Slice::first<T>(values)`、`Slice::last<T>(values)` | 返回首项或末项，空切片返回 `none()` |
| `Slice::position<T>(values,predicate)` | 返回首个满足谓词的下标，类型为 `Option<usize>` |
| `Slice::any<T>(values,predicate)` | 至少一项满足谓词时返回 `true`。空切片返回 `false` |
| `Slice::all<T>(values,predicate)` | 每项都满足谓词时返回 `true`。空切片返回 `true` |

这些接口接受 `T[]`。可用 `array[..]` 从数组得到切片。谓词的类型为 `fn(T): bool`，从下标零开始逐项调用，结果一旦确定就停止。空切片不会调用谓词。

## 运行示例

[批处理计划](../examples/library/batch_plan.iss) 用最大公约数确定每组大小，计算需要的组数，并给空标签选一个默认值。程序用断言检查结果，同时使用包装符 `->` 调用函数、用倒置符 `^` 应用泛式。

[切片查询](../examples/library/slice_queries.iss) 在字符切片中查找首个 ASCII 数字，将下标或错误原因交给 `Result` 的不同变体。

示例声明了所需模块。在仓库根目录运行入口文件即可。

```powershell
.\build\gcc\isc.exe --run .\examples\library\batch_plan.iss
.\build\gcc\isc.exe --run .\examples\library\slice_queries.iss
```

Linux 上使用同一个入口。

```sh
./build/gcc/isc --run examples/library/batch_plan.iss
./build/gcc/isc --run examples/library/slice_queries.iss
```

断言全部通过时输出 `()`。库中的错误会显示库文件的路径及行列。
