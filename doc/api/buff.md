# Buff

在 `load()` 中注册，再用名称施加：

```lua
local function on_apply(player, time, source)
    mod.info("沉稳效果已生效")
end

function load()
    mod.buff.register {
        name = "steady",
        texture = "steady.png",
        language = {
            en = { name = "Steady", description = "A little more mana." },
            zh = { name = "沉稳", description = "增加少量魔力。" },
        },
        apply = on_apply,
    }
end
```

常用选项：

| 字段 | 作用 |
|---|---|
| `name` | Mod 内唯一名称，必填 |
| `texture` | Buff 图标；不提供时使用占位图 |
| `debuff` | 标记为减益 |
| `no_time` | 隐藏剩余时间 |
| `persist_on_death` | 死亡后保留 |
| `group`、`priority` | 让同组 Buff 互斥；优先级高者留下 |
| `language` | 名称和说明 |
| `apply(player, time, source)` | Buff 成功施加时调用 |
| `update(player, buff_index)` | Buff 激活期间每帧调用 |

回调收到原版玩家对象句柄。读取或修改玩家字段时使用 [PatchLib](patch.md)。
Buff 计时、图标显示和联机同步沿用原版流程；Buff 的效果由 Mod 回调实现。

```lua
mod.buff.add("lzup333.lualoader:example.mod:steady", player, 300)
mod.buff.time("lzup333.lualoader:example.mod:steady", player)
mod.buff.remove("lzup333.lualoader:example.mod:steady", player)
```

时间单位是游戏帧。`add` 返回实际剩余帧数；失败时返回 `-1`。自定义 Buff 使用 `loader_id:mod_id:name`。
