# 入口和生命周期

`luamod.json` 的 `schema_version` 与 `api_version` 都必须是 3。入口脚本执行后，
LuaLoader 查找下面这些全局函数；不用的回调可以省略。

```lua
function load()
    -- Mod 启动时调用一次；在这里注册内容、按键和网络回调。
end

function on_ResetEffects(player)
    player.mana = 200
end

function on_gui()
    mod.gui.text("我的 Mod")
end
```

`on_ResetEffects(player)` 在每次玩家重置效果后调用。当前可读写的玩家属性只有
`player.mana`，对象只在这次回调中有效。

存档与联机生命周期：

| 函数 | 调用时机 |
|---|---|
| `on_load(mod)` | 角色读档后 |
| `on_save(mod)` | 角色保存时 |
| `on_world_load(mod)` | 本地世界读档后 |
| `on_world_save(mod)` | 本地世界保存时 |
| `on_world_exit(mod)` | 退出世界或离开服务器 |
| `on_server_join(mod, server_character)` | 作为客机进入服务器世界 |
| `on_server_leave(mod)` | 离开服务器 |

内容注册和配方只能在 `load()` 中执行。顶层可以声明函数和加载 Lua 模块，但不能直接注册内容。
通过 `require()` 加载的文件也遵守同一规则：从 `load()` 调用注册函数。

```lua
local content = require("content")

function load()
    content.register()
end
```
