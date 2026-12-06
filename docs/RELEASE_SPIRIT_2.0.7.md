# PrintPet Spirit 2.0.7

- 同一拓竹账号最多监控 **8 台打印机**。总览每页最多四台，上下键跨页选机，短按 OK 看详情，长按 OK 回到原页。
- 修复温度等详情页显示台词却没有声音的问题。固件按实际配置的台数分配状态内存。
- 修复较长的打印状态分段到达时刷新不完整的问题。主菜单新增「重启测试」，可查看设备记录的重启原因。

下载完整安装与恢复包 `PrintPet-Spirit-2.0.7-install-recovery.zip`，解压后先运行包内离线校验，再按设备的现有分区和引导选择安装方式。 [安装说明](https://github.com/ericwubeta/printpet-firmware/blob/v2.0.7/docs/INSTALL.md)

同代码实测标识 `2.0.7-fix.1` 在一台 AI Passport 上保留原配置并恢复温度页语音。一真七模拟版本验证了实体键跨页、进入第八台详情和返回原页。正式标识镜像通过构建和安装流程模拟。八台真实打印机同时联网及完整安装包刷写属于后续实机验证范围。 [对应源码](https://github.com/ericwubeta/printpet-firmware/tree/v2.0.7)
