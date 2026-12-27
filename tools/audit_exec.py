"""Check AArch64 cache maintenance in a single-CPU QEMU execlog slice."""
import argparse
import csv
import json
import re


def audit(lines, va, pa, size):
    if min(va, pa) < 0 or size <= 0 or (va | pa | size) & 63:
        raise ValueError("need one 64-byte-aligned linear mapping")
    stages = {}
    regs = {}
    checked = 0
    errors = []
    cpu = None
    for row in csv.reader(lines, skipinitialspace=True, strict=True):
        if not row:
            continue
        if len(row) < 4 or not row[0].isdigit():
            raise ValueError("incomplete execlog record")
        if cpu is None:
            cpu = row[0]
        if cpu != row[0]:
            raise ValueError("cannot establish inter-core ordering")
        pc = int(row[1], 16)
        insn = " ".join(row[3].lower().split())
        line = (pc - va) & ~63
        if line in stages:
            checked += 1
            stage = stages.pop(line)
            if stage != 5:
                missing = ("dc clean", "dsb", "ic invalidate", "dsb", "isb")[stage]
                errors.append({"pc": hex(pc), "missing": missing})
        op = re.fullmatch(r"(dc (?:cvau|cvac|civac)|ic ivau), *(x[0-9]+)", insn)
        if op and stages:
            if op[2] not in regs:
                raise ValueError("missing register history for " + op[2])
            target = (regs[op[2]] - va) & ~63
            if target in stages:
                if op[1].startswith("dc"):
                    stages[target] = max(stages[target], 1)
                elif stages[target] == 2:
                    stages[target] = 3
        elif insn in ("dsb ish", "dsb sy", "dsb", "ic iallu", "ic ialluis", "isb", "isb sy"):
            for addr, stage in stages.items():
                if ((stage in (1, 3) and insn.startswith("dsb")) or
                        (stage == 2 and insn.startswith("ic")) or
                        (stage == 4 and insn.startswith("isb"))):
                    stages[addr] += 1
        for i, field in enumerate(row[4:], 4):
            if field == "store":
                addr = int(row[i+1], 16) - pa
                if 0 <= addr < size:
                    stages[addr & ~63] = 0
            change = re.fullmatch(r"(x[0-9]+) -> (0x[0-9a-f]+)", field.lower())
            if change:
                regs[change[1]] = int(change[2], 16)
    return {"checked": checked, "unexecuted": len(stages), "errors": errors,
            "pass": bool(checked and not errors and not stages)}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("trace", type=argparse.FileType("r", encoding="utf-8"))
    for arg in ("va", "pa", "size"):
        parser.add_argument(arg, type=lambda s: int(s, 0))
    args = parser.parse_args()
    result = audit(args.trace, args.va, args.pa, args.size)
    print(json.dumps(result))
    raise SystemExit(0 if result["pass"] else 1)
