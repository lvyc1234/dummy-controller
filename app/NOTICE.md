# Dummy Control 资源来源

模型来自随 Dummy V2 提供的《Dummy-B v2装配体.step》（视频款），原项目附 GNU GPL v3 许可，见 app/src/main/assets/arm/LICENSE。模型以关节轴心拆分，在 REF Home 下对齐为毫米坐标，简化了内部零件、连接件、底座及末端法兰。三角面属性标记外壳、金属、电机、紧固件和指示环材质。底座红环为外观示意，不反映设备通电或使能状态。排线、夹具和周围物体未建模。

控制逻辑参考 Dummy REF 主控的运动学、减速比、角度限制、ASCII 串口协议以及 arm-secure-2 无线固件的 HTTPS 与 WSS 接口。应用内不含主控或 ESP32 固件镜像。
