# Dummy REF1 主控

主控 1.0.38 保留[六轴减速比和方向配置](GEAR.md)。使用前在 Web 或 App 核对传动参数。未确认、存储异常或待重启时无法使能。

适配 1 MiB STM32F405RG。主控应用、引导程序和关节驱动是三个独立部分。应用通过 CAN 连接原关节板，UART4 连接 ESP32，USB CDC 可连接电脑或手机。不要将 ESP32 固件、双槽包、裸应用与首次烧录镜像混用。

## 源码

| 位置 | 内容 |
| --- | --- |
| [firmware/](firmware/) | 控制任务、运动指令、USB、CAN 和 STM32 HAL |
| [boot/](boot/README.md) | USB 与 UART4 共享分区、签名校验、试启动和回滚 |
| [tools/](tools/) | 升级包校验、USB 维护和回滚 |
| [tests/](tests/) | 主机模拟、故障注入、引导和网页协议测试 |

## 在此目录构建

需要 Python 3.10+、cryptography、CMake、Ninja、Arm GNU Toolchain。主机测试另需原生 C/C++17 编译器和 Node.js。使用 `ARM_GCC_BIN`、`HOST_CC`、`HOST_CXX` 可指定工具路径，交叉编译器的 bin 目录也需在 PATH 中。

~~~sh
python -B check.py
python -B check.py --build-only 1.0.38
python -B tools/ref_package.py verify /path/to/signed-dual.bin
~~~

指定版本会构建引导程序与 A、B 两个链接地址的应用。检查 `boot/build/` 和 `build/1.0.38/{A,B}/`。正式包需使用与主控公钥一致的发布身份单独签名。首次改造必须先核对 Flash 容量、时钟、引脚、板型及完整备份，使用 ST-Link 一次性部署匹配的引导程序、启动日志和应用。日常更新仅写备用应用槽。

- [包格式与首装](PACKAGE.md)
- [维护协议](PROTOCOL.md)
