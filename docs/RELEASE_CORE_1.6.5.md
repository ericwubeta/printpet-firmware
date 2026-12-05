# PrintPet Core 1.6.5

- 修复绑定多台打印机后总览空白的问题。总览最多显示同一拓竹账号下已选中的八台打印机，每页最多四台。用上下键选中打印机，跨页时自动翻页，短按 OK 查看详情。
- 配网页支持从已绑定列表选择最多八台设备。详情页按已选设备显示状态和耗材，升级后继续使用已有配网和设备配置。
- 修复较长的打印状态报文分段到达时的处理问题。增加「重启测试」页，供排查电池供电时息屏后的异常重启。页面记录可取得的复位原因、上次阶段和电源状态。

完整安装与恢复请下载 `PrintPet-Core-1.6.5-install-recovery.zip`，先运行包内离线校验，再按 [安装说明](https://github.com/ericwubeta/printpet-firmware/blob/v1.6.5/docs/INSTALL.md) 选择安装或升级。适用于 ESP32-C3、8 MiB Flash 的 FoloToy AI Passport。PrintPet 只读监控打印状态。

八台分页与遥测通过模拟测试。带本地标记的同功能构建在一台 Passport 上验证了单台真实打印机连接、设置保留和应用回退。正式标识镜像通过构建、主机回归、安装包校验和模拟安装，尚未烧录实机。八台真实打印机同时运行与电池异常重启仍需继续实测。

## English

- Fixed the blank multi-printer overview. Select up to eight printers on the same Bambu account and browse up to four per page. Use Up and Down to select a printer across pages, then press OK to open its details.
- Provisioning supports selecting those printers from the account's bound devices. Existing Wi-Fi, account and printer settings carry forward when upgrading on the supported layout.
- Handled fragmented printer status messages and added a diagnostic screen for unexpected restarts after the display turns off. The screen shows the recorded reset reason, previous phase and power state when available.

Download the complete installation and recovery ZIP, run its offline verifier, and follow the [installation guide](https://github.com/ericwubeta/printpet-firmware/blob/v1.6.5/docs/INSTALL.md). The release build, host regressions and offline installer simulations passed. Physical testing covered a same-feature build with a local version marker and one real printer. Eight concurrent real printers and the battery restart condition remain unverified.
