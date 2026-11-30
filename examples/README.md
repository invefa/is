# islang 示例

语法和行为说明见 [islang 使用手册](../docs/manual.md)。

直接位于 `examples/` 的 `.iss` 文件可以在仓库根目录用 `isc --run` 单独运行。示例用 `assert` 写出预期。通过时入口返回 unit，`isc` 打印 `()` 并以状态码 `0` 退出。断言失败时会指出源码位置。

```powershell
.\build\gcc\isc.exe --run .\examples\tuple_selection.iss
.\build\gcc\isc.exe --run .\examples\type_entities.iss
```

在 PowerShell 中可以一次运行 `examples/` 下的全部可运行示例，遇到失败时停在对应文件。

```powershell
$examples = @(Get-ChildItem .\examples -File -Filter '*.iss' | ForEach-Object FullName)
$examples += '.\examples\library\batch_plan.iss'
$examples += '.\examples\probes\inline_struct_name.iss'
foreach ($example in $examples) {
    Write-Host $example
    .\build\gcc\isc.exe --run $example
    if ($LASTEXITCODE -ne 0) {
        throw "Example failed: $example"
    }
}
```

## 可运行的示例

- [control.iss](control.iss) 演示两种 `if` 和 `while` 写法，检查 `break`、`continue`、`return` 和 `done` 的结果。
- [scalar_values.iss](scalar_values.iss) 检查不同宽度的整数、浮点数和 UTF-8 字符串，包含编译期算术、运行时 fn 调用以及结构体字段。
- [construction_scope.iss](construction_scope.iss) 检查具名初始化、隐式指派前件、联合体构造和指针数组的倒置解引用。
- [operators.iss](operators.iss) 检查单语句作用域、短路、固定宽度位运算和更新时的求值顺序。
- [composite_values.iss](composite_values.iss) 检查元组值、结构体数组、切片、指针数组、枚举匹配和联合体的重叠读写。
- [arrays.iss](arrays.iss) 检查多维数组构造、整数索引、元素改写、值复制和传参，以及编译期浮点数组。
- [exports.iss](exports.iss) 演示显式和同名导出，并导出一个由泛式生成的 fn。可用 `isc --emit-vm examples/exports.iss` 查看导出记录。
- [closures.iss](closures.iss) 验证部分应用、返回闭包、共享 region 及每次调用的独立状态。
- [form_entities.iss](form_entities.iss) 应用泛式生成复合类型和 fn，验证结构归并、词法环境和身份。示例还包含嵌套尖括号、分组形参及存入 region 后的间接调用。
- [region_initialization.iss](region_initialization.iss) 验证两条分支分别初始化同一个 region，以及循环在初始化后用 `break` 退出。
- [bindings.iss](bindings.iss) 验证 `use` 别名共享 region，同名的具名 `let` 可以绑定到新 region。块在每个使用位置执行，块内的名称在定义处解析。
- [constscope.iss](constscope.iss) 用 `@Build!` 取得 constscope，用 `BuildRef!` 取得生成的 space。也演示常量折叠、开放条件的阶段选择，以及将赋值交给运行时执行。
- [recursive_fn.iss](recursive_fn.iss) 在 VM 中调用通过 space 内别名递归的 fn。
- [tuple_instance.iss](tuple_instance.iss) 构造具名元组值，并通过分量名称读取。
- [tuple_selection.iss](tuple_selection.iss) 验证 `T.count` 使用元组内部绑定，`T.(count)` 使用外层绑定，并用 `T::count` 取得位置。
- [struct_fields.iss](struct_fields.iss) 验证字段别名、默认初值、字段位置身份，以及嵌套字段继承实例的可写性。
- [inline_struct_name.iss](probes/inline_struct_name.iss) 验证在 `let` 的类型位置构造并绑定具名结构体，使同一条声明的初值能引用它。
- [static_regions.iss](static_regions.iss) 逐步检查归并的结构类型共享静态域，以及指派静态域时左侧块中的副作用被跳过。
- [type_entities.iss](type_entities.iss) 用编译期比较检查元组的成员绑定、名义类型、数组维度、枚举变体顺序、联合体成员绑定。也可以用默认模式观察实体编号。

带标记的退出、表达式中的绑定以及原型构造函数也有可直接运行的断言用例，分别见 [控制流](../tests/language/control.iss)、[绑定](../tests/language/bindings.iss)和[调用](../tests/language/calls.iss)。

### 使用源码库

[批处理计划](library/batch_plan.iss) 为三个模块分别绑定调用处使用的名称，再调用直接从文件顶层导出的整数算法、字符串操作和类型泛式。运行命令见[源码库说明](../lib/README.md#运行示例)。

## 观察诊断

分别用 `isc --run` 运行以下文件可以查看对应的诊断。

- [assertion_failed.iss](probes/assertion_failed.iss) 在第 2 行报告 `assertion failed`，退出状态码为 `1`。
- [compile_time_fn.iss](probes/compile_time_fn.iss) 在第 2 行报告 `fn calls are only allowed at runtime`。即使实参都是常量，`const` 内也不能执行普通 fn 调用。
- [nested_const_equality.iss](probes/nested_const_equality.iss) 报告 `expected a compile-time constant`。文件末尾的注释给出了当前可以通过的断言。
- [immutable_field_write.iss](probes/immutable_field_write.iss) 报告 `cannot modify immutable region`。已初始化字段的改写要求访问路径可写。把实例声明改为 `let mut x` 后，末尾的断言可以通过。
