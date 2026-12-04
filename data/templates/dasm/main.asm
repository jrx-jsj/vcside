; {{NAME}} - made with VCSIDE
; Template: SPDX-License-Identifier: CC0-1.0 (public domain; your game, your licence)
; {{FORMAT}} cartridge, {{TV}} timing. Build: F7 (or Build > Build). Run: F5.

	processor 6502
	include "2600.h"

; ---- TV timing (scanlines) -------------------------------------------------
{{TVDEFS}}
; The timer values (TIM64T counts 64 cycles) that give those lines when each
; is written at the start of a line, as below: measured in Gopher2600, 262
; lines in all at 60 Hz and 312 at 50 Hz.
VBLANK_TIME   = [VBLANK_LINES*76-44]/64
OVERSCAN_TIME = [OVERSCAN_LINES*76+52]/64

; ---- RAM -------------------------------------------------------------------
	SEG.U Variables
	ORG $80
Frame   ds 1

; ---- Code ------------------------------------------------------------------
	SEG Code
	ORG {{ROM_START}}

Reset
	sei
	cld
	ldx #0
	txa
.clear
	dex
	txs
	pha
	bne .clear              ; clears RAM and TIA, S ends at $FF

StartFrame
	lda #2
	sta WSYNC               ; VSYNC from the start of a line
	sta VBLANK
	sta VSYNC
	sta WSYNC
	sta WSYNC
	sta WSYNC
	lda #0
	sta VSYNC

	lda #VBLANK_TIME        ; timer for the vertical blank
	sta TIM64T
	inc Frame
.vblank
	lda INTIM
	bne .vblank
	sta WSYNC
	sta VBLANK              ; A = 0: beam on

	clc                     ; adc adds the carry: from 0, the colours depend on Frame alone
	ldx #VISIBLE_LINES
	lda Frame
.kernel
	sta WSYNC               ; 3
	sta COLUBK              ; 3  one colour per line, scrolling down
	adc #1                  ; 2
	dex                     ; 2
	bne .kernel             ; 2/3

	lda #2
	sta VBLANK
	sta WSYNC               ; the timer from the start of a line
	lda #OVERSCAN_TIME
	sta TIM64T
.over
	lda INTIM
	bne .over
	jmp StartFrame

	ORG $FFFC
	.word Reset             ; RESET: where the 6507 starts at power on
	.word Reset             ; IRQ/BRK: a stray BRK starts again
