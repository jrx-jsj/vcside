// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Juan Sánchez Jurado
//
// vcsprobe runs an Atari 2600 ROM without a window, under a scripted input, and prints what every frame did as JSON:
// its length in scanlines, the RAM at its end, the audio registers, the collision latches seen during the frame, a
// digest of its picture, the most common colour of each visible line and where the other colours are. The emulation is Gopher2600's, used as a
// library (github.com/jetsetilly/gopher2600, GPL-3.0-or-later). The behaviour checks of the assistant benchmark
// (tools/assistant_eval/behaviour.py) read its output.
//
//	vcsprobe [-tv NTSC|PAL|PAL60] [-pictures 10,20] ROM SCRIPT
//
// A frame is the program's: it starts when the program turns VSYNC on and ends when it turns it on again (what the
// television makes of it does not matter, so a ROM the television cannot lock to is still measured frame by frame).
// Frame 1 starts at the first VSYNC; a frame with no VSYNC in 400 lines is cut there and reported without one.
//
// SCRIPT is a list of steps separated by ";". A step is a number of frames, optionally followed by ":" and the
// controls held during them, joined by "+": fire, up, down, left, right (the left joystick), reset, select (the
// console switches), bw (the colour switch on B/W), p0a and p1a (difficulty switches on A). "30;5:fire;40:right+select"
// runs 30 frames with nothing held, 5 with the button down and 40 more with the joystick right and Select down. What a
// step does not name is released. The first step's controls are also held while the program starts.
//
// A visible line is one drawn whole: VBLANK off from its first pixel to its last. Per visible line, line_colours has its most common colour and line_others how many of its pixels (from clock 8 on, past
// the HMOVE bar) have another one; spot is the leftmost and rightmost clock of those pixels in the whole frame ([-1, -1]
// with none): on a plain background, where the objects are.
//
// -pictures adds, for the listed frames, every visible line's colours (160 per line, as hex).
package main

import (
	"crypto/sha1"
	"encoding/hex"
	"encoding/json"
	"flag"
	"fmt"
	"os"
	"sort"
	"strconv"
	"strings"

	"github.com/jetsetilly/gopher2600/cartridgeloader"
	"github.com/jetsetilly/gopher2600/environment"
	"github.com/jetsetilly/gopher2600/hardware"
	"github.com/jetsetilly/gopher2600/hardware/peripherals/controllers"
	"github.com/jetsetilly/gopher2600/hardware/preferences"
	"github.com/jetsetilly/gopher2600/hardware/riot/ports"
	"github.com/jetsetilly/gopher2600/hardware/riot/ports/plugging"
	"github.com/jetsetilly/gopher2600/hardware/television"
	"github.com/jetsetilly/gopher2600/hardware/television/signal"
	"github.com/jetsetilly/gopher2600/hardware/television/specification"
)

const (
	visibleClocks = specification.ClksVisible // colour clocks of picture in a line
	lineClocks    = specification.ClksScanline
	longestFrame  = 400 // lines: a frame with no VSYNC by then is cut
	bootLines     = 4000
	hmoveBar      = 8 // the clocks an HMOVE can blank at the left of a line
)

type step struct {
	frames int
	held   map[string]bool
}

type frameReport struct {
	Number      int       `json:"n"`
	Held        []string  `json:"held,omitempty"`
	Lines       int       `json:"lines"`
	FromVSYNC   bool      `json:"vsync"`
	RAM         string    `json:"ram"`
	Audio       [2][3]int `json:"audio"`
	AudioVolume [2]int    `json:"audio_peak"`
	Collisions  string    `json:"collisions"`
	Picture     string    `json:"picture"`
	FirstLine   int       `json:"first_line"`
	LineColours string    `json:"line_colours"`
	LineOthers  string    `json:"line_others"`
	Spot        [2]int    `json:"spot"`
	Pixels      []string  `json:"pixels,omitempty"`
}

type report struct {
	Frames []frameReport `json:"frames"`
	Jammed bool          `json:"jammed,omitempty"`
	Error  string        `json:"error,omitempty"`
}

// frame is what the colour clocks of the frame being drawn left behind.
type frame struct {
	line       int // lines started since VSYNC went on
	pixels     [longestFrame][visibleClocks]uint8
	visible    [longestFrame]bool // some of the line's picture was drawn...
	blanked    [longestFrame]bool // ...and some was blank: only lines drawn whole count
	collisions [8]uint8
	peakVolume [2]int
}

func (f *frame) reset() {
	f.line = 0
	f.visible = [longestFrame]bool{}
	f.blanked = [longestFrame]bool{}
	f.collisions = [8]uint8{}
	f.peakVolume = [2]int{}
}

// summary reads the frame just drawn: a digest of its visible lines, the most common colour of each of them, how many
// of their pixels have another colour and the leftmost and rightmost of those pixels.
func (f *frame) summary(withPixels bool) (s frameSummary) {
	hash := sha1.New()
	s.firstLine = -1
	s.spot = [2]int{-1, -1}
	var common, others []byte
	for line := 0; line < longestFrame && line <= f.line; line++ {
		if !f.visible[line] || f.blanked[line] {
			continue
		}
		if s.firstLine < 0 {
			s.firstLine = line
		}
		row := f.pixels[line][:]
		fmt.Fprintf(hash, "%d:", line)
		hash.Write(row)
		var counts [256]int
		best := int(row[0])
		for _, colour := range row {
			counts[colour]++
			if counts[colour] > counts[best] {
				best = int(colour)
			}
		}
		other := 0
		for x := hmoveBar; x < visibleClocks; x++ {
			if int(row[x]) == best {
				continue
			}
			other++
			if s.spot[0] < 0 || x < s.spot[0] {
				s.spot[0] = x
			}
			if x > s.spot[1] {
				s.spot[1] = x
			}
		}
		common = append(common, byte(best))
		others = append(others, byte(other))
		if withPixels {
			s.pixels = append(s.pixels, hex.EncodeToString(row))
		}
	}
	s.digest = hex.EncodeToString(hash.Sum(nil))
	s.colours = hex.EncodeToString(common)
	s.others = hex.EncodeToString(others)
	return s
}

type frameSummary struct {
	digest    string
	firstLine int
	colours   string
	others    string
	spot      [2]int
	pixels    []string
}

var holdable = map[string]bool{"fire": true, "up": true, "down": true, "left": true, "right": true, "reset": true,
	"select": true, "bw": true, "p0a": true, "p1a": true}

func parseScript(text string) ([]step, error) {
	var steps []step
	for _, part := range strings.Split(text, ";") {
		part = strings.TrimSpace(part)
		if part == "" {
			continue
		}
		count, controls, _ := strings.Cut(part, ":")
		frames, err := strconv.Atoi(strings.TrimSpace(count))
		if err != nil || frames < 0 {
			return nil, fmt.Errorf("script: %q is not a number of frames", count)
		}
		held := map[string]bool{}
		for _, control := range strings.Split(controls, "+") {
			control = strings.ToLower(strings.TrimSpace(control))
			if control == "" {
				continue
			}
			if !holdable[control] {
				return nil, fmt.Errorf("script: unknown control %q", control)
			}
			held[control] = true
		}
		steps = append(steps, step{frames: frames, held: held})
	}
	if len(steps) == 0 {
		return nil, fmt.Errorf("script: no steps")
	}
	return steps, nil
}

// applyControls sets the controls a step holds. The stick gets events only for the directions that change: Gopher2600
// toggles a direction that is pushed again while it is held.
func applyControls(vcs *hardware.VCS, before, held map[string]bool) error {
	stick := []struct {
		name  string
		event ports.Event
	}{{"up", ports.Up}, {"down", ports.Down}, {"left", ports.Left}, {"right", ports.Right}}
	for _, direction := range stick {
		if held[direction.name] == before[direction.name] {
			continue
		}
		data := ports.DataStickFalse
		if held[direction.name] {
			data = ports.DataStickTrue
		}
		if _, err := vcs.Input.HandleInputEvent(ports.InputEvent{Port: plugging.PortLeft, Ev: direction.event, D: data}); err != nil {
			return err
		}
	}
	if _, err := vcs.Input.HandleInputEvent(ports.InputEvent{Port: plugging.PortLeft, Ev: ports.Fire, D: held["fire"]}); err != nil {
		return err
	}
	panelEvents := []struct {
		name  string
		event ports.Event
	}{{"reset", ports.PanelReset}, {"select", ports.PanelSelect}, {"bw", ports.PanelSetColor},
		{"p0a", ports.PanelSetPlayer0Pro}, {"p1a", ports.PanelSetPlayer1Pro}}
	for _, switchEvent := range panelEvents {
		value := held[switchEvent.name]
		if switchEvent.name == "bw" {
			value = !value // the event sets colour; holding "bw" means colour off
		}
		if _, err := vcs.Input.HandleInputEvent(ports.InputEvent{Port: plugging.PortPanel, Ev: switchEvent.event, D: value}); err != nil {
			return err
		}
	}
	return nil
}

func heldNames(held map[string]bool) []string {
	var names []string
	for name := range held {
		names = append(names, name)
	}
	sort.Strings(names)
	return names
}

// machine runs the console one colour clock at a time and notices where the program's frames start.
type machine struct {
	vcs        *hardware.VCS
	tv         *television.Television
	current    frame
	lastVSYNC  bool
	frameEnded bool // set when VSYNC goes on, or a frame runs too long
	endedVSYNC bool
	started    bool // the first VSYNC has been seen
	bootLines  int
}

// colourClock is called after every colour clock with what the TIA has just sent to the television.
func (m *machine) colourClock() {
	sig := m.tv.GetLastSignal()
	coords := m.tv.GetCoords()
	if sig.VSync && !m.lastVSYNC {
		m.frameEnded, m.endedVSYNC = true, true
	}
	m.lastVSYNC = sig.VSync
	// the television counts the clock before it stores the signal, so the coordinates are the signal's own: -68 to -1
	// is the horizontal blank, 0 to 159 the picture
	x := coords.Clock
	f := &m.current
	if m.started && x >= 0 && f.line < longestFrame {
		if !sig.VBlank && !sig.VSync && sig.Index != signal.NoSignal {
			colour := uint8(sig.Color)
			if sig.Color == signal.ZeroBlack {
				colour = 0
			}
			f.pixels[f.line][x] = colour
			f.visible[f.line] = true
		} else {
			f.pixels[f.line][x] = 0
			f.blanked[f.line] = true
		}
	}
	if coords.Clock == -specification.ClksHBlank {
		m.newLine()
	}
}

// newLine gathers what latches during a frame and can be cleared before its end: the collision registers and the
// loudest volume set on each audio channel.
func (m *machine) newLine() {
	if !m.started {
		m.bootLines++
		return
	}
	f := &m.current
	f.line++
	for i := range f.collisions {
		if value, err := m.vcs.Mem.TIA.Peek(uint16(i)); err == nil {
			f.collisions[i] |= value & 0xc0
		}
	}
	volumes := [2]uint8{m.vcs.TIA.Audio.Channel0.Registers.Volume, m.vcs.TIA.Audio.Channel1.Registers.Volume}
	for i, volume := range volumes {
		f.peakVolume[i] = max(f.peakVolume[i], int(volume&0x0f))
	}
	if f.line >= longestFrame {
		m.frameEnded, m.endedVSYNC = true, false
	}
}

// cycle is one CPU cycle: three colour clocks of the TIA, as hardware.VCS.Run does it, watching each.
func (m *machine) cycle() error {
	vcs := m.vcs
	if err := vcs.Input.Handle(); err != nil {
		return err
	}
	if reg, ok := vcs.Mem.TIA.ChipHasChanged(); ok {
		vcs.TIA.QuickStep(1)
		m.colourClock()
		vcs.TIA.QuickStep(2)
		m.colourClock()
		vcs.TIA.Step(reg, 3)
		m.colourClock()
		vcs.RIOT.QuickStep()
	} else {
		vcs.TIA.QuickStep(1)
		m.colourClock()
		vcs.TIA.QuickStep(2)
		m.colourClock()
		vcs.TIA.QuickStep(3)
		m.colourClock()
		if reg, ok := vcs.Mem.RIOT.ChipHasChanged(); ok {
			vcs.RIOT.Step(reg)
		} else {
			vcs.RIOT.QuickStep()
		}
	}
	vcs.Mem.Cart.Step(vcs.Clock)
	return nil
}

// runFrame runs until the program starts its next frame. It returns false if the 6507 jammed.
func (m *machine) runFrame() (bool, error) {
	m.frameEnded = false
	for !m.frameEnded {
		if err := m.vcs.CPU.ExecuteInstruction(m.cycle); err != nil {
			return false, err
		}
		if m.vcs.CPU.Jammed {
			return false, nil
		}
		if !m.started && m.bootLines > bootLines {
			return false, fmt.Errorf("no VSYNC in the first %d lines", bootLines)
		}
	}
	return true, nil
}

func run(romPath, scriptText, tvSpec string, pictureFrames map[int]bool) report {
	var out report
	steps, err := parseScript(scriptText)
	if err != nil {
		out.Error = err.Error()
		return out
	}
	tv, err := television.NewTelevision(tvSpec)
	if err != nil {
		out.Error = err.Error()
		return out
	}
	defer tv.End()
	tv.SetFPSLimit(false)
	prefs, err := preferences.NewPreferences()
	if err != nil {
		out.Error = err.Error()
		return out
	}
	// The same power-on state every time, whatever the user's own Gopher2600 preferences say.
	prefs.RandomState.Set(false)
	prefs.RandomPins.Set(false)
	vcs, err := hardware.NewVCS(environment.MainEmulation, tv, nil, prefs)
	if err != nil {
		out.Error = err.Error()
		return out
	}
	loader, err := cartridgeloader.NewLoaderFromFilename(romPath, "AUTO", "AUTO", nil, nil)
	if err != nil {
		out.Error = err.Error()
		return out
	}
	defer loader.Close()
	if err := vcs.AttachCartridge(loader, nil); err != nil {
		out.Error = err.Error()
		return out
	}
	if err := vcs.RIOT.Ports.Plug(plugging.PortLeft, controllers.NewStick); err != nil {
		out.Error = err.Error()
		return out
	}

	m := &machine{vcs: vcs, tv: tv}
	// start: run to the program's first VSYNC with the first step's controls held
	if err := applyControls(vcs, nil, steps[0].held); err != nil {
		out.Error = err.Error()
		return out
	}
	if ok, err := m.runFrame(); err != nil || !ok {
		out.Jammed = err == nil
		if err != nil {
			out.Error = err.Error()
		}
		return out
	}
	m.started = true
	m.current.reset()

	number := 0
	before := steps[0].held
	for _, current := range steps {
		err := applyControls(vcs, before, current.held)
		before = current.held
		if err != nil {
			out.Error = err.Error()
			return out
		}
		held := heldNames(current.held)
		for i := 0; i < current.frames; i++ {
			number++
			ok, err := m.runFrame()
			if err != nil {
				out.Error = err.Error()
				return out
			}
			if !ok {
				out.Jammed = true
				return out
			}
			f := &m.current
			summary := f.summary(pictureFrames[number])
			audio0, audio1 := vcs.TIA.Audio.Channel0.Registers, vcs.TIA.Audio.Channel1.Registers
			out.Frames = append(out.Frames, frameReport{
				Number:      number,
				Held:        held,
				Lines:       f.line,
				FromVSYNC:   m.endedVSYNC,
				RAM:         hex.EncodeToString(vcs.Mem.RAM.RAM),
				Audio:       [2][3]int{{int(audio0.Control), int(audio0.Freq), int(audio0.Volume)}, {int(audio1.Control), int(audio1.Freq), int(audio1.Volume)}},
				AudioVolume: f.peakVolume,
				Collisions:  hex.EncodeToString(f.collisions[:]),
				Picture:     summary.digest,
				FirstLine:   summary.firstLine,
				LineColours: summary.colours,
				LineOthers:  summary.others,
				Spot:        summary.spot,
				Pixels:      summary.pixels,
			})
			f.reset()
		}
	}
	return out
}

func main() {
	tv := flag.String("tv", "NTSC", "television: NTSC, PAL or PAL60")
	pictures := flag.String("pictures", "", "frames whose every visible line is printed, e.g. 10,20")
	flag.Usage = func() {
		fmt.Fprintf(os.Stderr, "usage: vcsprobe [-tv NTSC|PAL|PAL60] [-pictures N,M] ROM SCRIPT\n")
		flag.PrintDefaults()
	}
	flag.Parse()
	if flag.NArg() != 2 {
		flag.Usage()
		os.Exit(2)
	}
	pictureFrames := map[int]bool{}
	for _, item := range strings.Split(*pictures, ",") {
		if number, err := strconv.Atoi(strings.TrimSpace(item)); err == nil {
			pictureFrames[number] = true
		}
	}
	out := run(flag.Arg(0), flag.Arg(1), *tv, pictureFrames)
	if err := json.NewEncoder(os.Stdout).Encode(out); err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
	if out.Error != "" {
		os.Exit(1)
	}
}
