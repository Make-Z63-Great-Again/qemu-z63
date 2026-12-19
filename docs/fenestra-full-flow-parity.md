# Z6III QEMU ↔ 真机一致性差距盘点与 Fenestra 全流程仿真（Item 47）

分支：`feat/real-camera-parity`（独立 worktree 一个独立 worktree，
基于 `dcdd2bb`，已合并 `line-a` / `line-b`）。本文件只记录实测过的内容；
没有跑到的项目在“尚未验证/硬件级局限”里明说。

## 0. 目标重定位

`SAPP-Z6III-*.bin` 是 AnyZcam ZFlashCore 的**安装器**（`.zplugin` 的真实写入者，
也是“插件存储区不可用，必须刷写才能继续”报错的来源），不是 Fenestra 的运行目标。
Fenestra 全流程是：

1. 原厂 EG → `.zplugin` 校验/安装（NOR-EG 补丁 + 私有插件存储历史）；
2. 重启后按设备身份重挂载插件存储；
3. 从卡上的 `A:\FENESTRA\{BOOT.BIN, PORTS\P_*.BIN, PLUGINS\*.wlm}` 启动
   Card Loader → Core/Port → WLM worker；
4. 菜单/外设行为与录制落 CFexpress（本轮部分未闭环，见 §3）。

本分支没有把“在 QEMU 里启动 SAPP”当作交付物；它只在旁支验证中使用，
最终保留的是 `.zplugin` 安装结果、插件存储区契约与 Fenestra 全流程运行。

## 1. 差距盘点与已补项

| 缺口 | 真机行为 | 旧 QEMU/交接包行为 | 本分支处理 | 实测证据 |
|---|---|---|---|---|
| `.zplugin` 安装阶段被绕过 | 按 vendor/model/firmware 与每条记录 preimage 校验后写入 NOR-EG，并在私有 NAND FTL 保留原始镜像/历史 | 交接包直接把预先打好补丁的 EG 当 `-bios` 内存快照运行，完全不校验安装前置条件，也不产生插件存储状态 | 新增 `z63-tools/fenestra_flow.py install/check/revert`：直接复用 AnyZcam/ZFlashCore `host/mksappatch.py` 的 v6/v7 SAPPLUGIN 解析/校验；写安装后 EG + 持久 store（含 inverse archive） | 真实 `z63-fenestra-c201-loader-candidate.zplugin`：679 条记录、单元 `[15,107]`、结果 SHA-256 `3cbfa1b5…bb78`；错误身份 `0x00020000` 被拒绝且未产生输出 EG |
| 插件存储区 `MountReady` / 身份 / 持久重挂载 | 固件身份 `0x00020001`（C2.01）/`0x00020002`（C2.02）必须与 store 一致；身份不符、存储缺失或镜像被改都报“插件存储区不可用” | `nikon-z63` 只有裸 NAND 页模型，没有私有插件存储的 mount/identity/history 契约 | 新增 `hw/arm/nikon-z63-pluginstore.h` + `-machine plugin-store=<file>`；机器初始化时从 `-bios` 的 `Ver.02.01.i0`/`Ver.02.02.i0` 推导身份，校验 store 身份、EG 长度/SHA-256 与 history phase，输出 `READY` / `FAILED reason=1` / `NF_UNAVAILABLE` 及真机同款告警文案；QOM 暴露 `plugin-store-state`/`plugin-store-identity`/`plugin-store-plugin` | C2.01 安装 EG + 同身份 store：启动日志 `Z63_PLUGIN_STORE: READY … generation=2`（重挂载）；C2.02 EG + C2.01 store：`FAILED reason=1 firmware=0x00020002 store_firmware=0x00020001`；缺失 store：`NF_UNAVAILABLE reason=missing` |
| 卡格式与盘符目录 | 真机/接手树实际挂载的卡是 **MBR（分区 0x0C，起始 LBA 63）+ FAT32 128 MiB**（`bps=512, spc=1, res=32, 2×2033 扇区 FAT`，根簇 2）；模块在 `A:\FENESTRA\PLUGINS\`，另有 `S_236BBD.0` / `GYRO.ON` 等启动状态文件 | 旧 QEMU 卡是 FAT16 超级软盘（64 MiB，`spc=4, res=1, spf=256`），没有 `PLUGINS` 目录；v21 卡只有 `BOOT.BIN`/`PORTS` | `fenestra_flow.py card` 按真机几何生成 MBR+FAT32（含 VFAT LFN）；支持 `FENESTRA/PLUGINS/*.wlm`（主）与 `FENESTRA/*.wlm`（回退）两种布局，并可从干净状态注入 `S_<TAG>.0`/`GYRO.ON` | 用本分支 QEMU + 安装 EG + store + `PLUGINS` 三模块卡：2.0–4.6 s 内 `phase=4 stage=8 res=0 drive=0x46584441('A') startup_phase=3 desired=1 abnormal=0 worker_count=1`；根目录回退布局 `worker_count=2` |
| 残留 `B_236BBD.FLG` 导致“异常启动” | 该文件存在 = 上次未干净关机；Port 置 `abnormal=1` 并禁用 `FX_STARTUP_AUTO`（`desired` 被清 0） | 旧卡直接把上一次运行残留当成正常输入，全流程在 `worker_count=0` 处停滞且难辨因果 | 卡构造与流程脚本按“干净卡”启动（不带陈旧 `B_<TAG>.FLG`），并在报告记录该规则 | 带 `B_236BBD.FLG`：`startup_phase=1 desired=0 abnormal=1 worker_count=0`；移除后：`desired=1 abnormal=0 worker_count=1` |
| SD 卡检测 | EXS `+0x00c` bit0 是 SD 在位（低有效）；在位后 SDHCI/SDH40 Present State 报插入，固件才会发 SD 命令 | `nikon-z63-usb.h` 无条件 `|1`（空卡）；UHS2L/SDH40 的 Present State 是空位向量，所以 RTOS 从不发 SD 命令 | `nikon-z63-usb.h`/`nikon-z63-storage.h`/`nikon-z63.c`：新增 `-machine sd-card=on|off`（默认按 `-drive if=sd` 自动）；EXS bit0 跟随在位数；UHS-II 寄存器文件在卡在位时返回 `CARD_INSERTED|STABLE|CD|DAT|CMD` | 挂 `-drive if=sd` 后启动日志出现 `Z63_SD: card attached…` 与 `card present at reset … EXS detect bit0 low … CARD_INSERTED`；固件不再把 SD 当空槽 |
| `rom-page-stub` 与 XDMAC | 固件 `sub_40D710DC` 用 XDMAC 把 `0x40195000` 的 4 KiB 拷到 WorkSRAM `0x08201000`（ROM 服务页） | 分支缺交接包构建笔记 §6.1 的放行：`rom-page-stub` 覆盖成 IO 页后，XDMAC 的 `z63_xdmac_backed()` 拒绝写 `0x08201000` 并停机 | `hw/arm/nikon-z63-xdmac.h`：放行写方向 `[0x08201000,0x08202000)`（写回调落到下层 WorkSRAM） | 默认风格启动不再停在 `Z63 XDMAC … 0x08201000 … stopping`；后续可清到 ROM 拷贝与卡挂载 |
| `body-resume` 默认值与启动时序 | 真机由 MCU 按键唤醒后回到恢复路径；Fenestra Card Loader 依赖卡服务先挂载 | 主仓未提交的 `body-resume` 补丁默认 on；`body-resume=on` 时 loader 在卡挂载完成前触发，5 s `MOUNT_MS` 到期报 `FX_TIMEOUT(res=7)` | 承接该属性但默认改为 **off**（保留 `-machine body-resume=on` 作为 A/B）；全流程默认使用 `rom-page-stub=on` 的默认风格（与交接包一致） | 全流程默认：2.0–4.6 s `phase=4`；`body-resume=on` 的旧路径：约 12–15 s 才到 `phase=2 res=7` |
| 录制 / `CMovieFileService` | 录像键经 RTOS 录制状态机、编码器事件 `0xA03D85618 bit 0x10`，`CMovieFileService` 把 MOV 写到 CFexpress | QEMU 只有 `-machine movie-out=` 宿主侧 MOV 替身；`record` 启动等待编码器/管线完成事件超时（`first_frame=0` 的夹具），不是真实卡文件 | **本轮未修复**；不把宿主 `movie-out` 当原厂链证据 | 交接树文档 `RECORDING-CHAIN.md` / `PIPELINE-PRODUCER.md`：`movie_state=0`，`evr_* = 0` |

## 2. 复现步骤（本分支 + 本地夹具）

夹具来自只读的接手树/交接包快照（`fixtures/fenestra-c201/`，不修改
`fenestra-c201-takeover` 或 `out/fenestra-c201-takeover`）：
`<stock-image.bin>`（C2.01 `Ver.02.01.i0`）、`BOOT.BIN`、`P_236BBD.BIN`（78336 B，
与参考卡同版）、`battery_guard.wlm` / `compose.wlm` / `cfgmenu.wlm`、
`S_236BBD.0`、`GYRO.ON`、`li.bi`、`snor.bin`、`nand.img`、`bars.raw`、`mcu.bi`。

```powershell
python z63-tools\fenestra_flow.py install `
  --zplugin fixtures\fenestra-c201\loader.zplugin `
  --eg fixturesenestra-c201\<stock-image.bin> `
  --out-eg runs\flow2\eg.installed.bin --store runs\flow2\plugin-store.bin `
  --fw-identity 0x00020001

# 真机同款 MBR+FAT32 卡（LBA63，FENESTRA/PLUGINS）
python z63-tools\fenestra_flow.py card --out runs\flow2\card-plugins-3.raw `
  --boot fixtures\fenestra-c201\BOOT.BIN `
  --port fixtures\fenestra-c201\P_236BBD.BIN `
  --wlm fixtures\fenestra-c201\battery_guard.wlm `
  --wlm fixtures\fenestra-c201\compose.wlm `
  --wlm fixtures\fenestra-c201\cfgmenu.wlm --layout plugins `
  --extra S_236BBD.0=fixtures\fenestra-c201\S_236BBD.0 `
  --extra GYRO.ON=fixtures\fenestra-c201\GYRO.ON

# 先确认没有其他 QEMU 进程；默认（交接包一致）风格跑全流程
python z63-tools\fenestra_flow.py run --style default `
  --bios runs\flow2\eg.installed.bin --store runs\flow2\plugin-store.bin `
  --card runs\flow2\card-plugins-3.raw --fixtures fixtures\fenestra-c201 `
  --run-dir runs\flow2\run-plugins-3 --port 4622 --timeout 20
```

实测结果（`runs/flow2/run-plugins-3/result.json`）：
`ready_seconds=4.57`，`phase=4`，`gate=0x22a`，`stage=8`，`result=0`，
`drive=0x46584441`（'A'），`startup_phase=3`，`startup_desired=1`，
`startup_abnormal=0`，`worker_count=1`，
`Z63_PLUGIN_STORE: READY firmware=0x00020001 plugin="loader.zplugin"
history_phase=3 generation=2`。

边界实测：
* 工具层：`--fw-identity 0x00020000` 安装被 `mksappatch` 以
  `firmware version mismatch: header=0x00020001 expected=0x00020000` 拒绝，
  未写输出 EG；`revert` 恢复出的 EG SHA-256 与原厂镜像的 SHA-256
  逐字节一致。
* QEMU 层：C2.02 EG（`Ver.02.02.i0` → `0x00020002`）配 C2.01 store 报
  `FAILED reason=1`；不存在的 store 报 `NF_UNAVAILABLE reason=missing`。

## 3. 尚未验证 / 硬件级局限（未冒充完成）

1. **插件存储是契约级模型，不是物理 NAND FTL**：`nikon-z63-pluginstore.h`
   只建模 ZFlashCore 的 mount_state / firmware identity / history phase /
   安装区摘要与 inverse archive；未实现私有 FTL 的 LPN 映射、`SAPHIST2`
   页写入与 NAND 双副本恢复。`.zplugin` 里的 NAND-NISI 成员（若有）也未被
   本模型安装（只处理 `nor-eg` 成员）。未在 QEMU 中执行真实 ZFlashCore
   SAPP 安装器。
2. **SD 卡只修到检测与在位语义**：`-drive if=sd` 现在能挂到 RTOS 的
   SDHCI（0x17820000）并被 EXS/UHS-II 文件报告为在位；UHS-II SDH40 的
   FIFO/响应/ADMA 仍是寄存器文件，未接到真实 SD 协议。实测同时挂
   CFexpress + SD 时固件无未建模停机，但 20 秒窗口内 loader 停在
   `phase=1`，未完成 SD 路径的端到端验收。CFexpress（NVMe on dw-pcie）
   路径已完成上面全流程实测。
3. **录制 / CMovieFileService**：未修复，真实录像仍缺编码器/管线完成事件
   与 `CMovieFileService` 落卡闭环；`movie-out` 仍是宿主替身，不能作为
   真机等价证据。
4. **QEMU 版本行为断层**：交接包二进制 `d2136d0-dirty` 的源码不在本机，
   本轮只能通过实测对照锁定并移植其文档化的 XDMAC §6.1 修复与
   `body-resume` 时序差异；不能证明两棵二进制完全等价。其它未文档化差异
   未审计。
5. 真机硬件验收（实卡、CFexpress/exFAT 写入、实体录制按键、曝光/对焦、
   USB/PTP、机械快门等）本轮未做，也不在只读/离线验证范围内。

## 4. 2026-12-18 补全复验（覆盖第 3 节已过时项）

### 4.1 双卡同挂（CFexpress + 真实 SD）已通过

根因在 `hw/sd/sdhci.c`：固件在 `CMD18/BCEN=1/BLKCNT=0` 的 open-ended
读上使用手动 `CMD12` 收尾，同时在没有设置 status-enable 时轮询
Normal Interrupt Status。原模型提前 return 而不填 FIFO、把状态位
错误地按 enable 门控，并把手动 CMD12 当成无传输状态处理，导致固件在
SD 探测循环里卡在 `phase=1`。修复后：

```powershell
python z63-tools\fenestra_flow.py run --style default `
  --qemu <qemu-system-aarch64> `
  --bios runs\flow2\eg.installed.bin --store runs\flow2\plugin-store.bin `
  --card runs\flow2\card-full-clean.raw --sd-image runs\flow2\sd-plugins.raw `
  --sd-card --fixtures fixtures\fenestra-c201 --nand runs\flow2\nand-final.img `
  --run-dir runs\flow2\run-final-dual --port 4696 --timeout 10 --settle 2
```

实测：`ready_seconds=4.02`，`phase=4`，`gate=0xa2a`，`stage=8`，
`result=0`，`drive='A'`，`startup_phase=3`，`startup_desired=1`，
`startup_abnormal=0`，`worker_count=1`。不带真实 SD 后端时同参数
也保持原基线。

### 4.2 UHS-II SDH40 命令/响应/PIO 读写已打通并实测

`hw/arm/nikon-z63-storage.h` 增加 SDH40 UHS-II 20 字节命令包解析、
响应寄存器、CMD0/8/41/2/3/7/13/9/10/55/16/51/6/17/18/24/25 子集和
511/64/8 字节 PIO 数据通路；`-machine sdh40-uhs2=on` 让 SDH40
Present State 报 `UHS2_DETECT|LANE_SYNC`，复用同一 `-drive if=sd`
后端。固件开启该选项时实际发出 native init/enumerate/config 与
SD CMD0/41/2/3/7/13/9/16/51/6 等事务，并在 3.55–5.06 s 到达
`phase=4`。

为避免把“命令出现”误判成“文件读写”，新增 guest 级自检
`z63-tools/sdh40_rw_test.py`（源码 `sdh40-test.rs`）：guest 经
`0x17828200` 发 CMD18 从真实 SD 镜像读 LBA0，再发 CMD25 写到镜像
偏移 `0x2000`，宿主机校验两段 512 字节：

```powershell
python z63-tools\sdh40_rw_test.py `
  --qemu <qemu-system-aarch64> `
  --sd-image runs\flow2\sd-plugins.raw --run-dir runs\final-sdh40-test `
  --rustc <rustc>
# SDH40 CMD18->CMD25 read/write parity: True
```

限制仍在：本固件在 SDH40 Capabilities 下选择 PIO（没有构造 DMA
描述符），所以本轮验证的是真实命令/响应/PIO 文件读写；SDH40
ADMA 描述符引擎尚未实现。启用 `sdh40-uhs2=on` 跑完整 Fenestra 全流程
虽能到 `phase=4`，但 Port 仍为 `abnormal=1/worker=0`（干净卡、
`gate=0x22a`）；默认关闭该选项走 SDHCI 路径才是 4.1 的绿灯结果。

### 4.3 真实 ZFlashCore SAPP 已在 QEMU 内运行并挂载 FTL READY

QEMU 新增：

- `-machine sapp=<SAPP-Z6III-0.2.1.bin>`：加载真实 SAPP 到
  `0x840200000` 并从其直接 C 入口 `0x840202c00` 启动；
- `0x800000000` 64 MiB scratch、`0x600010000` 最小 NVMe doorbell/CQ
  完成桩、`0x1a800000` 根状态页；
- `0x80250000..0x80260000` NAND DMA 映射到 BUFFER_EXT
  `0x840250000`，以及 ZFlashCore 需要的 2-LUN/128-spare/FEATURE
  发现寄存器视图（仅 `sapp=` 模式）；
- `0x0d140000` 系统计数器寄存器窗口扩到 0x100，允许 SAPP 写频率与
  控制字。

实测：

```powershell
python scripts\sapp_probe.py `
  --qemu <qemu-system-aarch64> `
  --sapp <zflashcore-dist>\SAPP-Z6III-<version>.bin `
  --nand <runs>\nand-final-sapp.img `
  --run-dir runs\final-sapp --port 4698 --seconds 5 --snap-every 5
```

白板实测：`nf=4`（NF_CONFIGURED）、`nf_reason=0`、
`boot_mount=2 READY`、`boot_reason=0`、`mount=2 READY`、
`mount_reason=0`；`nf_diag` 到达 `stage=580`（NF_CFG_DONE），
`nand_diag` 无 poison/reason，FTL 区 `mounted=1`，并实际向 NAND
控制器发 SET FEATURES/RESET/READ。

边界：为避免把 NVMe/PCIe asm bring-up 的未建模表项混进 NAND
验证，本轮从 SAPP 自带的 C 入口启动，并用零数据成功 CQ 的 NVMe
桩让 `blk_dma_retired()` 成立；未验证 SAPP 的 NVMe 数据读写、
SAPHIST2 历史写入/回滚和插件身份校验（身份/mount 仍由
`nikon-z63-pluginstore.h` 契约模型覆盖）。

### 4.4 `CMovieFileService` 仍阻塞，未冒充完成

在本分支完整启动后发送 `lever=video` + `movie`，QMP 读到
`movie_state(0xA03D857E0)=0`，名称区未写入，EVR 未更新；录制开始仍
等待 `0xA03D85618 bit 0x10` 的编码器/容器完成事件，`movie-out` 只是
宿主替身。本轮没有把替身包装成真实 CMovieFileService 落盘。

