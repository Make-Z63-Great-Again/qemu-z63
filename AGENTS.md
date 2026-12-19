# AGENTS.md — qemu-z63

本文件对本仓库所有目录生效。中文为主；提交说明用英文。

## 仓库用途

Nikon Z6III 的 QEMU 仿真器（`nikon-z63` 机器模型）与配套工具、夹具脚本。用途是**离线**验证 Fenestra 的开机流程和卡 I/O：真机不能刷、不能写，能在 QEMU 里先跑通的都在这里跑。

## 目录结构

| 目录/文件 | 内容 |
|---|---|
| `hw/arm/nikon-z63*`、`hw/arm/nikon-expeed-*`、`hw/arm/nikon-z9-*` | 机器模型：总线、时钟、NAND/NOR、存储、USB、XDMAC、显示、MCU 等 |
| `hw/arm/*-impl.c` | 各设备的实现文件，与同名 `.h` 成对 |
| `z63-tools/` | Python/shell/Rust 工具：启动脚本、卡镜像生成、全流程驱动、SDH40 测试、追踪分析 |
| `run-z63.sh` | 最小启动入口 |
| `Z63_QEMU_PROGRESS.md` | 进度与证据记录（地址、静态链、实测结果） |
| `docs/fenestra-full-flow-parity.md` | Fenestra 全流程仿真说明与复现步骤 |

## 本机工具

本机路径不写进仓库。工具位置全部来自环境变量：

| 变量 | 含义 |
|---|---|
| `FENESTRA_QEMU` | `qemu-system-aarch64.exe` 路径（`fenestra_flow.py run`、`sapp_probe.py` 的 `--qemu` 默认值） |
| `FENESTRA_LLVM_BIN` | 可选。QEMU 运行所需的 DLL 目录，设了才加到 `PATH` 前面 |
| `ZFLASHCORE_HOST` | AnyZcam/ZFlashCore 的 `host/mksappatch.py`，`fenestra_flow.py install/check/revert` 用它解析和校验 `.zplugin` |
| `FENESTRA_QEMU_LOCK` | QEMU 互斥锁文件；同一时刻只跑一个 QEMU |

本机实际取值写在 `AGENTS.host.md`（已 gitignore）。没有就向主管要。

**夹具不入库。** 原厂镜像、NOR/NAND 副本、`loader.zplugin`、MCU/LI 镜像、启动状态文件等都由主管提供到本地夹具目录，任何情况下不要 `git add`。

## 常用命令

### 冷启动工具

tools/qemu-coldboot.ps1 使用仓库内 z63-tools/fenestra_flow.py，并从环境变量读取 QEMU 和私有夹具位置。先设置 FENESTRA_QEMU、FENESTRA_FIXTURES，必要时设置 FENESTRA_PYTHON、FENESTRA_FLOW 和 FENESTRA_QEMU_LOCK，再运行：

    & .\tools\qemu-coldboot.ps1 -Pkg <package-dir>
    & .\tools\qemu-coldboot.ps1 -Pkg <package-dir> -Scenario module-fault-recovery
    & .\tools\qemu-coldboot.ps1 -Pkg <package-dir> -InjectAppReady -Master 0

依赖安装和结果判定见 tools/README-qemu-coldboot.md。QEMU、夹具、运行目录和生成的虚拟盘均留在仓库外。

```powershell
# 生成真机同款 MBR+FAT32 卡镜像（纯 Python，不需要 QEMU）
python -B z63-tools\fenestra_flow.py card --out <card.raw> --boot <BOOT.BIN> --port <P_*.BIN> --wlm <a.wlm> --layout plugins

# 安装 .zplugin 到本地 EG 副本 + 生成插件存储（需要 ZFLASHCORE_HOST）
python -B z63-tools\fenestra_flow.py install --zplugin <loader.zplugin> --eg <stock-image.bin> --out-eg <out.bin> --store <store.bin> --fw-identity 0x00020001

# 冷启全流程（需要 FENESTRA_QEMU）
python -B z63-tools\fenestra_flow.py run --bios <installed.bin> --store <store.bin> --card <card.raw> --run-dir <run-dir>
```

更完整的复现步骤见 `docs/fenestra-full-flow-parity.md`。

## 硬约束

1. **QEMU 只是仿真，不是验收。** QEMU 通过不等于真机通过；汇报时必须分开写，不要混。
2. **同一时刻只跑一个 QEMU。** 用 `FENESTRA_QEMU_LOCK` 互斥，结束必须删自己的锁；不要删别人的锁、不要杀别人的 QEMU 进程。
3. **只操作工作目录下的私有虚拟盘和 NOR/NAND 副本。** 绝不把 `-drive file=` 指向实体卡、物理磁盘或任何 `\\.\PhysicalDrive`。
4. **绝不写相机 Flash/NOR/NAND/NVM，不刷固件。** 这条在本仓库的含义是：任何会产出"可直接刷入机身"的镜像的脚本，输出只能落在本地运行目录，且不能被描述为安装包。
5. **不自行 push。** 本地提交可以，推送由主管统筹。
6. **固件文件名、哈希、本机路径一律不进仓库。** 提交前跑一次公开闸门（见下）。

## 提交规范

- 提交小而独立；QEMU 通用改动与 Z63 专有改动分开，方便提上游。
- 每个模型改动的提交说明里写清：改了哪个寄存器/行为、依据是什么地址或静态证据、在 QEMU 里观察到什么。
- 汇报写明：commit、复现命令、观察到的日志行（原文摘录）。没跑到的写"未验证"。

## 公开闸门

本仓库目前没有自带闸门脚本，提交前借用 fenestra-z6iii 的检查器：

```powershell
python -B <fenestra-z6iii>\tools\check_public_export.py   # 在本仓库根目录的副本上运行
```

## 已知边界

- `z63-tools/fenestra_flow.py run` 依赖 `nikon-z63` 机器的 `plugin-store` QOM 属性（`-machine plugin-store=<file>`），该属性只在 `feat/real-camera-parity` 分支的 `hw/` 里实现；**本仓库现有 `hw/` 暂不支持**，`run` 子命令在本仓库模型上跑不通，来源待项目主人确认。`install` / `check` / `revert` / `card` 不依赖 QEMU，可用。
- `run-z63.sh` 的 `EG` 默认值是脱敏后留下的占位符，不设 `EG` 环境变量时无法启动，必须显式 `EG=<原厂镜像> ./run-z63.sh`。


## 固件解析参考

开发或修复任何相机功能前，先查组织私有仓 `Make-Z63-Great-Again/Z-Firmware-Analysis` 的 `docs/`，其中收录 ZR、Z6III 等 EXPEED 7 固件解析成果。公开仓只引用文档名，不复制解析产物、密钥、固件镜像或文档原文。

入口文档按用途使用：

- `README`：解析仓总览、范围和证据边界。
- `FEATURE_MAP`、`FUNCTION_CATALOG`：功能与函数索引。
- `DIFF_Z63_ZR`：Z63 与 ZR 的差异。
- `PORTING_ZR_TO_Z63`、`PORTING_PLAN`、`PORTING_GAPS`：移植路径、计划和缺口。
- `MENU_ENABLE`、`MENU_PORTING`：菜单启用与移植参考。

按主题查阅：

- 色彩：`LOG3G10_CURVE`、`COLOR_LUT_PORT`、`LUT_CONSUMERS`、`DSP_PIPELINE`。
- 视频格式/R3D：`R3D_PAYLOAD`、`FORMAT_WRITER`、`FORMAT_RECORD_FILL`、`MOVIE_CONTAINERS`、`CODEC_MATRIX`。
- 照片：`EG_PHOTO_PIPELINE`、`HEVC_STILL_*`、`STILL_CODEC_TASKS`。
- 陀螺仪：`VR_*`、`EG_VR_VIDEO_METADATA`。
- 系统：`EG_SYSTEM_RUNTIME`、`STORAGE_PLAYBACK`。

使用文档中已核实的地址前，仍需对目标固件版本重新核对。解析产物、密钥、固件镜像和文档原文不得复制进公开仓，公开仓只引用文档名。

## Collaboration rules

- Use a branch named `<topic>-<yyyymmdd>` from the current `main` or the explicitly documented dependency branch. Keep one theme per pull request.
- PR descriptions must include background, changed files and behavior, validation (QEMU and/or real camera), and known limitations.
- Run `tools/check_public_export.py` or this repository's documented public sanitization check before pushing, and require zero findings. Never include `out/`, logs, local absolute paths, private keys, or factory images.
- Never push `main`, force-push another developer's branch, or merge a pull request. Maintainers decide review and merge.
- Commit messages use `<type>(<scope>): <imperative summary>`, for example `fix(port): bound APP_READY retry`.
- Safety rules are mandatory: never write camera Flash, NOR, NAND, or NVM. No card I/O before APP_READY. New features default off. QEMU and host evidence must be labeled separately from real-camera acceptance.
- Repository roles are separate. `fenestra-z6iii` contains source, Port, Core, and WLM modules. `fenestra-devtools` contains the host debug bridge and deployment tooling. `qemu-z63` contains the offline emulator and fixtures. `Z63-Ultra` contains the public project portal and status documents.
- Machine-specific paths and credentials belong in the gitignored `AGENTS.host.md`, never in tracked files.
