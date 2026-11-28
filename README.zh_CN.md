# PrintPet 固件

[English](README.md) | 简体中文

PrintPet 是运行在第三方 FoloToy AI Passport（ESP32-C3、8 MiB Flash、无 PSRAM）上的社区固件，用于只读查看拓竹打印机的进度、温度和耗材。

## 下载固件

- **[PrintPet Core 1.6.2](https://github.com/ericwubeta/printpet-firmware/releases/tag/v1.6.2)** 提供简洁监控和可选的局域网相机预览。本版减少了相机预览的重复读帧，并降低了 接入 USB 主机预览时的 Wi-Fi 接收延迟。 [下载完整 ZIP](https://github.com/ericwubeta/printpet-firmware/releases/download/v1.6.2/PrintPet-Core-1.6.2-install-recovery.zip)
- **[PrintPet Spirit 2.0.6](https://github.com/ericwubeta/printpet-firmware/releases/tag/v2.0.6)** 在监控界面中加入六位精灵、打印状态动画和短语音。本版在云端重连期间保留上次读取的外挂耗材的名称和颜色，并修复了读取云状态时因内存不足导致的断连。 [下载完整 ZIP](https://github.com/ericwubeta/printpet-firmware/releases/download/v2.0.6/PrintPet-Spirit-2.0.6-install-recovery.zip)

两版均新增独立的「外挂耗材」页。X2D 接着 AMS 时，也可以单独查看外挂耗材。

Windows 桌面版「PrintPet - 打印小监工」独立提供。 [PrintPet 官网](https://printpet.684159.xyz/#downloads) · [历史版本](https://github.com/ericwubeta/printpet-firmware/releases)

## 安装、升级与恢复

解压所选版本的完整 ZIP，先运行 `python printpet_flash.py` 做离线校验。首次安装、从旧布局或社区单文件迁移，以及误刷恢复，请使用完整安装模式。仅升级应用时，按对应指南确认设备现有的分区和引导程序。 [Core 安装指南](https://github.com/ericwubeta/printpet-firmware/blob/v1.6.2/docs/INSTALL.md) · [Spirit 安装指南](https://github.com/ericwubeta/printpet-firmware/blob/v2.0.6/docs/INSTALL.md)

两版共用保护原厂身份区的分区布局。引导程序写入 `0x0`，应用写入 `0x370000`，Spirit 资源写入 `0x10000`。刷写时须保留整个 `0x310000–0x36FFFF` 区间，其中 `cardid` 分区为只读。安装工具会先备份本机。原厂身份数据如已丢失，需通过这台设备自己的原始备份或厂商渠道恢复。

## Core 相机监控与自动关机

在配网页填写打印机地址和局域网访问码后，详情第二页可显示 JPEG 预览、实测帧率和打印状态。目前相机的实机验证覆盖 X2D。 [相机配置与兼容性](https://github.com/ericwubeta/printpet-firmware/blob/v1.6.2/docs/CAMERA_UI.md)

Core 启动时恢复上次浏览的打印机和页面。在息屏、未检测到 USB 主机连接且没有已知活动任务的情况下，持续 10 分钟后进入深睡。按实体键可恢复监控。USB 主机检测可能无法识别普通充电头或充电宝。 [自动关机说明](https://github.com/ericwubeta/printpet-firmware/blob/v1.6.2/docs/AUTO_POWEROFF.md)

## 版本验证

- **Core 1.6.2** 的相机改动使用同一套相机代码的开发版在一台 X2D 打印时验证，约 96 秒内收到 71 帧不同画面。 [Core 验证详情](https://github.com/ericwubeta/printpet-firmware/blob/v1.6.2/docs/RELEASE_CORE_1.6.2.md)
- **Spirit 2.0.6** 的正式应用在一台 AI Passport 上完成应用升级，回读确认原有配置与原厂身份数据保留，并成功显示 X2D 的外挂夜光料。连云后观察 5 分 12 秒，连接保持正常。 [Spirit 验证详情](https://github.com/ericwubeta/printpet-firmware/blob/v2.0.6/docs/RELEASE_SPIRIT_2.0.6.md)

两份完整 ZIP 的验证覆盖离线校验、模拟安装与模拟升级。

## 从源码构建

选择对应版本的源码标签，使用 ESP-IDF 5.5.x，目标设为 `esp32c3`，运行 `idf.py build`。需要分发时，使用 `main/secrets.h.example` 中的示例配置。 [Core v1.6.2 源码](https://github.com/ericwubeta/printpet-firmware/tree/v1.6.2) · [Spirit v2.0.6 源码](https://github.com/ericwubeta/printpet-firmware/tree/v2.0.6)

## 许可

当前 PrintPet 源码采用 [MPL-2.0](LICENSE)。上游 MIT 代码、依赖、内嵌素材及历史版本的许可范围见[固件许可说明](LICENSING.md)。

## 角色与声音

精灵版素材保留各自来源与权利。芙宁娜、胡桃为《原神》/米哈游的非官方同人形象，相关短语音是AI克隆合成、非商用；原作中文演绎为钱琛和陶典，不是演员为本项目新录音，也不暗示官方或演员背书。软件许可证不转授第三方角色、商标或声线权利。
