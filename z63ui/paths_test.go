package main

import (
	"strings"
	"testing"
)

func TestImageOptions(t *testing.T) {
	c := parseConfig([]string{"-fw", "/firmware", "-eg", "/custom e/payload.bi", "-ex", "/mcu/ex.bi", "-li", "a,b.bi", "-snor_user", "/body/user.bin", "-loader", "/boot/l.bin", "-card", "/disk 1/cf,1.raw", "-plugin="})
	a := c.qemuArgs(RunFiles{}, "", "")
	got := strings.Join(a, "\n")
	for _, part := range []string{"-bios\n/custom e/payload.bi\n", "mcu-image=/mcu/ex.bi,", "li-image=/firmware/a,,b.bi,", "snor-user=/body/user.bin,", "loader=/boot/l.bin,", "cfexpress=on", "file=/disk 1/cf,,1.raw,format=raw,snapshot=on", "nvme,drive=cf"} {
		if !strings.Contains(got, part) {
			t.Errorf("missing %s in %s", part, got)
		}
	}
}
func TestOptionalImages(t *testing.T) {
	c := parseConfig([]string{"-fw", "/fw", "-eg", "payload.bi", "-loader=", "-plugin="})
	got := strings.Join(c.qemuArgs(RunFiles{}, "", ""), "\n")
	if !strings.Contains(got, "-bios\n/fw/payload.bi\n") || !strings.Contains(got, "mcu-image=/fw/ex2010_0200a0.bi,") {
		t.Fatal(got)
	}
	for _, s := range []string{"loader=", "li-image=", "cfexpress=", "-drive", "nand="} {
		if strings.Contains(got, s) {
			t.Fatal(got)
		}
	}
}
