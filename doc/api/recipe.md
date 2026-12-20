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

## 内容引用

- 原版内容用数字 ID，例如 `20`。
- 自定义内容用 `loader_id:mod_id:name`，依次填写加载器包名、Mod 包名和注册时的 `name`。引用自己的内容也要写全。

LuaLoader 在内核分配 ID 后解析名称。不同加载器或 Mod 可以注册同名内容，完整名称会明确指向其中一个。同一加载器下，同一个 Mod 的同类内容不能重名。请在 Mod 清单中声明所需依赖。
