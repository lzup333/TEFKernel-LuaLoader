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
- `town`：[城镇 NPC](#城镇-npc) 的头像、对话、商店、入住条件和近战配置。

主动生成 NPC：

```lua
mod.npc.spawn("lzup333.lualoader:example.mod:green_slime", x, y)
```

坐标是世界坐标。自定义 NPC 使用 `loader_id:mod_id:name`。

`hit_sound` 和 `death_sound` 可填原版音效名或 [音频文件名](audio.md#自动播放)。

## 城镇 NPC

在 `load()` 中照常注册 NPC，并添加 `town` 表。内核会把它标记为友好的城镇居民；`aiStyle = 7` 使用原版城镇 AI，负责走动、坐下等行为。不需要为了对话或开店自己写 `ai`。如果确实要叠加自定义 AI，请设置 `vanilla_ai = true` 来保留原版 AI。

```lua
function load()
    mod.npc.register {
        name = "trail_merchant",
        texture = "trail_merchant.png",
        frames = 16,
        width = 18,
        height = 40,
        lifeMax = 250,
        defense = 15,
        aiStyle = 7,
        language = {
            zh = { name = "山径商人" },
            en = { name = "Trail Merchant" },
        },
        town = {
            head = "trail_merchant_head.png",
            dialogue = {
                "走夜路？火把多带两根准没错。",
                "空房找到了，下一步是找个好邻居。",
            },
            shop = {
                { item = 8, copper = 50 }, -- 火把：50 铜币
                { item = 9, copper = 100 }, -- 木材：1 银币
            },
            can_move_in = function()
                return true -- 允许成为入住候选，不代表立刻生成
            end,
        },
    }
end
```

| 字段 | 作用 |
|---|---|
| `town.head` | 城镇小头像 PNG，与 NPC 本体贴图分开。两张图都放在 `Resources/Image/` |
| `town.dialogue` | 非空字符串组成的数组，按顺序轮流显示；不填时显示 `...`。台词按原文显示，不会从 `language` 自动切换 |
| `town.shop` | 商店货架，最多 40 项。每项为 `{ item = 原版物品ID, copper = 铜币价格 }`；不填或留空时没有商店入口 |
| `town.can_move_in()` | 单人世界检查入住候选时调用，无参数。必须返回布尔值 `true` 才允许成为候选；省略时不会通过这条入住流程自行到访 |
| `town.attack` | 可选的城镇近战配置；省略时不启用这套近战挥击 |

`shop` 当前不接受物品名称或自定义物品引用。`item` 和 `copper` 都必须是正整数，价格最大为 `100000000` 铜币。自定义城镇 NPC 不使用原版心情和邻居偏好来调整价格。

### 入住和调试

`town.can_move_in` 只负责资格，不负责找房、分配住房或直接刷出 NPC。游戏按原版周期检查房屋：没有合格空房时不会入住；有空房也可能要等下一次检查或其他优先候选。已有同类型 NPC 时不会再次成为新居民候选。这个回调和普通敌怪的 `spawn.can_spawn(player)` 是两条不同的路径。

调试对话和商店时，可以先用 `mod.npc.spawn` 在世界坐标生成 NPC，不用等入住。要验证自动到访，请用没有这个 NPC 的单人世界，分别试无房和有合格空房两种情况。

### 近战和贴图帧

NPC 本体贴图按等高帧纵向排列，顶层 `frames` 是**整张图的总帧数**；`width` 和 `height` 是 NPC 的碰撞尺寸。若启用近战，把挥击帧接在普通帧之后。例如普通帧有 16 张，再加 4 张挥击帧，顶层 `frames` 改为 `20`，并在 `town` 表里加入：

```lua
attack = {
    damage = 15,
    knockback = 3,
    chance = 300,
    time = 30,
    frames = 4,
},
```

| `attack` 字段 | 作用 | 默认值 |
|---|---|---|
| `damage` | 挥击伤害，正整数 | `15` |
| `knockback` | 击退，不能为负 | `3` |
| `chance` | 原版攻击触发参数，正整数；不是百分比 | `300` |
| `time` | 攻击持续时间，单位为游戏帧 | `30` |
| `frames` | 尾部为攻击保留的帧数；建议有挥击贴图用 `4`，没有则用 `0` | `4` |

这套配置仅提供近战，不用于远程或魔法攻击。

NPC 的 AI 可以使用 [mod.projectile.spawn](projectile.md#生成弹幕) 发射弹幕，传入当前 NPC，省略 owner 即可由服务端生成。
