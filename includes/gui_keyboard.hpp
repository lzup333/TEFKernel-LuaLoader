#pragma once
#include <string>

namespace lualoader::gui::kbd {

    /// 一帧内解析出的编辑动作
    struct Event {
        std::string append;      // 物理键盘本帧新输入的字符（UTF-8，通常为 ASCII）
        std::string ime;         // 输入法(IME)本帧提交的字符（含中文）
        bool backspace = false;
        bool enter = false;
        bool escape = false;
        bool toggle_ime = false; // 单独按一下 Shift（未配合其它键）→ 切换中/英
    };

    /// 能否读取物理键盘（Terraria 的 PlayerInput.GetPressedKeys 可用时为真）
    bool supported();

    /// PC 优先使用原版文本编辑；不可用时返回 false，交给物理键盘后备路径。
    bool poll_native(std::string &text, bool &finished);

    /// 在原版采样后恢复编辑标记，避免绘制聊天时关闭正在使用的输入法。
    void keep_native_focus();

    /// 清空按键边沿状态（开始/结束编辑时调用）
    void reset();

    /// 每帧轮询物理键盘，输出本帧新按下的字符 / 退格 / 回车 / ESC。
    void poll(Event &out);

    /// 释放解析过程中缓存的反射句柄（GUI 卸载时调用）。
    void shutdown();

} // namespace lualoader::gui::kbd
