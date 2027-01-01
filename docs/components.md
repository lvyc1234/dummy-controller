# 来源与发布内容

项目主许可保留在 [LICENSE](../LICENSE)。各第三方组件保留其原有版权标注与许可。打包或重新分发时需一并检查相应目录的说明与源文件头。

| 路径 | 来源与说明 |
| --- | --- |
| `app/app/src/main/assets/arm/` | Dummy 机械模型及许可证，见 [App 声明](../app/NOTICE.md) |
| `stm/firmware/` | 基于 Dummy REF 主控工程，许可文本见 [stm/LICENSE](../stm/LICENSE) |
| `stm/firmware/Drivers/` | ST STM32F4 HAL、设备头和 Arm CMSIS，含原工程链接所需 Cortex-M4F 数学库 |
| `stm/firmware/Middlewares/` | ST USB Device、FreeRTOS Kernel 与适配层，保留各文件原有声明 |
| `stm/firmware/3rdParty/` | 原工程的 Fibre 通信和 u8g2 显示组件 |
| `stm/boot/vendor/` | [micro-ecc](../stm/boot/vendor/micro-ecc/LICENSE.txt) 和 [TinyCrypt](../stm/boot/vendor/tinycrypt/LICENSE) |
| `esp/components/lwip_mdns/` | 构建时使用本地 ESP-IDF 中的 lwIP，适配文件在构建目录生成。SDK 及其依赖不随仓库分发 |
| `app/gradle/wrapper/` | Gradle Wrapper。AndroidX、Kotlin 等版本由 Gradle 工程声明 |

源码发布不附带设备证书私钥、手机签名文件、OTA 发布私钥、账号、Wi-Fi 密码、目标机 Flash 副本、现场采集日志或单机配对资产。源码中的验签公钥与签名指纹用于核对发布物，不提供签发能力。
