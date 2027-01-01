# 构建与发布

从 [Releases](https://github.com/lvyc1234/dummy-controller/releases/latest) 下载签名 APK、STM32 双槽升级包、ESP32 OTA 包和 `SHA256SUMS.txt`。Actions 中的 `unsigned-*` 是中间产物，不能用于安装或刷写。源码 ZIP 中也不包含安装包。

## 版本和构建

[release.json](../release.json) 记录三端版本。每次整套发布都要提高 Android 版本号和两块板的版本。发布标签为 `v1.0.<android>`。例如第一套从 10039、1.0.38、4.2.24 更新到 10040、1.0.39、4.2.25，对应 `v1.0.10040`。工作流重跑不会改变版本。

将更改推送至 `main` 或在 Actions 手动运行 **Build Android and firmware**。该工作流执行 Android 单测、构建发布 APK，编译 STM32 引导与两个应用槽，验证主机模拟和网页测试，并用 ESP-IDF 6.1.1 构建无线桥。待签名文件保留 7 天。

## 维护者签名

正式包使用原有的三份 Windows DPAPI 发布身份。签名在原签名账户的电脑上完成。密钥放在仓库与产物目录之外。请先审查本次提交、构建日志、产物摘要与目标版本。公开工作流无需签名私钥。

1. 在干净的 `main` 工作区使用 Python 3.10+、cryptography、pywin32、JDK 17、Android Build Tools 35.0.0 和已登录的 GitHub CLI。设置 `ANDROID_HOME`，将 JDK 加入 PATH。先在本机运行一次 `app/gradlew -p app assembleRelease`，以便缓存受摘要校验的 apksig 8.7.3。
2. 从成功构建的页面地址末尾取得运行 ID。以下 PowerShell 示例使用仓库外的新目录。`ANDROID_KEY`、`REF_KEY` 和 `ESP_KEY` 是外部 DPAPI 文件路径。账号不同的情况下，可在各自的签名账户下分别运行签名命令，每次只传入相应身份，使用同一份输入和输出目录。
3. 首次发布还需把 `BASE_APK` 指向原 10039 签名 APK。脚本核对预置摘要，用它做升级测试，发布前从草稿移除。后续发布自动采用上一个正式版。

~~~powershell
$run = Read-Host "构建运行 ID"
$inputs = "../release-$run/inputs"
$signed = "../release-$run/signed"
python -B tools/release/stage.py fetch --run $run --inputs $inputs
python -B tools/release/sign.py --inputs $inputs --out $signed --android $env:ANDROID_KEY --stm32 $env:REF_KEY --esp32 $env:ESP_KEY
python -B tools/release/stage.py stage --run $run --inputs $inputs --signed $signed --baseline $env:BASE_APK --dispatch
~~~

后续发布省略 `--baseline $env:BASE_APK`。任一步失败时停止，先检查错误。脚本只接收指定仓库的 `main` 最新提交对应的成功构建。签名结果不覆盖同名文件。若草稿已经上传而触发权限不足，可在 Actions 的 **Verify upgrades and publish** 页面从 `main` 手动运行，无需重新上传或另建标签。

## 验证与发布

发布工作流核对草稿、构建运行和源码提交，逐项比较已签名 APK 的内容及两种固件的镜像。它验证应用包名、版本和签名指纹，两块板的型号、版本、签名与公钥，并用主控引导程序模拟升级。Android 9 模拟器用上一版保存一个示教点，覆盖安装新版后重新读取，并执行离线界面测试。

全部通过后，工作流再次核对草稿中的文件编号与摘要，再公开 Release 和对应标签。若检查失败，请查看 Actions 日志，勿手动公开未通过的草稿。签名密钥、配对证书、设备身份与实机记录均不作为附件发布。验证不连接机械臂。
