# islang 快速导览

阅读或生成 islang 代码时，先判断每段源码所在的解释位置。先查手册和可执行示例，再根据源码确认行为。

- **实体与值**。编译期实体可以是类型、名称、存储描述、泛式、模式或表达式描述。一个表达式进入值位才按该处要求求值。`use` 建立名称绑定，保留目标的实体身份。用 `type expression` 取得表达式的类型。
- **存储与位置**。`region` 描述带归属、类型和可变性的存储。字段选择、下标与解引用也可以提供 `place`。`&` 取得只读指针，`&mut` 要求目标可写。只能对已初始化的位置取址，不能让普通指针越过目标 region 的生存期。联合体可以整体取址，不能直接取得其成员的普通指针。
- **阶段与作用域**。`{ ... }` 是运行时 scope，`const { ... }` 可以交付编译期实体，`space { ... }` 组织名称与导出。constscope 产生的 region 描述在外部接纳后才建立运行时存储。`form` 在编译期接受并交付实体，`fn` 描述运行时函数。
- **构造与解构**。`patt P` 检查实体，`patt: (P)` 解构表达式，`patt$` 匹配词法序列。捕获写 `P as name: C`，可省略其中的通配槽。描述位的子模式交付捕获，指称位的子模式提供判定。
- **捕获与导出**。`patt P = subject` 交付一个 space。用 `use patt P = subject;` 导入其成员，或通过 `(patt P = subject)::member` 选取单个捕获。运行时 `let patt` 读取前件，并为捕获值创建 region。
- **原语与语法糖**。先比较原语的语义。构造体位置和具名初值会降解到相应字段的写入。新增语法时，检查构造和解构是否观察到同一语义形态。

```islang
use Pick = patt (i32 as IntType | bool as BoolType);
use Result = patt Pick = bool;
assert_const<concept { Result::BoolType <=> bool }!>;
```

[手册](manual.md)给出现行规则，[示例索引](../examples/README.md)提供可运行源码。`isc --run file.iss` 验证行为，`isc --emit-prim file.iss` 检查降解形态，`isc --analyze file.iss` 查看源码诊断。代码改动应从正常的源码入口验证。
