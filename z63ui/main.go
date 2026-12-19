// z63ui displays the Z 6III scanout and sends controls through QMP.
// Adapted from WonderLantern/z63-qemu, see README.md for upstream details.
// QEMU runs as a child so restarting the guest keeps the window open.
package main

import (
	"context"
	"flag"
	"log"
	"net/http"
	"os"
	"path/filepath"

	"github.com/egoist/mygo"
)

// Config holds the machine and per-session paths.
type Config struct {
	QEMU     string   `json:"qemu"`
	Dir      string   `json:"dir"`      // QEMU's working directory
	Firmware string   `json:"firmware"` // firmware components
	EG       string   `json:"eg"`
	LI       string   `json:"li"`
	EX       string   `json:"ex"`
	Card     string   `json:"card"`
	Loader   string   `json:"loader"`
	SNOR     string   `json:"snor"`
	NAND     string   `json:"nand"` // copied to <out>/nand-ui.img before each run
	Raw      string   `json:"raw"`  // z9-capture-raw
	Machine  string   `json:"machine"`
	Plugin   string   `json:"plugin"` // libz63log; empty for none
	Gdb      string   `json:"gdb"`
	Out      string   `json:"out"`
	Extra    []string `json:"extra"`
	NoStart  bool     `json:"noStart"`
}

func parseConfig(args []string) Config {
	root, err := os.Getwd()
	if err != nil {
		log.Fatal(err)
	}
	run := filepath.Join(root, ".local", "run")
	inputs := filepath.Join(root, ".local", "inputs")
	var c Config
	fs := flag.NewFlagSet("z63ui", flag.ContinueOnError)
	fs.StringVar(&c.QEMU, "qemu", filepath.Join(root, "build", "qemu-system-aarch64"), "QEMU binary")
	fs.StringVar(&c.Dir, "dir", run, "QEMU's working directory")
	fs.StringVar(&c.Firmware, "fw", inputs, "firmware components")
	fs.StringVar(&c.EG, "eg", "eg2010_0201i0.bi", "EG image (absolute or relative to -fw)")
	fs.StringVar(&c.LI, "li", "", "Linux image (absolute or relative to -fw)")
	fs.StringVar(&c.EX, "ex", "ex2010_0200a0.bi", "MCU image (absolute or relative to -fw)")
	fs.StringVar(&c.Card, "card", "", "raw CFexpress image (temporary snapshot)")
	fs.StringVar(&c.Loader, "loader", "", "loader band dump")
	fs.StringVar(&c.SNOR, "snor", filepath.Join(inputs, "snor.bin"), "SNOR_USER body")
	fs.StringVar(&c.SNOR, "snor_user", c.SNOR, "SNOR_USER body")
	fs.StringVar(&c.SNOR, "snor-user", c.SNOR, "SNOR_USER body")
	fs.StringVar(&c.NAND, "nand", "", "NAND image (copied per run)")
	fs.StringVar(&c.Raw, "raw", filepath.Join(inputs, "bars.raw"), "Bayer file for z9-capture-raw")
	fs.StringVar(&c.Machine, "machine", "sio-sink=9:8:7", "more -machine options")
	fs.StringVar(&c.Plugin, "plugin", "", "z63log plugin, empty for none")
	fs.StringVar(&c.Gdb, "gdb", "", "gdbstub, empty for none")
	fs.StringVar(&c.Out, "out", run, "sockets, the live frame and runs/")
	fs.BoolVar(&c.NoStart, "no-start", false, "do not boot at launch")
	// macOS once passed -psn_ to apps opened from Finder; never fail on flags.
	if err := fs.Parse(args); err != nil {
		log.Printf("z63ui: %v", err)
	}
	c.Extra = fs.Args()
	if c.Plugin != "" {
		if _, err := os.Stat(c.Plugin); err != nil {
			log.Printf("z63ui: no z63log plugin at %s, firmware log off", c.Plugin)
			c.Plugin = ""
		}
	}
	return c
}

// Status is what both windows show at the top.
type Status struct {
	State   string   `json:"state"` // off, starting, running, paused, stopped, exited
	Detail  string   `json:"detail"`
	Run     string   `json:"run"`
	Started int64    `json:"started"` // unix ms
	Pid     int      `json:"pid"`
	Held    []string `json:"held"`
	Files   RunFiles `json:"files"`
	Cmdline []string `json:"cmdline"`
}

// RunFiles are the current run's files.
type RunFiles struct {
	Serial string `json:"serial"`
	Log    string `json:"log"`
	Z63log string `json:"z63log"`
	Live   string `json:"live"`
	Top    string `json:"top"`
	QMP    string `json:"qmp"`
	Gdb    string `json:"gdb"`
}

// LogBatch is a run of lines (or, for the serial console, raw text).
type LogBatch struct {
	Run     string   `json:"run"`
	Items   []string `json:"items"`
	Dropped int      `json:"dropped"` // items the page was too slow for
	Reset   bool     `json:"reset"`   // a new run starts with these items
}

// StatusChanged goes to every window when the machine's state moves.
var StatusChanged = mygo.NewEvent[Status]("status")

// Camera is the machine as both pages see it.
type Camera struct{ m *Machine }

// Status returns the machine's state.
func (c *Camera) Status() Status { return c.m.Status() }

// Config returns where everything is.
func (c *Camera) Config() Config { return c.m.cfg }

// Start boots a new run if none is running.
func (c *Camera) Start() error { return c.m.Start() }

// Stop ends the run: QMP quit, then a kill.
func (c *Camera) Stop() error { return c.m.Stop() }

// Restart stops the run and boots a new one.
func (c *Camera) Restart() error {
	if err := c.m.Stop(); err != nil {
		return err
	}
	return c.m.Start()
}

// Pause stops the vCPUs (QMP stop).
func (c *Camera) Pause() error { return c.m.Pause() }

// Resume continues them (QMP cont).
func (c *Camera) Resume() error { return c.m.Resume() }

// SetKeys holds exactly these buttons (mcu-keys names). seq orders calls,
// which arrive on goroutines of their own: an older one is dropped.
func (c *Camera) SetKeys(seq int, keys []string) error { return c.m.SetKeys(seq, keys) }

// SerialInput types text on the UART.
func (c *Camera) SerialInput(text string) error { return c.m.SerialInput(text) }

// Monitor runs a QEMU monitor (HMP) command.
func (c *Camera) Monitor(command string) (string, error) { return c.m.Monitor(command) }

// Touch sends contacts on the monitor to the machine.
func (c *Camera) Touch(points []TouchPoint) error { return c.m.Touch(points) }

// Screenshot saves the monitor's picture as a PNG next to the run's logs.
func (c *Camera) Screenshot() (string, error) { return c.m.Screenshot() }

// Tags counts stderr lines by their leading tag.
func (c *Camera) Tags() []TagCount { return c.m.stderr.Tags() }

// Serial streams the UART: the backlog, then text as it arrives.
func (c *Camera) Serial(ctx context.Context, ch *mygo.Channel[LogBatch]) error {
	return c.m.serial.Follow(ctx, 256<<10, ch.Send)
}

// Stderr streams QEMU's stderr, a line an item.
func (c *Camera) Stderr(ctx context.Context, ch *mygo.Channel[LogBatch]) error {
	return c.m.stderr.Follow(ctx, 4000, ch.Send)
}

// Firmware streams the z63log lines.
func (c *Camera) Firmware(ctx context.Context, ch *mygo.Channel[LogBatch]) error {
	return c.m.fwlog.Follow(ctx, 4000, ch.Send)
}

var (
	machine *Machine
	win     *mygo.Window
)

func main() {
	cfg := parseConfig(os.Args[1:])
	machine = NewMachine(cfg)
	mygo.Bind(&Camera{m: machine})
	frames := http.NewServeMux()
	frames.Handle("/top/", http.StripPrefix("/top", machine.top))
	frames.Handle("/", machine.live)
	if err := mygo.Protocol.Handle("frame", frames); err != nil {
		log.Fatal(err)
	}

	mygo.App.WhenReady(func() {
		if err := os.MkdirAll(filepath.Join(cfg.Out, "runs"), 0o755); err != nil {
			log.Fatal(err)
		}
		if err := listenControl(filepath.Join(cfg.Out, "ctl.sock")); err != nil {
			log.Fatal(err)
		}
		machine.OnStatus(func(s Status) { StatusChanged.Broadcast(s) })
		win = mygo.NewWindow(mygo.WindowOptions{
			Title:           "Z 6III",
			URL:             "/",
			Width:           1110,
			Height:          602,
			MinWidth:        820,
			MinHeight:       460,
			StateKey:        "compact",
			BackgroundColor: "#090a0c", // --page in src/style.css
		})
		win.OnClosed(func() { mygo.App.Quit() })
		if !cfg.NoStart {
			go func() {
				if err := machine.Start(); err != nil {
					log.Printf("z63ui: start: %v", err)
				}
			}()
		}
	})
	mygo.App.OnQuit(func() { machine.Stop() })
	if err := mygo.App.Run(); err != nil {
		log.Fatal(err)
	}
}
