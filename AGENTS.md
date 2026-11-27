# islang 项目约定

使用 GCC 编译标准 C++20。构建与测试从仓库根目录运行：

```sh
cmake --preset gcc
cmake --build --preset gcc
ctest --preset gcc
```

先实现语言原语，再将语法糖降解到同一条语义路径。`use` 只建立绑定；新增一个名字应保留原实体的身份。修改构造、名称解析或类型判等时，通过源码入口验证相关行为。

若存在，请读取[工作区约定](.work/AGENTS.md)。
