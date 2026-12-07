# islang

<picture>
  <source media="(prefers-color-scheme: light)" srcset="assets/banner_light.jpg">
  <img src="assets/banner.jpg" alt="islang" width="480">
</picture>

[图标和横幅配色](assets/README.md)

islang 是语言名，编译器叫 isc。当前版本可以检查源码、执行编译期求值，并把程序编译到内存中的 ISVM 运行。

[AI 快速导览](docs/ai-guide.md)概括语言模型和验证入口。[使用手册](docs/manual.md)解释现有语法、实体及编译期与运行时的规则。[示例索引](examples/README.md)提供可以独立运行的源码。

[VS Code 扩展](editors/vscode/README.md)支持 `.is`、`.iss` 和 `.isp`，提供语法高亮、编译器诊断、补全、参数提示、定义跳转、实体悬停和语法树。

[通用 LSP 服务](editors/lsp/README.md)通过标准输入输出向其他编辑器提供增量诊断、补全、跳转和语义着色。

[islang 源码库](lib/README.md)提供整数算法、字符判断、类型泛式和泛型切片查询，以及可运行的示例。

每个 `.is` 文件的顶层内容共同构成模块的 `space`。在 `calc.is` 顶层写 `pub fn add(a:i32, b:i32) { a + b }`，同目录的文件就可以用 `use mod calc;` 绑定模块，再调用 `calc::add(20, 22)`。在 `.iss` 脚本里可以直接执行顶层语句。模块提供无参数的 `fn main` 时也可以运行。库示例可直接用 `isc --run examples/library/batch_plan.iss` 运行。

## 编译器源码

[编译器入口](src/compiler/compiler.cpp) 组装各个阶段。实现和测试的构建目标分别在 [src/CMakeLists.txt](src/CMakeLists.txt) 和 [tests/CMakeLists.txt](tests/CMakeLists.txt)。

| 目录 | 职责 |
| --- | --- |
| [source](src/compiler/source) 与 [lexer](src/compiler/lexer) | 读取源文件和模块，记录位置并生成 token |
| [syntax](src/compiler/syntax) 与 [parser](src/compiler/parser) | 语法数据、优先级和语法规则。解析器按绑定、表达式、调用、复合构造、控制流和编译器控制项组织 |
| [semantic](src/compiler/semantic) | 实体和语义树。elab 解析名称并构造实体，eval 执行编译期求值 |
| [isprim](src/compiler/isprim) 与 [analysis](src/compiler/analysis) | 原语输出、语法糖检查和编辑器分析 |
| [project](src/compiler/project)、[lir](src/compiler/lir)、[codegen](src/compiler/codegen) 与 [vm](src/vm) | 投影运行时操作、保存 LIR、生成并执行 ISVM 指令 |

## 构建 isc

需要支持 C++20 的 GCC、Ninja 和 CMake 3.21 或更高版本。下面的命令在实现仓根目录执行。先用 `g++ --version` 确认终端能找到合适的 GCC，本仓已用 GCC 14.2 验证。

```powershell
cmake --preset gcc
cmake --build --preset gcc
.\build\gcc\isc.exe --help
```

如果 PowerShell 找到了旧版 GCC，可以在配置前把新版 GCC 的 `bin` 目录放到当前会话的 `PATH` 前面。下面的路径对应一套 MinGW-w64 GCC 14.2 安装，按本机位置替换。

```powershell
$env:Path = 'D:\Applications\MinGW\64\14.2\bin;' + $env:Path
```

Windows 上构建得到的 isc 已静态链接 MinGW 运行库，可以直接从普通终端启动。运行 CTest 时，请在当前终端保留构建所用的 MinGW `bin` 路径。C++ 测试程序需要加载同版本的运行库。若 Windows 报出 `0xc0000139`，请检查 `PATH` 中是否有旧版 MinGW 排在前面。Linux 上同一预设的可执行文件为 `./build/gcc/isc` 。

## 写一个程序试试

在 VS Code 里新建 `build/try.iss` ，用 UTF-8 保存下面的源码。先用这个文件试写，Git 会忽略 `build/` 下的内容。

```is
use double = fn(n:i32):i32 => n * 2;
let mut 数值 = 20;
数值 = 数值 + 1;
let result = if(数值 > 0) double(数值) else 0;
assert(result == 42);
```

```powershell
.\build\gcc\isc.exe --run .\build\try.iss
```

断言通过时入口返回 unit，isc 打印 `()` 并以状态码 `0` 退出。把最后一行改成尾表达式 `result`，isc 会直接打印 `42`。

| 想做什么 | 从实现仓根目录执行 |
|---|---|
| 运行并打印结果 | `.\build\gcc\isc.exe --run .\build\try.iss` |
| 生成带具体类型的 C 源码 | `isc --emit-c -o build/route_costs.c examples/library/route_costs.iss` |
| 查看 ISVM 指令 | `.\build\gcc\isc.exe --emit-vm .\build\try.iss` |
| 导出原语源码 | `.\build\gcc\isc.exe --emit-prim -o .\build\try.isp .\build\try.iss` |
| 按可读预设生成原语 | `.\build\gcc\isc.exe --emit-prim --sugar readable .\build\try.iss` |
| 查看顶层绑定和实体编号 | `.\build\gcc\isc.exe .\build\try.iss` |

修改 `.iss` 源码后直接重新执行命令即可。语法或语义诊断由 isc 打印在终端，格式包含文件名、行和列。只想试一行表达式时，可以从标准输入传入源码。

```powershell
'assert(20 + 22 == 42);' | .\build\gcc\isc.exe --run -
```

分组声明与调用可以逐层建立函数或泛式。返回的函数可以保留外层的局部存储。用 `isc --run examples/functions/closures.iss` 可以查看共享捕获和部分应用的断言示例。规则见[柯里化](docs/manual.md#柯里化)和[闭包](docs/manual.md#闭包)。

## 试试实体身份

把 `build/try.iss` 改成下面的代码，再用 `--run` 检查两个名字是否引用同一个字段 region。

```is
use Pair = struct {
    x:i32;
    use alias = x;
};
use first = Pair::x;
use second = Pair::alias;
assert(const first == second);
```

用默认模式还可以看到 `Pair` 显示为 `struct fields=1`，`first` 和 `second` 的编号相同。编号只用于观察本次编译中的实体身份。

路径符 `::` 用来取得名称绑定，指派符 `.` 用来按位置取元组分量类型，或把字段 region 应用到实例。

```is
use T = (flag:bool, count:i32);
struct S {
    count: T.count,
};
let mut x = S{42};
x.count = x.count + 1;
assert(x.S::count == 43);
assert(x.S::count == x.count);
```

`T::count` 得到位置 `1` ，`T.count` 得到类型 `i32` 。`x.S::count` 和 `x.count` 读取同一个字段。字段继承实例的可写性，`let mut x` 足以允许改写。结构体、数组和元组的实例都可整体传参和返回，也可以按各自的规则存取分量。

## 在 islang 里写断言

内置的 `assert` 是接收 bool 的运行时 fn。内置泛式 `assert_const` 在编译期验证它的布尔表达式。两者都会报告断言的失败位置。

`const` 修饰后面的完整表达式，`const 1 + 2 * 3` 会在编译期得到 `7`。只想让一部分在编译期求值时，用括号围住整个 `const` 表达式，比如 `(const 1 + 2) * factor`。

```is
assert(1 + 2 == 3);
assert_const<1 + 2 == 3>;

let via_expression = if(true) 42 else 0;
let via_block = if true { 42 } else { 0 };

assert(via_expression == via_block);
assert(via_block == 42);
```

可以直接运行 [控制流示例](examples/basics/control.iss)，也可以通过 [示例索引](examples/README.md) 查看其他可运行程序和诊断用例。

## 用泛式构造实体

应用 `form` 时写 `S<i32>`，左尖括号紧接前件。编译器按指称检查实参与结果的类别或值类型，并在编译期执行构造。普通 `fn` 调用写作 `f(x)`，在运行时执行。

```is
struct Box<T> {
    value:T,
};

use MakeBox = form<T: ::Kinds::Type>: ::Kinds::Type => struct { value:T };
assert_const<const Box<i32> == MakeBox<i32>>;

let box:Box<i32> = _{42};
assert(box.value == 42);
```

更多用法见 [泛式示例](examples/comptime/form_entities.iss)。

## 把试验保存成回归用例

先用 CLI 确认结果或诊断。涉及执行结果或错误的用例可以加到 [VM 测试](tests/vm/execution.cmake) 。成功用例写退出码 `0` 和预期输出，失败用例写退出码 `1` 和诊断匹配式。

```cmake
check(--run "let n = 21; n * 2" 0 "42")
check(--run "let n:i32; n" 1 "uninitialized region")
```

```powershell
ctest --preset gcc -R vm_execution
```

只检查类型构造、名称绑定或实体身份的用例可以加到 [编译器原语测试](tests/compiler/primitives.cmake) ，用 `ctest --preset gcc -R primitives` 运行。运行全部测试用 `ctest --preset gcc` 。
