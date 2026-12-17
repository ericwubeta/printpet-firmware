# PrintPet Spirit 2.0.10

- Added Global account binding by email verification. The Chinese build defaults to Mainland China and the English build defaults to Global. Either build can select the account region during setup.
- Sign in, choose up to eight printers, and save. Existing Mainland China account settings continue to work after an application-only upgrade. A community installation starts fresh setup.
- Spirit retains per-printer companions, key sounds, screen timeout settings and separate pages for connected AMS HT units.

Host tests and a simulated setup flow covered email verification, printer selection and MQTT subscription and reconnection. A live Global account on hardware awaits validation.

## 中文

- 新增 Global 拓竹账号邮箱验证码绑定。中文固件默认中国区，英文固件默认 Global，均可在配网时选择区域。
- 登录后选择最多八台打印机并保存。仅升级应用时，原中国区账号配置可以继续使用。社区版完整安装后需要重新配网。
- 延续上一版的逐机精灵、按键音、亮屏时间设置和多台 AMS HT 独立分页。

邮箱验证码、选机、MQTT 订阅与重连已通过模拟和主机测试。Global 真实账号仍待实机验证。
