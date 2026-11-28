# islang 示例

每个 `.is` 文件可以独立运行或检查。下面的命令在实现仓根目录执行。

```powershell
.\build\gcc\isc.exe --run .\examples\tuple_selection.is
.\build\gcc\isc.exe .\examples\type_entities.is
```

## 可以运行的例子

- [tuple_selection.is](tuple_selection.is) 输出 `43` 。`T.count` 使用元组内部绑定的位置 `1` ，`T.(count)` 使用外层绑定的位置 `0` 。`T::count` 可以单独取得位置，`T.T::count` 再用它取得类型。
- [struct_fields.is](struct_fields.is) 输出 `42` 。通过别名改写字段后，两个实例的字段值都为 `21` 。值比较为真，位置身份仍然不同。同一实例的 `x.value` 与 `x._::alias` 具有相同的位置身份。
- [static_regions.is](static_regions.is) 输出 `420` 。两个独立写出的结构类型归并后共享静态域，函数调用也读写该静态域。尾表达式中，块只为静态指派提供类型，块里的自增在运行时没有执行。
- [bindings.is](bindings.is) 输出 `266` 。绑定到 `next` 的块在两个使用位置各执行一次。执行结果分别为 `2` 和 `6` 。使用处的同名 `alias` 不改变块内已解析的引用。
- [constscope.is](constscope.is) 输出 `42` 。`(@Build)!` 取得 constscope 实体。随后用 `BuildRef!` 取得它生成的 space。生成过程使用定义处的 `Seed` 。
- [recursive_fn.is](recursive_fn.is) 输出 `42` 。同一个 fn 通过 space 中的别名递归，在编译期和 VM 中分别计算一次，每次得到 `21` 。

## 查看实体绑定

[type_entities.is](type_entities.is) 用默认模式检查。关注编号之间的关系，编号的具体数值会随着代码变化。

- `Original` 和 `Same` 共享编号。`Renamed` 具有相同的分量类型与顺序，但成员绑定因改名而不同，因此获得自己的编号。
- `Nominal` 和 `AnotherNominal` 分别构造名义类型。`Alias` 复用 `Nominal` 的编号。
- `Grid` 是二维数组类型，`Nested` 是嵌套数组类型。枚举变体 `Number` 和联合体 `Bits` 也能在编译期取得。

## 观察当前诊断

在这些文件上运行 `isc --run` 会看到当前实现的诊断。

- [nested_const_equality.is](probes/nested_const_equality.is) 报 `expected a compile-time constant` 。把末尾改成文件注释里的直接比较会得到 `true` 。当前实现只在显式 `const` 直接包住比较时选择位置身份比较，条件表达式内的比较仍会试图读字段值。
- [inline_struct_name.is](probes/inline_struct_name.is) 报 `expected '{'` 。当前支持先用独立声明 `struct S { … }` 绑定名称，也支持在类型位置写匿名结构体并用 `_{…}` 推导构造目标。这个例子的内联具名写法还未实现。
- [immutable_field_write.is](probes/immutable_field_write.is) 报 `cannot modify immutable region` 。当前实现要求已初始化字段的再次写入同时满足字段和实例的可写性。把实例声明改为 `let mut x` 后输出 `42` 。
- [tuple_instance.is](probes/tuple_instance.is) 报 `expected type` 。当前括号分量列表可以构造元组类型，这里的元组值写法尚未实现。
