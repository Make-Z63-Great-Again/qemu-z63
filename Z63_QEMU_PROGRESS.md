# Z63-QEMU 进度（2026-12-03）

## 0.0 2026-12-08：LinuxMa 激活链、`body-resume` 与 NLoader smoke

**结论**：`§4` 的“LinuxMa tstat=0、四核 idle”是旧二进制/旧提交的观察。
用当前 `nikon-z63` 源码重新编译后，即使不加本次改动，LinuxMa 也会运行、
`share_mem` 会出现 `MASTER`，GFX/scanout 会出 1024x682 帧和 720x480
预览层。本次改动补的是 LinuxMa 上游的真实输入模型（体 MCU 上电/续跑线和
上一级装载器字节），并把它做成可 A/B 的 `-machine body-resume=on|off`。

### 0.0.1 静态链（证据 A）

| 环节 | 地址 / 依据 |
|---|---|
| LinuxMa 任务入口 | `0x40c9cd68`；任务 ID `0x59`，对象 `0xa02fc2030`，核心 2 |
| LinuxMa 创建者 | `0x40c9cd28`：先 `0x40c9ea18()`，再以 `obj=0xa02fc2030, entry=0x40c9cd68` 调通用建任务 `0x40d33d64` |
| 创建者入口 | Linux 模块 init `0x40c9d728`；`w0==3` 走 `0x40c9cd28`，`w0==1` 只建 `LinuxMaE` 事件 |
| 系统 phase | STSQNOR 入口 `0x40d710dc` 调 `0x40d71d70(w0=3, w1=STSQNOR mode)` |
| mode==1 启动 | `0x40d71d70` 调 `0x40d746b0(0x59, 1)`；这是全镜像唯一以 `0x59` 调用的静态启动点 |
| mode==0 路径 | `0x40d71d70` 改调 `0x40d74000` 的任务服务/通知表，LinuxMa 仍可被后续服务唤醒 |
| mode 来源 | `0x40d6f7f0`：`w19 = byte[0xa1bff7880] & bit6(GPIO port3, 0xd15100c)` |
| mode 传递 | `w19` → PKGB1 参数 `0xa035d5f00`（`0x40d6fa28`）→ 存储 init `0x40d70f9c` 的 `w0` → STSQNOR 参数 `0xa035d5fb8` |

GPIO port 3 数据字 `0xd15100c`：`0x800` 是 bit11 电源保持，`0x840` 才是
bit6 续跑线；`0x40d6f7f0` 只取 bit6。`0xa1bff7880` 是上一级装载器留下的
“已经跑过一次”字节：代码先读旧值，再写 1。两者相与才得到 mode=1。

### 0.0.2 QEMU 改动

`hw/arm/nikon-z63.c` 增加 `body-resume`（默认 on）：

* 读 GPIO_TOP port 3 时把 bit6 置为 `body_resume`；
* 机器初始化时把 `0xa1bff7880` 置 1；
* 位置在 `Z63_BODY_RESUME_WORD/BIT`、`Z63_LOADER_BOOT_FLAG`，
  说明为什么它是缺失 loader band / MCU 电源线的显式替身。

`body-resume=off` 保留原来的两个 0 输入（bit6=0、字节=0）。但当前重建
基线在 mode=0 下也会启动 LinuxMa，所以这个属性是**输入保真/A-B 旋钮**，
不是唯一激活条件；`§4` 的旧结论应按“旧二进制”理解。

### 0.0.3 仍阻塞 Linux 的最后一跳（证据 A）

LinuxMa 在 `0x40c9cdf0` 等 `LinuxMaE` 事件（对象 `0xa02fc2068`，内核对象
id=1、控制块 `0xa04d1bc80`，状态字 `+0x18` 当前 0；等待模式为 bit0）。
全镜像唯一静态 signal 是模块 slot 3 `0x40c9d780` → `0x40c9d5a4`，它发
bit2，不是 bit0；没有找到 bit0 的写者。等不到 bit0 就不会执行
`0x40c9ce60` → `0x416684e0` → ROM 页 `0x082013e0` → 写 `0xd151404`。
CPU3 因此停在 `0x082013cc` 等 `0xd151404` bit0。这个事件应由缺失的
loader band / 真机 SNOR 启动记录提供；当前输入里没有。

另外，`li-wait-ipc` 的轮询在 `release_status bit3` 被早期 `0x40160000`
释放置位后直接返回，不再做 `0xa07800000` 的交接；这是独立的 QEMU 逻辑
问题，修它之前 Linux 仍不会从 `li-image=` 启动。

### 0.0.4 NLoader smoke（`eg200_nloader_code.bin`）

镜像是 88,830,365 B 的完整 EG 镜像，前 0x40000 字节与 `<eg-image.bi>`
相同；差异集中在 `0x40001..0x63c88`（NLoader/code hook 区）和少量数据。
用 `-bios` 直接启动：

* RTOS 正常启动，`share_mem` 出现 `MASTER`；
* GFX 出 512x682/1024x682 clear、路径/字形、720x480 `RGBA8888→Y+UV`，
  `Z63_SCANOUT: first frame -- 1024x682`；
* 30 s 内进程存活、无 `fatal/Lockup/panic`。

默认模式拨盘 ADC 值 `0x800` 是 **U2**；NLoader 启动后显示
“The camera is too hot... will turn itself off.”（截图
`run-win/nloader-live.png`）。把拨盘改到 M（`mcu-keys=mode=M` 或
ADC 通道 1 = `0x3af`）热提示消失，但 M 档无 live view，屏幕为黑；
按 `menu` 也没有稳定抓到 Setup 覆盖层。NLoader 自己的
`<path>` 包在 QEMU 的 SD 上是空的，
所以 NLoader 菜单/ABI 入口还不能继续。热提示与 U2/合成 SNOR_USER 的
用户设置一致，不是 STM32 ADC 通道 16 的温度换算（已实测改通道 16 无效）。

### 0.0.5 可复现检查

```powershell
# RTOS + GUI（LinuxMa/share_mem/GFX）
.\build\qemu-system-aarch64.exe -machine `
  nikon-z63,snor-user=snor_user.bin,body-resume=on,`
  mcu-image=<mcu-image.bi>,gfx-skip-unmodelled=on,power-off=continue `
  -cpu cortex-a53 -smp 4,maxcpus=5 -bios <eg-image.bi> `
  -serial file:final-serial.log -display none -qmp tcp:127.0.0.1:4502,server=on,wait=off

# NLoader smoke
.\build\qemu-system-aarch64.exe -machine `
  nikon-z63,snor-user=snor_user.bin,body-resume=on,`
  mcu-image=<mcu-image.bi>,gfx-skip-unmodelled=on,power-off=continue `
  -cpu cortex-a53 -smp 4,maxcpus=5 -bios <...>\eg200_nloader_code.bin `
  -serial file:nloader-final-serial.log -display none `
  -qmp tcp:127.0.0.1:4503,server=on,wait=off
```

| 检查 | 结果 |
|---|---|
| RTOS `Z63_BOOT` | `body-resume=on -- GPIO port 3 bit 6 high ... LinuxMa` |
| 任务表 | LinuxMa `0x42`，LinuxR0/1/5/7 `0x0a`，GUISRV `0x42` |
| `share_mem` `0xa14c00000` | `00001000 00000005 "MASTER"` |
| scanout | 1024x682 first frame；GFX image 8 720x480 |
| NLoader 进程 | 30 s 存活，CPU 120 s，无 panic |
| NLoader GFX | 512/1024 clear、路径/字形、720x480 层 |
| NLoader UI | U2 热保护截图；M 档黑屏，Setup 未稳定抓到 |

## 0. 结论先说

**合并状态（最新）**：`nikon-z63` 已合并两条线，构建与 smoke 在合并后
重新跑过，均通过。

* `4f3dbd3` 线 A：SD 卡走 QEMU 真 SDHCI（`-drive if=sd`）、回放
  resizer（A1 `0x15421100` → B1 `0x15432000`）、SNOR 写回自检；
  `z63-tools/model_checks.py` 提供 `sd` / `resize` / `snor` 三项可复现检查。
* `11a68ec` 线 B：录像键 → `-machine movie-out=` 产出 QuickTime/ISO-BMFF
  （ffprobe 认 H.264 320x240 30 fps、88 帧）；`z63-tools/wlm_test.py`
  把 Fenestra v2 包注入 guest 并用 FAT16 镜像走通读取与校验。

两条线的共同边界：**都是模型/宿主侧证据**，不是固件真的写卡或真的录像。
线 A 的 SD 卡只被 QEMU 插入过，RTOS 没发过一条 SD 命令；线 B 的 MOV 落在
宿主机而不是 CFexpress，`CMovieFileService` 没执行。要变成端到端，仍然
要过 §4 的 GUI 卡口。

1. **`qemu-system-aarch64.exe` 已在 Windows / MSYS2 上编译成功**（127 MB，
   `build/qemu-system-aarch64.exe`），并且**能启动真固件**：RTOS 三核起来、
   体 MCU 跑自己的 `<mcu-image.bi>`、MCU 帧双向通、NAND 与 SNOR_USER 被读写。
   这是本轮最大的状态变化——此前所有工作都在 macOS 上。
   **`smoke.sh` 两项检查在 Windows 上全绿**（RTOS 45 s 无 stop；Linux 到
   BusyBox，145 行串口）。
2. 为在 Windows 上编译，改了 4 个文件里的可移植性问题（见 §2），
   都是条件编译，macOS/Linux 行为不变。
3. **`snor-user-save=on` 已实现**：NOR 的擦除/页编程在完成后写回
   `snor-user=` 指定的文件。编译通过、机器能带该选项正常启动；
   但**跨重启持久化的端到端验证做不了**：GUI 起不来（原因见 §4），
   固件就不会走到“保存设置”那一步，NOR 也就没有擦/写可写回。
4. 设备模型这一侧，**机械快门机构、EFCS 之外的快门链路、USB/PTP、视频、
   音频、镜头、AF/AE/AWB、VR、Wi-Fi 的补全都还没有开始**。本轮没有把它们
   做成，就不在文档里写成“已推进”。

## 1. 构建

```
<path> -l -c '
  cd /c/WorkSpace/qemu-z63 &&
  export PATH=/mingw64/bin:/usr/bin:/bin &&
  ./configure --target-list=aarch64-softmmu --enable-plugins --disable-docs \
      --disable-werror --disable-gtk --disable-sdl --disable-vnc \
      --disable-curses --disable-tpm --disable-smartcard --disable-brlapi \
      --disable-glusterfs --disable-libnfs --disable-rbd --disable-vde \
      --disable-netmap --disable-rdma --disable-usb-redir --disable-opengl \
      --disable-slirp --disable-curl &&
  ninja -C build qemu-system-aarch64.exe'
```

Windows 上目标名带 `.exe`：`ninja -C build qemu-system-aarch64.exe`。

依赖（pacman，均已安装）：`mingw-w64-x86_64-toolchain meson ninja pkgconf
pixman x264 x265 libjpeg-turbo zlib dtc python python-pip python-setuptools
python-packaging git diffutils patch make`。

注意：`<path>` 的 `parallel downloads` 曾触发清华源 403，已改成 1；
`pacman` 的 `db.lck` 曾是陈旧锁，已清理。

## 2. 为 Windows 做的可移植性改动

| 文件 | 问题 | 改法 |
|---|---|---|
| `hw/arm/nikon-z63-scanout.h` | `sys/mman.h` 不存在 | `_WIN32` 下走 `CreateFileMapping`/`MapViewOfFile`，其余平台不变 |
| `hw/arm/nikon-z63-nand.h` | 无 `pread`/`pwrite` | `_WIN32` 下用 `_lseeki64` + `read`/`write` 的等价实现 |
| `hw/arm/nikon-z63-z9lab.c`（生成物） | `windows.h` 把 `near`、`interface` 定义成宏 | 顶部 `#undef near/far/interface`；结构体字段 `interface` 改名 `iface`（JSON 键名不变） |
| `z63-tools/import_z9lab.py` | 同上，生成器必须能复现 | 新增三条 `edit(...)`，重新生成会得到同样结果 |

这四处之外没有改动任何机器行为。

## 3. `snor-user-save=on`

`-machine nikon-z63,snor-user=<body>,snor-user-save=on`：

* 默认关闭，输入文件不被修改（与之前一致）。
* 打开时，`nikon-z63-nor.h` 在**擦除完成**和**页编程完成**之后，把该段
  内容写回同一个文件（`z63_nor_writeback`）。写回位置是
  `flash offset - SNOR_USER 基址`，与 NAND 模型在同一文件里写的做法一致。
* 打开失败、或给了 `snor-user-save=on` 却没给 `snor-user=`，启动即报错退出。

验证到哪一步：

| 检查 | 结果 |
|---|---|
| 编译 | 通过 |
| 带该选项启动 | 正常，`Z63_SNOR_USER: erases and programs go back to <file>` 打印 |
| 运行 70 s / 150 s 无崩溃 | 通过（与不带该选项的对照组一致） |
| 真机设置改动 → 重启后读回 | **未验证**，见 §4 |

## 3.1 `smoke.sh` 在 Windows 上修好并跑通

`smoke.sh` 原本假设 POSIX：可执行名无 `.exe`、`mktemp -d` 的 `/tmp/...`
交给原生 QEMU、MinGW 的 DLL 不在 `PATH`。三处都改了（`case $(uname -s)`），
另加一条“QEMU 根本没起来”的显式判据，免得把启动失败误报成
“nothing stopped”。现在：

```
== 1/2  RTOS alone
   ok -- nothing stopped in 45s (the crank has run out of blockers)
== 2/2  RTOS + LI payload, expecting a shell
   ok -- 145 serial lines, BusyBox reached
PASS
```

`z63-tools/frontier` 的 frontier 行按它自己的注释清空（RTOS 45 s 不再 stop）。

## 4. 当前真正的阻塞：到不了 GUI

### 4.00 进展：NAND 能在没有 loader band 的情况下灌注了

`z63-tools/nand_provision.py` 原来必须给 `--loader`（那段 1.4 MB 只有
NOR dump 才有）。实测不需要：固件自己会把 ROM 服务页从镜像
`0x40195000` 拷到 WorkSRAM `0x08201000`，XDMAC 拷贝能落地，STSQNAND
就能到。改成 `--loader` 可选，Windows 上跑通：

```
sub_4118A198(0, 13374, 0xa07800000) = 0 after 1.2 s
nand.img sha256 f8fac068...
```

所以 "Linux 必须从 NAND 起" 这条路现在是通的（以前卡在缺文件）。
**但用它启动整机时，RTOS 仍然没有走 `0x0d151404` 释放 CPU3**，
`share_mem` 也仍然全 0；Linux 侧只能靠 `li-image=` + `cpu3-entry=`
先起来。GUI 的卡口因此没有消失，只是理由更清楚了：NAND 里有了 li，
但 RTOS 的 Linux 启动条件还差别的。

### 4.00b 已排除的解释

* 不是"RTOS 慢"：默认 `li-wait-ipc=on` 跑到 6 分钟，`share_mem` 全 0。
* 不是"地址偏了"：`pmemsave` 取 `0xa14c00000` 起 16 MiB，**没有一个非 0
  字节**，也不含 `"MASTER"`。RTOS 从未写过这段。
* 不是"没给 CPU3 释放钩子"：`0x0d151404` 的写入钩子已在，但用
  `Z63_GPIO_DEBUG` 抓了 70 s 的 bank-4 写，只有引脚配置写
  （`+0x404 = 0x00ff0000` 这种），**没有 `0x00010001`**。也就是说
  RTOS 根本没执行到 ROM 服务页入口 `0x082013e0`。
* 不是"缺 CFexpress"：带 `cfexpress=on` + NVMe 跑 150 s，scanout 仍然
  报 `output size is 0x0`。
* 不是"没灌 NAND"：灌了 `li` 的 nand.img 启动，NAND 只有第一次
  SET FEATURES/RESET/READ，随后没有整段读，Linux 也没起来。

**结论：卡口在 RTOS 自己的启动序列里，早于它调用 ROM 服务页之前。**
下一步应当从任务表里找"谁该激活 LinuxMa（entry 0x40c9cd68）"——
它的 tstat 一直是 0，和其它未启动任务一样。这属于 RTOS 侧状态机，
不是再加一个设备模型能解决的。

### 4.00c 四核都在 idle

用 QMP 把四个 vCPU 的 PC 都读出来，90 s 时**四个都是 0x40190bd8**，
反汇编是 `wfi; mov x0,#0; msr daif,x0; ...` 那条 idle 循环。也就是说
RTOS 不是卡在某个访问上，而是**启动完成后进入 idle 再也没事做**。
所以 GUI / `share_mem` 的缺失不是"某个设备没应答导致停住"，而是
某个本该被唤醒的任务从未被激活。

另外：README 里 GUI 的状态是拿一份**真机 SNOR body**（经
`snor_user_clear_error.py`、`snor_user_sensor_version.py`、
`snor_user_capture_index.py` 处理过）测的，而本机只有
`snor_user_input.py` 生成的**合成 framing**。那份 body 是逐机的、
不在任何升级包里，真机侧也读不到（`0xF032` 的 blocklist 正好覆盖
SNOR_USER 的 `0x45980000`）。这是一个目前无法自己补上的输入缺口。

对照实验：**完全不给 snor-user** 跑 100 s，同样 `output size is 0x0`、
同样四核 idle。也就是说合成 body 不是"让事情变坏"的原因——两种输入
都停在同一个地方。缺的是那份真实 body 里的设置记录，而不是 framing。

`snor_user_sensor_version.py` / `snor_user_clear_error.py` 在我们这份
合成 body 上都直接拒绝（`no record header at 0x2500000` /
`no saved error record`），说明合成 framing 里根本没有它们要改的记录。

### 4.00d 另一个可疑点：体 MCU 在擦自己的升级扇区

所有跑过 60 s 的日志里都有：

```
Z63_STM32: flash erased 0x08010000..+0x10000 (pc=0x2003cf2c)
Z63_STM32: SYSRESETREQ at pc=0x08051a64 -> MCU-local reset
```

`0x08010000` 是 STM32F4 的扇区 4，`docs/UPDATE_LANDING.md` 记着它是
升级落点。体 MCU 每次上电都在擦它然后自复位（1–2 次后停止）。如果
EXPEED 在等 MCU 的"上电完成"，这条循环就足以让 RTOS 停在 idle。
不是本轮引入的（基线日志同样有），但和"四核 idle"是同一个时间窗口。

### 4.00e 两份缺不掉的输入

README 里"boots to its GUI"那次测量用的输入是：`loader=` 的 1.4 MB
装载带 + 一份**真机 SNOR body** + 灌好 `li` 的 NAND。本机三样里只有
最后一样能自己造（本轮已做）。另外两样：

* `loader_0x40000000-0x40160000.bin`：只存在于 NOR dump，升级包里没有；
  `docs/serial-nor-resources.md` 已写明那张分区表里它不在 `eg`/`li` 内。
* 真机 SNOR body：逐机、不在升级包、真机 `0xF032` 又读不到
  （blocklist 覆盖 `0x45980000`）。

在这两样到位之前，GUI 不能算"模型没写完"，而是"输入不完整"。

### 4.0 Linux 跑起来了，但 GUI 还差 IPC

`li-image=` 加 `li-wait-ipc=off` 的组合在 Windows 构建上**能到 BusyBox 提示符**
（实测 `run-win/li6-serial.log`，9,374 字节，`BusyBox v1.34.1 … #`）。所以
Linux 侧不再需要 NAND 灌注：

```
-machine nikon-z63,snor-user=snor_user.bin,li-image=<li-image.bi>,\
li-wait-ipc=off,cpu3-entry=0xa07800000,mcu-image=<mcu-image.bi>,...
```

但 shell 之后立刻是：

```
# kcon_init: initialized with id=H'{E.124}
CIpcPorting_Initialize[105], error.
```

`share_mem` 目录（`0xa14c00000+8`，期望 `"MASTER"`）在 100 s 时仍全 0
（QMP `xp /8xw 0xa14c00008` 实测）。所以 `li-wait-ipc=on`（默认）会一直等，
CPU3 永不启动；`li-wait-ipc=off` 能进 shell 但 LaMainApp 的 IPC 起不来，
**因此没有 GUI**。这与 `z63-tools/frontier` 的注释一致：真正的交接是 RTOS 自己的
`sub_40C9CD68` 先从 WorkSRAM `0x082013e0` 起 CPU3，再建 `share_mem`；
`cpu3-entry` 抢跑就打乱了这条顺序。

补充测量：默认 `li-wait-ipc=on` 跑到 **6 分钟**，`share_mem` 仍全 0、串口
仍是 0 字节，说明模拟 RTOS 在这条路径上根本走不到发布那一步，不只是“慢”。
更强的证据：用 QMP `pmemsave` 把 `0xa14c00000` 起 **16 MiB** 整段 dump 出来
（`run-win/shm.bin`，120 s 时），**一个非 0 字节都没有**，也不含 `"MASTER"`。
所以不是地址偏了一点，是这段窗口在本次运行里从未被写过。

**下一步不是找 loader，而是让 RTOS 自己走到 `sub_40C9CD68`。**

### 4.0a 一个可疑的下游：MCU 在自更新里循环

所有跑到 60 s 以上的日志里都有同一条循环：

```
Z63_STM32: flash erased 0x08010000..+0x10000 (pc=0x2003cf2c)
Z63_STM32: SYSRESETREQ at pc=0x08051a64 -> MCU-local reset (not a machine reset)
```

`0x08010000` 是 STM32F4 的扇区 4，`docs/UPDATE_LANDING.md` 说那是升级
落点。也就是说体 MCU 在反复擦自己的升级扇区并复位。**它不是本轮引入的**
（改动前的基线日志里也有），但它可能是 RTOS 迟迟走不到
`sub_40C9CD68` 的原因之一——MCU 一直在复位，启动握手就没有完成的时候。
下一次从这里查。

本轮已确认可以直接用的固件（SHA-256 与 `SHA256SUMS` 全部吻合）：

```
<workspace> Studio\90_work\lanes\nikon-parse\z63-fwkey\extracted\
  <eg-image.bi>  736cea…1c47fda
  <mcu-image.bi>  411498…1ee56
  <li-image.bi>  77befe…7ae0b7
  vr2010_010000.bi  98bbe4…9f56
```

四个文件的 SHA-256 与 `SHA256SUMS` 逐条比对通过。

### 4.0b NAND 路线的现状

`nand_provision.py` 仍需要 `--loader loader_0x40000000-0x40160000.bin`
（0x160000 = 1,441,792 字节），这个文件在本机不存在——既不在升级包里，
也不在 NOR dump 里（`docs/serial-nor-resources.md` 已写明）。如果以后要走
NAND 路线，仍需先取得它；但 §4.0 的 `li-image` 路线已经绕开这一步。

### 4.1 本轮顺带查到的一件事：`rom-page-stub` 反而挡住启动

`z63-tools/smoke.sh` 在没有 `LOADER` 时会退回 `rom-page-stub=on`。实测这条
路线是**有害**的：

```
Z63_XDMAC: XDMAC-PERI channel 1: 4096 bytes 0x40195000 -> 0x08201000,
           an address no NoC window of group 1 resolves
```

stub 把 `0x08201000` 变成一个 IO 区，而固件自己的 `sub_40D710DC` 正是用
XDMAC 把服务页从 `0x40195000` 拷到 `0x08201000`（WorkSRAM）。stub 一开，
这次 DMA 写就被拒，机器停在启动早期。不开 stub 时 WorkSRAM 是真 RAM，
拷贝落地、机器继续跑（已实测：45 s 内无任何 stop）。

`smoke.sh` 的 fallback 已按这个结论改掉。**这条也说明 loader band 未必
必须**：固件自己会把服务页拷进 WorkSRAM，只要别用 stub 去挡它。

## 5. 各子系统状态（对照 `Z63_QEMU_HANDOFF.md`）

| 子系统 | 状态 | 本轮做了什么 |
|---|---|---|
| EXPEED 7 启动 | 已实现 | Windows 上验证通过 |
| RTOS / Linux | 已实现；**Windows 上 Linux 到 BusyBox** | `li-image` + `li-wait-ipc=off` 实测 |
| Body MCU / STM32F4 | 已实现 | Windows 上验证通过（帧、GPIO、闪存擦除、MCU-local reset 都有日志） |
| 显示、菜单、触摸 | 已实现（需 GUI） | 未变 |
| Live View | 已实现（需 GUI） | 未变 |
| 电子快门 JPEG | 已实现（需 GUI） | 未变 |
| 机械快门 | 模型在（TIM2 PWM + TIM3 编码器 + PC6/PC7），**未验证** | 只读代码，未改 |
| EFCS | 未完成 | 未开始 |
| JPEG 回放 | 部分实现（停在 resizer） | 未开始 |
| CFexpress | 已实现 | 未变 |
| SD 卡 | 部分实现（仅空卡） | 未开始 |
| SNOR 持久化 | **本轮实现写回**，未做端到端验证 | `snor-user-save=on` |
| USB / PTP | 部分实现 | 未开始 |
| 视频录制 | 未完成 | 未开始 |
| 音频 | 部分实现 | 未开始 |
| 镜头 | 部分实现 | 未开始 |
| AF / AE / AWB | 部分实现 | 未开始 |
| VR / IBIS | 部分实现 | 未开始 |
| Wi-Fi / Bluetooth | 未完成 | 未开始 |
| Fenestra | 部分实现 | 未开始 |

## 6. 复现本轮状态

```
cd <workspace>
..\build\qemu-system-aarch64.exe -name z63 ^
  -machine nikon-z63,snor-user=snor_user.bin,snor-user-save=on,^
mcu-image=<mcu-image.bi>,z9-capture=on,z9-capture-raw=bars.raw,^
gfx-skip-unmodelled=on,sio-sink=9:8:7,power-off=continue ^
  -cpu cortex-a53 -smp 4,maxcpus=5 -bios <eg-image.bi> ^
  -serial file:serial.log -monitor none -display none -action shutdown=pause
```

`run-win/` 里是固件副本、`snor_user.bin`（`snor_user_input.py` 生成）、
`bars.raw`（`make_raw.py` 生成）、`cf.raw`（8 GiB 空卡）。

到 Linux shell（本轮的验证方式）：

```
..\build\qemu-system-aarch64.exe -name z63li ^
  -machine nikon-z63,snor-user=snor_user.bin,li-image=<li-image.bi>,^
li-wait-ipc=off,cpu3-entry=0xa07800000,mcu-image=<mcu-image.bi>,^
gfx-skip-unmodelled=on,sio-sink=9:8:7,power-off=continue ^
  -cpu cortex-a53 -smp 4,maxcpus=5 -bios <eg-image.bi> ^
  -serial file:li-serial.log -monitor none -display none -action shutdown=pause
```

约 100 s 后 `li-serial.log` 出现 `BusyBox v1.34.1 … #`，随后是
`CIpcPorting_Initialize[105], error.`。
