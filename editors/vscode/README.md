# islang for VS Code

扩展识别 `.is` 模块、`.iss` 脚本和原语输出 `.isp`，支持行注释、块注释、字符串、字面量和 islang 运算符的语法高亮。编译器分析使用当前编辑缓冲区，保存之前就能查看结果。

## 在编辑器中使用

| 功能 | 入口 |
| --- | --- |
| 语法与语义高亮 | 打开 `.is`、`.iss` 或 `.isp` 文件。提供语义颜色的主题可进一步区分函数、泛式、类型、字段和参数 |
| 语法、语义与初始化诊断 | 在编辑器和「问题」面板查看 `isc` 的错误 |
| 实体悬停 | 名称显示实体编号、绑定定义和值类型，字段还显示所属类型。运算符显示自身含义和所在表达式的结果 |
| 代码补全 | 使用 Ctrl+Space 补全作用域中的名称，输入 `::` 或 `.` 查询成员 |
| 参数提示 | 输入 `(`、`<`、`,` 或 `;` 时，在函数和泛式调用中查看当前调用层的签名及实参位置 |
| 定义跳转 | 使用 F12 或 Ctrl+单击跳到声明，支持别名、泛式形参、模块和库成员 |
| 刷新分析 | 在命令面板运行 `Refresh islang Analysis`，或点资源管理器中 `islang Analysis` 视图的刷新按钮 |
| 文档大纲 | 使用资源管理器的「大纲」查看声明、参数和成员 |
| 语法树与实体 | 命令面板运行 `islang: Show Analysis`。展开 `Syntax tree` 或 `Entities`，单击语法节点或顶层绑定定位源码 |

语法树展示编译器解析所得的形态，所以包装符和倒置符会显示为调用或泛式应用。实体视图可沿成员、类型、初值和签名展开。单击 `Definition` 可以打开完整定义，包括库里的定义。实体编号只在本次分析中有意义。

名称按绑定的实体类别着色。对于尚未应用的泛式，参数和引用按已声明的 kind 着色。字段等可从声明判定的名称也会着色。惰化符 `@`、`@:` 和紧接操作数的解语义符 `!` 有独立的语法标记。

内置运算符沿用主题的控制关键字颜色。`=>`、`:` 等固定分隔符使用普通文字颜色。绑定到编译期值的名称沿用主题的常量颜色，包括声明、引用和别名。One Dark Pro Darker 中这两种颜色分别为紫色与橙色。

泛式参数和实参的尖括号使用普通文字颜色，包括 `F<G<T>>` 的两个闭括号。表达式中的比较和移位由编译器分析识别后着色。仅有 TextMate 语法高亮时，尖括号、比较和移位使用普通文字颜色。

能确定产物类别的泛式沿用最终产物的颜色。例如，构造结构体的泛式与结构体同色，交付这种泛式的二阶泛式也采用同一颜色。悬停显示泛式签名及其阶数。能够从定义确定的结果类别会补入签名，依赖实参的结果可以在应用处查看。

悬停分别识别名称和运算符。例如 `x == y` 中两个名称各自显示绑定，`==` 显示等值比较及整个表达式的 `bool` 类型。详细模式会显示分析时已取得的编译期值及其类型。包装调用、倒置和字段简写等位置还可看到 isprim 原语形态。在泛式定义中查看形参和局部绑定时看到的是其声明。具体构造结果可在应用位置查看。

复合类型的成员绑定模式中，`use name: C = P;` 的名称按实际成员类别着色。悬停显示这条匹配及成员类型，定义跳转定位到原成员或别名声明。分析确认成员缺失时，悬停显示检查结果。

`expr` 模式标记和无序余项标记有独立着色。元组的具名选择器可跳到声明，悬停区分索引捕获与分量捕获。

详细悬停会显示名称所绑定的表达式。表达式执行时自行建立的 region 可以用 `let ... in` 展示。引用外层 region 时保留原来的名称，并附上定义链接。

打开或恢复可见编辑器时，扩展立即请求分析。输入短暂停顿后，诊断与语义着色使用最新的编辑缓冲区。语法尚不完整时，扩展保留未受影响行的语义着色，发生编辑的行先用词法着色。新增块注释也会清除受影响的后续语义颜色。短暂的分析失败会自动重试一次。

扩展以当前文件的路径解析 `mod`。当前文件使用编辑缓冲区，依赖模块读取磁盘内容。保存依赖文件后，打开的 islang 文件会重新分析。库中的错误出现在「问题」面板对应的文件下，也可以从入口的 `islang Analysis` 诊断节点跳转过去。

如果 `files.associations` 已把 `*.is` 指派到普通文本、C 或其他语言，请移除该关联或改成 `islang`。也可以点击状态栏右下角的语言模式，选择 `islang`。

### 补全

补全使用当前作用域的名称和成员类型。未写完的成员访问也可显示候选，例如 `make().` 和 `items[i].`。选中外部模块的导出候选时可生成模块引用。

### 悬停设置

`islang.hover.detail` 默认是 `detailed`，可以改为只显示实体和签名的 `summary`。详细模式可以通过以下开关调整，各项默认启用。

| 设置 | 内容 |
| --- | --- |
| `islang.hover.showDefinition` | 带着色的声明摘要，函数与泛式显示签名 |
| `islang.hover.showEnclosingExpression` | 名称所在表达式的类型 |
| `islang.hover.showOwnerType` | 字段的所属复合类型 |

## 编译器选择

语法高亮随扩展提供。受信任的工作区可通过 `isc --analyze --source-path file.is -` 解析、检查源码及依赖，并验证入口的运行时投影。分析过程中入口程序不执行。

打开窗口时优先分析可见的 islang 文件。其余标签页在显示、编辑器主动请求时再分析。每个扩展宿主一次运行一个分析进程，当前编辑器和交互请求优先。扩展保留可见文件和最近三个后台文件的完整分析。模块改动只刷新依赖该模块的已分析文件。

- 可用设置 `islang.compilerPath` 指向支持 `--analyze --source-path` 的 isc。使用相对路径时，以当前文件所在的工作区文件夹为基准。
- 留空时，扩展优先使用自带的 isc。没有自带编译器时，从当前文件向工作区根目录寻找 `build/gcc` 和 `build/gcc-release`，最后使用 `PATH`。
- 如果编译器找不到或版本过旧，`islang Analysis` 面板会显示具体问题，语法高亮仍可用。

## 从源码运行

从仓库根目录构建编译器，再用新窗口加载扩展。

~~~powershell
cmake --preset gcc
cmake --build --preset gcc
code --extensionDevelopmentPath="$PWD/editors/vscode" .
~~~

在扩展目录运行 `npm test` 可验证分析协议、错误阶段和 UTF-8 源码位置。测试默认使用仓库 Debug 构建，可以用 `ISLANG_TEST_ISC` 指定别的 isc。

## 打包

Windows x64 可以把 Release 编译器放入扩展的 `bin` 目录后打包。安装这个 VSIX 即可在受信任的工作区分析源码。

~~~powershell
# Run in the repository root.
cmake --preset gcc -B build/gcc-release -D CMAKE_BUILD_TYPE=Release
cmake --build build/gcc-release

New-Item -Path editors/vscode/bin -ItemType Directory -Force | Out-Null
Copy-Item build/gcc-release/isc.exe editors/vscode/bin/isc.exe
Push-Location editors/vscode
npm exec --yes --package @vscode/vsce@4.1.1 -- vsce package --no-dependencies --skip-license --target win32-x64 -o ../../build/islang-win32-x64.vsix
Pop-Location

code --install-extension build/islang-win32-x64.vsix
~~~

悬停先给出实体类别和带类型的 islang 写法。详细模式按需要显示求值结果、所属类型、定义和 isprim。类型沿用主题的类型色，模式名称使用枚举成员色，保留的 constscope 使用编译期修饰色。路径和成员分隔符维持标点色，实体名称由语义分析分别着色。
