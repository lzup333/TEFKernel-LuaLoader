# `mod.npc`：自定义 NPC

> [← API 索引](README.md)

```lua
mod.npc.register{
    name    = "lua_slime",
    texture = "slime.png",
    frames  = 1,                     -- 竖向帧数，写入 Main.npcFrameCount
    width = 32, height = 32,
    lifeMax = 200, life = 200,
    damage = 10, defense = 0,
    friendly = true,
    aiStyle = 0,
    noTileCollide = true,
    knockBackResist = 0.5,
    boss = false,                    -- true：Boss 血条 + 小地图图标
    vanilla_ai = false,              -- true：原版 AI 先跑，再调 ai
    auto_facing = false,             -- true：内核自动把 spriteDirection 同步为 direction
    ai = function(npc) end,          -- 定义后跳过原版 NPC.AI()，位移/重力自己做
    loot = {                         -- 死亡时自动掉落（支持原版 id / 本 Mod 自定义物品名）
        { id = 23, count = 3 },
        { item = "my_slime_gel", min = 1, max = 3, chance = 0.5 },
    },
    language = {                     -- 名称与图鉴简介（也支持 zh = "我的史莱姆" 简写）
        en = { name = "Lua Slime", bestiary = "A gel cube from Lua." },
        zh = { name = "Lua 史莱姆", bestiary = "一只来自 Lua 的凝胶方块。" },
    },
    on_death = function(npc) end,    -- 死亡回调（别名 on_kill），先于 loot 执行
    spawn = {                        -- 省略则不参与自然生成
        weight = 1,                  -- 相对权重；0 禁止自然生成
        time = "day",               -- "day" / "night"，或两者的数组；省略不限
        depth = "surface",          -- surface / underground / cavern / underworld
        biomes = { "forest" },      -- 群系列表，满足任意一项；省略不限
        can_spawn = function(player) return true end, -- 可选附加条件
    },
}

-- 取运行时 ID（已分配时返回 >= 697）
local rid = mod.npc.runtime_id("lua_slime")

-- 生成（世界坐标），返回 Main.npc 下标
local index = mod.npc.spawn("lua_slime", x, y)

-- 手动掉落（世界坐标），返回 Main.item 下标；失败返回 nil
local drop = mod.npc.drop_item(23, x, y, 3)
```

- 自定义 ID 从 `NPCID.Count`（697）之后分配，不占用原版 ID；
- 内核会扩容 `TextureAssets.Npc`、`Main.npcFrameCount`、`NPCID.Sets.*`、`Player.npcTypeNoAggro`、`Lang._npcNameCache` 等按 type 索引的表；
- `language` 会同时注入 `Lang.GetNPCName` 与怪物图鉴简介（`bestiary` / `flavor` / `description` 字段）；
- `loot` 在 NPC 死亡时按尸体中心掉落，支持 `id`/`item`/`name`、`count`/`stack`/`min`/`max`、`chance`（`0..1`）或 `chance_numerator`/`chance_denominator`；`on_death`（`on_kill`）先执行；
- `boss = true` 时内核会自动补 `NPCID.Sets.BossHeadTextures`，Boss 血条与小地图图标随即可用。
- 朝向：原版 `NPC.FindFrame()` 里所有帧动画/翻转分支都是按原版 type 硬编码的 `switch`，自定义 type 匹配不到任何 case。
  - `aiStyle = 7` 的城镇 NPC：内核自动补齐通用分支（落地翻转 `spriteDirection`、待机 0 号帧、走路 2 号帧起循环），无需声明；近战挥击（`ai[0]=15`）按 `NPCID.Sets.AttackTime`/`AttackFrameCount` 进度播攻击帧，与玩家聊天（`ai[0]=3/4`）按原版时间轴播手势帧；坐姿原版对通用类型本就不改帧，表现一致。聊天时的表情气泡暂不生成。
  - 其他自定义 NPC：原版 AI（如史莱姆）自带翻转的仍由原版处理；使用自定义 `ai` 时可声明 `auto_facing = true`，内核会在每帧 `FindFrame` 后自动把 `spriteDirection` 同步为 `direction`，帧动画仍需自行处理。
- `Terraria.NPC` 的实例字段直接写在注册表顶层；未知字段或值类型不符会让注册立即失败。
- 自然生成只在单人或服务端执行；`spawn.weight` 是进入自定义生成池的相对权重，不是每次刷怪检查的概率。原版全局刷怪速度、数量上限、环境快照和生成位置检查仍由 Terraria 管理。
- `spawn.biomes` 支持 `forest`、`desert`、`snow`、`jungle`、`ocean`、`mushroom`、`hallow`、`corruption`、`crimson`、`meteor`、`dungeon`；多个深度或时间可用数组。`can_spawn` 返回 `false` 可临时排除该 NPC。

## 城镇 NPC

在 `mod.npc.register` 的注册表里提供 `town`，内核会设置居民、友好和初始无家状态。城镇 NPC 走原版到访和入住流程，`spawn` 的刷怪配置不会用于这些 NPC。手动生成仍可调用 `mod.npc.spawn`。

```lua
mod.npc.register{
    name = "village_trader",
    texture = "village_trader.png",
    frames = 25, -- 按贴图实际帧数设置
    width = 18, height = 40, lifeMax = 250, damage = 10, defense = 15,
    aiStyle = 7,
    language = { zh = { name = "村庄商人" }, en = { name = "Village Trader" } },
    town = {
        head = "village_trader_head.png",
        dialogue = { "看看今天的新货。", "附近有空房吗？" },
        shop = {
            { item = 8, copper = 50 }, -- 火把
            { item = 28, copper = 300 }, -- 弱效治疗药水
        },
        -- 可选：敌怪靠近时主动近战（省略则不攻击）
        attack = {
            damage = 15,      -- 挥击基础伤害
            knockback = 4,    -- 击退
            chance = 300,     -- 触发密度：越大越懒（原版商人 300）
            time = 30,        -- 单次挥击帧数
            frames = 4,       -- 贴图攻击帧数（帧表尾部，>=4 才播攻击帧）
        },
        can_move_in = function()
            local npc = mod.patch.get_type("Terraria", "NPC")
            local defeated_eye = mod.patch.get_field(npc, "downedBoss1")
            return mod.patch.get_field_value(defeated_eye, nil, "bool") == true
        end,
    },
}
```

- `head` 是城镇 NPC 头像的 PNG 路径，查找规则与 `texture` 相同。房屋旗帜会使用该头像，省略或加载失败时显示向导占位头像。
- `dialogue` 是按顺序循环显示的非空字符串列表。省略时显示 `...`。
- `shop` 最多 40 项。每项使用原版物品 ID 和 1 到 100,000,000 铜币的基础价格。最终价格由游戏计算。移动端在该居民的对话框内显示「商店」，点击进入原生购买界面。空表或省略时不显示商店入口。
- `can_move_in()` 在单人世界定期重算城镇 NPC 到访资格时调用。只有返回 `true`、且该类型的居民尚未出现，才会加入原版候选表。原版决定何时生成、住房是否合格，以及没有空房时是否先以无家状态到访。省略回调时，仍可手动生成该居民。
