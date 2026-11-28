# islang 源码库

这里放了一套可以用当前 isc 执行的小库。每个文件以一个 `space` 提供接口。用 `Math::gcd(12,18)` 可以直接访问导出成员，也可以先写 `use Math;` 再调用 `gcd(12,18)`。

## 接口

| 接口 | 行为 |
| --- | --- |
| `Math::min(a,b)`、`Math::max(a,b)` | 取两个 `i32` 的较小值或较大值 |
| `Math::clamp(value,lower,upper)` | 把 `i32` 限在闭区间内。若 `lower > upper`，断言失败 |
| `Math::gcd(a,b)` | 计算两个非负 `i32` 的最大公约数。`gcd(0,0)` 返回 `0` |
| `Math::ceil_div(value,divisor)` | 对非负 `i32` 被除数和正 `i32` 除数做向上取整除法 |
| `Math::pow(base,exponent)` | 计算整数幂。底数是 `i32`，指数是非负 `i32`。指数为零返回 `1`，溢出由 isc 报告 |
| `Text::is_empty(value)` | 判断 `str` 是否为空 |
| `Text::or_else(value,fallback)` | 字符串为空时返回备用值。两个实参按普通函数调用规则求值 |
| `Types::Pair<A,B>` | 构造带 `first`、`second` 字段的结构类型 |
| `Types::ArrayOf<T,N>` | 构造分量类型为 `T`、长度为 `N` 的数组类型。`N` 是非负整数字面量 |

`gcd`、`ceil_div` 和 `pow` 会对超出所列参数范围的输入报告断言失败。类型构造发生在编译期。当前 isc 支持局部结构体和字段访问，数组接口提供的是类型实体。

## 运行示例

[批处理计划](../examples/library/batch_plan.is) 用最大公约数确定每组大小，计算需要的组数，并给空标签选一个默认值。程序用断言检查结果，同时使用包装符 `->` 调用函数、用倒置符 `^` 应用泛式。

当前 isc 的入口是单份源码。编译示例时先把需要的库文件置于调用方之前，再把整份源码传给 isc。在仓库根目录执行以下 PowerShell 命令。

```powershell
$OutputEncoding = [Text.UTF8Encoding]::new($false)
$files = 'lib/math.is', 'lib/text.is', 'lib/types.is', 'examples/library/batch_plan.is'
((Get-Content -LiteralPath $files -Raw -Encoding utf8) -join "`n") |
    .\build\gcc\isc.exe --run -
```

Linux 上使用同样的文件顺序。

```sh
cat lib/math.is lib/text.is lib/types.is examples/library/batch_plan.is |
    ./build/gcc/isc --run -
```

断言全部通过时输出 `()`。从标准输入编译时，诊断以 `-` 标记源码，其行号对应拼接后的文本。
