# Buff

PE的Buff说明可用Lua字符串里的`\n`换行。原版提示会分别测量名称和说明，再由SpriteBatch绘制说明。

`reapply_cap` 和 `npc_reapply_cap` 分别设置玩家和 NPC 重复施加时的累加上限，单位为帧。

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
| `reapply_cap` | 对玩家重复施加时累加持续时间，最多叠到指定帧数。省略或填 0 时沿用取较长时间的规则 |
| `group`、`priority` | 让同组 Buff 互斥；优先级高者留下 |
| `language` | 名称和说明 |
| `apply(player, time, source)` | Buff 成功施加时调用 |
| `update(player, buff_index)` | Buff 激活期间每帧调用 |
| `update_npc(npc, buff_index)` | NPC 身上的 Buff 激活期间每帧调用 |

回调收到原版玩家对象句柄。读取或修改玩家字段时使用 [PatchLib](patch.md)。
Buff 计时、图标显示和联机同步沿用原版流程；Buff 的效果由 Mod 回调实现。

```lua
mod.buff.add("lzup333.lualoader:example.mod:steady", player, 300)
mod.buff.time("lzup333.lualoader:example.mod:steady", player)
mod.buff.remove("lzup333.lualoader:example.mod:steady", player)
```

时间单位是游戏帧。`add` 返回实际剩余帧数；失败时返回 `-1`。自定义 Buff 使用 `loader_id:mod_id:name`。

对 NPC 可使用原版 Buff 数字 ID 或自定义 Buff 完整名称：

```lua
mod.buff.add_npc("lzup333.lualoader:example.mod:steady", npc, 300)
local time = mod.buff.npc_time("lzup333.lualoader:example.mod:steady", npc)
mod.buff.remove_npc("lzup333.lualoader:example.mod:steady", npc)
```

施加沿用原版 NPC Buff 的同步；移除需在单机或服务端执行。联机客机一次施加最多 32767 帧，服务端最多 65535 帧。`add_npc` 失败返回 `-1`，`remove_npc` 返回是否成功。
`update_npc` 在各端的 NPC 更新中调用；生成物品或修改世界等操作应判断网络端。
