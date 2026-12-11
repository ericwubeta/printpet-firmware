# PrintPet Spirit 2.0.8

- **扩充简繁体字库。** 监控界面的小字库现覆盖 8,836 个汉字，包括 GB2312 两级汉字和 Big5 常用汉字，改善打印机昵称和任务名中的缺字方框。
- **修复中文任务名丢字。** 拓竹状态中的 JSON `\uXXXX` 转义现在会正确解码。普通 UTF-8、全转义和中英混合任务名均可显示，长任务名会在完整字符处截断。

下载 `PrintPet-Spirit-2.0.8-install-recovery.zip`，按[安装和升级说明](https://github.com/ericwubeta/printpet-firmware/blob/v2.0.8/docs/INSTALL.md)核对安装方式。修复候选版已在一台 AI Passport 上保留原配置完成应用升级，并由用户确认真实中文任务名正常显示。简繁体字形和三种任务名输入通过主机测试。

## English

- **Expanded Simplified and Traditional Chinese coverage.** The small UI font now includes 8,836 Han characters, improving coverage for printer nicknames and job names.
- **Fixed missing characters in Chinese job names.** Printer status strings containing JSON `\uXXXX` escapes now decode correctly. The fix handles plain UTF-8, escaped text and mixed Chinese-English names. Long names are truncated at character boundaries.

Download the installation and recovery ZIP and follow the [installation guide](https://github.com/ericwubeta/printpet-firmware/blob/v2.0.8/docs/INSTALL.md). The release candidate retained its settings during an app-only upgrade on one AI Passport, and the owner confirmed a live Chinese job name displayed correctly. Host tests cover the expanded glyph set and all three input forms.
