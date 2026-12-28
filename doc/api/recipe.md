# 配方

在 `load()` 中添加配方。原版内容用数字 ID，自定义内容用名称：

```lua
function load()
    mod.recipe.add {
        result = "lzup333.lualoader:example.charms:copper_charm",
        materials = {
            { id = 20, count = 5 },
            { id = "lzup333.lualoader:example.gems:green_gem", count = 2 },
        },
        station = "lzup333.lualoader:example.workshops:gem_workbench",
    }
end
```

`result` 是物品名或 ID；也可写 `{ id = ..., count = ... }` 设置产出数量。
`materials` 是材料列表。`station` 是图格名或 ID，省略表示徒手制作。

## 材料组

`materials` 中可以用 `{ group = "Wood", count = 5 }` 表示任意木材，也可以用
`{ group = "IronBar", count = 2 }` 表示铁锭或铅锭。组名使用原版的名称并区分大小写。
同一个材料槽填写 `group` 或 `id`。同一组需要多份材料时，把数量合写到一个槽。

组匹配沿用游戏原版规则。同一配方中，若普通材料也属于该组，游戏可能一并将它视为组材料。

自定义组也在 `load()` 中注册。下面的组允许铜锭和锡锭互换：

```lua
function load()
    mod.recipe.register_group {
        name = "copper_or_tin",
        label_key = "ItemName.CopperBar",
        items = { 20, 703 },
    }
end
```

`label_key` 是组名称使用的游戏本地化键。成员可以填原版物品 ID 或自定义物品的完整名称。
配方材料通过 `{ group = "lzup333.lualoader:example.mod:copper_or_tin", count = 2 }` 引用该组。

## 环境条件

在配方表中填写 `conditions = { "water", "snow" }`，表示同时需要水源和雪地。可选值为
`water`（水源）、`honey`（蜂蜜）、`lava`（熔岩）、`snow`（雪地）和 `graveyard`（墓地）。
条件和合成站都须满足，由原版合成逻辑检查。

需要检查其他游戏状态时，可以填写 `condition`。它接收当前玩家句柄，返回 `true` 才允许合成。
这个函数会在刷新合成列表和开始合成时运行。只读取状态，不在这里发放物品或修改世界。
联机时由执行合成的客户端检查。向导仍可查询配方。

## 内容引用

- 原版内容用数字 ID，例如 `20`。
- 自定义内容用 `loader_id:mod_id:name`，依次填写加载器包名、Mod 包名和注册时的 `name`。引用自己的内容也要写全。

LuaLoader 在内核分配 ID 后解析名称。不同加载器或 Mod 可以注册同名内容，完整名称会明确指向其中一个。同一加载器下，同一个 Mod 的同类内容不能重名。请在 Mod 清单中声明所需依赖。
