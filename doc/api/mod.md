# Mod 基础功能

## Mod 信息

| 字段 | 含义 |
|---|---|
| `mod.id` | `Info.json` 中的包名 |
| `mod.version` | Mod 版本 |
| `mod.platform`、`mod.arch` | 当前平台与架构 |
| `mod.mod_dir` | Mod 文件目录，也是 `require()` 的搜索目录 |
| `mod.private_dir` | Mod 私有数据目录 |

## 查询当前语言

LuaLoader 4.0.7.0配合TEFKernel 1.5.2及以上版本提供`mod.language.current()`，依次返回语言键和游戏语言编号。
语言键与物品、设置和按键的本地化表一致。首次加载前、无法识别编号或缺少内核查询接口时返回`nil, 0`。

| 编号 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | 10 | 11 | 12 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 语言键 | en | de | it | fr | es | ru | zh | pt | pl | ja | ko | zh-hant |

每次绘制时查询即可跟随语言切换。以PE语言包为例，加载`zh-Hans`后，即使菜单占用英语槽位，仍返回`"zh", 7`。
接口使用最近一次`LoadLanguage`的参数。只替换部分译文的补丁不会改变语言编号。

```lua
local names = { en = "Refresh", zh = "刷新", ["zh-hant"] = "重新整理", ru = "Обновить" }

function on_gui()
    local code, id = mod.language.current()
    mod.gui.text(names[code] or names.en)
end
```

## 日志

`mod.content.id(kind, full_name)` 在游戏运行期间查询内容的分配 ID。支持 `item`、`projectile`、`tile`、`buff`、`npc` 和 `prefix`，未分配时返回 `nil`。自定义名称使用 `loader_id:mod_id:name`，存档和配方中仍应使用完整名称。

```lua
mod.info("开始运行")
mod.warn("找不到目标")
mod.error("加载失败")

mod.log("debug", "当前值：", 42)
```

日志函数会把参数用空格连接。可用级别为 `trace`、`debug`、`info`、`warn`、`error` 和 `fatal`。

## 私有文件

文件 API 只能访问 `mod.private_dir` 内的相对路径：

```lua
local text, err = mod.read_file("settings.txt")
mod.write_file("settings.txt", "enabled=true")
local exists = mod.file_exists("settings.txt")
```

## PNG像素读取

从4.0.13.0起，`mod.decode_png(bytes[, max_pixels])`接收PNG文件的二进制内容，返回RGBA8字符串、宽、高。像素从左上角逐行排列，不预乘透明度。失败返回`nil, err`。输入最大16MiB，像素上限默认且最多4194304，可传更小的正整数。此接口不创建GPU纹理，建议在加载时调用。

```lua
local bytes = mod.read_file("map.png")
if bytes then
    local rgba, width, height = mod.decode_png(bytes, 40000)
    if rgba then local r, g, b, a = rgba:byte(1, 4) end
end
```

## 角色和世界存档

存档回调收到全局 `mod` 表。通过 `mod.save` 读写当前 Mod 的数据：

```lua
local visits = 0

function on_world_load()
    local data, version = mod.save.read()
    if version == 1 then
        visits = data.visits or 0
    end
    visits = visits + 1
end

function on_world_save()
    local ok, err = mod.save.write({ visits = visits }, 1)
    if not ok then
        mod.error(err)
    end
end
```

`read()` 返回数据和版本；没有存档时返回 `nil, nil`。`write(data, version)` 只能在保存回调里调用。
数据支持布尔值、数字、字符串、数组和字符串键表。每个Mod的伴生存档编码预算为4 MiB（含表结构），单文件总上限8 MiB。

角色数据用 `on_load`/`on_save`，世界数据用 `on_world_load`/`on_world_save`。
这些是本地伴生存档，不会写入云存档；备份或移动本地角色、世界时，也要带上相应的 `.tef.ll` 文件。
