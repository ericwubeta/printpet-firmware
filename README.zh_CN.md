# PrintPet Core 1.6.6

[English](README.md) | 简体中文

面向拓竹打印机的只读监控固件，运行于第三方FoloToy AI Passport（ESP32-C3、8MiB Flash、无PSRAM）。本项目不制造硬件，与FoloToy、Bambu Lab无官方关联。

## 两条固件，按喜好选择

- **[Core 1.6.6](docs/RELEASE_CORE_1.6.6.md)** 扩充打印机昵称和任务名的简繁体字库，修复 JSON Unicode 转义造成的中文任务名丢字。
- **[Core 1.6.5](https://github.com/ericwubeta/printpet-firmware/releases/tag/v1.6.5)** 修复多机总览空白，同账号最多监控八台，每页最多四台。[更新说明](docs/RELEASE_CORE_1.6.5.md)
- **[Core 1.5.2](https://github.com/ericwubeta/printpet-firmware/releases/tag/v1.5.2)**：保留的1.5.x简洁监控版，不含1.6.0新增相机功能。
- **[Spirit 2.0.6](https://github.com/ericwubeta/printpet-firmware/releases/tag/v2.0.6)**：提供六位精灵、状态动作和短语音。

这些完整版本共用身份区保护布局，可以使用对应包的升级模式切换。桌面版仍是独立产品，固件没有桌面AI聊天或两端联动，也不控制打印机。Core 1.6.0相机功能不代表既有Spirit 2.0.1也已加入。历史tag和附件不删改；新用户请选择完整包，不要使用历史裸应用作为通用安装包。

## 相机监控与自动关机

详情第二页显示支持机型的局域网相机画面、实测帧率和打印信息，需要在配网页设置打印机地址和 LAN 访问码。相机改动在一台 X2D 上用同代码开发构建做过短时打印观察。 [验证范围](docs/RELEASE_CORE_1.6.2.md)

设备重启后恢复上次打印机与页面。未检测到USB供电且没有已知的活动任务时，连续息屏10分钟后进入深度睡眠。深睡会关闭网络监控，需实体按键重新开机；USB主机检测不能可靠识别普通充电头或充电宝。详见[相机页面](docs/CAMERA_UI.md)和[自动关机](docs/AUTO_POWEROFF.md)。

## 为什么此次改为完整安装包

早先2.2.0 ZIP只包含应用与精灵资源，适合已在PrintPet专用旧布局上的升级，不能恢复被覆盖的bootloader/分区表。应用误写0x0会破坏引导区；旧4MiB应用布局又与厂商Arduino身份保护布局冲突。

本版提供配套bootloader、分区表、应用和Spirit所需资源，使用清单锁定地址并校验SHA。只有bootloader写0x0，**应用写0x370000**，资源写0x10000；0x356000起16KiB的cardid为只读，整个0x310000–0x36FFFF保留。不要合并填充该间隙、不要全片擦除，也不要把应用写到0x0或沿用旧0x10000应用地址。

完整步骤见[INSTALL.md](docs/INSTALL.md)。包内脚本默认只做离线检查；仅明确指定安装/升级模式、端口和confirm-write后才连接设备。它先保留本机备份，失败不自动重刷。误刷前已丢失的原厂身份或账号只能从原机备份/厂商渠道恢复，不能用别人的Flash替代。

## 从源码构建

使用ESP-IDF 5.5.3至5.5.x，目标esp32c3。干净源码自动回退使用`main/secrets.h.example`，发布包不填开发者账号。

```text
idf.py build
python tools/build_bundle.py --build build --output dist
```

自行重新编译不继承本Release的实机结论。打包默认标记未实测；只有确有对应二进制记录时，才同时提供`--device-tested`和`--device-test-scope`说明范围。

使用dist中的完整包和校验工具；不要直接运行构建日志中的默认烧录命令来处理未知设备。SDK的默认flash目标没有自动验证本项目保护区或完整资源输入。

## 验证范围

通过固件构建、八台主机回归、离线包校验和模拟安装。Core 1.6.6 的中文显示通过主机验证，正式应用已验证启动、配置保留和按键音。八台真实打印机并发、相机与电池异常重启仍需分别实测。 [验证范围](docs/RELEASE_CORE_1.6.6.md)

## 角色与声音

精灵版素材保留各自来源与权利。芙宁娜、胡桃为《原神》/米哈游的非官方同人形象，相关短语音是AI克隆合成、非商用；原作中文演绎为钱琛和陶典，不是演员为本项目新录音，也不暗示官方或演员背书。软件许可证不转授第三方角色、商标或声线权利。
