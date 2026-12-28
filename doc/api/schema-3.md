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

## 玩家事件

在入口脚本中声明需要的函数。

| 函数 | 调用时机 |
|---|---|
| `on_ResetEffects(player)` | 玩家重置状态后 |
| `on_UpdateBuffs(player)` | 游戏更新玩家 Buff 后 |
| `on_UpdateEquips(player)` | 游戏更新装备效果后 |
| `on_ItemCheck(player)` | 游戏处理本次物品检查后，每次检查都可能调用 |
| `on_Hurt(player, damage)` | 实际受到伤害后；`damage` 是实际伤害 |
| `on_Death(player, damage)` | 开始处理死亡前；`damage` 是传入死亡处理的伤害 |
| `on_Respawn(player)` | 死亡复活完成后；进入世界和传送不会触发 |

可以直接读写生命、魔力和移动属性。例如在装备效果更新后增加移动速度：

```lua
function on_UpdateEquips(player)
    player.move_speed = player.move_speed + 0.10
end
```

- 整数属性：`life`、`max_life`、`mana`、`max_mana`、`defense`、`immune_time`。上限是当前生效的上限，无敌时间以游戏帧计。
- 小数属性：`move_speed`、`max_run_speed`、`run_acceleration`、`gravity`。

`player` 只在当前回调内可用。这些回调跟随当前设备上的游戏逻辑，可能收到其他玩家；不会自动发送自定义网络消息。每帧由游戏重新计算的属性应在对应的事件里修改。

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
