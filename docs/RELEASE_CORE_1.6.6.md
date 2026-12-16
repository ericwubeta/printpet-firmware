# PrintPet Core 1.6.6

- **修复按键音。** 短音播完后再关闭音频芯片，避免按下后听不到声音。新增独立的「按键音量」，范围 0%–100%，默认 60%，按键音默认关闭。
- **亮屏时间可调。** 长按 OK 回主菜单，进入「基础设置」。上下键选择，短按 OK 调整。亮屏时间默认 30 秒，可设为 15 秒、30 秒、1 分钟、2 分钟、5 分钟或常亮。
- **修复多台 AMS HT 漏显示。** 每台 HT 独立分页，空仓也显示。单台 AMS 更新时，其余已连接的料仓继续保留。
- **中文显示。** 扩充简繁体字库，修复中文任务名以 JSON `\uXXXX` 转义传入时的丢字。

已在一台 AI Passport 上刷入本版应用，保留原配置并重新连回打印机。用户确认按键音测试通过。 双 HT 及 4 台普通 AMS 加 8 台 HT 的显示通过主机测试，满配联机仍待实机验证。完整安装与应用升级见[安装说明](INSTALL.md)。

## English

- Fixed key sounds that could be cut off before playback. Key volume has its own 0–100% control, with a default of 60%. Key sounds are off by default.
- Added an adjustable screen timeout under Basic Settings, from 15 seconds to five minutes, plus an always-on option. The default is 30 seconds.
- Fixed missing AMS HT units in multi-AMS setups. Each connected HT gets a page, including empty units, and partial reports retain the other units.
- Expanded Simplified and Traditional Chinese glyph coverage and fixed missing characters in escaped job names.

The exact application build was installed on one AI Passport. It retained its settings and reconnected to the configured printer. The owner confirmed the key sound test passed. Host tests covered two HTs and a 12-unit layout. The full topology awaits hardware verification. See the [installation guide](INSTALL.md).
