# islang 示例

每个正向示例都可以单独用 `isc --run` 执行。脚本用 `assert` 或 `assert_const` 写出预期，成功时输出 `()`。语法细节见[使用手册](../docs/manual.md)。

```powershell
.\build\gcc\isc.exe --run .\examples\composite\arrays.iss
.\build\gcc\isc.exe --run .\examples\isprim\field_access.isp
ctest --preset gcc -R '^examples$'
```

最后一条命令会运行各主题下的示例，并逐个检查诊断示例的错误消息。`isprim` 和 `isprim_readable` 两组 CTest 分别验证严格与可读输出可以重新编译执行。

## 基础用法

- [名称、别名与重绑](basics/bindings.iss) 演示同一 region 的多个引用，以及块在定义处解析名称。
- [算术与位运算](basics/operators.iss) 检查按位与、或、异或、移位、短路和更新顺序。
- [控制流](basics/control.iss) 对照开放和封闭的 `if`、`while`，并检查各类退出。
- [region 初始化](basics/region_initialization.iss) 在分支和循环里初始化同一个 region。
- [标量和字符串](basics/scalar_values.iss) 检查整数宽度、浮点运算和 UTF-8 字符串。

## 复合类型

- [多维数组](composite/arrays.iss) 对照连续维度、分号维度和倒置写法，检查复制、索引和传参。
- [复合值](composite/composite_values.iss) 演示结构体数组、切片、枚举匹配和联合体重叠存储。
- [边界展开](composite/boundary_expansion.iss) 在调用和构造中展开分量，并通过转发成员访问子对象。
- [泛元组](comptime/pack.iss) 通过常量索引访问 compent，解构签名并传递变长泛式实参。
- [复合模式](composite/patterns.iss) 通过字段别名捕获 region 声明，再用嵌套模式解构和匹配结构体数组。
- [构造作用域](composite/construction_scope.iss) 使用字段初始化简写、隐式实例，以及指针数组的倒置解引用。
- [字段与别名](composite/struct_fields.iss) 检查默认值、字段身份和嵌套字段的可写性。
- [内联具名类型](composite/inline_struct_name.iss) 在 region 类型位定义并命名结构体，再在后续声明中复用该类型。
- [静态 region](composite/static_regions.iss) 检查归并类型的静态存储，以及静态字段指派对前件求值的规则。
- [元组类型指派](composite/tuple_selection.iss) 对照 `T.count`、`T.(count)` 和 `T::count`。
- [元组值](composite/tuple_instance.iss) 构造具名元组并读取分量。
- [匿名和类型](composite/sum_types.iss) 组合备选类型，汇合不同类型的分支，并用模式取得选中的载荷。
- [类型身份](composite/type_entities.iss) 比较结构和名义类型，以及不同数组维度、枚举顺序和成员绑定。

## 函数和编译期构造

- [递归](functions/recursive_fn.iss) 通过 space 中的别名递归调用。
- [闭包与柯里化](functions/closures.iss) 验证部分应用、共享捕获和独立的 region 实例。
- [闭包环境与存储](functions/closure_storage.iss) 对照直接借用捕获、按值传递环境和调用方持有的共享存储。
- [可调用值](functions/callable_values.iss) 用 [`BindLeft`](../lib/callable.is) 固定函数的第一个参数，并展示下标与调用的组合。
- [外部导出](functions/exports.iss) 使用显式导出、同名导出和由泛式生成的函数。切换到 `--emit-vm` 可以查看导出记录。
- [constscope](comptime/constscope.iss) 保留并求取编译期实体，切换开放条件的分支阶段，并交付运行时赋值。
- [编译期循环](comptime/loops.iss) 演示编译期重绑、局部迭代上限和 `break` 交付实体。
- [词法 DSL](comptime/lexical_dsl.iss) 用泛式定义 `for n in collection { ... }`，演示词法实参定界、孤立括号转义及各类 `#[highlight(...)]` 标记。
- [泛式](comptime/form_entities.iss) 构造复合类型和 fn，验证词法环境、结构归并和多层应用。
- [concept 指称](comptime/concepts.iss) 演示具名 concept、用后置 `!` 求取判定结果，以及泛式如何使用检查通过的成员。

## 模块和原语

- [批处理计划](library/batch_plan.iss) 调用三个模块的整数算法、文本操作和类型泛式。参见[源码库说明](../lib/README.md#运行示例)。
- [切片查询](library/slice_queries.iss) 查找切片中的首个 ASCII 数字，并用 `Option` 和 `Result` 表达查询结果。
- [手写 isprim](isprim/field_access.isp) 在文件头显式允许字段所属类型、let 类型和 use 指称的省略。用 `--emit-prim` 和 `--emit-prim --sugar readable` 可以对照展开结果。

## C 后端示例

[路线计分](library/route_costs.iss) 使用枚举索引表、编译期乘数、递归和数组更新。
[信号汇总](library/signal_totals.iss) 通过切片遍历带载荷枚举，并通过可变指针更新结果。

```sh
cmake -E make_directory .ignore/CArtifacts/Routes
isc --emit-c -o .ignore/CArtifacts/Routes/route_costs.c examples/library/route_costs.iss
gcc -std=c11 -O2 .ignore/CArtifacts/Routes/route_costs.c -o .ignore/CArtifacts/Routes/route_costs -lm
```

路线计分生成的 C 包含带整数签名的递归函数、C 枚举、结构体字段和数组索引。
CTest 的 `c_backend` 对照执行这两份源码，并检查生成后的 C 源码形态。
用例也覆盖已有语言测试，并通过独立 C 程序链接并调用 `#export(c, ...)` 生成的符号。

## 诊断示例

以下脚本在 `isc --run` 下以状态码 `1` 退出。

- [断言失败](diagnostics/assertion_failed.iss) 报告 `assertion failed`。
- [编译期调用普通函数](diagnostics/comptime_fn.iss) 报告 `fn calls are only allowed at runtime`。
- [运行时条件分支中的实体比较](diagnostics/nested_const_equality.iss) 报告 `expected a compile-time constant`。源码末尾给出可用的身份比较写法。
- [改写不可变字段](diagnostics/immutable_field_write.iss) 报告 `cannot modify immutable region`。
- [通过未知回调传递指针](diagnostics/pointer_indirect_call.iss) 缺少足够的生存期信息。同一个跨模块函数在[指针生存期示例](functions/pointer_lifetimes.iss)中直接调用时可以通过检查。
- [闭包捕获保存指针的 region](diagnostics/pointer_closure_capture.iss) 超出当前静态检查的范围。可参照[指针生存期示例](functions/pointer_lifetimes.iss)，直接捕获数据并在调用时取址。
