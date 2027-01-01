# Dummy Controller

通过 Android App 控制 Dummy V2 六轴机械臂，并通过 Wi-Fi 升级 STM32 主控和 ESP32 无线桥的固件。

[下载最新 APK 和两种固件](https://github.com/lvyc1234/dummy-controller/releases/latest) · [查看全部版本](https://github.com/lvyc1234/dummy-controller/releases) · [构建与签名](docs/release.md)

- **App 控制**　连接机械臂后，在「控制」页调整关节角度和末端位姿，或在「示教」页记录和回放动作。
- **无线升级**　在 App 的「设备」页选择「ESP32 固件管理」或「STM32 主控固件」，使用对应的签名升级包。

## 配套版本

| 目录 | 配套版本 | 说明 |
| --- | --- | --- |
| [app/](app/) | Dummy Control 1.0.10040 | [Android 9 及以上的安装与控制指南](app/README.md) |
| [esp/](esp/) | 4.2.25 | [ESP32 无线桥配置与升级](esp/README.md) |
| [stm/](stm/) | REF1 1.0.39 | [STM32 主控构建与验证](stm/README.md) · [升级包与首次安装](stm/PACKAGE.md) · [维护协议](stm/PROTOCOL.md) |

覆盖安装 App 需使用相同的应用签名。无线升级前需完成两块板的首次安装。升级时，主控和无线桥分别写入各自的备用槽，重启后独立自检，支持回退。升级包不含关节板固件和校准数据。

## 连接前检查

先核对[六轴传动配置](stm/GEAR.md)、方向、多圈零位、限位和实际装配。传动参数保存在主控。升级时保留已确认的配置，首次配置或更换传动结构后按实物逐轴核对。`?GEAR` 的 `BUSY` 仅表示当前不可写入传动配置。是否使能须另行核对。

升级前保持可靠承托、空载、停稳和失能，物理隔离电机动力，保持逻辑供电稳定。保持单一控制端，升级后核对两板运行版本和自检结果。软件停止不能替代物理急停。带电使用前另行核对现场条件和完整路径。

## 离线核验

在仓库根目录运行下列命令。主机测试需要 Python 3.10+、cryptography、pyserial、C/C++17 编译器和 Node.js。各组件的工具链和签名步骤见对应目录。

~~~sh
python -B stm/check.py
python -B esp/tests/profile/run.py
./app/gradlew -p app testReleaseUnitTest assembleRelease
~~~

测试覆盖关节映射、目标和速度、串口协议、USB 维护、网页命令过滤、回滚以及 Android 控制逻辑。离线测试不会连接电机。含签名包的集成测试需另备匹配的发布文件。

## 发布内容

仓库保留公钥、签名指纹和[第三方组件说明](docs/components.md)。设备证书、密码、发布私钥、实机记录与编译产物保存在仓库外。请妥善保管原发布身份，以便既有设备验证后续版本。项目许可见 [LICENSE](LICENSE)。
