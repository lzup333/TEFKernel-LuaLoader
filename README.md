# LuaLoader

LuaLoader 是 TEFKernel 的 ModLoader。Mod 用 Lua 编写，可在 Android 和桌面端运行。

- [从零开始写 Mod](doc/api/getting-started.md)
- [API 索引](doc/api/README.md)
- [图形界面](doc/gui.md)
- [许可证与第三方组件](THIRD_PARTY_NOTICES.md)

## 最小示例

入口文件放在 `Resources/lib/main.lua`：

```lua
function load()
    mod.info("你好，" .. mod.id)
end
```

内容、按键和网络回调都在 `load()` 中注册。目录和清单格式见[入门指南](doc/api/getting-started.md)。

## 构建

优先使用项目构建脚本：

```sh
./build.sh -r
```

支持平台和打包参数以 `./build.sh --help` 与 CMake presets 为准。

## 安全

LuaLoader 提供 Lua 标准库。Mod 可以访问文件、进程等系统能力。只安装可信来源的 Mod。

## 许可证

LuaLoader 本体使用 AGPL-3.0-or-later。第三方组件及许可证见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。
