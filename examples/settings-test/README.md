# Lua 设置联测

使用支持多页面的 TEFKernel 和 LuaLoader 4.0.1.0。PC 如还没更新通用 transpiler API，需要同时换对应 TEFLoader。

1. 打开「模组设置 → Lua 设置联测」。PE 可同时启用光影，两个页面应同时出现；来回切换检查没有串值。
2. 进世界查看 Lua 预览窗口：默认显示「冷色」和 5 颗星。切换开关、配色和星数后，窗口应立即变化，不重载 Mod；每次有效改动应有一条 `[SettingsTest] applied` 日志。
3. 星数只能输入 1–20。确认 1、20 可提交；0、21、小数或字母不能提交；取消不应改变预览或计数。
4. 重启后检查读回；日志 `[SettingsTest] startup` 应打印保存值，本次修改次数重新从零开始。

测试只读写此 Mod 私有目录的 `settings-test.txt`。
