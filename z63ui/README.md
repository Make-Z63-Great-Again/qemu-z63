# Z63-Ultra · C2.01 桌面模拟器

本目录基于 [WonderLantern/z63-qemu 的 z63ui](https://github.com/WonderLantern/z63-qemu/tree/4fb80a50c2d2a32680c88f7aa85e2921ad75e026/z63ui)，保留上游显示与控制协议。当前窗口左侧为背屏，右侧为常用按键。

## macOS 本地启动

请先准备下列 QEMU 程序、运行资源和个人镜像。在仓库根目录用 `./build-z63ui.sh` 编译界面，再运行 `./run-z63ui.command`。构建需要 Go 1.27.2 或更高的兼容版本和 Bun。当前启动脚本适用于 Apple Silicon。用右侧「照片」「视频」切换，按 i 打开快捷菜单，半按退出菜单。支持方向键、回车、M、I、D 和空格。关闭窗口会停止模拟器。

- `build/qemu-system-aarch64` 是含 0058 的社区机型程序。构建 UI 不会重新编译 QEMU。
- `.local/inputs/` 存放私有的 eg2010_0201i0.bi、ex2010_0200a0.bi、li2010_0201i0.bi、snor.bin、bars.raw、cf.raw。
- `.local/pc-bios/` 存放 QEMU 运行资源，`.local/run/` 存放本机控制套接字、屏幕、日志和截图。以上路径和编译产物均由 Git 忽略。
- 本机配置用原厂 C2.01、M 档、body-resume=off、彩条输入和虚拟 CFexpress 快照。关机后不保存虚拟卡写入。默认关闭 GDB 和外部日志插件，无需连接机身。
- 本机控制套接字能操作模拟器和窗口，仅限当前用户使用。私有输入不得随源码发布。

---

## 命令行选取镜像

默认路径在仓库的 `.local/inputs/`。以下参数都可独立覆盖，也可用 `--参数=文件`。相对路径以调用时的当前工作目录为准。路径含空格时请加引号。

```sh
./run-z63ui.command --help
./run-z63ui.command --dry-run --eg ./test/payload.bi
./run-z63ui.command \
    --eg ./test/payload.bi \
    --li ./test/li.bi \
    --ex ./test/ex.bi \
    --snor_user ./test/snor.bin \
    --card ./test/cf.raw \
    --loader ./test/loader.bin
```

`--card` 接受原始 CFexpress 磁盘镜像，写入使用临时快照。省略 `--loader` 时使用模拟引导头。指定时应提供从 0x40000000 起始且至少 0x160000 字节的机身引导区转储，QEMU 会检查引导头。不要用卡上的 BOOT.BIN 或 zplugin 代替。已运行的会话不会被覆盖，传入新路径会启动独立实例。控制台会打印本次运行目录。
