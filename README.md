<p align="center">
  <picture>
    <source media="(prefers-color-scheme: light)" srcset="assets/banner_readme_light.jpg">
    <img src="assets/banner_readme.jpg" alt="islang" width="420">
  </picture>
</p>

<h1 align="center">islang</h1>

<p align="center"><strong>一门可以在编译期构造和解构程序实体的静态类型编程语言。</strong></p>

<p align="center">
  用 <code>form</code> 在编译期构造类型、函数和其他实体，用 <code>patt</code> 观察它们的语义结构。<br>
  运行时程序可以交给 ISVM 执行，也可以生成带具体类型的 C 源码。
</p>

<p align="center">
  <a href="#项目状态"><img src="assets/badge_status.svg" alt="开发阶段：实验性"></a>
  <a href="#编译目标"><img src="assets/badge_targets.svg" alt="后端：ISVM 和 C"></a>
  <a href="#编辑器"><img src="assets/badge_editors.svg" alt="编辑器：VS Code 和 LSP"></a>
</p>

<p align="center">
  <a href="#快速开始">快速开始</a> ·
  <a href="docs/manual.md">语言手册</a> ·
  <a href="examples/README.md">可运行示例</a> ·
  <a href="lib/README.md">源码库</a> ·
  <a href="#编辑器">编辑器</a>
</p>

## 看一段代码

```islang
struct Box<T: type> {
    value: T,
};

form Double<N: i32>: i32 => const (N * 2);
fn unbox(box: Box<i32>): i32 => box.value;

let answer = Box<i32>{Double<21>};
unbox(answer)
```

`Box<i32>` 在编译期构造类型，`Double<21>` 在编译期计算出 `42`。`unbox(answer)` 是运行时函数调用，脚本以它的结果作为输出。

## 快速开始

需要支持 C++20 的 GCC、Ninja 和 CMake 3.21 或更高版本。确认 `g++` 和 `ninja` 在 `PATH` 上，然后在仓库根目录运行：

```sh
cmake --preset gcc
cmake --build --preset gcc
```

将示例保存为 `hello.iss`，然后执行：

```sh
./build/gcc/isc --run hello.iss
```

Windows PowerShell 使用 `./build/gcc/isc.exe --run hello.iss`。终端应输出：

```text
42
```

`.iss` 是可直接执行顶层语句的脚本；`.is` 的顶层构成模块，可以用 `use mod` 导入，也可以提供无参的 `fn main` 作为运行入口。`.isp` 用于保存 [isprim 原语源码](examples/isprim/field_access.isp)。

<details>
<summary>Windows 上选择 GCC 和运行测试</summary>

如果终端找到了旧版 GCC，把所用的 MinGW-w64 `bin` 目录放在 `PATH` 前面，再配置项目。可以用 `g++ --version` 确认实际选中的版本。运行 `ctest --preset gcc` 时也应保留同一个 `bin` 目录；测试程序需要加载与构建版本匹配的运行库。

</details>

## 语言特性

| 特性 | 可以用它做什么 |
| --- | --- |
| [编译期构造](examples/comptime/form_entities.iss) | 用 `form` 接收和返回编译期实体，在同一语言中生成类型和值。 |
| [语义解构](examples/composite/patterns.iss) | 用 `patt` 匹配类型、字段和表达式等实体结构，并捕获需要复用的部分。 |
| [词法模式与 DSL](examples/comptime/lexical_dsl.iss) | 用 `patt$` 匹配词法单元、提取表达式和块。示例用 `form` 定义了 `for n in collection { ... }`。 |
| [类型身份](examples/composite/type_entities.iss) | 等价的结构类型复用身份；显式 `type` 声明可以建立新的名义身份。 |
| [存储与指针](examples/functions/pointer_lifetimes.iss) | `let` 建立存储，`use` 建立名称绑定。普通指针的初始化、权限和生存期在编译期检查，原生 C 中以普通地址表示。 |

## 编译目标

同一份脚本可以交给不同的输出模式。以下命令假定 `isc` 已在 `PATH` 上；也可以使用上面的构建路径。

| 命令 | 用途 |
| --- | --- |
| `isc --run hello.iss` | 编译到 ISVM 并执行。 |
| `isc --emit-c -o .ignore/CArtifacts/QuickStart/hello.c hello.iss` | 生成可交给 C 编译器的源码，使用 C 函数、结构体和控制流表达程序。 |
| `isc --emit-vm hello.iss` | 查看 ISVM 指令。 |
| `isc --emit-prim hello.iss` | 查看语法糖展开后的 isprim 源码。 |

生成 C 前，先运行 `cmake -E make_directory .ignore/CArtifacts/QuickStart`。然后用 `gcc -std=c11 -O2 .ignore/CArtifacts/QuickStart/hello.c -o .ignore/CArtifacts/QuickStart/hello -lm` 编译成可执行文件。对于包含递归、枚举和数组更新的程序，可参照[路线计分示例](examples/library/route_costs.iss)和 [C 后端说明](docs/manual.md#生成-c-源码)。

## 编辑器

- [VS Code 扩展](editors/vscode/README.md)为 `.is`、`.iss` 和 `.isp` 提供语义着色、诊断、补全、定义跳转和实体悬停。
- [通用 LSP 服务](editors/lsp/README.md)通过标准输入输出与其他编辑器连接。

## 项目状态

> [!NOTE]
> islang 仍处于实验阶段，语法和工具链会随设计演进。请以[手册中的实现范围](docs/manual.md#当前运行时覆盖)和[仓库内的可运行示例](examples/README.md)为准。

<details>
<summary>从哪里阅读实现</summary>

从[编译器入口](src/compiler/compiler.cpp)可以跟踪各个阶段：[解析](src/compiler/parser)生成语法结构，[语义分析与编译期求值](src/compiler/semantic)构造实体，[投影](src/compiler/project)将运行时操作降低到 [LIR](src/compiler/lir)，再由[后端](src/compiler/codegen)生成产物。

在仓库根目录运行 `ctest --preset gcc` 可以执行编译器、后端和语言示例的回归测试。面向代码助手的约定和验证入口见 [AI 快速导览](docs/ai-guide.md)。

</details>
