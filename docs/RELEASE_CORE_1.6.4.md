# PrintPet Core 1.6.4

相较于上一个公开版 1.6.2，本版增加了版本提醒，统一了息屏规则，也放慢了拓竹标志开机动效。Wi-Fi 和拓竹云在动效播放期间开始连接。

- **检查更新**。空闲息屏后自动查版本，发现新版时在下次亮屏提示。长按 OK 回主菜单，选择「检查更新」即可手动查询。
- **约 30 秒自动息屏**。电池或 USB 供电、打印中或空闲，约 30 秒无按键就息屏。按任意实体键恢复原页面。

## Camera 相机

让 Passport 和打印机接入同一局域网。长按 OK 进入「配网」，按屏幕提示打开手机配网页，展开 **Camera (optional)**，为对应打印机填入 IP 和 8 位 LAN 访问码。保存重启后，在进度页短按下键打开相机。X2D 可保留拓竹云连接，按机型设置 LAN Liveview。

下载完整 ZIP 并按 [安装与恢复说明](https://github.com/ericwubeta/printpet-firmware/blob/v1.6.4/docs/INSTALL.md) 操作。应用和完整包通过主机回归、文件校验与模拟安装和升级。1.6.4 本身未在实机刷写。

## English

Since Core 1.6.2, Core adds idle update checks and a manual **Check for updates** entry in the main menu. A newer release is shown the next time the display wakes. After about 30 seconds without a key press, the display turns off on USB or battery, even during a print. Any physical key restores the page. The boot animation runs at a slower pace while Wi-Fi and Bambu cloud services start.

**Camera.** Connect the Passport and printer to the same LAN. Hold OK, choose setup, and open the setup page on your phone. Expand **Camera (optional)**, select the printer, and enter its IP address and 8-character LAN access code. Save and restart, then press Down from the progress page. The X2D can stay connected to Bambu Cloud while using local preview. Enable LAN Liveview as required by the printer model.

Download the full ZIP and follow the [installation and recovery guide](https://github.com/ericwubeta/printpet-firmware/blob/v1.6.4/docs/INSTALL.md). The application and installer passed host, integrity and simulated installation and upgrade checks. This exact 1.6.4 build has not been flashed on hardware.
