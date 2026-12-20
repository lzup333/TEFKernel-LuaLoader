# NPC

```lua
function load()
    mod.npc.register {
        name = "green_slime",
        texture = "green_slime.png",
        frames = 2,
        width = 32,
        height = 24,
        lifeMax = 40,
        damage = 8,
        defense = 2,
        aiStyle = 1,
        friendly = false,
        language = {
            en = { name = "Green Slime", bestiary = "A small slime." },
            zh = { name = "绿史莱姆", bestiary = "一只小史莱姆。" },
        },
        loot = {
            { id = 23, count = 1 },
        },
    }
end
```

属性直接写入原版 `Terraria.NPC` 字段。`texture`、`boss_head` 和城镇头像都使用 PNG。
自定义 AI 写在 `ai(npc)`；默认会跳过原版 AI，`vanilla_ai = true` 可在自定义 AI 前运行原版 AI。

常用选项：

- `language`：NPC 名称和图鉴简介。
- `loot`：死亡掉落，可用原版物品 ID 或物品名。
- `on_death(npc)`：死亡时调用。
- `spawn`：自然生成规则。不写时不会自然生成；可设置 `weight`、`time`、`depth`、`biomes` 和 `can_spawn(player)`。
- `town`：城镇 NPC 的对话、商店和入住条件。

主动生成 NPC：

```lua
mod.npc.spawn("lzup333.lualoader:example.mod:green_slime", x, y)
```

坐标是世界坐标。自定义 NPC 使用 `loader_id:mod_id:name`。

`hit_sound` 和 `death_sound` 可填原版音效名或 [音频文件名](audio.md#自动播放)。
