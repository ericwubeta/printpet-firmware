# PrintPet Core 1.6.6 完整安装／恢复包

本版扩充简繁体字库并修复中文任务名转义丢字。主菜单的「基础设置」提供按键音、按键音量与亮屏时间选项。多台 AMS HT 可独立显示。安装包沿用原厂身份区保护布局。[更新说明](RELEASE_CORE_1.6.6.md)

适用：FoloToy AI Passport，ESP32-C3、8MiB Flash、无PSRAM。它是社区固件，不是厂商官方固件。

## 先读：不要把应用写到0x0

本包是多文件、分地址的完整包，含配套bootloader、分区表、应用。没有从0x0连续填充的合并镜像，也没有预装任何人的NVS、账号或身份数据。

- bootloader：0x0
- 分区表：0x8000
- 精灵资源：0x10000（仅Spirit需要；Core保留资源区域）
- 应用：0x370000，最大4MiB。**不是0x0，也不是旧版的0x10000。**
- 厂商cardid：0x356000起0x4000字节，分区只读；整个0x310000–0x36FFFF保留。

这不是Arduino示例的3MiB应用布局。为避开厂商身份区，PrintPet两条新版本采用共同的专用布局；旧Core1.5.1、Spirit2.2.0或原厂/Arduino布局都不能直接使用新包的“仅应用升级”。首次必须使用完整安装/恢复模式。

## 操作

需要Python3和esptool4.x；可在自己的虚拟环境中运行 `python -m pip install -r requirements.txt`。不要覆盖他人的环境。

1. 解压完整ZIP，保留所有文件。先运行 `python printpet_flash.py`：只核对文件、地址、SHA和分区，不接串口。
2. 关闭占用串口的监视器。确认自己设备的端口。
3. 首次安装／旧布局迁移／误刷恢复：`python printpet_flash.py --install --port COM5 --confirm-write`，把COM5换成实际端口。
4. 只有已装本次共同分区布局时，才用 `python printpet_flash.py --upgrade --port COM5 --confirm-write`。不匹配会停止，不会偷偷改分区。

脚本先完整备份本机8MiB Flash到private-backups，然后按清单写入并全量回读验证，最后比较NVS/PHY及厂商保留区字节再启动。失败保留日志，不自动重复写或回滚。备份和日志可能含个人资料，**不能发给其他用户或放入GitHub**。不要使用erase_flash、通用合并工具或自己修改偏移。

## 从既有分区布局升级

已经安装采用共同保护布局的标准安装包时，可用 `--upgrade` 仅写 Core 应用，保留 Wi-Fi、云账号、原厂身份与其他分区。脚本先比对分区表。原厂、旧布局、社区单文件或来源不确定的引导请使用完整 `--install`。

升级后首次使用相机：长按OK回菜单，进入配网，展开Camera (optional)，逐机填写打印机IP/主机名和8位LAN访问码；它与云账号Token不同。保存后重启，从进度页按下进入相机页。无需相机的用户可不填写。首次连接按打印机序列号核对并保存证书指纹；只有确认需要重新信任证书时才选择重新配对。普通IP或访问码修改保留原指纹。

未检测到 USB、没有已知活动任务且连续息屏 10 分钟会进入深睡，需要实体按键开机。USB 主机检测可能无法识别普通充电头或充电宝。如果电池供电时息屏不到十分钟就重播开机动画，可长按 OK 返回主菜单并查看「重启测试」。多机详情需要先长按返回总览，再长按一次。 [相机兼容说明](https://github.com/ericwubeta/printpet-firmware/blob/v1.6.5/docs/CAMERA_UI.md)

## 误刷后的限制

完整程序文件可以用于恢复PrintPet启动，但不能重新生成原机身份、旧Wi-Fi或账号。如果之前把应用写到0x0，NVS、分区和cardid可能早已被覆盖；本包只能保留当前剩余内容。原厂身份只能从**这台机器自己的原始备份**或厂商渠道恢复，不能复制别人的整片Flash。受损NVS启动时可能被固件初始化，需要重新配网。

## 验证边界

1.6.6 的完整 ZIP 通过离线校验以及模拟安装和升级。中文昵称和任务名通过主机验证，最终应用已刷入一台设备并验证保留配置、重新联网及按键音。测试范围见[更新说明](RELEASE_CORE_1.6.6.md)，包内文件的校验值见 [SHA256SUMS.txt](SHA256SUMS.txt)。

## 产品区别

Core 1.6.6 提供分页监控和可选相机预览，Spirit 2.0.6 提供六位精灵、状态动作和语音。两者均为只读监控。根据设备上现有的分区和引导选择安装方式。

Spirit 2.0.1沿用此前本地2.2.0六角色功能重新编号，并非退回早期同号实验代码。芙宁娜/胡桃为《原神》/米哈游非官方同人形象；相关声音为AI克隆合成、非商用，原作中文演绎为钱琛/陶典，不暗示官方或演员背书。

对应源码见 [Core v1.6.6](https://github.com/ericwubeta/printpet-firmware/tree/v1.6.6)。包内附 `LICENSE`、`LICENSING.md`、`LICENSES/MIT.txt` 和 `LICENSES/NotoSansCJK-OFL.txt`。
