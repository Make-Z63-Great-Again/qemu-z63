#!/bin/zsh
set -eu
umask 077
root="${0:A:h}"
localdir="$root/.local"
fw="$localdir/inputs"
out="$localdir/run"
app="$root/z63ui/build/darwin-arm64/Z63.app"
qemu="$root/build/qemu-system-aarch64"
eg="$fw/eg2010_0201i0.bi"
li="$fw/li2010_0201i0.bi"
ex="$fw/ex2010_0200a0.bi"
snor="$fw/snor.bin"
card="$fw/cf.raw"
loader=""
dry=0
custom=0

usage() {
  cat <<'HELP'
用法  ./run-z63ui.command [选项]
  --eg FILE          EG 主固件
  --li FILE          LI Linux 镜像
  --ex FILE          EX 机身 MCU 镜像
  --snor_user FILE   SNOR_USER 分区镜像（也可用 --snor-user 或 --snor）
  --card FILE        CFexpress 原始卡镜像，使用临时快照
  --loader FILE      可选的机身 Loader 区域转储，默认使用模拟引导头
  --dry-run          检查并输出路径，不启动
  -h, --help         显示帮助
各项可单独指定。支持 --参数 路径 和 --参数=路径。相对路径从当前目录计算。
HELP
}
fail() { print -u2 -r -- "$1"; exit 2; }
while (( $# )); do
  case "$1" in
    -h|--help) usage; exit 0 ;;
    --dry-run) dry=1; shift; continue ;;
  esac
  opt="${1%%=*}"
  case "$opt" in
    --eg|--li|--ex|--snor_user|--snor-user|--snor|--card|--loader) ;;
    *) fail "未知参数 $1，请使用 --help" ;;
  esac
  if [[ "$1" == *=* ]]; then
    value="${1#*=}"
  else
    (( $# >= 2 )) && [[ "$2" != --* ]] || fail "$opt 缺少路径"
    shift
    value="$1"
  fi
  [[ -n "$value" ]] || fail "$opt 路径为空"
  value="${value:a}"
  case "$opt" in
    --eg) eg="$value" ;;
    --li) li="$value" ;;
    --ex) ex="$value" ;;
    --snor*) snor="$value" ;;
    --card) card="$value" ;;
    --loader) loader="$value" ;;
  esac
  custom=1
  shift
done

for f in "$eg" "$li" "$ex" "$snor" "$card" "$fw/bars.raw" ${loader:+"$loader"}; do
  [[ -f "$f" && -r "$f" && -s "$f" ]] || fail "不是可读的非空镜像文件 $f"
done
if [[ -n "$loader" ]]; then
  (( $(stat -f %z "$loader") >= 0x160000 )) || fail "Loader 需要至少 0x160000 字节的机身引导区转储"
fi
if (( dry )); then
  print -rl -- "eg=$eg" "li=$li" "ex=$ex" "snor_user=$snor" "card=$card" "loader=${loader:-模拟引导头}"
  exit 0
fi
for f in "$app/Contents/MacOS/Z63" "$qemu"; do
  [[ -x "$f" ]] || fail "缺少可执行文件 $f"
done
# LaunchServices ignores new arguments on reuse. Isolate custom runs.
typeset -a flags
flags=()
if (( custom )); then
  flags+=(-n)
  if [[ -S "$out/ctl.sock" ]]; then
    out=$(mktemp -d "$localdir/run.XXXXXX")
  fi
fi
mkdir -p "$out"
print -r -- "运行目录 $out"
open "${flags[@]}" "$app" --args -dir "$out" -out "$out" -qemu "$qemu" \
  -fw "$fw" -eg "$eg" -li "$li" -ex "$ex" -snor_user "$snor" -card "$card" \
  -loader="$loader" -raw "$fw/bars.raw" -nand= -plugin= -gdb= \
  -machine "body-resume=off,sio-sink=9:8:7,mcu-keys=mode=M" \
  -- -L "$localdir/pc-bios"
