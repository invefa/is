# islang 使用手册

本手册描述当前仓库中的 islang 和编译器 isc。标为 `is` 的代码默认可以保存为 UTF-8 编码的 `.iss` 文件，再用 `--run` 执行。需要多个文件的模块示例会注明文件名，预期报错的示例会注明诊断。

在同一工作区中，[islang 语言规范](../../IsplDocs/spec/README.md)按语言模型、类型、存储和编译期构造组织规则。可从规范的逐实体索引查阅身份、可观察结构和原语展开。

- [设计原则](#设计原则)
- [编译期实体](#编译期实体)
- [构建与运行](#构建与运行)
- [编译器控制项与原语源码](#编译器控制项与原语源码)
- [源码与基本值](#源码与基本值)
- [名称与存储](#名称与存储)
- [控制表达式](#控制表达式)
- [函数与命名空间](#函数与命名空间)
- [编译期求值](#编译期求值)
- [结构体和字段](#结构体和字段)
- [其他复合类型与名义类型](#其他复合类型与名义类型)
- [模式与 concept](#模式与-concept)
  - [类别指称与 Kinds](#类别指称与-kinds)
  - [签名模式](#签名模式)
  - [和类型模式](#和类型模式)
- [泛式](#泛式)
- [诊断与实现范围](#诊断与实现范围)

## 设计原则

islang 用编译期实体描述类型、存储和计算。实体的定义同时交付对该实体的引用。名称可以用来复用已有描述，例如两个 `use` 绑定可以指向同一个 region。对该 region 的读取在值位发生，对实际位置的写入要等到运行时。投影将程序需要执行的部分映射到指令和存储，编译期的名称、模式和泛元组可以在此消去。

同一种语义结构应有相同的观察结果。结构体字段短写建立的 region 和展开后的 `use` 一样可匹配。柯里化的分组写法展开为多层签名或多次调用。语法糖会在 isprim 中降到原语，或由文件显式列出需要保留的写法。指称里的 is 检查对象自身，fit 检查对象是否适合当前位置。比如 region 和位置表达式可以同样适合一个值位，各自仍保留自己的 compent 类别。

零成本抽象是后端和标准库的设计原则。编译期能证明的条件不在运行时重复检查，也不为此保存运行时状态。运行时检查、分配和复制来自语言操作或库接口明确规定的行为。

## 构建与运行

需要支持 C++20 的 GCC、Ninja 和 CMake 3.21 或更新版本。CMake 预设使用终端 PATH 中的 g++。在 Windows 上可以使用 MinGW-w64 GCC，当前仓库验证过 GCC 14.2。

~~~powershell
cmake --preset gcc
cmake --build --preset gcc
.\build\gcc\isc.exe --help
~~~

下面的 Windows 命令默认从仓库根目录执行。其他平台使用相应的可执行文件路径，例如 ./build/gcc/isc。

| 命令 | 作用 |
| --- | --- |
| `isc file.iss` | 解析并检查源码，输出顶层绑定和本次编译中的实体编号 |
| `isc --run file.iss` | 编译到内存中的 ISVM 程序并执行，输出入口结果 |
| `isc --emit-prim -o file.isp file.iss` | 展开语法糖，写出可重新编译的 isprim 源码 |
| `isc --emit-prim --sugar readable file.iss` | 输出原语源码并按预设保留可读的短写 |
| `isc --emit-vm file.iss` | 输出 ISVM 指令、局部槽及外部导出记录 |
| `isc --analyze file.iss` | 输出 JSON 语法树、实体和编译诊断，供编辑器使用 |
| `isc --analyze --source-path file.iss -` | 分析标准输入，用 `file.iss` 的路径解析依赖模块 |
| `isc --run -` | 从标准输入读取 islang 源码并执行 |
| `isc --help`、`isc --version` | 查看用法或版本标记 |

`isc --run` 输出的内容由文件入口的尾表达式决定。下面输出 `42`。

~~~is
// Expected output: 42
use double = fn(n:i32):i32 => n * 2;
let n = 21;
double(n)
~~~

尾表达式后加分号，会将它改成语句。没有尾表达式的入口返回 unit，isc 输出 `()`。如果只想验证代码，就用断言写出预期，成功时结果为 `()`。失败的源码检查或运行退出码为 `1`，命令参数错误为 `2`，成功为 `0`。结果写入标准输出，诊断写入标准错误。`--analyze` 使用 JSON 交付源码诊断，成功生成分析报告时以 `0` 退出。

整数按十进制输出，布尔值显示为 `true` 或 `false`，字符串直接输出其内容。若文件名以短横线开头，可写 `isc --run -- -demo.iss`。在 `--emit-vm` 模式下，isc 只展示生成的程序。

默认的检查模式主要展示实体构造和名称绑定。使用 `--run` 可以继续检查投影、VM 执行和运行时断言。同一次检查中，两个名字显示同一个实体编号，表示它们引用同一个实体。编号是本次编译的展示信息。

用 `isc --emit-prim -o file.isp file.iss` 可以查看展开后的写法。省略 `-o` 时，isc 将 isprim 写到标准输出。输出会补写可确定的指称、数字类型后缀以及可表达的推导签名。展开 `in` 时需要显式指定退出目标的，生成的标记按目标在源码中的顺序编号，避开已有标记。输出保留源文件是脚本还是模块，并沿用相对模块路径，所以可以放在源文件旁边再运行。泛式体中依赖形参的操作会保留待应用时判定的部分。

## 编译器控制项与原语源码

编译器控制项使用 `#`。开放的 `#名称(参数)` 必须独占一行。封闭的 `#[名称(参数)]` 可以与目标写在同一行。两种形态由各控制项定义各自的有效范围。文件级单参数控制项也接受 `#[名称 = 参数]`，例如 `#[isprim = space]`。控制项各自规定目标和有效位置。

`#isprim(scope)` 和 `#isprim(space)` 位于文件头，分别选用脚本和模块语义。脚本可用 `#isprim(scope, @out)` 给隐式顶层 scope 加标记。isprim 在展开后仍需退出原脚本顶层时会写出这个标记。仍可读取旧的 `script`、`module` 参数及 `// isprim module` 文件头。

### 语法糖开关

`patt` 是模式关键词。文件开头写 `#[legacy_pattern = true]` 可以兼容旧拼写 `pattern`。该开关默认关闭，关闭时 `pattern` 可以作普通名称。isprim 输出使用 `patt`。

`.isp` 只允许显式启用的语法糖。文件头用 `#sugar([规则名, ...])` 列出可用规则，或用 `#[sugar = [规则名, ...]]`。生成时列表写在 `#isprim` 之后。手写的 `.isp` 也可以直接以 `#sugar` 开头。没有列表时，启用集合为空。编译器在用到受限规则的位置报告规则名。位置确实无法展开时，例如匿名结构没有类型路径、泛式定义尚无可补全的结果指称，原语可保留相应的缺省形式。

生成 isprim 时，`--sugar strict` 是默认规则，展开可展开的语法糖。`--sugar readable` 允许保留字段所属类型、region 类型和 `use` 指称这三项省略。也可以逐项指定，例如 `--sugar field_access,let_type_omission`。文件头记录产物里保留的规则。泛式中的调用若在输出时还无法确定其前件，可以显式保留 `enum_variant_call`，供后续应用时选择语义。预设之后调整，也不会改变已有文件的选项。

| 生成器可保留的规则 | 形式 |
| --- | --- |
| `field_owner_omission` | 有可引用类型时保留 `p._::x`。也可以将 `p.x` 展开到这一层 |
| `field_access` | 保留成员指派简写 `p.x` |
| `let_type_omission` | 保留 `let:_ = expr` |
| `use_constraint_omission` | 保留 `use x := expr;` 的明确覆写语义 |
| `wildcard_selection` | 将仅含通配项的 `S::{*}` 写成 `S::*` |
| `slice_start_omission` | 保留 `a[..hi]` 的默认起点 |
| `numeric_suffix_omission` | 保留数值字面量的缺省后缀 |
| `numeric_separator` | 保留数字之间的下划线 |
| `array_initializer_colon` | 保留数组键的简写 `key: value`，原语使用 `key => value` |
| `boundary_expansion` | 保留列表或构造位置的后置 `!` 展开 |
| `member_expansion` | 保留 `name!: T` 或 `_!: T` 的成员转发 |
| `match_pattern_omission` | 省略分支左件的 `patt` 前缀，isprim 默认补全 |
| `pattern_capture_omission` | 省略 `P as name: C` 中的通配描述、捕获名或空指称，例如 `as n`、`as n: C` 和 `P as: C` |
| `enum_variant_call` | 允许 `E::number(1)` 或调用变体别名 |
| `fn_result_omission`、`form_result_omission` | 保留可推导的结果类型或结果指称 |
| `constructor_type_omission` | 保留可推导类型的 `_{...}` |
| `fn_expression_body`、`form_expression_body` | 用 `=> expr` 简写函数或泛式的封闭定义体 |
| `unbraced_if_arm` | 条件带括号时，省略任意一侧分支的花括号 |
| `export_shorthand` 与 `named_entity` | 两项同时开启时保留 `#[export(c)] fn name(...)` |

下列规则也可在手写的 `.isp` 中显式启用。除了上面的导出组合，生成器会展开这些写法。

| 规则 | 形式 |
| --- | --- |
| `named_entity`、`anonymous_constructor_form`、`named_region`、`const_binding` | 具名构造、匿名构造泛式、具名 `let`、`const name = expr;` |
| `binding_list`、`scoped_binding`、`postposed_binding` | 多项绑定、`in` 绑定、`use` 或 `let` 的后置 `as` 赋名 |
| `visibility_block` | `pub { ... }` 或 `!pub { ... }` 将前缀依次拼到各语句前，沿用所在作用域 |
| `inferred_binding_name` | 从 `use mod a;`、`use mod "lib/a.is";` 或 `use S::item;` 取得绑定名 |
| `implicit_subject`、`field_initializer`、`field_declaration`、`inline_type_binding` | 构造体内的 `.field`、`field: expr` 初值、字段声明简写及 region 类型位的具名结构声明 |
| `positional_initializer` | `S{a, b}` 按字段声明顺序提供初值 |
| `parameter_groups`、`argument_groups`、`form_type_omission` | 以分号分组的形参和实参，以及具名构造中的泛式形参默认指称 |
| `array_groups`、`array_reversal`、`operator_reversal` | 数组分号组、`^[...]` 和一元运算符倒置 |
| `wrapper_call`、`reversed_form_call`、`control_label_prefix` | `x->f()`、`x^F<>` 及在 `if` 或 `match` 后紧贴的块标记 |
| `enum_variant_declaration` | 枚举变体列表的 `empty`、`number(i32)` 等短写 |
| `bare_let` | 匿名 region 的 `let=expr` |
| `external_application` | `F<_, ...> inputs`、`F inputs` 与 `f inputs` 的外置调用 |

### 外部导出

`#export(c, fn表达式, "符号名")` 在文件顶层建立一条带 C ABI 的外部导出记录。目标在该处按普通实体规则解析，可引用名称、别名、模块成员或 `form` 生成的 fn。写 `#[export(c)] fn name(...)` 时，外部名从这个具名声明取得。两种写法降解为同一条导出操作。默认的 isprim 输出显式写出目标和符号名。

~~~is
fn add(x: i32, y: i32): i32 => x + y;
#export(c, add, "add_i32")

#[export(c)] fn twice(x: i32): i32 => x * 2;

assert(add(20, 22) == 42);
assert(twice(21) == 42);
~~~

导出记录归定义该控制项的文件。一个 fn 可有多个外部名称，单次编译的模块集合内每个外部符号名应唯一。普通的 `pub use` 和 `use` 仍按模块绑定规则工作。当前支持无运行时捕获的用户函数，参数及结果可用固定宽度数值类型或 `bool`，结果也可用 `()`。

`isc --emit-vm examples/functions/exports.iss` 会在指令前列出导出符号和 fn 编号。只有导出、没有 `main` 的模块也可以查看这份输出。当前后端将导出信息保留到编译产物，原生目标文件和 C 调用入口留待原生后端实现。

## 编译期实体

编译期实体（comptime entity，简称 compent）是编译器构造、绑定和检查的语义对象。类型描述可用的类型值，region 描述存储，expr 描述计算，literal 直接携带内容已知的 typed value。space、fn、form、patt 和 concept 也都是 compent。指称中的类别说明它是什么，值类型说明它能提供什么样的类型值。

~~~is
let mut counter: i32 = 20;
use alias = counter;
use offset = const 6 * 7;

alias = offset;
assert(counter == 42);
~~~

`use alias = counter` 保留原 region 的身份，赋值经由别名更新同一份存储。`const 6 * 7` 显式请求 constexpr 求值，交付含有 `42` 的 literal。编译期持有 region 的描述，运行时进入相应作用域时建立它的存储。

## 源码与基本值

### 源码

源码使用 UTF-8，可以有文件开头的 BOM。标识符首字符可用下划线或 Unicode 17.0 的 XID_Start 字符，后续字符可用 XID_Continue 字符，包括组合记号和多数文字系统的十进制数字。名称按原始拼写区分。诊断的行和列从 `1` 开始，列按 Unicode 码点计数。

`//` 注释延续到该行结束。`/* ... */` 可以跨行，在第一个 `*/` 处结束。块注释和空白一样分隔记号。字符串中的 `//`、`/*` 和 `*/` 是字面内容。缺少 `*/` 时，isc 会在块注释起点报告 `unterminated block comment`。

~~~is
/* A comment can span
   multiple lines. */
let result = 84 /* numerator */ / 2;
assert(result == 42); // Check the result.
assert("/* text */" == "/* text */");
~~~

### 标量和 unit

| 类型 | 当前用法 |
| --- | --- |
| `i8`、`i16`、`i32`、`i64` | 8、16、32、64 位有符号整数。无后缀的十进制整数默认是 `i32` |
| `u8`、`u16`、`u32`、`u64` | 8、16、32、64 位无符号整数 |
| `isize`、`usize` | 当前 ISVM 的有符号和无符号尺寸类型，宽度均为 64 位 |
| `f32`、`f64` | IEEE 754 浮点数，支持小数和十进制指数。无后缀的实数字面量默认是 `f64` |
| `bool` | `true`、`false`，支持 `!`、`==`、`!=` |
| `char` | 单引号包住的一个 Unicode 标量值，按标量值比较 |
| `str` | 双引号包住的 UTF-8 内容，支持相等和不等比较、参数传递和返回 |
| `()` | unit，表示正常完成且没有额外结果，可作函数返回类型 |

整数可用 `0b`、`0o`、`0x` 分别指定二、八、十六进制，例如 `0b10_1010`、`0o52` 和 `0x2a` 都等于 `42`。`0042` 仍是十进制，前缀可大写。下划线写在两个同进制数字之间。数值后缀可明确类型，如 `255u8`、`-32i16`、`1.25f32` 和 `1e3f64`。十进制整数、小数和指数的数字之间可以用单个 `_` 分隔，例如 `1_000u64`、`12.34_56f32` 和 `1e-0_3`。分组长度可以自定，数值按去掉下划线后的写法解释。初始化、赋值或形参位置有已知类型时，直接写出的数值字面量可由该类型推导。二元运算要求两个操作数类型一致，例如 `n + 1i64`。整数溢出和整数除零会报错。浮点除法和比较按 IEEE 754 结果处理，浮点取余使用截断商对应的余数。

`'中'` 和 `'\u{4e2d}'` 表达同一个 `char`。还可写 `'\n'`、`'\''` 等转义。字符可以存入 region、传参或返回。字符区间模式的两端限于 ASCII。

`str` 的内容不可变。可变 region 可以保存另一个字符串。支持转义 `\n`、`\r`、`\t`、`\"`、`\\`。源码内写换行符时使用转义。`"a//b"` 内的斜杠属于字符串内容。字符串比较依据内容，当前操作集中在字面量、赋值、相等比较和函数传递。

~~~is
let mut wide:i64 = 4294967296;
wide = 4294967297;
assert(wide + 1i64 == 4294967298i64);

let mut 文本 = "第一行\n第二行";
assert(文本 != "第一行\\n第二行");
文本 = "islang // 字符串中的斜杠";
assert(文本 == "islang // 字符串中的斜杠");
~~~

### 运算与分组

从紧到松，运算符的优先级如下。同一行的二元运算从左到右结合。括号可以指定分组。

| 优先级 | 写法 |
| --- | --- |
| 后置选择、构造、调用和更新 | `::`、`.`、下标、调用、倒置、后置 `!`、后置 `++` 和 `--` |
| 前置运算 | 前置 `!`、`~`、`+`、`-`、`&`、`*`、`++` 和 `--` |
| 乘除和取余 | `*`、`/`、`%` |
| 加减 | `+`、`-` |
| 移位 | `<<`、`>>` |
| 次序比较 | `<`、`<=`、`>`、`>=` |
| 等值比较 | `==`、`!=` |
| 与、异或、或 | `&`、`xor`、`\|`，依次降低 |
| 逻辑与、逻辑或 | `&&`、`\|\|`，依次降低 |
| 编译期求值 | `const` 取后面的完整表达式 |

算术和普通二元比较按从左到右的顺序求值。整数四则算术检查溢出，整数除法向零截断，除零和取余除零会报错。浮点算术采用基础类型的精度。

对同类型整数，`&`、`|`、`xor` 和一元 `~` 按固定宽度处理位。移位的右操作数可以是任意整数类型，合法范围是零到左操作数的位宽减一。左移舍弃超出的高位，右移对有符号整数复制符号位，对无符号整数补零。移位结果与左操作数同型。

布尔值使用 `!`、`&&` 和 `||`。布尔操作数上的 `&` 和 `|` 也分别表示短路逻辑与、或。布尔 `xor` 从左到右求出两个操作数并比较它们是否不同。

### 更新 region

`+=`、`-=`、`*=`、`/=`、`%=`、`&=`、`|=`、`xor=`、`<<=` 和 `>>=` 是复合赋值。算术复合赋值用于数值，位运算和移位的复合赋值用于整数。复合赋值先定位并读取左侧一次，再求右侧、计算新值并写回。普通 `=` 先求右侧，再定位左侧并写入。两者都交付实际写入的值，分号可以丢弃这个结果。赋值从右结合，`a = b = 42` 先写入 `b`，再将这次写入的值写入 `a`。

`++` 和 `--` 对已初始化、可写的数值位置加一或减一。前置形式返回新值，后置形式返回旧值。下标或指针形式的目标也只计算一次。整数更新沿用溢出检查，包含多次更新的表达式沿用普通求值顺序。

~~~is
let mut n = 20;
assert(n++ + ++n == 42);
assert(n == 22);

let mut a = [20, 22];
let mut i = 0;
a[i++] += a[1];
assert(i == 1);
assert(a[0] == 42);
~~~

## 名称与存储

### use 绑定实体

`use name = expr;` 给已有或新构造的实体提供一个名称引用。下例中的 `original` 和 `alias` 引用同一个 region，`saved` 是另一个 region，初始化时读取了当时的值。`later` 引用一个表达式，每次在值位使用时执行该表达式。

~~~is
let mut original = 1;
use alias = original;
use later = alias + 1;
let saved = alias;

alias = 10;
assert(original == 10);
assert(saved == 1);
assert(later == 11);
~~~

普通作用域按声明顺序解析名称，内层可以遮蔽外层的同名绑定。同一层的 `use x = expr;` 可以覆写现有绑定，编译器会发出警告。右侧先按已有绑定解析，覆写后已解析的引用和别名仍指向原来的实体。`space` 要求成员名唯一，重复声明会报错。在结构体的构造块里，重绑只改变名称引用。已经构造的 region 仍按原来的顺序参与字段布局。

`use x: _ = expr;` 显式给出由编译器推导的指称，可以简写为 `use x := expr;`，两种写法都不会产生覆写警告。指称符 `:` 根据右侧决定检查哪个关系。 `use x: let = expr;` 检查实体类别，对应 is 关系。 `use x:i32 = expr;` 检查值类型，对应 fit 关系。类型检查使用实体已有的值类型，并保留实体身份。写成 `use a = 1, b = a + 1;` 或 `use { a = 1, b = a + 1, }` 时，都会按顺序展开为 `use a = 1;` 和 `use b = a + 1;`。如果后面接 `in`，展开后的绑定仍只在同一个后件内可见。

语句也可先写实体再写名字。`use 1 + 1 as x;` 绑定表达式，`use let := 1 as cell;` 绑定匿名 region，`use struct { value: i32 } as Item;` 绑定结构体类型。`let 1 + 1 as x:i32;` 用值建立 region。两种形态也能作为子表达式。表达式中的绑定按源码顺序插入所在语句之前，因此同一语句里可以在 `as` 之前使用名称。每个 `if` 分支各有作用域，分支里的绑定在本分支开头建立，只有选中的分支才初始化它的 region。显式块和函数体也各自建立词法边界。

### 随位置解释的 `_`

`_` 的含义由语义位置决定。

| 位置 | 含义 |
| --- | --- |
| 函数体内的表达式 | 当前函数自身，匿名函数也可写 `_(args)` |
| 结构体或联合体构造作用域内的表达式 | 正在初始化的对象，`_.T::field` 选中该对象的字段 |
| `let _ = E;`、`let E as _;` | 省略 region 的名称，初始化遵循所在作用域的规则 |
| `let:_ = E` | 省略类型指称，由初值推导类型 |
| 模式描述位、形参命名位 | 通配或省略名称，按所在槽位解释 |
| `@_` | 空名称，作为作用域标签时跳过该块的 `done` 目标 |

需要在内层函数或构造作用域里继续引用外层的指代时，先写 `use self = _;`。别名保留所引用实体的身份。`_` 只由语义环境提供，`use _ = E;` 会报错。

### 内置名称与指称

前置 `::` 从预导入环境查找名称，可以在同名局部绑定存在时使用 `::i32`、`::Kinds::Region` 等引用。`Kinds` 的成员是由 [类别库](../lib/kinds.is) 定义的模式，可以取别名，再用于 `use` 或泛式的形参和结果指称。指称为类型时检查目标已有的值类型，保留原来绑定的实体。`is`、`fit`、`region` 和 `scope` 都可以用作普通名称。

~~~is
use i32 = str;
use CellKind = ::Kinds::Region;
use cell: CellKind = let mut: ::i32 = 20;
use alias: ::i32 = cell;
alias += 22;
assert(cell == 42);
~~~

### 单语句作用域

`use ... in` 将绑定或导入放进只覆盖一个后件的词法环境。正常完成时交付后件的语义值。`use T = i32 in T` 直接交付 `i32` 类型，`use T = i32 in concept { 42 => T }` 交付一个捕获了 `T` 的 concept。后件只交付编译期实体时，局部语句若需要运行时执行，会报告错误。后件自身显式要求编译期执行时，局部绑定按 constscope 处理，isprim 会写出 `const { ... }`。在后件中另写一对花括号时，由该块接收它自己的 `done`。具名 `let`、`const`、`fn`、`form`、`struct` 和模块绑定沿用这条规则。控制转移沿用原来所属的目标，例如 `use result = 42 in done result;` 结束外层块。原语输出用 `@_ { ... }` 表达局部绑定，并继承外层退出目标。

当前件只建立绑定时，`in` 保留后件的 compent，包括 expr 的结构和 place 的读写能力。例如 `(use Index = 0 in items[Index]) = 42` 写入选中的位置。isprim 可以用 constscope 建立局部绑定，再用 `@:` 直接交付结果。泛式中只给形参增加局部别名的写法也可以这样展开，形参类别由实际应用决定。

`let ... in` 的局部 region 在后件存在运行时用途时才建立实例。读取、写入和取址都算运行时用途。同一次执行中，多次使用同一个 region 共享一次初始化。编译器能确定没有运行时用途时，会在声明处提示初值不会执行。普通 `let` 执行到声明时即初始化。

~~~is
let mut answer = 20;
const extra = 21 in answer += extra;
let mut n = 0 in answer += ++n;
assert(answer == 42);

let scoped = (use x = 20 in x + 22);
assert(scoped == 42);

use T = (use Item = i32 in Item);
let value: T = 42;
assert(value == 42);

const total = use a = 20 in use b = a + 2 in const a + b;
assert_const<total == 42>;
~~~

### let 构造 region

region 是存储描述。运行进入相应的作用域时会建立存储实例。在赋值左侧使用 region 取得位置，在值位使用它会读取内容。`let n:i32 = 1;` 对应 `use n: patt let = let:i32 = 1i32;`。语法糖补全了名称的 region 类别指称，所以同一普通作用域内重复用具名 `let` 建立 region 不会产生覆写警告。新旧 region 各自独立，可以具有不同类型。已有别名继续引用旧 region。`let n = 1;` 由初值推导类型，在 isprim 中与显式标注类型的写法展开相同。`:` 是指称符，此处指定 region 的类型。`let { a:i32 = 1, b = 2, }` 和 `let a = 1, b = 2;` 都会构造两个 region。

可以单独写 `let:i32` 或 `let mut:_ = 20` 来构造未赋名的 region。这里的「匿名」表示该实体没有绑定名称，取得别名也不会改变它的身份。泛式也可以交付一个新 region。当声明处接纳尚未归属的 region 时，后续执行会在该作用域建立存储实例。再次绑定已经接纳的 region 只建立别名。下面两次泛式应用各构造了一个 region，因此改写其中一个不会改动另一个。

~~~is
form Cell<>: let => let mut:_ = 20;
use first = Cell<>;
use other = Cell<>;
use alias = first;

alias += 22;
assert(first == 42);
assert(other == 20);
~~~

普通 region 默认只能初始化一次。没有初值的 region 可以稍后赋值，之后的改写需要 `mut`。读取前必须已初始化。对于带分支的代码，检查覆盖所有能到达该读取位置的路径。

~~~is
use input = true;
let chosen:i32;
if input {
    chosen = 42;
} else {
    chosen = 0;
};
assert(chosen == 42);

let mut n = chosen;
n = n + 1;
assert(n == 43);
~~~

有可能已完成初始化的不可变 region，不能到另一个汇合位置再当成肯定未初始化的位置写入。循环体中给循环外的不可变 region 初始化时，编译器还会检查能否沿回边再次写入。可在初始化后直接退出循环，或者在每轮作用域内建立各自的局部 region。

### 块、尾表达式和 done

普通 `{ ... }` 建立自己的词法作用域。块末尾无分号的表达式是结果，省略尾表达式的块得到 unit。普通块的尾表达式和 `done` 必须交付运行时值。即使块里只有名称绑定，要交付类型等编译期实体，也要显式写 `const { ... }`。`done value` 提前给最近的普通块交付结果。`done` 交付 unit。能正常交付的路径需要同型。下面的 `if(true) done 40` 中，主体直接是 `done`，所以它退出外面的块。若把 `done` 写进新的花括号块，它会先作用于那个新块。

~~~is
let answer = 2 + {
    if(true) done 40;
    0
};
assert(answer == 42);
~~~

块也能被 `use` 绑定为表达式。同一个块在多个值位使用时各自执行一次，块内已经按定义处解析的引用保持原来的目标。需要保存一次执行的结果时，可以用 `let saved = block_name;`。

### 计算绑定名

`use (N)! = E` 先由 `N` 取得一个非空的名称实体，再以它的名称绑定 `E`。末尾的 `!` 在这个位置要求取出名称实体本身。若该名称已绑定到其他实体，仍取它的拼写。运行时作用域中也可用 `let (N)! = expr` 创建 region。

~~~is
form NameOf<> => @answer;
use (NameOf<>)! = 42;
assert_const<answer == 42>;
~~~

## 控制表达式

### if

`if cond { ... } else { ... }` 是条件表达式的原语。条件带括号时，两侧分支的花括号可以分别省略。直接写在分支位置的 `{ ... }` 就是分支体，写两层花括号可在分支内放一个普通 scope。`const { ... }` 则先构造自己的 constscope，再作为分支体里的后件。条件要求 `bool`。普通 `if` 的两个分支都要通过名称和类型检查，执行时只走选中的路径。省略 `else` 时，条件为假产生 unit。

每个分支都有独立的词法作用域。显式的分支块接收自身的 `done`。省略花括号的分支沿用外层退出目标，isprim 将它写成 `@_ { ... }`。

~~~is
let first = if(true) 42 else 0;
let second = if false { 0 } else { if true { 42 } else { 1 / 0 } };
assert(first == second);
~~~

### while、loop、break 和 continue

`while` 可以写带括号的条件和表达式体，也可以写无括号的条件和块体。条件变成假时，整个循环交付 `else` 的结果。没有 `else` 时，这条退出路径交付 unit。循环体正常完成时，其本轮结果会被丢弃。

`loop` 重复执行主体。主体可以使用块 `loop { ... }` 或带括号的表达式 `loop (expr)`，例如 `loop (break 42)` 交付 `42`。`break` 退出最近的循环，可以携带整个循环的结果。`continue` 进入最近循环的下一轮。`break` 退出时跳过 `while` 的 `else`。带值的 `break` 和条件失败的正常结果必须同型。循环体中还可以通过 `return` 退出所在的函数。

~~~is
let mut n = 0;
let found = while n < 5 {
    n = n + 1;
    if(n < 4) continue;
    break n;
} else {
    0
};
assert(found == 4);

let fallback = while(false) assert(false) else 42;
assert(fallback == 42);

let first:i32;
loop {
    first = 7;
    break;
};
assert(first == 7);
~~~


`const while` 和 `const loop` 在编译期检查条件并执行循环体。每轮有独立的词法作用域。
`use n = E` 建立当轮的绑定，`use n := E` 可以更新最近的、正在执行的编译期作用域中的绑定。
`const E` 或 `E!` 可先求值再绑定。若最近的绑定来自运行时或已保存的词法环境，这次绑定留在当前作用域。
`:=` 的原语写法是 `: _ =`。

```islang
const Total = {
    use n = 0;
    use total = 0;
    #[comptime_loop_limit(100)]
    const while n < 100 {
        use n := const (n + 1);
        use total := const (total + n);
    };
    done total;
};
assert_const<Total == 5050>;
```

`break` 可以交付编译期实体，`continue` 开始下一轮。`while` 在条件变为假时执行 `else`，
没有 `else` 时交付空 pack `<>`。可以用标签跳转到外围编译期循环。

默认每次进入一个循环最多执行 10000 轮。使用 `--comptime-loop-limit N` 调整全局上限。
`#comptime_loop_limit(N)` 独占一行，`#[comptime_loop_limit(N)]` 可以写在行内。
控制符影响所在词法作用域里从当前位置开始的循环，并被嵌套块继承。
局部值超过全局上限时，在控制符处提示并使用全局上限。设为零时仍可以检查条件，
条件为真的循环在第一次进入循环体前报错。

### 带标记的退出

`@name { ... }` 为块提供标记，`const @name { ... }` 为编译期块提供标记。`while@name` 和 `loop@name` 标记整个循环，`while cond @name { ... }` 标记循环体的块。`if@name` 和 `match@name` 标记整个表达式。

`done:@name value` 交付标记处的结果。`break:@name value` 和 `continue:@name` 的标记需要指向循环。循环上的带值退出跳过 `else`，交付值仍与循环的其他正常结果同型。标记按名称实体自身的名称在同一函数和执行阶段内查找。普通绑定不受标记影响。内外层同时生效的标记不能重名。先后执行的块或互斥分支可以重用名字。

定义标签使用以惰化符 `@` 开头的名称引用。`@out { ... }` 保留名称 `out`，`@(MakeLabel<@out>) { ... }` 保留泛式交付的名称。也可用 `@(LabelScope!)` 先求解 constscope。控制表达式的前缀标签使用同一形式，例如 `if@(MakeLabel<@out>) cond { ... }`。isprim 将带标签的 `if` 和 `match` 展开为带标签的块。

`done:`、`break:` 和 `continue:` 后是求值并交付 name 的表达式位。`done:out value` 直接引用没有绑定的名称。`done:MakeLabel<@out> value` 使用泛式的结果，`done:LabelScope value` 使用 constscope 的结果。`done:@out value` 显式保留拼写，适用于 `out` 已绑定其他实体的情况。可用圆括号给目标表达式分组。跟在目标后、以空白隔开的括号或块可作为退出值。

~~~is
let answer = @out {
    {
        if (true) done:@out 42;
    };
    0
};
assert(answer == 42);

let mut rounds = 0;
let result = loop@outer {
    rounds++;
    loop {
        if (rounds < 2) continue:@outer;
        break:@outer 42;
    };
};
assert(rounds == 2);
assert(result == 42);
~~~

### 忽略标签

`@_ { ... }` 仍建立独立词法作用域。空名称 `@_` 让该作用域跳过注册 `done` 目标，未指定标签的 `done` 继续向外查找。编译期作用域可写 `const @_ { ... }`，其退出目标限于编译期。空名称不能写作 `done:@_` 的目标。

~~~is
assert({ @_ { done 42; }; 0 } == 42);
const answer = { const @_ { done 42; }; done 0; };
assert_const<answer == 42>;
~~~

### `defer` 与作用域退出

运行到 `defer E;` 时登记 `E`，离开当前运行时作用域时按登记的逆序执行。`defer { ... }` 可以省略分号。尾值以及 `return`、`done`、`break` 的结果先求值，再执行延迟体；延迟体仍可读写尚未离开的局部 region。`continue` 也会执行它离开的作用域中已登记的延迟体。

延迟体内部可以有自己的作用域与控制流，但不能跳出延迟体。尚未执行到的 `defer` 不登记，也不会在编译期作用域或运行时故障上自动执行。这个原语只执行源码写出的操作，可作为以后库封装资源释放的基础。见 [退出顺序示例](../tests/language/defer.iss)。

## 函数与命名空间

### fn、fntype 和 fnproto

带函数体的 fn 可省略结果类型，编译器从可到达的 `return` 与函数体结果推导。遇到无法推导结果的递归环，需要显式声明结果类型。

带名称的签名可以单独建立原型，例如 `fn Step(value: i32): i32;`。
已有原型可通过 `Step { value + 1 }` 或 `Step => value + 1` 接上函数体。将形参名提供给已有 fntype，例如 `StepType(value)`，可以得到 fnproto。

fn 值以其 fntype 存入 region、作为实参或返回值传递，也可置于数组等复合值中。从 region 读出 fn 值后使用普通调用语法，ISVM 会调用运行时取得的目标。函数值可以携带闭包环境。

| 写法 | 得到的实体 |
| --- | --- |
| `fn(i32):i32` | fntype，描述参数和结果类型 |
| `fn(value:i32):i32` | fnproto，另带形参名称，可在类型位使用底层 fntype |
| `fn(value:i32):i32 => value + 1` | fn，带表达式体的函数 |
| `fn(value:i32):i32 { value + 1 }` | fn，带块体的函数 |
| `fn step(value:i32):i32 { value + 1 }` | 构造同样的 fn，并绑定给 `step` |

用 `use` 或具名 `fn` 声明绑定函数，用 `f(args)` 调用。可以用 `pub fn` 导出绑定。

形参可用 `= E` 保存一个编译期默认值。`E` 在定义处解析，可以引用定义处的私有辅助实体；动态读取和其他不能在编译期求值的操作不能用作默认值。调用可用 `_` 选用该槽的默认值，或省掉可缺省的尾部实参。例如 `f(_, 12, _)` 可以写成 `f(_, 12)`，中间的位置仍然由 `_` 保留。通过 fntype 持有的运行时函数值没有特定声明的默认值。

运行时调用的参数和结果可使用已有运行时表示的类型，包括标量、复合值、切片、指针、fn 和 unit。实参按顺序求值，参数和局部存储属于各次调用。`_` 可以用作无需绑定名称的形参。`return value` 是直接结束当前函数的原语，穿过内部的作用域和循环。`done value` 交付给它选中的块，目标是函数最外层的函数体时便结束函数。普通内层块接收自己的 `done`，`@_ { ... }` 可以让未标记的 `done` 继续寻找外层目标。正常走到末尾时，用函数体表达式的结果，块体使用尾表达式。`return` 交付 unit。

匿名函数可以通过 `_` 调用自身。自调用需要已知的函数签名，因此应写明结果类型。

~~~is
let factorial = fn(n: i32): i32 {
    if (n == 0) 1 else n * _(n - 1)
};
assert(factorial(5) == 120);
~~~

~~~is
fn StepType(i32): i32;
fn StepProto(value: i32): i32;
use Signature = (StepProto,);
use Renamed = StepType(n);

use step = StepProto {
    if value == 0 {
        return 42;
    };
    value + 1
};

assert(const Signature.0 == StepType);
assert(step(0) == 42);
assert(step(41) == 42);

use next = Renamed => n + 1;
assert(next(41) == 42);
~~~

### 柯里化

逗号分隔同一层的参数。分号划开调用层次，`f(a; b)` 展开为 `f(a)(b)`。先求值第一组实参并完成第一次调用，再求值第二组实参并调用第一层交付的函数。可以单独调用一层，把结果保存起来。泛式应用沿用同样的层次规则。数组使用方括号分组，参见[数组的柯里化与倒置](#数组的柯里化与倒置)。

声明里的分号也展开为嵌套构造。例如，`fn(a: i32; b: i32): i32` 在类型位表示 `fn(i32): (fn(i32): i32)`。最末的结果类型或函数体属于最后一层。具名原型的每层保留各自的形参名，用该原型接上函数体时，函数体可以引用前面各层的形参。isprim 输出展开后的签名、函数体和调用。

~~~is
fn add(a: i32; b: i32): i32 => a + b;
use explicit_add = fn(a: i32): (fn(i32): i32) =>
    fn(b: i32): i32 => a + b;

let add20 = add(20);
assert(add20(22) == 42);
assert(add(20; 22) == explicit_add(20)(22));
~~~

### 闭包

函数体的外部名称在定义处解析。闭包求值时保留它实际引用的运行时 region 实例，两次外层调用各有自己的局部实例。同一次调用内构造的多个闭包可以共享一个实例，别名照常指向同一处。把闭包存入另一个 region 会保留同一组捕获。外层返回以后，闭包仍可读写它持有的 region。

用 `use` 绑定的运行时表达式仍在使用时求值。要保存当时的值，可先用 `let` 建立新的 region 再捕获。捕获位置继续遵守原 region 的可写性。闭包可以直接捕获数据并在调用时取得仅在该次调用中使用的指针。当前不允许捕获包含普通指针的 region，也不因闭包持有某个 region 就允许将该 region 的普通指针导出。

~~~is
fn counter(start: i32) {
    let mut n = start;
    fn() => ++n
}

let a = counter(20);
let same = a;
let other = counter(20);
assert(a() == 21);
assert(same() == 22);
assert(other() == 21);
~~~

需要自递归时可在函数体内用 `_(args)`。原生 C 后端把捕获型函数的自调用降解为直接调用，并传入当前环境。

将闭包直接写入它捕获的 region 时，编译器能识别静态可知的直接持有环，并在赋值处给出警告。需要可替换的回调槽时，可在注销时把槽换回一个不捕获它的函数。替换会释放槽对旧环境的一份持有，其他副本可以继续使用旧闭包。

闭包构造处须能确定被捕获的 region 已完成初始化，并且该 region 使用单个可寻址槽。分字段保存的结构体暂不可整体捕获。ISVM 与原生 C 中，作为值交付的闭包使用共享所有权保存环境和 region，计数降至零时释放。应在丢掉最后一个可用于注销的句柄前断开持有环。更多用法见 [闭包示例](../examples/functions/closures.iss)。

仅供直接调用的捕获函数在原生 C 中可以借用现有 region。调用时传入捕获位置，函数体读写的是调用时的原存储。如果同一 region 也被作为值交付的闭包持有，直接调用会借用该闭包所共享的存储。也可以手动用普通结构体保存按值环境，或用普通指针访问调用方提供的共享存储。见[闭包环境与存储示例](../examples/functions/closure_storage.iss)。

### 包装符

`a->f(b,c)` 把前件 `a` 放入函数调用的第一个实参位置，等价于 `f(a,b,c)`。`a->f` 和 `a->f()` 都等价于 `f(a)`。第一组中的裸 `_` 可以指定插入位置，`a->f(b, _)` 等价于 `f(b, a)`。如果没有占位符，仍插到第一组开头，例如 `a->f(b; c)` 展开为 `f(a, b)(c)`。插入后按普通调用的顺序求值。`(x, y)!->f(b, _)` 与 `f(b, (x, y)!)` 一样在指定位置展开元组，源元组表达式只求值一次。

链式包装从左到右构造，`a->f(b)->g(c)` 等价于 `g(f(a,b),c)`。包装会先于算术和比较结合，`a + b->f` 等价于 `a + f(b)`。要包装整个和，可以写 `(a + b)->f`。目标可以写成名称、路径或括号表达式。

~~~is
use add = fn(a:i32, b:i32):i32 => a + b;
use double = fn(n:i32):i32 => n * 2;

assert((20->add(1)->double) == 42);
assert((21->double()) == 42);
~~~

### space 和导入

`space { ... }` 构造一个命名空间。在其中使用 `pub use` 导出绑定，普通 `use` 可以为实现提供内部名称。若单独的名称 `S` 指向 space，`use S;` 将其公开绑定引入当前作用域。`S::name` 从 S 的导出绑定取实体。`use S::name;` 等价于 `use name = S::name;`，路径末段即使指向 space 也按这一规则赋名。`S::{a, b as c}` 构造一个 space，其中 `a` 和 `c` 分别引用原来的 `a` 和 `b`。`*` 选择全部导出成员，`S::*` 是 `S::{*}` 的简写。`use S::*;` 将这个无名 space 的内容引入当前作用域。批量导入时，同名且目标不同会报冲突，目标相同则复用绑定。

space 的成员可以引用同一 space 中稍后定义的成员。函数可以通过该机制直接递归、互递归，或通过同一函数的成员别名递归。相互依赖且无法完成的普通绑定会报循环。

构造 space 时，新建 region 沿外层 space 向外寻找存储归属。最近的运行时 scope 接纳这些 region，并在构造处初始化。遇到 constscope 时，存储接纳推迟到空间交付给外部运行时作用域。同一个 region 通过别名或多次导入共享既有存储。`let=Space` 则读取各公开绑定的值，按原名构造新的 region 和 space。

~~~is
use Math = space {
    pub use sum = impl;
    use impl = fn(n:i32):i32 => if(n == 0) 0 else n + sum(n - 1);
};

assert(Math::sum(6) == 21);
use Math;
assert(sum(0) == 0);
~~~

### mod 模块

每个 `.is` 文件的具名声明和导入直接组成模块的 `space`，成员支持前向引用。模块通过无参的 `fn main` 提供入口。需要直接在文件顶层写运行语句和尾表达式时，使用 `.iss` 脚本。

`mod` 引用模块，本身可以出现在表达式中。写 `use mod calc;` 会从相邻的 `calc.is` 加载模块，并把得到的 space 绑定为 `calc`。写 `use mod "../lib/calc.is";` 时，编译器从文件名去掉 `.is`，等价于 `use calc = mod "../lib/calc.is";`。文件名无法直接用作标识符时，可用 `use arithmetic = mod "../lib/calc-impl.is";` 指定绑定名。使用 `use calc;` 可以把模块的公开绑定引入当前作用域。路径字符串相对于写出 `mod` 的源码文件解析，可以省略 `.is`。写 `mod lib::calc::Tools` 时，编译器从路径最长的文件开始查找，找到模块后沿剩余路径查找公开成员。

将模块保存为 `calc.is`。

~~~is
pub fn double(n: i32) { n + n }
~~~

将脚本保存为同目录的 `main.iss`，再执行 `isc --run main.iss`。

~~~is
use mod calc;
assert(calc::double(21) == 42);

use mod calc::{double as twice};
assert(twice(21) == 42);

use calc::double;
assert(double(21) == 42);
~~~

`use` 后接具名引用时，引入最后一段的名称。接无名 space 时，引入该 space 的公开内容。若要公开引入的目标，可写 `pub use mod calc;`、`pub use calc::double;` 或 `pub use calc::*;`。

模块从内置名称建立词法环境，公开声明对外可见。加载器按实际文件路径复用模块，依赖闭环会报错。到达模块根的 region 归属 artifact 的全局存储。同一 artifact 中，能访问该 region 的模块共享一份存储，写入遵守 region 的可变性。当前全局初值须在编译期归约为标量。

## 编译期求值

### constexpr 及 const 的范围

`const E` 构造显式的 constexpr。constexpr 是 expr 的伴生实体类别，要求在编译期完成表达式的求值。得到内容已确定的 typed value 时，结果属于 literal，可用 `: const` 指称。类别库当前对这个 literal 提供匹配，constexpr 写法本身会在求值中消去。联动写法 `const { ... }` 构造 constscope，它提供独立的编译期名称环境与退出规则，并按块的规则交付编译期实体。

`const if` 和直接处于 constscope 的 `if` 在编译期求出条件，只对选中的分支进行语义构造。带括号的条件也遵循同样的规则。选中的分支可以直接交付类型等 compent。若要交付一个普通 scope，就在分支体里再写一层普通花括号。

~~~is
assert_const<(const if (true) 42 else missing) == 42>;

const Answer = {
    if (true) done 42 else missing;
    0
};
assert_const<Answer == 42>;
~~~

~~~is
use ByExpression = const if (true) const { done i32; } else missing;
use ByBlock = const if true { done i32; } else { missing; };
assert_const<const ByExpression == ByBlock>;
~~~

### 开放形式和封闭形式

开放和封闭描述书写时的边界。`use name = expr` 由后续的语法边界结束右侧表达式，`use expr as name` 用名字结束这次赋名，并降为等号绑定。`fn` 的 `=> expr` 降为封闭定义体 `{ expr }`，交付运行时值。`form` 的 `=> expr` 降为 `{ done expr; }`，交付编译期实体。条件括号允许省略 `if` 分支的花括号，省略形式仍沿用同一套分支语义。

`const expr` 是 constexpr 的显式写法。它要求后面的完整表达式在编译期求值，直到遇到当前语法位置的边界，例如分号、实参间的逗号、右括号或泛式实参列表的右尖括号。运算符仍按自己的优先级分组。`const (20 + 1) * 2` 会把乘法一起求值。若只想让左侧在编译期完成，要围住整个 `const` 表达式。

~~~is
use four = const 2 + 2;
use forty_two = const (20 + 1) * 2;

let factor = 14;
let mixed = (const 1 + 2) * factor;
assert(four == 4);
assert(forty_two == 42);
assert(mixed == 42);
~~~

编译期可以求整数运算、布尔和字符串比较以及受支持的控制表达式。它可以使用本次求值中建立的局部存储。仅凭运行时 region 写了常量初值，编译期也无法读取它。要引用一个编译期字面量，可以写 `use n = 21;`。

`const name = expr;` 展开为 `use name: const = const expr;`。绑定指称里的 `: const` 精确检查右侧交付的 literal。花括号形式先执行 constscope，再检查它的结果。结果必须是内容已在编译期确定的 typed value。标量和已经求出的复合值均由 literal 承载。要绑定一个类型、region 或待执行的表达式，可以用 `use name = const { ... };` 取得构造结果。可导出的位置也支持 `pub const name = expr;`。

~~~is
const answer = 6 * 7;
const coefficients = [20, 22];
use Build = const { done i64; };
~~~

`fn` 的调用是运行时操作。编译期可以构造 `fn` 实体和描述调用的表达式。需要当场执行一个普通 `fn` 调用时会报阶段错误，即使所有实参都已知。要复用具名编译期构造，使用[泛式](#泛式)。

~~~is
// Expected diagnostic: fn calls are only allowed at runtime
use twice = fn(n:i32):i32 => n * 2;
const twice(21)
~~~

### 断言

`assert(condition)` 是运行时 fn，只接受布尔值，失败时报告调用处。`assert_const<condition>` 是编译期泛式，要求布尔表达式可在编译期求值。两种断言成功时都交付 unit，可以用 `use` 给它们取别名。

~~~is
use verify = assert_const;
verify<6 * 7 == 42>;

let input = 6;
assert(input * 7 == 42);
~~~

### constscope 和实体结果

`const { ... }` 将 `const` 的编译期执行与 `{ ... }` 的局部名称环境和退出规则联动，构造编译期作用域 constscope。`const expr` 对一个 constexpr 请求求值，`: const` 检查内容已经确定的 typed value。constscope 可以执行多条语句，并由自身规则决定交付什么实体。尾置实体或 `done` 提供结果，可交付类型、region、space、函数或表达式等实体。`done` 结束当前构造，之后的语句不再处理。自然结束和裸 `done;` 都交付空 pack `<>`。显式 `done ();` 交付 unit。

constscope 内的 `use` 按普通绑定位解释右侧。比如 `use sum = 20 + 22;` 绑定算术表达式，`use sum = const 20 + 22;` 绑定已经求出的 `42`。构造中直接出现的 `if` 要求条件能在编译期求得 bool，只构造选中的分支。分支的花括号继承当前构造阶段，分支中的 `done` 可以结束整个 constscope。

~~~is
const Answer = {
    use sum = 20 + 22;
    if sum == 42 {
        done sum;
    };
    0
};
assert_const<Answer == 42>;
~~~

用尾表达式或 `done` 交付计算时，constscope 尝试求值。如果计算依赖运行时输入或普通 fn，编译器可以保留表达式并给出警告。直接交付赋值表达式会保留赋值操作。需要立即得到结果的位置会报告阶段错误，包括显式 `const`、`if` 条件和直接执行的语句。除零等求值错误也会报错。独立作为实体使用的 `{ ... }` 形成普通 scope，可以显式保留待运行的代码及其结果。

~~~is
fn read(): i32 { 42 }
use Later = const { { read() } };
assert(Later == 42);
~~~

数组长度、元组序号、编译期条件以及要求常量的初值也会按需求值。当前 ISVM 路径会将普通的 `20 + 22` 生成为运行时加法。需要在编译期执行一个带局部 region 和控制流的普通块时，可以写 `const ({ ... })`。

~~~is
use Build = const {
    done i64;
};
let n:Build = 4294967296;
assert(n == 4294967296i64);

use sum = const ({
    let mut total = 0;
    total = total + 42;
    total
});
assert_const<sum == 42>;
~~~

constscope 成功构造后按实体身份保存结果。多个名字索取同一个 constscope 的结果时会得到已构造的实体。构造过程中使用定义时的名称环境。若结果是一个运行时表达式，后来在多个值位使用它时仍会分别执行。

下例中，第一次在运行时声明处绑定结果会接纳该 region。再次索取结果得到同一个 region，别名之间可以看到对同一存储的改写。

~~~is
use Build = @const { let mut:i32 = 1 };
use a = Build;
use b = Build!;
b = 42;
assert(a == 42);
~~~

constscope 中的 region 声明只构造存储描述。仅在编译期局部绑定它时，运行时不会建立该存储，也不会运行它的初值。可以用 `done x` 把描述交给外层声明接纳。也可以用 `done x = value` 交付赋值表达式，运行这个表达式时才为其中尚未接纳的目标 region 建立临时存储。临时 region 的名称仍只在原 constscope 内可见。

~~~is
let mut count = 0;
fn initial() {
    count += 1;
    20
}
use Work = const {
    let mut x = initial();
    done x = x + 22;
};
assert(count == 0);

assert(Work == 42);
assert(Work == 42);
assert(count == 2);

(let mut=1) = 2;
~~~

### 惰化符、解语义符和导入

| 写法 | 当前行为 |
| --- | --- |
| `@name` | 取得名称实体，保留当时的绑定关系。名称还可以处于未绑定状态 |
| `@:name` | 取名称或路径末段直接绑定的实体。结果可以仍是名称，也可以是 constscope 等实体 |
| `@const { ... }` | 保留 constscope，延迟索取结果 |
| `operand!` | 按操作数类别解语义。名称实体沿直接目标解析，constscope 取得构造结果，普通表达式尝试编译期求值 |
| `!condition` | 前置布尔取反 |

`@` 和 `@:` 先取完整路径，再应用后置 `!`。`@Build!` 解析名称链，得到 Build 指向的 constscope。`@Build!!` 再对该 constscope 解语义，取得构造结果。若它交付一个 space，可以用 `use BuildRef!;` 导入导出名称，导入依旧由 `use` 完成。

~~~is
use Seed = 40;
use Build = @const {
    space {
        pub use answer = Seed + 2;
    }
};
use BuildRef = @Build!;

{
    use Seed = 1;
    use BuildRef!;
    assert_const<answer == 42>;
    assert(Seed == 1);
};

use value = (20 + 22)!;
assert(value == 42);

use S = space { pub use reference = @Build; };
use Link: ::Kinds::Name = @:S::reference;
assert_const<(@:S::reference!!)::answer == 42>;

use Pending: ::Kinds::Name = @unbound;
~~~

`use n = @_;` 清空当前绑定。`use n = @n;` 建立自指绑定，解引用在到达名称自身时结束。两种写法都可以交付名称 `n` 本身。已经保留的旧名称仍指向先前的目标。

在 `space` 中，`@` 可以保留尚未解析的成员名称。解析名称链时，若再次遇到已经经过的名称，就交付那个名称。下例的 `Links::a` 解完一圈仍表达 `a`，`@:Links::a` 可取得它直接绑定的 `b`。成员的名称环仍保存各自的绑定。

~~~is
space Links {
    pub use a = @b;
    pub use b = @c;
    pub use c = @a;
};
use patt use (as Entry) = (as Target) = Links::a;
assert_const<concept { (@:Entry) <=> Links::a, (@:Target) <=> Links::b }!>;
~~~

保留名称后，可以用 `const` 比较取得的名称实体及其绑定身份。

~~~is
use a = 42;
assert_const<(use ata = @a in const @:ata == @a)>;
~~~

### 未归属的 region

`constscope` 可以执行具名 `let`，在编译期绑定 region 描述。输出该描述，或者交付依赖它的表达式或空间后，运行时使用可以为它建立存储。编译器确认本作用域丢弃该 region 时，会在 `let` 处说明它的初值不会执行。需要显式保留这种写法时，可以用 `use name = let: T = initial;`，也可以在该词法作用域内写 `#allow(unowned_region)` 或 `#[allow(unowned_region)]`。控制项从声明处生效，离开该块后恢复此前的设置。

## 结构体和字段

### 字段来源、实例构造与解构

`let x:struct S { a:i32 } = S{42};` 会先在当前作用域构造并绑定 `S`，再用该类型声明 `x`。这条声明的初值和同一作用域中后续的声明都可以引用 `S`。

`struct { ... }` 构造一个结构类型。`struct S { ... }` 是构造并赋名的简写。`value:i32` 相当于 `use value = let mut:i32;`。写成 `value = 42` 时，可以用默认初值推导字段类型。结构体按顺序收集属于它的新 region。给同一 region 增加名字只增加成员引用。外部或已经归属的 region 可以作为绑定被引用，其存储不进入该结构。泛式在成员声明中交付的新 region 也可被接纳为字段。

`S{args}` 的位置项按字段构造顺序提供初值。知道目标结构类型时可以写 `_{args}`，如 `let x:S = _{42};`。

严格 isprim 将 `Sample{20, false}` 展开为 `Sample{ _.Sample::value = 20i32; _.Sample::ready = false; }`，先执行位置项，再执行构造体中的其余语句。具名初值同样降为字段赋值。枚举变体调用若用多个实参构造结构体载荷，载荷也沿用这条展开规则。若字段依赖尚未应用的泛式，或位置项对应没有可引用名称的字段，则在文件头列出 `positional_initializer` 并保留所需的位置项。

只由声明顺序上的前缀字段赋值组成、且右件不访问构造前件的结构体构造，与位置构造交付同一形态的值。这包括仍有字段待初始化的构造结果。保留具名初值时只需启用 `field_initializer`。其中的字段选择由构造规则提供，无需再启用 `field_access`。

构造作用域可以执行普通运行时语句，并按源码顺序执行。`_.field` 从最近的构造作用域取得实例，再应用普通指派规则。`.field` 是它的简写，`field: expr` 简写对该位置的初始化。嵌套构造提供自己的前件，普通子块继续使用最近的构造前件。构造期间可以读已经初始化的字段，实例字段的地址要在构造完成后取得。

~~~is
struct Point { x:i32, y:i32, scale:i32 = 2 };
let p = Point{
    x: 20,
    .y = _.x + 22,
};
assert(p.y == 42);
assert(p.scale == 2);
~~~

解构使用构造时的字段和赋值形态。`patt struct { x: P, ... }` 检查类型的字段 region，`patt: (Point { _.Point::x = as X; ... })` 捕获构造式写给 `x` 的输入。见[复合值的构造模式](#复合值的构造模式)。

结构体字段在同一条执行路径上只能显式初始化一次，别名指向同一字段。构造体执行结束后，用字段默认值补齐未初始化的位置。读取字段时仍要求该字段已经初始化，因此默认值要到构造结束后才可读。整体值要求字段齐全，直接构造到 `let` 声明的 region 可以留待后续首次写入。

若遗漏的字段是可以完全默认初始化的结构体，就递归采用其字段默认值。若字段是有运行时布局的联合体，就建立尚未写入任何成员的重叠存储。位置构造、构造作用域、region 声明和 `const` 求值共用这条规则。

~~~is
struct Item {
    value:i32,
    enabled:bool = true;
    use alias = value;
};

let mut x = Item{20};
let y:Item = _{21};

x.alias = x.value + 1;
assert(x.value == 21);
assert(y.enabled);

let first:Item;
first.value = 42;
assert(first.value == 42);
~~~

`first.value = 42` 是首次写入，即使 `first` 用普通 `let` 声明也允许。字段值已初始化后，改写权限由实例的访问路径决定，普通字段和嵌套字段都继承前件的权限。只需在实例声明上使用 `let mut`。历史写法 `let mut value:i32;` 作为实例字段被接纳后，也得到同一套继承规则。需要内联类型时可以在 `let` 的类型位使用匿名 `struct { ... }`，具名结构的短写用独立声明。

### 边界展开与成员转发

后置 `!` 出现在元组、泛元组或实参列表的一项上时，可以解除一层边界。例如 `f(a, (b, c)!)` 依次提供三项。元组值源在原位置求值一次。嵌套列表展开到当前列表，分号分组仍按柯里化规则处理。

在元组或函数实参列表里，直接写 `()!` 展开零项。所以 `(()!,)` 仍得到 unit。要在元组类型中保留 never 分量，可以写 `((()!), i32)`，也可以在赋名后写 `(Never, i32)`。

isprim 可以把形状已知的运行时元组保存在临时 region 中，再用位置索引交付每项。求值顺序要求先计算的前项才需要一同暂存。泛元组通过局部 `use` 共享源 compent，展开的名称索引按新位置重新绑定。若展开项数依赖尚未应用的泛式，产物用 `boundary_expansion` 保留该写法。

`Point{p1!, y: 12}` 只接受同类型的展开源。显式项覆盖展开项，两者指向同一个 region 时也按此规则。第一个展开填入未显式指定的字段，后续同型展开提示冗余。展开源仍按书写顺序求值。生成 isprim 时，已被覆盖的复制赋值不会出现。需要保留边界展开时，产物声明 `boundary_expansion`。

~~~is
struct Animal { food: i32 };
struct Dog { super!: Animal, age: i32 };
let mut dog = Dog{Animal{20}, 4};
dog.food = 42;
assert(dog.super.food == 42);
~~~

`super!: Animal` 构造一份 `Animal` 子对象存储，并转发它的可访问成员。显式名称优先，多个展开项提供同名绑定时取最早的一项。`_!: Animal` 保留子对象和转发路径，省略它自己的名称。已有的转发成员可以继续出现在下一层展开中。字段原语使用 `let mut`，写权限由选中该字段的前件 place 逐层决定。可显式表达的转发降成 `use` 绑定。匿名转发在 isprim 中借助 `member_expansion` 保留其隐藏语义。

### 路径符、指派符和位置身份

`::` 在左侧提供的绑定集中查找名称，例如 `S::value` 取得字段的相对位置描述。`.` 将右侧取得的实体应用于左侧。对实例和字段描述使用指派符，得到该实例里的字段位置。

| 写法 | 含义 |
| --- | --- |
| `S::value` | 取得类型 S 上的字段描述 |
| `x.(S::value)` 或 `x.S::value` | 把完整字段描述应用到 x |
| `x._::value` | 从 x 推导右侧路径的起点 |
| `x.value` | 先按左侧类型找成员，再应用该字段描述 |
| `x.(selector)` | 按使用处的词法环境解释 selector |

对裸名称短写，找不到同名成员时会查使用处的词法作用域，再检查得到的实体能否应用。若同名成员已存在，就用该成员作为后件。链式指派从左到右执行。`x.value` 放在值位时读取，放在赋值左侧时使用该位置。isprim 在当前位置能找到同一类型的名称时，会把 `x.value` 或 `x._::value` 写成 `x.S::value`。构造体内会写成 `_.S::value`，其中前件 `_` 指当前实例。

显式 `const` 直接修饰的 `==` 和 `!=` 可以比较类型实体，也可以比较 region 或字段位置的身份。下面的 `x` 和 `y` 各自有一个字段位置，内容相同时普通值比较为真。字段位置比较不要求先给字段初始化。

~~~is
struct S {
    value:i32;
    use alias = value;
};

let x:S;
let y = S{21};
assert(const x.value == x.S::value);
assert(const x._::alias != y.value);

x.value = 21;
assert(x.alias == y.value);
~~~

在编译期分支中可以直接比较 compent 的身份，例如 `const if true { x.a == x.S::a } else { false }`。若比较位于普通运行时 scope 中，比较按值解释。可在比较处用 `const x.a == x.S::a` 显式求出身份比较结果。[诊断示例](../examples/diagnostics/nested_const_equality.iss)

### 静态字段

`static name:T = initial` 在结构类型内声明独立存储。普通运行时 scope 也可声明 `static let name:T = initial`，原语写作 `static name:T = initial`。该 region 的存储提升到脚本顶层，名称仍只在原词法范围内可见。每次执行从标量常量初值开始。普通 space 中的 static region 随该 space 被运行时作用域接纳时提升。`static mut` 允许改写。构造实例时，位置参数只对应实例字段。`S::total` 和通过 S 的实例访问 `x.total` 都得到同一个静态域。静态指派的前件提供类型，执行时只访问静态域。静态内容是运行时状态，每次运行从初值开始。

~~~is
struct S {
    static mut total:i32 = 0,
    item:i32,
};

let x = S{1};
let y = S{2};
x.total = 42;
assert(y.total == 42);
assert(S::total == 42);
assert(const x.total == S::total);
~~~

### 成员可见性

struct、enum 和 union 的非公开成员只能由定义模块访问。公开成员在类型可达的位置可见。struct 字段简写默认非公开，enum 变体和 union 字段简写默认公开，显式成员绑定使用 `pub use` 控制公开。字段访问、构造和模式匹配共用成员权限。

### 结构等价

实体归并比较有序的字段描述、初值、静态域和成员绑定。属于结构内部的引用按相应位置比较，外部引用保留原有身份。两套构造产生同样的语义组成时，可以通过 `const A == B` 验证它们归并为同一个实体。增加成员别名会改变可用于查找的绑定，可能改变类型等价关系。等价的结构体类型也共用静态域。

## 其他复合类型与名义类型

### 元组

`(i32, bool)` 构造二元组类型，`(i32,)` 构造一元组类型，`(i32)` 是对类型 i32 的分组。空括号 `()` 提供 unit。元组分量可以带名称，例如 `(flag:bool, count:i32)`。名称绑定到从零开始的位置常量，供路径符取得。

~~~is
use T = (flag:bool, count:i32);
use count = 0;

assert(const T::count == 1);
assert(const T.count == T.1);
assert(const T.T::count == i32);
assert(const T.(count) == bool);

let n:T.(1 + 0) = 42;
assert(n == 42);
~~~

`T.count` 优先使用元组内的绑定，`T.(count)` 显式在词法作用域中查找。位置可以由表达式或泛式产生，必须能在编译期取得范围内的整数。元组的分量类型、顺序和成员绑定共同参与归并。

括号里是值时构造元组值。`(42,)` 构造单分量元组，`(42)` 提供整数值。给出元组类型时，各分量沿用该类型的位置、名称和预期类型。没有预期类型时，构造式可为分量赋名，例如 `(count:42, ready:true)`。

~~~is
use Entry = (count:i64, ready:bool);
let mut entry:Entry = (20, true);
entry.count = entry.0 + 22i64;
assert(entry.count == 42i64);
assert(entry.ready);
~~~

对元组类型指派位置，得到对应的分量类型。对元组值指派位置，得到对应的分量值。对可写元组 region 指派位置，可以改写该分量。元组可以整体复制、传参和返回。

类型与值沿用同一套分量模式。用 `patt (...)` 检查元组类型，用 `patt: (as First, ...)` 捕获元组表达式的首项。`let patt` 和 `match` 的模式已在值位，可直接使用 `(as First, ...)`。

### 泛元组（pack）

`<A, B>` 构造有序的泛元组，可混合存放类型、名称、region、指称和 literal。项经 `use` 的实体语义解释。给项赋名会把名称绑定到常量位置，选择分量时保留原 compent 的身份。

~~~is
let count = 42;
use Parts = <input: i32, storage: count, @count, 7>;
assert_const<Parts::input == 0>;
assert_const<concept { Parts.input <=> i32, Parts.storage <=> count }!>;
use patt <input: as Input, ...> = Parts;
assert_const<concept { Input <=> i32 }!>;
~~~

`Parts.0`、`Parts.input` 和 `Parts.(Parts::input)` 选中同一分量。`<>` 是空泛元组，`<A>` 是单项泛元组。`F< <A, B>!>` 在泛式实参列表中展开两项。排版上为紧邻的左尖括号留空格，以便和移位符区分。泛元组只在编译期使用。

### 数组

`[1,2,3]` 构造数组值。各元素必须同型，编译器可以从首个元素推导元素类型，或从声明给出的数组类型取得它。`[]` 需要上下文提供长度为零的数组类型。各元素按源码顺序求值。

`T[N]` 构造以整数索引的定长数组。长度是在编译期确定的非负整数，索引从零开始，每层都检查边界。`T[E]` 以枚举类型 `E` 为索引域，按变体声明顺序为每个变体分配一个槽位。`table[E::reading]` 直接用变体选槽，`table[E::reading(42)]` 按枚举值的变体选同一个槽。载荷可以用来做 `match` 中的动态判断。数组类型身份包含元素类型及索引域，所以 `T[E]` 与长度相同的 `T[N]` 仍是两个类型。定长数组类型和数组值都可用 `.len` 取得外层长度，结果类型为 `usize`。

~~~is
let mut grid:i32[3;2] = [[1,2], [3,4], [5,6]];
let saved = grid;
let row = 1;
grid[row;0] = 42;
assert(grid[row][0] == 42);
assert(saved[1][0] == 3);
assert_const<const [20,42][1] == 42>;
~~~

数组可以存放标量、结构体、元组、枚举值、可存储的联合体、指针和函数值，也可以嵌套。数组可复制、传参和返回。改写元素要求数组 region 已初始化且可写。可整体赋值给尚未初始化的 region。可在编译期求出元素和索引时，也可以在 `const` 中构造和读取数组。当前的值比较只覆盖受支持的标量类型，比较数组内容时可逐个比较元素。

#### 按键初始化

带键构造从上下文取得数组类型。`key => value` 指定键对应的槽，`key: value` 是简写。数字键是编译期整数，枚举键是索引域中的变体。枚举键可以直接写变体名，也可以写 `E::variant`。`a | b` 与 `|a, b|` 选择一组槽位，组内共用一次求值的结果。可用圆括号让键位计算一个普通表达式，例如 `(0 | 1) => 8` 只填第 1 项，而 `0 | 1 => 8` 和 `|0, 1| => 8` 同时填第 0、1 项。

显式键先保留槽位，无键项从最靠前的空位依次填入。`_ => value` 给填完后剩余的所有槽位提供默认值。各项右件按书写顺序求值，每项至多一次。默认值没有槽可填时省去求值。重复键、重复默认项、越界键和缺少初值都会报告错误。

~~~is
enum Event { idle, reading(i32), paused, failed, complete };
let cost: i32[Event] = [_ => 0, |failed, complete| => 4, reading: 2, 1];
assert(cost[Event::idle] == 1);
assert(cost[Event::reading(42)] == 2);
assert(cost[Event::paused] == 0);
~~~

#### 数组的柯里化与倒置

连续书写的数组维度按外层到内层排列。用分号把它们写在同一对方括号中，展开后仍逐层构造类型或取得元素。用括号可以先构造一个类型，再给它包一层。

| 写法 | 展开或含义 |
| --- | --- |
| `T[A; B]`、`T[A][B]` | `(T[B])[A]`，外层长度为 A，每个元素是长度为 B 的数组 |
| `T^[B; A]` | `T[A; B]`，再按同样的规则逐层构造 |
| `a[i; j]` | `a[i][j]`，先用 i 取外层元素，再用 j 取其中的元素 |
| `a^[j; i]` | `a[i; j]`，先求值 i，再求值 j |
| `a^[k; j][i]` | `a[j][k][i]`，倒置只作用于紧跟 `^` 的这一组 |

方括号出现在值构造位置时，用逗号列元素，例如 `[1, 2]`。索引按展开后的顺序求值，每一项至多执行一次。这个顺序适用于编译期和运行时，`--emit-prim` 会写出倒置后的逐层索引及逐层包裹的类型。

~~~is
use Grid = i32[2; 3];
assert_const<const Grid == i32[2][3]>;
assert_const<const Grid == (i32[3])[2]>;
assert_const<const Grid == i32^[3; 2]>;
assert_const<Grid.len == 2usize>;

let a: Grid = [[0, 1, 2], [10, 20, 42]];
assert(a.len == 2usize);
assert(a[0].len == 3usize);
assert(a[1; 2] == a[1][2]);

let mut order = 0;
let value = a^[{ order = order * 10 + 2; 2 }; { order = order * 10 + 1; 1 }];
assert(value == 42);
assert(order == 12);

assert_const<const [[0, 1, 2], [10, 20, 42]]^[2; 1] == 42>;
~~~

### 切片和指针

`T[]` 是元素类型为 T 的切片类型。`a[lo..hi]` 取半开区间，从 lo 开始，到 hi 前结束。省略左端时从零开始，省略右端时取到末尾，`a[..]` 取整段。两端可相等以取得空切片，超界或反向区间会报错。切片的范围使用普通方括号，`a^[lo..hi]` 会报告 `cannot reverse slice bounds`。切片可继续切分和按下标读取，`.len` 提供 `usize` 长度。切片保留构造时的数组内容。源数组后续改写后，已有切片仍读取原来的内容。

`T*` 指向只读的 `T` place，`mut T*` 指向可写的 `T` place。每层指针类型都记录其目标以及写权限。

| 写法 | `*p` | `**p` |
| --- | --- | --- |
| `i32*` | 只读的 `i32` | |
| `mut i32*` | 可写的 `i32` | |
| `i32 mut**` | 可改写的 `i32*` | 只读的 `i32` |
| `mut i32 mut**` | 可改写的 `mut i32*` | 可写的 `i32` |
| `mut i32**` | 只读的 `mut i32*` | 可写的 `i32` |

`mut` 修饰右侧类型描述。`i32 mut*` 的修饰没有外层指针承接，属于无效类型。用 `let mut p: i32*` 声明可改写的指针存储。写权限在取址时显式选择。赋值和实参检查要求指针目标与每一层写权限相同。

`&place` 取得只读指针，`&mut place` 取得可写指针，并要求该位置可写。倒置形式是 `place^&` 和 `place^&mut`。`*p` 按指针类型交付原位置及访问权限。`&*p` 对同一位置取得只读指针，`&mut *p` 要求原指针可写。region、结构体字段、元组分量和定长数组的元素都可取址。联合体可以整体取址，例如通过 `p.member` 访问成员；不能对成员本身使用 `&` 或 `&mut`。

取址不读取内容，但编译器必须能证明该位置已经初始化。结构体构造时可以先取一个已写字段的地址；取整个对象的地址则要求所有字段都已写入。指针指向位置，整个 region 换值后，指向分量的指针访问新值的同一分量。指针可以放入数组或随 `fn` 传递。`T[5]*[6]` 表示长度为 6 的指针数组，每个元素指向一个长度为 5 的数组。

~~~is
let mut row = [20, 0];
let second = [0, 22];
let rows:i32[2]*[2] = [&row, &second];
let before = row[..];
(*rows[0])[1] = (*rows[1])[1];
assert(before[1] == 0);
assert(row[1] == 22);
~~~

指针值不能逃出目标 region 的生存期。这个约束也适用于装有指针的结构体、元组、数组和变体。`return`、`done`、`break`、外层赋值及循环回边都要满足此规则。普通指针不持有存储；`&mut` 只声明写权限，不要求独占访问。函数可以返回来自实参或静态 region 的指针。编译器能看到具体函数体时，会检查指针的来源，模块导入不改变这条规则。仅知道函数类型的间接调用、在闭包中捕获包含指针的 region，以及经实参指针读写其他指针等情况，当前缺少足够的静态信息，会保守拒绝。见[可运行的例子和反例](../examples/README.md#诊断示例)。

动态下标的边界检查发生在选择位置时，例如 `&a[i]`，它与指针生存期检查无关。联合体的直接成员访问仍遵循有效字节和成员表示的规则。将来若需要独立传递成员访问，可以考虑显式视图、专用语言操作或基于泛式的封装；它需要保留对联合体及其有效字节的访问，不能从普通 `T*` 恢复。指针跨 C ABI 所需的契约也留待单独定义。

切片保留创建时的数组版本；切片元素如果包含普通指针，指针仍受原目标 region 的生存期约束。

~~~is
let mut data = [10, 20];
let view = data[..];
let element = &data[1];

data = [0, 40];
*element = 42;

assert(data[1] == 42);
assert(view[1] == 20);
~~~

### 枚举与联合体

枚举和联合体可以直接具名声明，例如 `enum Reading { missing, ready(i32, bool) };` 和 `union Bits { word: u32 };`。`space Math { ... }` 与 `type Count = i32;` 也会构造并绑定对应的实体。

枚举用有序的 region 声明载荷位置。`empty` 是 `use empty: let = let mut: ();` 的简写，unit 载荷无需独立存储。`number(i32)` 对应 `use number: let = let mut: i32;`，`pair(i32, bool)` 声明元组载荷。`E::number` 引用在枚举中拥有标签身份的 region 描述。`use alias = number;` 为已有标签增加入口，判别顺序照常按区域声明顺序分配。

~~~is
use Reading: enum = enum {
    use empty: let = let mut: ();
    use number: let = let mut: i32;
    use count = number;
};
let a: Reading = Reading{ _.number = 42 };
let b: Reading = Reading{ _.empty = () };
assert(match a { number(as n) => n, empty => 0 } == 42);
assert(match b { number(_) => false, empty => true });
~~~

`E{ _.number = 1 }` 是枚举构造原语。`number: 1`、`.number = 1` 和 `E::number(1)` 都展开为这项赋值。`E::empty()` 则展开为 `E{ _.empty = () }`。一次构造恰好初始化一个变体 region，该 region 决定标签和载荷。`_.name` 在枚举体里直接从已知枚举选择变体。

联合体类型使用 region 描述备选成员，支持用 `use` 建立别名以及用 `U::member` 取得成员描述。成员声明使用无初值形式。

~~~is
use E = enum { empty, number(i32), pair(i32, bool) };
use Variant = E::number;
use Same = enum { empty(), number(i32), pair((i32, bool)) };
assert(const E == Same);

use U = union {
    integer:i32,
    flag:bool;
    use alias = integer;
};
assert(const U::alias == U::integer);
~~~

变体调用简写可用于有载荷或 unit 载荷的标签。元组和结构体载荷可整体传入，也可以按位置传入各分量。按位置构造结构体载荷时，末尾可省略有默认值的字段，沿用结构体构造规则。`match` 求值一次，然后执行第一个匹配的分支。可以用 `E::pair(_ as payload)` 捕获整个载荷，或者在括号内写子模式匹配载荷内容。推荐用 `pair(as payload)` 捕获。旧写法 `pair(payload)` 继续按捕获解释，编译器会在该名字上提示迁移。若要匹配已绑定的 `payload`，可以写 `pair((payload))`。分支用逗号或分号分隔，各正常结束分支须有同一结果类型。被匹配的值及所选分支都可在编译期求值时，可以用 `const match` 计算结果。前件是类型等无运行时值类型的实体时，使用实体模式，按顺序选择首个成功分支，只构造该分支并在其中建立捕获绑定。

~~~is
enum E { empty, number(i32), pair(i32, bool) };
let result = match E::pair(42, true) {
    empty => 0,
    number(as n) => n,
    pair(as value) => if value.1 { value.0 } else { 0 },
};
assert(result == 42);
assert_const<(const match E::number(42) { number(as n) => n; _ => 0; }) == 42>;
~~~

联合体实例可用 `U{member: value}` 选择初始解释。用 `let mut x:U` 或 `U{}` 建立尚无已初始化字节的实例。当前 ISVM 为整数、浮点数和 `bool` 成员提供重叠存储。所有成员从首字节开始，低位字节在前。写入某成员覆盖它所占的字节，保留宽成员的其余字节。读取时按成员类型解读这些字节，并检查所需字节已初始化以及 `bool` 的编码有效。

~~~is
use Bits = union { word:u32, real:f32, byte:u8 };
let mut bits = Bits{word: 1065353216};
assert(bits.real == 1f32);
bits.byte = 1u8;
assert(bits.word == 1065353217u32);
~~~

联合体也可以在构造作用域中按顺序使用 `member: expr` 或 `.member = expr`。这两种写法都向同一段重叠存储写入。后续表达式可以通过 `_.member` 或短写读取已经初始化的字节。联合体复制会复制字节及其初始化状态。默认的 `isc file.iss` 模式可查看枚举变体和联合体成员的实体编号。

### 匿名和类型（sum）

元组是 islang 的有序积类型。用 `(i32, bool)` 组合同时存在的两个分量，用 `|i32, str|` 表达两种备选中的一种。成对的竖线围住以逗号分隔的项，至少要有一项。`(|i32, str|)` 中的圆括号只负责分组。开放与封闭形态共用同一运算。`|i32, str|` 与 `i32 | str` 构造同一个和类型，`|1, 2|` 与 `1 | 2` 同样按整数置位。

和类型按备选类型的身份归并，嵌套和类型会展开。因此 `A | B` 与 `B | A` 等价，`A | A` 归并为 `A`。需要让相同载荷类型承担不同的分支含义时，可以用枚举变体分别赋名。名义构造 `type i32 | str` 对整个和类型引入新身份。需要让名义构造只作用于一个备选时，可以用括号限定其范围。

列表中读完一项后，同层的竖线结束列表。用 `|(A | B), C|` 在单项里写中缀和类型，或用 `|A, |B, C| |` 直接嵌套列表。相邻的结束竖线要留空格，连续两个竖线 `||` 是逻辑或。

构造出的和类型可用 `patt |...|` 检查类别，也可用 `patt |as First, ..?|` 捕获首个备选。备选按规范顺序排列。例如 `|str, i32|` 与 `i32 | str` 都先捕获 `i32`。有多个模式项时，每项使用不同的备选，按模式项的书写顺序选择位置序列最靠前的完整匹配。

当 region 初值、赋值、实参或函数结果明确要求和类型时，备选类型的值会自动注入。一个和类型的备选全部包含于目标类型时，也可以转入目标类型。两种转换都只求值一次。无后缀数字由唯一适用的数值备选提供类型。多个备选都适用时，请写出后缀，例如在 `i32 | i64` 中使用 `42i64`。元组、数组和 `_{...}` 初始化在只有一个候选形态时，可以从该备选取得类型信息。

~~~is
fn read(ok: bool): i32 | str {
    if ok { 42 } else { "unavailable" }
}

let result = match read(true) {
    i32(as n) => n,
    str(_) => 0,
};
assert(result == 42);
~~~

带有预期和类型的 `if` 和 `match` 会把每个正常结束的分支注入该类型。类型未标注时，分支仍按原有规则检查共同的结果类型。`T(P)` 按备选类型 `T` 匹配，再用 `P` 检查载荷，可以继续解构元组等复合值。匹配必须覆盖全部备选。`()` 可以作为一个备选，先用 `use Empty = ();` 给它取名，再用 `Empty()` 匹配。

### 类型查询与名义类型

`type E` 可以取得带类型操作数 `E` 的已有类型。例如 `type 1 + 1` 交付 `i32`，`type f()` 交付函数调用的结果类型，查询过程不会执行 `f`。可以用 `(type E)` 作为更大表达式的操作数。

`type` 在指称中是所有类型实体的统一入口。基础类型、结构体、枚举、数组、元组、切片、指针、联合体、和类型、函数类型和名义类型各自保留可匹配的组成。每个类型在本次编译中拥有一个实体身份，等价的结构类型复用同一个身份。

`()!` 是 never 类型的原语写法。它没有可构造的值，可以标注不会正常返回的函数，例如 `fn wait(): ()! { loop {} }`。可用 `patt ()!` 匹配该类型实体，或把它直接传给泛式，如 `F<()!>`。

`type T` 在已有类型 T 的基础上构造新的名义类型实体。每次执行该构造都得到新的身份。再次名义化时，新身份直接引用原名义类型的底层。复合类型内部的分量类型保留各自身份。`use` 给同一个名义类型起别名时保留原身份。当前支持在编译期构造、传递和比较名义类型实体，ISVM 运行时存储尚未覆盖这种类型。

~~~is
use A = type i32;
use B = type i32;
use Alias = A;

assert(const A != B);
assert(const A == Alias);
~~~

## 作用域与文件顶层

| 位置 | 可以写的内容与结果 |
| --- | --- |
| `{ ... }`、`.iss` 顶层 | 建立局部绑定和 region，可执行运行时语句。尾表达式或 `done` 可交付运行时结果 |
| `const { ... }` | 在本地建立编译期绑定，执行编译期操作。尾件或 `done` 可交付实体。局部 `let` 先只形成 region 描述，外部接纳时才建立存储。无法在编译期写入已存在的运行时 region |
| `space { ... }`、`.is` 顶层 | 构造带成员的命名环境，接受声明与导入。通过 `pub` 提供可见成员。执行通过成员的初始化或使用发生。space 没有尾结果 |
| `.isp` 顶层 | `#isprim(scope)` 选用脚本的 scope，`#isprim(space)` 选用模块的 space |

## 模式与 concept

`patt` 构造可赋名、传递和由泛式交付的编译期实体。匹配检查已经得到的语义对象。实体位可以匹配类型、region 或 scope 等 compent，值位匹配带类型的值。模式里的引用在构造处解析。

| 模式 | 检查 |
| --- | --- |
| `_` | 接受当前位置的对象 |
| `i32`、`42`、`@name` | 匹配指定的类型、字面量或名称实体 |
| `_ as _: i32`、`as: i32` | 用类型指称检查当前对象 |
| `{ ... }`、`const { ... }` | 匹配普通 scope 或保留的 constscope，跳过块体 |
| `patt _` | 匹配模式 compent，外层写 `patt patt _` 构造这个类别模式 |
| `let: P`、`let mut: P`、`let mut: P = Q` | 检查声明类型、可变性和初值槽。写出 `= Q` 时匹配初值，省略时要求无初值 |
| `_ { ... }` | 检查复合值构造 compent，完整写作 `patt: (_ { ... })` |
| `const _` | 匹配内容已经在编译期确定的类型值 |
| `(A, B)`、`(A, ...)` | 匹配元组。结尾的 `...` 接受零个或多个剩余分量 |
| `[A, B]`、`[A, ...]` | 按位置匹配定长数组值。结尾的 `...` 接受零个或多个剩余元素 |
| `Point { x: P, ... }` | 先检查值的结构体类型，再用 `P` 匹配字段 `x` 的值 |
| `struct { x: P, ... }` | 用 `P` 匹配第一个实例字段 `x` 的 region 声明 |
| `T[N]`、`T[E]`、`T[]` | 匹配数字索引数组、枚举索引数组或切片 |
| `use N = E` | 用 `N` 检查名称本身，用 `E` 检查直接目标 |
| `space { use member = P; ... }` | 匹配 space 的有序导出绑定 |
| `fn(P): R`、`fn(x: P): R`、`fn(x: P): R { ... }` | 分别匹配 fntype、fnproto、fn 的签名 |
| `form<X: P>: R` | 匹配泛式的形参指称和结果指称 |
| `type P` | 匹配名义类型的底层类型 |
| [和类型模式](#和类型模式) | `patt \|...\|` 检查和类型，带 `..?` 的竖线模式解构归并后的备选集合 |
| `concept { P => Q, ... }` | 匹配 concept 的要求关系及其两侧 |
| `patt:T: P` | 构造由类型 `T` 限定的值模式，可用于运行时分派 |
| `... as rest` | 捕获唯一确定的连续余段 |
| `patt: _`、`patt: (P)` | 检查表达式 compent，或解构它的语义操作数 |
| `E::variant(P)` | 匹配指定变体，再用 `P` 匹配其载荷 |
| `A \| B` | 按顺序采用第一个成功项 |

`P as name: C` 是带捕获和指称的完整形态。描述位 `P` 匹配对象，`C` 可以是类型、模式、concept 或单参约束泛式。`_` 在描述位表示通配，在名称位表示省略捕获，在指称位表示省略约束。`as name` 展开为 `_ as name: _`，`P as: C` 展开为 `P as _: C`。在描述位组合已有的子模式会带出它的捕获，放在指称位时只使用它的判定结果。

任意一条成功路径上的捕获名必须唯一。编译期择一只导出第一个成功项的捕获，各候选可交付不同的名字。若同一模式的多条路径需要在运行时合并，各路径须交付相同的名字和对应的类型。择一之后的子模式只能引用每个候选都捕获的名称。模式通过后才交付捕获。独立的 `...` 跳过连续余项，`... as rest` 可捕获由两端确定的整段。`..?` 跳过无序余项，不能带捕获。写带 `as` 的重复项可逐项匹配再汇集捕获。后面的子模式可以引用已经捕获的实体。例如 `[as N, N, ..?]` 选取两个不同位置上的相等项。`@:N` 可以取得完整的捕获实体，`as: N` 把 `N` 当作指称。已有命名模式的捕获替换当前作用域中的绑定时，诊断指向使用位置。

~~~is
use Scope = patt { ... };
use S: Scope = { 42 };
form RegionOf<T: type>: patt => patt let: T;
use I32Region = RegionOf<i32>;

let mut original: i32 = 20;
use patt I32Region as alias = original;
alias += 22;
assert(original == 42);

let patt (as left: i32, as right: i32) = (20, 22);
assert(left + right == 42);
~~~

模式本身用 `use Name = patt ...;` 赋名。随后可写 `use patt Name = subject;`，匹配成功后引入其捕获名。例如：

~~~is
use Pair = patt: (as left: i32, as right: i32);
use patt Pair = (20, 22);
assert_const<left + right == 42>;
~~~

`let patt Pair = value;` 和 `match value { Pair => left + right }` 也能引用同一个模式。

`use patt` 在 scope 或编译期构造块中匹配 compent。捕获到的 region 保持原来的身份，匹配失败时报错。`let patt` 在值 scope 中求值一次，用捕获到的分量初始化新 region。它要求模式对前件类型保证成功。`let mut patt` 建立可写 region。可能失败的值模式可放在 `match` 分支，捕获名只在选中的分支内可见。`match` 和 `let patt` 都能匹配 `()`，并在需要时仅执行一次产生 unit 的表达式。捕获 unit 时直接绑定该值。运行时 `match` 也可以检查标量字面量、元组分量、定长数组元素、结构体字段值和枚举变体。编译器检查布尔值、枚举及和类型的备选、整数区间和切片长度。更复杂的约束可能需要兜底分支。

### 值模式和 match 边界

`patt:T: P` 创建值模式。`T` 指定匹配的值类型，`_` 交由使用点确定类型。`T[N]`、`T[_]`、`T[]` 分别限定已知长度的数组、任意定长数组和切片。`patt: (P)` 仍检查表达式的语义结构。运行时 `match` 只接受分支，isprim 在每个左件补出 `patt`。匹配按源码顺序选择首个成功分支，再为该分支建立公开捕获。`P as n` 捕获通过 `P` 的整个值；分量里的 `as n` 捕获该分量。

~~~islang
use Small = patt:i32: (1 | 2) as n;
assert(match 2 { Small => n == 2, _ => false });
assert(match (20, 22) {
    patt:(i32, i32): (as a, as b) => { done a + b; }
} == 42);
~~~

裸 `done` 退出当前 `match`，直接写在分支右件的无标签块也使用该退出目标。局部绑定仍随该块离开。`match@label` 可显式指向此目标，`match@_` 跳过它。更深的块及显式命名块遵循普通块的退出规则。`const match` 对已知前件在编译期选择分支，使用同样的标签规则。

| 模式位置 | `... as rest` 的结果 |
| --- | --- |
| 编译期的泛元组、元组分量、调用实参 | 按顺序保留原实体的泛元组 |
| 定长数组值 | 保留元素类型的定长数组 |
| 运行时的元组 | 依原顺序构造剩余分量的元组，空段为 `()` |
| 运行时的切片 | 同元素类型的子切片 |

`... as rest` 所在层只能有一个空档，且不用具名或索引选择器。运行时位置必须由类型、字段名、固定前后缀或切片长度唯一确定。具名字段可调换书写顺序。需要搜索的 `..?` 和需要试探分段的复略留在编译期匹配。

区间模式 `1..100` 包含 1 并排除 100。`1..100..2` 从 1 起每隔 2 匹配一次，`100..1..-2` 反向匹配。`1..=100` 包含 100。显式步长必须是非零整数，终点也须与起点满足步长关系。端点可用编译期整数或 ASCII 字符，例如 `'0'..='9'`。匹配用边界比较和步长计算，不展开为逐元素枚举。

数组模式 `[]` 匹配长度为零的定长数组，`[P]` 要求恰好一个元素。数组、元组和结构体字段默认按各自的位置顺序匹配。`_` 占一个位置，`...` 在开头、中间或末尾跳过零个或多个连续位置。末尾的 `..?` 允许按任意顺序选取，并接受余项。每个显式项须选中不同的位置，原名和别名指向同一个字段位置。同一层有多组完整匹配时，按模式项书写顺序取所选位置序列最靠前的一组。有类型名的字段模式可以匹配可从构造描述取得的字段内容，也可以匹配经 `const` 求出的结构体字面量。

~~~is
let pair = (42, 0);
assert((match pair {
    (0, as n) | (as n, 0) => n,
    _ => 0,
}) == 42);

struct Point { x: i32, y: i32 = 22 };
use patt struct { x: let: i32 as x_field, ... } = Point;
assert_const<concept { x_field <=> Point::x }!>;

let points = [Point{20}, Point{0, 0}];
let patt [Point { x: as first_x, y: as first_y }, ...] = points;
assert(first_x + first_y == 42);

assert((match points {
    [Point { x: 20, y: as y }, ...] => y,
    _ => 0,
}) == 22);
~~~

`concept { ... }` 构造一个捕获定义处词法环境的编译期实体。`concept Name { ... }` 将这个实体绑定为 `Name`，`concept Name<T> { ... }` 绑定一个交付 concept 的泛式。后置 `!` 检查封闭 concept 并交付编译期 `bool`。没有要求的 concept 判定为真。块顶层允许局部绑定、编译期语句和判定要求。构造时执行不依赖主体的准备语句，并解析已绑定名称。结构模式可在求布尔值之前取得判定子句的语义槽位。`concept x => i32 & (type x) <=> i32` 是带两个要求的开放写法。

要求按源码顺序处理。每条先探查左件，左件可达才解析右件和检查关系。缺少查找的成员会立即得到 `false`，后续要求不会求值。根名称未定义、成员定义无效，或求值到的右件写错时，编译器会报告对应错误。例如左件是泛式应用，泛式体用到了不存在的成员，就会在泛式体内报告错误。指派符 `.` 仍先查成员，再按通常规则查词法名称。

- `a <=> b` 检查两个实体是否等价。比较值类型可写 `(type a) <=> T`。
- `a => C` 检查左件是否满足类型、模式、concept 或单参约束泛式。单参泛式以左件 compent 为实参，可以交付 concept 或已经能在编译期求出的 `bool`。
- `S: CanMake` 在泛式应用时检查传入的 `S`。通过后，泛式体可以按已确认的成员及类型使用它。检查保持传入 compent 的身份。

~~~is
concept FitsI32<X: patt _> { X => i32 }
use S = { 42 };
assert_const<concept { S => ::Kinds::Scope, S => FitsI32 }!>;

space Factory {
    pub fn make(n: i32): i32 => n + 1;
}
concept CanMake<S: patt _> { S::make => fn(i32): i32 }
form Maker<S: CanMake> => S::make;
assert_const<CanMake<Factory>!>;
assert(Maker<Factory>(41) == 42);
use Empty = space {};
assert_const<!CanMake<Empty>!>;
~~~

`concept { _ => i32 }` 可直接作指称，`_` 交付本次检查的主体。`&` 将两个 concept 或 patt 组合为 concept，只交付判定结果。`|` 组合为 patt，保留第一个成功候选的捕获。

### 类别指称与 Kinds

`::Kinds` 是预导入的 space，成员是可以赋名和复用的类别模式。实际定义见[类别库](../lib/kinds.is)。同一个 compent 可以满足多个类别，例如 literal 同时属于 Expr，fntype 同时属于 Type。`BaseType` 用择一模式匹配内置整数、浮点、`bool`、`char`、`str` 和无正常结果的类型。`Construct` 由 `patt: (_ { ... })` 定义。

指称位根据右侧决定检查对象的类别、结构或值类型。`F: fn` 检查函数 compent，`F: fn(i32): i32` 检查 `F` 在值位是否适合这个签名，`S: patt fn(_ ...): _` 检查函数类型 compent。通过指称的绑定保留原对象的身份。

~~~is
fn increment(value: i32): i32 => value + 1;
use Callable: fn(i32): i32 = increment;
use Signature: patt fn(_ ...): _ = fn(i32): i32;
use Prototype: patt fn(_: _ ...) = fn(value: i32): i32;

use Matcher: patt = patt 42;
use patt Matcher = 42;
assert_const<concept {
    increment => fn,
    Signature => type,
    Matcher => patt patt _,
}!>;
assert(Callable(41) == 42);
~~~

| 关键词指称 | 检查的 compent | 等价的类别模式 |
| --- | --- | --- |
| `let` | region 声明或枚举变体 region | `::Kinds::Region`、`patt let` |
| `const` | literal，包括已算出的复合值与 unit | `::Kinds::Literal`、`patt const _` |
| `type` | 数据类型，包括基础类型、复合类型、名义类型和 fntype | `patt type` |
| `struct`、`enum`、`union` | 结构体、枚举、联合体类型 | `patt struct`、`patt enum`、`patt union` |
| `space` | 命名空间，包括模块 | `patt space` |
| `fn`、`form` | 函数、泛式 | `patt fn`、`patt form` |
| `patt`、`concept` | 模式、已经构造的 concept | `patt patt`、`patt concept` |

`T: type` 指称类型实体。`f: fn` 指称函数实体。带参数的完整签名 `f: fn(i32): i32` 检查值与该签名是否适合。`struct<T> { ... }` 满足 `form`，应用这个泛式才得到满足 `struct` 的类型。泛化的 `concept` 同理。

| 其他类别 | 可直接使用的模式 |
| --- | --- |
| 普通 scope、constscope | `patt { ... }`、`patt const { ... }`，或 `::Kinds::Scope`、`::Kinds::Constscope` |
| name、basetype | `patt use _ = _` 或 `::Kinds::Name`、`::Kinds::BaseType` |
| tuple、array | `patt (...)`、`patt _[_]`，或 `::Kinds::Tuple`、`::Kinds::Array` |
| fntype、fnproto | `patt fn(_ ...): _`、`patt fn(_: _ ...): _`，或 `::Kinds::FnType`、`::Kinds::FnProto` |
| expr、construct、Kind | `patt: _`、`patt: (_ { ... })` 或 `::Kinds::Expr`、`::Kinds::Construct`、`::Kinds::Kind`。当前 `Kind` 与 `Pattern` 的命中范围一致 |
| place | `patt mut? _ = ...` 或 `::Kinds::Place`，检查实体是否能提供存储位置 |
| sumtype | `::Kinds::SumType` 或 `patt \|...\|`，匹配归并后仍有多个备选的匿名和类型 |
| slice、pointer、名义类型、unit | `patt _[]`、`patt _*`、`patt type _`、`patt ()` |
| region 与枚举变体 | `patt let` 匹配 region，包括枚举变体的 region。可用枚举类型或具名变体验证所属枚举与变体 |
| 表达式的运算结构 | `patt: (_ + _)`、`patt: ((_) . (_))`、`patt: (_[_])` 分别检查加法、字段指派和下标 |

isprim 将关键词指称写成显式类别模式，例如 `S: patt struct`。类型指称可直接写成 `x: i32`。严格输出补全 `P as name: C` 的三个槽。单独检查指称写 `P as: C`。若需要两次检查，可以写 `(P as: C) as name: D`。在 `field: P`、`let: P` 和签名中，冒号分隔结构槽位。

### 模式应用与模式解构

region 模式的 `mut?` 接受只读与可写，`(= P)?` 接受省略初值，若初值存在则匹配 `P`。`patt { P; ... }` 按顺序检查普通 scope 的语义项。带尾件的 `patt const { ...; P }` 检查已经求出的结果。检查块内内容时不能捕获。可在整个块模式外写 `as name` 来绑定原块实体。

`patt space { use (as N) = (as E); ... }` 可观察公开成员的 name 和直接目标。原语写出 `pub use`，匹配仅按公开成员排序。

`patt P = subject` 交付一个 space，捕获默认成为公开绑定。`P as !pub name: C` 将捕获限制在匹配过程内，后续子模式可以引用该名称。模式结果、导入语句和 `match` 分支体只接收公开捕获。要为单个结果赋名，可写 `use Flag = (patt (bool as FlagType | i32 as IntType) = bool)::FlagType;`。`use patt P = subject` 导入该 space。`let patt P = subject` 等价于 `use let=(patt P = subject)`，以捕获值初始化新 region。用于 `let` 的运行时前件求值一次，模式必须对前件类型保证成功。

捕获受匹配位置的可见性约束。公开表达式可以调用内部函数；在外部解构该表达式时，不能通过捕获调用前件或实参余段取得原本不可访问的私有实体。

~~~is
use Value = 42;
use MatchValue = patt Value as: i32;
use patt (patt _) as Whole = MatchValue;
use patt patt Value as: (as T) = Whole;
use patt patt (as E) as: i32 = Whole;
assert_const<const T == i32>;
assert_const<E == 42>;
~~~

对整个模式的捕获取得原引用。模式内部的 `as` 结构可以检查描述和指称，括号中的捕获属于外层。可用 `const P == Q` 比较模式结构，比较保留捕获名、已解析的实体引用和择一顺序。

### 复合类型的成员绑定模式

```islang
struct Point {
    x: i32,
    y: i32,
    use horizontal = x;
}

use patt struct {
    use x: let = (let mut: i32) as field;
    ...;
    use horizontal = _ as alias;
    ...
} = Point;
assert_const<concept { alias <=> field }!>;
```

`use name: C = P;` 查找类型已有的成员绑定，可用 `: C` 检查目标 compent，再交给子模式 `P`。可省略指称。只有 `as` 建立捕获。成员绑定按构造完成后保留的顺序匹配，别名各占一个位置。上例用 `...;` 跳过 `y`。写 `..?` 可以按名称匹配任意位置的绑定。

同一写法适用于 `enum { use number = let mut: i32; ... }` 和 `union { use word = let mut: u32; ... }`，分别检查变体与联合体成员的 region 声明。元组用 `(left: P, ...)` 检查第一个分量的名字与内容，`(0: P,)` 检查指定索引，`((as i): P, ...)` 捕获当前位置的 `i32` 索引。`(as x: C, ...)` 捕获分量本身。需要限定前件为元组类型时写 `patt (...)`。`struct { x: P }` 检查结构体的实例字段集合，`Point { x: P }` 检查实例的字段内容。

在实体位，`Point { x: P }` 可以从位置参数、具名参数和原语写入取得字段内容，并在能够确认字段未被赋值时取得其默认值。匹配过程保留输入 compent，捕获一个可独立使用的调用表达式时，调用仍在使用该捕获时执行。构造作用域中的一般操作可能决定字段内容。实体位可以检查已知的直接字面量写入，无法独立取得的字段内容会使对应子模式匹配失败。值位的 `match` 读取构造完成的实例。


### 复合值的构造模式

`patt: (_ { P; ... })` 检查构造 compent，并按求值顺序匹配显式初始化输入。定向数组的一组键共用一个输入，未使用的默认项没有输入。省略项可以跳过构造中的其他步骤。折叠后的值仍使用数组、元组、结构体等值模式。

`patt: (_ { ... })` 检查复合值的构造描述，等价于 `::Kinds::Construct`。结构体、数组、元组、枚举与联合体的构造都可用这个类别检查。求值为 literal 后，就按 literal 匹配。

结构体可进一步匹配显式初始化，按构造的实际执行顺序检查字段写入。位置项、具名项和原语写入在初始化目标与顺序相同时给出同样的结果。`_.Point::x` 和 `_.x` 都可以选定字段，字段别名按原 region 身份解析。

~~~is
struct Point { x: i32, y: i32 = 22 };
use XInput = patt: (Point { _.Point::x = as Input; ... });
use Pending = Point{x: 20};
use patt XInput = Pending;
assert_const<Input == 20>;
assert_const<concept { Pending => patt: (_ { ... }) }!>;
~~~

捕获交付输入 compent。若输入是函数调用，匹配本身无需执行它。缺省字段由原构造规则在结束时补齐。带赋值的构造模式只检查显式初始化，`...` 可以跳过其他初始化项和不展开的步骤，例如运行时分支。没有 `...` 时要求列出完整的显式初始化序列。数组、元组、枚举与联合体在这里使用类别检查。

### 数组类型和表达式解构

`patt (as T)[as Index]` 捕获定长数组的元素类型及索引描述。数字索引数组交付 `usize` 长度，枚举索引数组交付枚举类型。`patt _[]` 匹配切片类型。连续维度从外到内，分号与倒置写法在 isprim 中展开为逐层模式。`[P, ...]` 按位置匹配数组值的元素。

`patt _*` 匹配指针类型，`patt (as T)*` 捕获它的目标类型，`patt mut (as T)*` 另外要求这个目标可写。`patt _*[3]` 匹配有三个指针元素的定长数组类型，`patt _[3]*` 匹配指向三元素定长数组的指针类型。

`patt: _` 检查表达式 compent，包括 literal、值构造、闭包和位置表达式。`Point::x` 取得 region 描述，`point.Point::x` 构造位置表达式。值位读取这个位置，赋值左侧使用这个位置。直接 region 引用、字段选择、可定位的下标和解引用都能提供 place。place 的类型、可写性和存储生存期沿定位路径取得。保留位置表达式用于匹配时，操作数不会因此求值。

`patt _ = ...` 检查只读 place，`patt mut _ = ...` 检查可写 place，`patt mut? _ = ...` 检查两者，亦可使用 `::Kinds::Place`。`...` 省略赋值右件。匹配不读取位置或执行其操作数。

```islang
use Add = patt: ((as lhs) + (as rhs));
let x = 20;
use Calculation = x + 22;
use patt Add = Calculation;
assert_const<rhs == 22>;
```

二元运算、赋值、字段指派、索引和函数调用都可以按语义操作数解构。`patt: ((as Callee)(as First, ...))` 匹配调用并分别捕获目标和首个实参。匹配阶段读取已解析的调用结构，执行发生在该表达式进入值位时。显式求值折叠后的结果按 literal 匹配。

### 名称、签名和 concept 的结构模式

~~~is
use UnboundName = patt use (as N) = @_;
use n = 42;
use Previous = @n;
use n = @n;
use patt UnboundName = @n;
assert_const<Previous! == 42>;

use Signature = fn(i32): bool;
use patt fn((as Input)): (as Output) = Signature;
assert_const<concept { Input <=> i32, Output <=> bool }!>;
~~~

`patt use _ = _` 检查任意名称实体。右侧匹配直接绑定。用 `patt use _ = @_` 检查未绑定，用 `patt use (as N) = @:N` 检查自指。跟随名称引用遇到环时在重复名称处结束。

`patt patt _` 的外层 `patt` 构造模式，内层 `patt _` 描述模式类别。用 `use patt Named = subject;` 引用已有模式时，名前的 `patt` 引出解构所用的模式。

`space` 复用成员绑定模式，按导出的书写顺序检查可见成员，包括重新导入并导出的成员。名称检查可以用 `...` 跳过连续成员，或用末尾的 `..?` 放宽顺序。

#### 签名模式

函数和泛式的签名按柯里化层次匹配。独立的 `...` 接受余项，`P ...` 对相邻的零项或多项重复匹配。重复中的捕获按位置收集为泛元组，零次匹配也会交付空泛元组。运行时值模式在结果形状确定时可用普通元组承载重复捕获。

`patt fn(_ ...): _`、`patt fn(_: _ ...): _`、`patt fn(...) { ... }` 和 `patt form<...>` 分别只检查 fntype、fnproto、fn 和 form 类别。编译器把这些模式归约为类别检查。`patt fn(...)` 只跳过形参，因此同时接受 fntype 与 fnproto。指定参数数量、名称、指称或捕获时，仍按签名逐项匹配。`fn(i32, ...)` 至少要求一个 `i32` 参数。`fn(i32 ...)` 逐项要求 `i32`，允许零项。`patt form<...>` 接受省略结果指称的泛式，`patt form<...>: _` 只接受已经具有结果指称的泛式。

~~~is
use Sig = fn(i32, bool, i32): str;
use patt fn((as Types) ...): (as Result) = Sig;
assert_const<concept { Types.1 <=> bool, Result <=> str }!>;

form Select<T: type, N: T>: T => N;
use patt form<(as Names): (as Constraints) ...>: (as Output) = Select;
assert_const<Select<i32, 42> == 42>;
~~~

`fn(_: _ ...): _` 检查原型，名称通配也接受省略的形参名称。可用 `(_ as: ::Kinds::Name): _` 要求这一槽确实有名称，完整形态为 `(_ as _: ::Kinds::Name): _`。泛式签名检查保留对前置形参的直接引用，应用时由实参确定其指称。函数与泛式声明中的 `T ...` 对余项逐项检查，裸 `...` 接受无逐项限制的余项。运行时同类型的函数余项在函数体内表现为切片，泛式余项在泛式体内表现为泛元组。无约束变长函数的调用约定尚未定义。

#### 和类型模式

`patt type (as Base)` 取得名义类型的底层类型。和类型模式检查归并后的备选集合。

```islang
patt |i32, str| as: type
patt (i32 | str) as: type
patt |str, ..?|
patt |i32, str|
```

前两种要求和类型恰好有两个备选。第三种要求存在 `str`，允许余项。只写 `patt |...|` 匹配任意匿名和类型。封闭竖线内有候选项时，余项使用 `..?`，单独的 `...` 与 `..?` 不能用在同一层。最后一种依次对整个对象尝试两项。若一个备选需要择一，可以写 `patt |(i32 | bool), str| as: type`。见[匿名和类型](#匿名和类型sum)。

#### concept 结构模式

`concept { P => Q, ... }` 按声明顺序检查要求。左侧和右侧可分别捕获，`=>` 与 `<=>` 必须和原要求一致。整个匹配不执行 concept 判定。通配的一侧可以直接跳过解析，末尾的 `...` 跳过剩余要求。其余参与匹配的槽位需要解析引用。槽位直接引用的名称或成员不可达时，模式不匹配。解析时遇到泛式体或成员定义中的错误，编译器会在出错处报告。

### 词法模式与 DSL

`$in`、`$$`、`$}` 构造单个 token，`${ ... }` 构造有序 tokens。两者都可独立赋名和作为编译期实参。`patt$` 中的精确 token 可直接用引号形态或引用已有 token。把 tokens 交给词法模式后，模式在使用处解析名称、表达式和作用域，并把捕获交付为 space。`patt Syntax = Input` 和泛式中带词法指称的实参共用匹配入口。支持外置参数的词法应用可省略 `${ ... }` 边界。括号须配对，单独的括号以 `$}` 等形式转义。

`#[highlight(category)]` 写在 `$token` 前，指定该 token 在模式声明和调用处使用的编辑器配色。类别名也使用对应配色。支持 `keyword`、`type`、`function`、`variant` 和 `operator`，分别复用主题的关键词、类型、函数、枚举变体和运算符样式。例如 `#[highlight(variant)] $ready` 将 `ready` 按枚举变体显示。该标记只影响着色，词法匹配仍比较 token 的拼写。

生成代码用 `@_ P::body` 展开捕获的块时，块保留调用处的词法绑定，同时可引用生成作用域中计算名称建立的绑定。块内控制转移按展开后的位置确定目标。这样可以通过 `form` 和 `while` 定义 `for`，循环变量从名称捕获得到，循环体可使用 `continue`、`break` 和外层的 `done`。

[词法 DSL 示例](../examples/comptime/lexical_dsl.iss) 将长模式赋名为 `ForSyntax`，再由 `form<P!: ForSyntax>` 引用。模式里的 `_ as collection: Collection` 在匹配时要求集合是整数下标的数组或切片，对应循环体的 `usize` 下标。

~~~is
use ApplySyntax = patt$
    _ as n: ::Kinds::Name
    #[highlight(keyword)] $from
    _ as input: i32
    {...} as body;
use Apply = form<P!: ApplySyntax> {
    @_ {
        let (P::n)! = P::input;
        @_ P::body;
    }
};
let answer = {
    Apply x from 42 { done x; };
    0
};
assert(answer == 42);
~~~

## 泛式

泛式形参也可以用分号分组。每一组构造下一层泛式，最终的结果指称约束最后一层的产物。前一层的形参可供后续层引用。`F<A; B>` 展开为 `F<A><B>`，每一层先完成构造，再把结果作为下一层的前件。倒置符也只在第一组插入前件，例如 `A^F<B; C>` 展开为 `F<A, B><C>`。

~~~is
form Add<A: const; B: const>: const => const A + B;
use Add20 = Add<20>;
assert_const<Add20<22> == 42>;
assert_const<Add<20; 22> == Add<20><22>>;
~~~

可以省略结果指称，由构造结果决定类别。若类别依赖实参，直到应用时才能确定。

用 `?` 声明可推导的形参。调用可以在该槽写 `_`，也可以省略尾部可推导或有默认值的槽。若形参有 `?` 和 `= E`，由实参得到的推导优先，缺少证据时才选用默认值。`!` 外置槽不能同时标记 `?` 或声明默认值。

~~~is
form typeof<x: T, T?: type> => T;
assert(const typeof<42i64> == i64);

fn increment<T?: type>(x: T) => x + 1;
assert(increment<_>(123) == 124);
assert(increment(123) == 124);
~~~

`^` 和 `->` 在没有占位符时把前件插到第一槽。有裸 `_` 时，选第一个不能缺省的占位槽；用 `(_)` 可明确选择插入位置，包括原本可缺省的槽。

`use N => E` 将 fn 或 form 加入 `N` 的重载集合。首次绑定时建立 `symbol`，重复声明向同一集合追加候选。编译器按调用提供的实参和指称筛选候选；补了默认值或推导了形参的数量不参与排序。多个适用候选无法区分时报告歧义。

具名定义第一次建立普通绑定。同一作用域再次为同名可调用实体写具名 `fn` 或 `form`，就把原候选和新候选放进 `symbol`。之前取得的函数或泛式引用仍指向原实体。单个 `symbol` 不能作为候选加入另一个集合；`use dst => src!;` 显式展开候选，整批验证通过后才更新绑定。函数的参数名、默认值和结果类型不能把相同输入签名区分开；高阶泛式可以由后续参数组区分。

### 运算符重载

```is
struct Point { x: i32, y: i32 }
use patt: (as: Point) + (as: Point)
    => fn add(a: Point, b: Point) => Point{a.x + b.x, a.y + b.y};
fn subtract(patt: _ as a: Point - _ as b: Point): Point
    => Point{a.x - b.x, a.y - b.y};
```

`fn(patt: _ as a: Point + _ as b: Point): Point` 从模式构造函数原型。单独写原型不登记重载；具名定义带函数体时自动登记。`use patt: … => fn add(…) …` 中的具名函数先绑定，再作为候选引用；如果 `add` 已升级为 `symbol`，本次登记报错。右件也可写能生成匹配签名的函数的泛式。登记模式接受带类型指称的二元运算、下标 `[]` 和调用 `()`。分派在编译期完成，运行时接收者和实参按原顺序各求值一次。短路布尔操作及编译期实体运算未开放用户重载。

私有重载可以为外部类型登记。公开重载要求至少一个操作数类型在当前模块实际定义；别名不赋予归属。通过空间通配导入得到公开候选，重复导入同一候选可以去重。两个不同候选的操作数签名相同则报告冲突。

可见的用户候选优先参与筛选，没有适用候选时使用 [预导入](../lib/prelude.is) 声明的默认标量候选。`space` 和模块允许成员前向引用，因此在其中引用一个重载名称时可见该空间收集完毕的集合；脚本中的绑定按语句顺序生效。

下标和调用模式把接收者作为处理函数的第一个参数。例如：

```is
struct Offset { base: i32 }
fn apply_offset(patt: (as self: Offset)(as n: i32)): i32
    => self.base + n;
let add20 = Offset{20};
assert(add20(22) == 42);
```

也可以写 `use patt: (as: Offset)((as: i32)) => apply_offset;` 作为独立登记。零参模式写作 `(as: T)()`；下标模式写作 `(as: T)[(as: Index)]`。普通函数调用继续直接按其签名解析。数组类型后缀照常使用，多级下标逐级处理，某一级的结果可以接着下标或调用。可调用结构体的布局由字段决定；上例按值传入 `base`，生成普通调用，无需分配捕获环境。[`BindLeft`](../lib/callable.is) 进一步把函数作为 `form` 的编译期参数，只把绑定的运行时参数存进结构体。

### 基础类型和实现桩

```is
#[intrinsic(i32)] type Word = ...;
#[intrinsic(add)] fn add_words(a: Word, b: Word): Word => ...;
```

`type Word = ...` 降解为 `use Word = type ...` 的具名绑定。控制标签将类型桩指向编译器提供的原有类型实体，`Word` 因而与 `i32` 有相同身份。函数桩必须写结果类型，可用 `=> ...` 或 `{ ... }`，原语输出采用后者。带实现的函数可以直接调用或作为函数值传递；直接调用内置算术桩会降解到对应的底层操作。无实现的桩即使没有被使用也会收到 `note`；需要具体布局或运行该函数时会报错。写错实现名称或签名时，会在声明处报错。

预导入在构建编译器时嵌入。`lib/prelude.is` 提供基础类型名称和默认二元算术、关系及位运算候选；词法、优先级、短路规则和编译期实体运算仍由语言定义。重载后的运算符使用选中函数的语义颜色；绑定编译器实现的运算符保留内置色。悬停显示实际选中的候选，具名函数显示其绑定名称。

### 参数和结果类别

`form` 在编译期接收实体并执行构造，然后交付一个实体。下面的 `Vector` 接受一个类型和一个字面量，结果是类型。`Bump` 使用表达式体，显式要求算术在编译期求值，以便返回字面量。

~~~is
form Vector<T: type, N: const>: type {
    use length = const N + 1;
    done T[length];
}

use Bump = form<N: const>: const => const N + 1;
assert(const Vector<i32, 2> == i32[3]);
assert_const<Bump<41> == 42>;
~~~

泛式参数和结果的 `:` 与 `use` 共用指称规则，接受类别关键词、类型、模式、concept 和单参约束泛式。类别关键词也可用于模式指称和 concept 的 fit 右件。

这类检查的写法和例子见[类别指称与 Kinds](#类别指称与-kinds)。

`form F<>: struct { ... }` 中的花括号是泛式体。块式泛式的结果指称如果需要写完整的构造表达式，可以用括号定界，例如 `form F<>: (struct { value: i32 }) { ... }`。

可用 `patt (as: struct | as: enum)` 组合类别，也可用 `patt let: i32` 在类别上加结构要求。检查 constscope 本身时，用 `@const { ... }` 保留构造，或用 `@:Plan` 取得直接绑定。普通引用 `Plan` 会取得构造结果。

实参按实体解释。普通算术写法提供一个表达式，如果形参要求 `literal`，可以通过 `F<const 20 + 22>` 显式求出字面量。块式泛式可以用尾置实体或直接 `done` 交付结果。未交付实体时得到空 pack `<>`，空结果指称可以写 `: <>`，展开为 `: patt <>`。编译器检查实参数量，并按各自的指称检查实参与结果的类别或值类型。编译期可以传入或构造一个运行时调用表达式，等到把它放在运行时值位才执行。

### 非卫生泛式

`form! name<...> { ... }` 在应用处解析泛式体中尚未解引用成功的名称。`@name` 显式在调用处解析。`@@name` 交付调用处的 name 实体。`use` 左件保留名称以建立绑定。用作语句时，`pub @v;` 直接取得调用方绑定的操作并在该处执行。顶层第一个 `pub` 给调用方注入一条语句。调用方支持公开成员时，`pub pub use` 的第二个 `pub` 公开注入的绑定。普通作用域中可用 `:=` 显式替换同名绑定。带 `@_` 的体继承调用处的退出目标。 泛式体的普通标签也可由内部直接求值的 constscope 访问。例如 `form F<x!: i32> @out { const @_ { done:@out x + 1; } }` 在编译期向泛式体交付 `x + 1`。

~~~islang
form! Install<> {
    pub { pub static let x = 20; let y = 22; }
}
space Values {
    Install!<>;
    pub use total = x + y;
}
assert(Values::x == 20);
assert(Values::total == 42);
~~~

`pub { ... }` 按原顺序给各条语句拼接一个 `pub`，因此这里分别注入公开的 `x` 和私有的 `y`。块沿用所在作用域。成员列表也可直接使用 `pub { ... }`，例如 `struct Point { pub { x:i32; y:i32; } }`。`!pub` 显式保留私有成员，可写在默认公开的 enum 变体或 union 成员短写前，也可写成 `!pub { ... }`。

### 应用、词法环境和身份

应用泛式时左尖括号紧接前件，可以写 `F<T>`、`F<>`、`S::F<T>` 或 `F<G<T>>`。在最后一个写法中，内层和外层各由一个 `>` 闭合。实参中使用比较或移位时，可以用括号明确范围，例如 `assert_const<(2 > 1)>` 和 `assert_const<(8 >> 1) == 4>`。普通函数调用使用圆括号，可以接在应用产生的函数后面，如 `Make<i32>(42)`。

`form` 使用定义时的词法环境，并为每次应用建立自己的参数绑定。每次应用都会执行构造。若交付一个已存在的实体，其身份保持不变。若构造了新 region 或新名义类型，各次应用交付各自的实体。各次应用构造出等价结构类型时，仍由结构类型的判等规则归并。

~~~is
use Offset = 1;
use Count = form<N: const>: const => const N + Offset;

{
    use Offset = 2;
    assert_const<Count<41> == 42>;
};

use NewType = form<T: type>: type => type T;
use A = NewType<i32>;
use B = NewType<i32>;
assert(const A != B);
~~~

### 倒置符

`a^F<b,c>` 把前件实体 `a` 插入第一个泛式实参位置，等价于 `F<a,b,c>`。`a^F` 和 `a^F<>` 都等价于 `F<a>`。第一组实参可以用裸 `_` 指定插入位置，`a^F<b, _, c>` 展开为 `F<b, a, c>`。`<x, y>!^F<b, _, c>` 展开为 `F<b, <x, y>!, c>`，pack 按普通应用的规则展开。目标可以写成名称、路径或括号表达式。链式应用从左到右构造，上一项交付的实体进入下一项。应用由普通泛式规则检查参数类别及结果类别，左尖括号照常紧接目标。

~~~is
use Add = form<A: const, B: const>: const => const A + B;
use Double = form<N: const>: const => const N * 2;

assert_const<20^Add<1>^Double == 42>;
~~~

倒置符也能改变一元运算符的位置。后置写法先消费左侧已经形成的操作数，随后继续处理下标或指派。反向写法沿用普通前置运算的操作数边界。符号链按操作数的位置结合。操作数在右侧时，`!^!^x` 展开为 `(x!)!`，`*^mut*^mut i32` 展开为 `mut i32 mut**`。操作数在左侧时，`x^!^!` 展开为 `!(!x)`。泛式调用的倒置按书写顺序从左到右应用。

~~~text
a[1]^*[2]    // (*a[1])[2]
a^!         // !a
!^ a[i]     // (a[i])!
~~~

### 外置实参与重复形参

形参名后写 `!`，例如 `B!: i32`，应用时可以把对应实参写到尖括号或圆括号之后。混合内置、外置形参时，用 `_` 为每个外置实参留出位置。所有形参都外置时，可以省略只包含占位符的列表。外置实参按位置进入正常应用，仍可使用完整的普通调用。若在生成原语时可以确定目标，调用还原为普通实参列表，词法实参以 `${ ... }` 保留原始 token。调用目标尚未确定，或同一调用位置的各次实例化需要不同的实参写法时，生成器保留外置调用，并用 `external_application` 控制允许该写法。

~~~is
form Add<A: i32, B!: i32>: const => const A + B;
assert_const<(Add<20, _> 22) == 42>;
fn sum(a!: i32, b!: i32): i32 { a + b }
assert((sum 20 22) == 42);
~~~

每组可声明一个有指称的重复项 `Items: C ...`，前后都可以有固定项。匹配先给固定项保留位置，其余实参依次进入重复项。泛式中的重复项绑定为 pack，函数中的重复项绑定为切片。词法实参在实参列表中间或形参组有重复项时用 `${ ... }` 明确分隔，固定签名的最后一个外置词法实参可以直接占用应用剩余的 token。

### 构造泛式

form 可以交付普通 `if` 表达式，条件在使用该表达式时求值。要在泛式应用时只构造选中的一侧，用 `const if`。直接位于 constscope 的 `if` 也按编译期分支选择处理。

泛式形参写在构造关键字后。具名写法把名称放在关键字和形参之间。两者都在应用时构造相应实体。省略形参指称时，`T` 是 `T: type` 的简写。显式指称依旧可以约束实体类别或值类型。形参列表支持用分号分层，每次应用只处理一层。

| 具名写法 | 匿名构造泛式 | 完成应用后交付 |
| --- | --- | --- |
| `struct Box<T> { value: T }` | `struct<T> { value: T }` | 结构体类型 |
| `fn identity<T>(value: T): T { value }` | `fn<T>(value: T): T { value }` | 函数 |
| `enum Maybe<T> { empty, some(T) }` | `enum<T> { empty, some(T) }` | 枚举类型 |
| `union Bits<T> { word: T, byte: u8 }` | `union<T> { word: T, byte: u8 }` | 联合体类型 |
| `space Toolbox<T> { pub use Element = T; }` | `space<T> { pub use Element = T; }` | 命名空间 |
| `type Key<T> = T;` | `type<T> T` | 名义类型 |
| `concept IsI32<T> { T <=> i32 }` | `concept<T> { T <=> i32 }` | concept |
| `use CellOf = patt<T> let: T;` | `patt<T> let: T` | 模式 |

具名和匿名构造泛式都展开为显式 `form`。例如 `struct<T> { value: T }` 对应 `form<T: type>: struct { struct { value: T } }`，也可写 `(struct<T> { value: T })<i32>` 直接应用。泛化的 `fn` 仍按参数名和函数体区分 fntype、fnproto 与 fn。

#### 泛化结构体

~~~is
struct Box<T> {
    value:T,
};

use MakeBox = form<T: type>: type => struct { value:T };
assert_const<const Box<i32> == MakeBox<i32>>;

let mut box:Box<i32> = _{20};
box.value = 42;
assert(box.value == 42);

use Make = form<T: type>: fn => fn(x:T):T => x;
assert(Make<i64>(4294967296) == 4294967296i64);
~~~

#### 其他具名声明

~~~is
fn identity<T>(value: T): T { value }
enum Maybe<T> { empty, some(T) };
union Bits<T> { word: T, byte: u8 };
space Toolbox<T> { pub use Element = T; }
type Key<T> = T;

let n: Toolbox<i32>::Element = identity<i32>(42);
let item = Maybe<i32>::some(n);
assert((match item { some(as value) => value, _ => 0 }) == 42);

let bits = Bits<u32>{word: 42};
assert(bits.byte == 42u8);
assert_const<const Key<i32> != Key<i32>>;
~~~

## 诊断与实现范围

### 编辑器里的跨文件分析

VS Code 插件分析导入方时使用已打开模块的未保存内容。依赖发生编辑时会重新分析导入方，补全、悬停与诊断从同一份分析报告取得。命令行编译仍按磁盘内容读取模块。

### 常见诊断

| 诊断 | 意义 |
| --- | --- |
| `unknown name`、`unknown member` | 词法作用域或实体绑定集里缺少相应名称 |
| `member 'name' is private` | 成员存在，但所属 space 没有导出它。附注指向成员声明 |
| `expected ';' after use binding` | 具名绑定缺少结束分号，位置在绑定末尾 |
| `argument type mismatch`、`wrong argument count` | 函数调用的参数类型或数量不符。消息列出预期和实际情况 |
| `conditional branch type mismatch` | 两个分支交付的类型不同。诊断标在后一个分支，附注指向前一个分支 |
| `duplicate binding` | 同一作用域内已经有这个名称 |
| `read of uninitialized region` | 有可达路径在读取前未初始化该存储 |
| `cannot modify immutable region` | 位置可能已经初始化，改写权限不足 |
| `expected a compile-time constant` | 这次计算需要读取编译期求值环境之外的值，或操作缺少编译期规则 |
| `fn calls are only allowed at runtime` | 编译期求值到达一个普通函数调用 |
| `form argument must be of kind ...` | 实参实体不属于泛式要求的类别 |
| `fn result type mismatch`、`control transfer result type mismatch` | 函数体结果或退出提供的值与所在位置要求的类型不同 |
| `assertion failed` | 对应阶段的断言条件为假 |

下面的程序在读取处报错。

~~~is
// Expected diagnostic: read of uninitialized region
let n:i32;
n
~~~

下面的断言会在编译时失败，使用 `--emit-vm` 也会看到诊断。

~~~is
// Expected diagnostic: assertion failed
assert_const<6 * 7 == 43>;
~~~

编译器对求值设置资源限制。当前一次 eval 最多推进 100000 次实体求值，泛式应用最多嵌套 64 层，VM 最多同时保留 4096 个调用帧。超过时给出相应诊断。

### 当前运行时覆盖

| 特性 | 当前覆盖 |
| --- | --- |
| 结构体 | 支持位置构造、构造作用域、字段读写、静态域、整体赋值、传参与返回 |
| 元组和数组 | 支持值构造、分量存取、改写、传参与返回。数组支持结构体元素、只读切片和指针元素 |
| 枚举和联合体 | 支持枚举值与穷尽匹配，以及整数、浮点数和布尔成员的重叠存储 |
| 函数 | 支持直接和间接调用、分组声明与多层调用。fn 值可存储、传参和返回，闭包可捕获运行时 region |
| 泛式 | 模式、类型和 concept 指称 |
| 模式 | 编译期 compent、元组、定长数组、结构体和枚举匹配，以及 `use` 和 `let` 解构 |
| 绑定与控制流 | 支持表达式位置的 `as` 绑定、单语句作用域和带标记的退出。`for` 仍待接入 |
| 其他 | 字符类型、独立构件链接和程序输入输出接口仍待接入 |

[示例索引](../examples/README.md)按主题列出独立的断言示例和故意触发的诊断。可用下面的命令复跑编译器的测试。Windows 下请先确认 `PATH` 优先使用构建所用的 MinGW，见[构建 isc](../README.md#构建-isc)。

~~~powershell
ctest --preset gcc
~~~


## 生成 C 源码

```sh
cmake -E make_directory .ignore/CArtifacts/Routes
isc --emit-c -o .ignore/CArtifacts/Routes/route_costs.c examples/library/route_costs.iss
gcc -std=c11 -O2 .ignore/CArtifacts/Routes/route_costs.c -o .ignore/CArtifacts/Routes/route_costs -lm
```

`--emit-c` 从完成检查的语义结构生成带具体类型的 C。
普通函数生成带类型的参数与返回值，region 对应局部或静态 C 存储，结构体字段和数组下标直接生成 C 访问。
局部 region 声明在相应的 C 词法块内；尾值和 `done` 写入同一结果存储，能直接写到接收位置时不再逐块转存。
入口、函数体和可直接复用的分支体使用已有的 C 花括号。其余内部步骤只有需要限制局部 region 或临时变量的存储范围时才生成独立的 C 块。省去花括号不改变 islang 的作用域、求值顺序、退出目标或清理时机。
普通局部值直接用 C 声明初始化。独立的数组、元组、结构体和变体构造可使用 C 指定初始化项；遇到多个可能影响彼此的输入，先按 islang 的顺序求值，再组装结果。依赖构造对象自身的字段写入仍按构造作用域的顺序执行。
需要保留求值顺序、检查或存储生存期的中间值仍会生成临时变量。
无载荷枚举只存变体标签；带载荷枚举与和类型使用标签和联合载荷，标签足以确定是否有载荷及其类型。C 后端按变体数量选取标签宽度。内部留出的空槽标签不属于语言的变体编号。
`()` 不需要独立的 C 值，函数结果用 `void`，元组中的 unit 分量不占字段。产生 `()` 的操作仍会执行，打印结果时也保留 `()`。整个复合值需要作为 C 对象、却没有可存字段时，仍用最小占位满足 C11 的对象布局要求。
编译期计算交付的结果直接作为常量、类型或展开后的操作参与生成。

数组和复合值赋值保留复制语义。切片使用数据地址、长度和所持有的快照。
普通指针直接生成 C 指针，每一层目标的写权限用 C 的 `const` 表达。普通取址不装箱，复制指针不操作引用计数，解引用不生成初始化或生存期检查。闭包和切片仍按各自的语义管理存储。字段默认值只在编译期无法确定该字段是否已写入时，才生成记录写入状态的局部变量。
fn 值生成 `IscClosureNNN`，在 `call` 和 `env` 字段中保存函数体入口和环境指针。捕获环境生成 `IscClosureEnvNNN`，多个闭包可共享同一个捕获 region。闭包入口统一接收环境指针，有捕获的函数在体内恢复具体环境类型；无捕获的函数被用作值时传入 `NULL`，仅供直调的无捕获函数不需要环境参数。打印用的函数编号由调用入口查得，无需在每个 fn 值里单独存放。
新产生的闭包可直接初始化局部 region；复制已有闭包时，新的 region 保留对同一环境的一份持有。调用已有闭包时，若局部存储能保住被调者，且实参求值不会改变它，C 代码直接读取调用入口和环境。需要先固定被调者的场合（例如实参可能替换回调，或被调者由另一次调用产生），仍保留快照直到调用结束。
生成的 C 类型名反映类型类别，例如 `IscTuple206`、`IscStruct229_Pair` 和 `IscSumType230`。内部编号紧跟前缀，有可用的源码绑定名时作为后缀，例如 `isc_fn167_add`。这些编号不属于语言的接口，显式导出的 C 符号不受影响。
对于持有引用的值，辅助函数以 C 类型名为前缀，例如 `IscClosure135_retain` 和 `IscClosure135_release`。它们保留或释放值内的引用；值本身的复制由 C 赋值完成。复合值的辅助函数对持有引用的成员执行相应操作。
溢出、除零、越界及断言等仍按 islang 的规则检查。
生成的 C 文件按需内嵌运行时辅助代码及其依赖。整数检查按实际用到的类型和运算生成，例如只用到 `i32` 乘法时，整数运算辅助函数只有 `isc_i32_mul`。

带有参数为空的 `fn main` 的模块以及脚本可以生成独立程序，运行时打印入口结果。
只有 `#export(c, ...)` 而没有入口的模块可编译成 C 对象文件，再链接到 C 程序。
导出保留已声明的 C 符号和固定宽度标量签名，unit 结果对应 `void`。

`--emit-c-stack` 提供按 ISVM 操作数栈模型生成 C 的版本，接受相同的 `-o` 写法。
