# islang LSP

使用 Node.js 18 或更新版本运行。命令和参数可以填入任何支持 stdio LSP 的编辑器。

```sh
node editors/lsp/server.js --compiler /path/to/isc
```

省略 `--compiler` 时，依次查找仓库的 GCC Release 构建、GCC Debug 构建和 PATH 中的 `isc`。
将 `.is`、`.iss`、`.isp` 文件关联到这个服务器。服务器提供 UTF-16 增量同步、诊断、悬停、
跳转定义、文档符号、补全和语义标记。修改已打开的模块后，依赖它的文档会用未保存的内容重算。
外部文件变更可由客户端发送 `workspace/didChangeWatchedFiles`，监听 `**/*.is`。

服务器按需启动一个低优先级 `isc --analysis-server` 进程，共享解析缓存。
连续编辑在 120 毫秒内合并，交互请求优先，并复用当前版本的报告。
打开文档后才分析，文档报告缓存最多四份。单份输入最多 1 MiB，未保存模块的覆盖内容合计最多 24 MiB。

```sh
node --test editors/lsp/server.test.js
```

测试默认使用 `build/gcc` 里的 `isc`。可通过 `ISLANG_COMPILER` 指定另一份编译器。

协议参考 [Language Server Protocol 3.17](https://microsoft.github.io/language-server-protocol/specifications/lsp/3.17/specification/)。
