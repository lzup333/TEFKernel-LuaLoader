# API 文档

从 [API 索引](api/README.md) 开始阅读。

从4.0.22.0起，`luamod.json`可声明一个可选的顶层字符串`display_name`。
`mod.content.mod_display_name(mod_id)`返回已加载Lua模组声明的显示名，未声明或未加载时返回`nil`。使用模组包ID作为参数。需要兼容旧版LuaLoader的模组应省略此字段，并在调用前检查函数是否存在。
