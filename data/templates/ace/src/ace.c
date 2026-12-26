/*
 * {{NAME}} - the ACE bus library (see include/ace.h).
 * Template: SPDX-License-Identifier: CC0-1.0 (public domain; your game, your licence)
 *
 * The 6507 fetches its instructions one byte per cycle from increasing addresses, so the
 * library knows the next address and waits for it. The bus itself is answered as a ROM
 * cartridge answers it: every byte given goes into a 4 KB image first, and whatever
 * cartridge address the 6507 puts on the bus gets the byte last given there; on a TIA, RIOT
 * or RAM address the ARM lets go of the data bus. A repeated read of an address (the dummy
 * read of a NOP, a read the 6507 makes again) gets the same byte.
 */
#include "ace.h"

static volatile uint16_t* address_in;
static volatile uint8_t* data_in;
static volatile uint8_t* data_out;
static volatile uint16_t* data_mode;
static uint16_t next_fetch;           /* the cartridge address the 6507 fetches next */
static uint16_t answered;             /* the address last answered: its byte is on the bus (a
                                         cartridge address), or the bus is let go (any other) */
static volatile uint8_t image[4096];  /* the byte last given at each cartridge address (volatile:
                                         the next byte's goes in after this byte is out) */

#define CARTRIDGE      0x1000         /* A12: the cartridge's addresses */
#define START          0x1000         /* where the 6507's code starts, after each JMP */
#define JUMP_BACK_FROM 0x1F00         /* past this, JMP $1000 before the next instruction */
#define READ_PORT      0x1FF0         /* ace_read stores A here, and the ARM reads it */
#define OVERBLANK_POLL 0x1FFF         /* the overblank program's last loop reads here ($FFFF),
                                         and next_fetch while it runs */
#define OVERBLANK_EXIT 0x00B3         /* the first address only its way out reads (JMP's operand) */

/* The address bus once it has settled: the same value read twice in a row, as the
 * firmware's own cartridges do. */
static inline uint16_t stable_address(void)
{
	uint16_t address = *address_in & 0x1FFF, again;
	while ((again = *address_in & 0x1FFF) != address)
		address = again;
	return address;
}

static inline void drive(uint8_t value)
{
	*data_out = value;
	*data_mode = 0x5555;
}

/* Answers the bus until the 6507 puts `target` there, and returns with nothing done for
 * it yet. Meanwhile every new address is answered from the image, or with the bus let go.
 * The address read is not always the one the 6507 is at, as seen on a UnoCart in a 7800.
 * Its lines do not all switch at once: A12 falls before the others change and rises after
 * them, so a cartridge address first reads as one outside it. And A12 reads low for a
 * moment at the start of every cycle, also while the 6507 stays at a cartridge address, as
 * it does for the rest of the line after STA WSYNC, waiting to fetch what follows. Each
 * time the bus is let go, as for any address outside the cartridge, and driven again from
 * the image once the cartridge address is back: a byte given only once would be lost
 * there. Inline in every byte: the byte must be on the bus before the end of the 6507's
 * cycle, so the sooner the address is seen, the more time the caller has between two
 * calls. */
static inline void serve_until(uint16_t target)
{
	uint16_t address, last = answered;
	while ((address = stable_address()) != target) {
		if (address == last) continue;
		last = address;
		if (address & CARTRIDGE) drive(image[address & 0xFFF]);
		else *data_mode = 0;
	}
	answered = target;
}

static inline void feed(uint8_t value)
{
	uint16_t target = next_fetch;
	image[target & 0xFFF] = value;
	serve_until(target);
	drive(value);
	next_fetch = (uint16_t)(target + 1);
}

/* Room for an instruction of `bytes` bytes before the end of the 4 KB window. While the
 * overblank runs, next_fetch is past it too, so the first instruction after it goes
 * through ace_jmp, which ends the overblank. */
static void room(int bytes)
{
	if (next_fetch + bytes > JUMP_BACK_FROM) ace_jmp();
}

/* Takes the 6507 over. Until this call the 6507 runs the cartridge menu's loading routine
 * from its own RAM, so main() may set up whatever it needs first. The firmware then reboots
 * the console into this cartridge: it serves its menu again until the menu, from the
 * 6507's RAM, says it is ready (a write to $1FE6), and returns. The 6507 then runs two
 * WSYNCs and JMP ($FFFC): it reads the reset vector at least a line later (about 64
 * microseconds), and the loop below must already be there to answer it with $1000. In
 * Gopher2600 the reboot is a stub and the 6507 starts at the reset vector.
 * Until then the cartridge is a 4 KB ROM: the reset vector, and BIT $24 everywhere else up
 * to nine NOPs and JMP $1000 at its end. Should the 6507 be anywhere else in it, it runs
 * BIT $24 (two bytes, three cycles) to the NOPs, where it falls into step whatever byte
 * it started on, and the JMP takes it to $1000 too. */
void ace_start(void)
{
	const AceArguments* arguments = ACE_ARGUMENTS;
	address_in = arguments->address_in;
	data_in = arguments->data_in;
	data_out = arguments->data_out;
	data_mode = arguments->data_mode;
	for (int i = 0; i < 0xFF0; i++) image[i] = 0x24;           /* BIT $24 */
	for (int i = 0xFF0; i < 0xFF9; i++) image[i] = 0xEA;       /* NOP */
	static const uint8_t end[] = {
		0x4C, START & 0xFF, START >> 8,                        /* $1FF9: JMP $1000 */
		START & 0xFF, START >> 8,                              /* $1FFC: the reset vector */
		START & 0xFF, START >> 8,                              /* $1FFE: the BRK vector */
	};
	for (unsigned i = 0; i < sizeof end; i++) image[0xFF9 + i] = end[i];
	arguments->reboot_into_cartridge();  /* returns with interrupts on */
	__asm volatile("cpsid i");    /* no interrupts from here on: they would miss bus cycles */
	/* The 6507 goes to $1000 after the vector's high byte or the JMP's: there next_fetch
	 * waits for it. */
	uint16_t address, last = 0xFFFF;  /* no address yet */
	do {
		address = stable_address();
		if (address == last) continue;
		last = address;
		if (address & CARTRIDGE) drive(image[address & 0xFFF]);
		else *data_mode = 0;
	} while (address != 0x1FFD && address != 0x1FFB);
	answered = address;
	next_fetch = START;
}

void ace_jmp(void)
{
	if (next_fetch == OVERBLANK_POLL) {   /* the overblank's end takes the 6507 to $1000 */
		ace_overblank_end();
		return;
	}
	feed(0x4C);
	feed(START & 0xFF);
	feed(START >> 8);
	next_fetch = START;
}

void ace_lda(uint8_t value)
{
	room(2);
	feed(0xA9);
	feed(value);
}

void ace_sta(uint8_t address)
{
	room(2);
	feed(0x85);
	feed(address);
}

void ace_write(uint8_t address, uint8_t value)
{
	room(4);
	feed(0xA9);
	feed(value);
	feed(0x85);
	feed(address);
}

void ace_wsync(void)
{
	ace_sta(WSYNC);
}

void ace_nops(int count)
{
	while (count-- > 0) {
		room(1);
		feed(0xEA);
	}
}

void ace_code(const uint8_t* bytes, int count)
{
	room(count);
	while (count-- > 0) feed(*bytes++);
}

uint8_t ace_read(uint16_t address)
{
	room(7);
	if (address < 0x100) {
		feed(0xA5);                   /* LDA zero page */
		feed((uint8_t)address);
	} else {
		feed(0xAD);                   /* LDA absolute */
		feed((uint8_t)address);
		feed((uint8_t)(address >> 8));
	}
	feed(0x8D);                       /* STA $1FF0 */
	feed(READ_PORT & 0xFF);
	feed(READ_PORT >> 8);
	/* The write cycle: the 6507 drives the bus. The last sample may be taken after the
	 * address has changed, so the one before it is the value. The 6507 fetches its next
	 * instruction right after it, sooner than the caller could get to its next call, so
	 * the loop answers that fetch itself with a NOP: its second cycle reads the address
	 * after it, where the caller's next instruction then waits with time to spare. */
	uint16_t nop = next_fetch;
	image[nop & 0xFFF] = 0xEA;
	serve_until(READ_PORT);
	*data_mode = 0;
	*data_out = 0xEA;
	uint8_t value = *data_in, previous = value;
	while ((*address_in & 0x1FFF) == READ_PORT) {
		previous = value;
		value = *data_in;
	}
	*data_mode = 0x5555;              /* NOP */
	answered = nop;
	next_fetch = (uint16_t)(nop + 1);
	return previous;
}

/* The overblank program, at $80 of the 6507's RAM. Line 0 plays the low nibble of $E0;
 * then 31 pairs of lines play the low and the high nibble of $E0-$FE. VSYNC is on from
 * line 29 (the first line of pair 17) to line 32 (the second line of pair 16), about where
 * the ELF loaders' program has it: the 29 lines before it end the last frame (with the
 * kernel's last ones, the overscan) and the 30 after it start the next (with the kernel's
 * first ones, the vertical blank), so the picture sits where a TV expects it. 63 WSYNCs
 * in all. Then it reads $FFFF until it gets 0, as the ELF loaders' program does: the ARM
 * answers once it is ready for the kernel, and until then nobody drives the bus, which
 * keeps the $FF of the address just read. */
static const uint8_t overblank_program[] = {
	0xA0, 0x00,             /* $80        ldy #0          */
	0xA5, 0xE0,             /* $82        lda $E0         */
	0x85, 0x02,             /* $84        sta WSYNC       line 0 */
	0x85, 0x19,             /* $86        sta AUDV0       */
	0xA2, 0x1F,             /* $88        ldx #31         */
	0x85, 0x02,             /* $8A pair:  sta WSYNC       line 2(31 - x) + 1 */
	0xE0, 0x11,             /* $8C        cpx #17         */
	0xD0, 0x04,             /* $8E        bne sample      */
	0xA9, 0x02,             /* $90        lda #2          */
	0x85, 0x00,             /* $92        sta VSYNC       line 29: on */
	0xB9, 0xE0, 0x00,       /* $94 sample: lda $00E0,y    */
	0x85, 0x19,             /* $97        sta AUDV0       low nibble */
	0x4A, 0x4A, 0x4A, 0x4A, /* $99        lsr (4 times)   */
	0xC8,                   /* $9D        iny             */
	0x85, 0x02,             /* $9E        sta WSYNC       line 2(31 - x) + 2 */
	0x85, 0x19,             /* $A0        sta AUDV0       high nibble */
	0xE0, 0x10,             /* $A2        cpx #16         */
	0xD0, 0x04,             /* $A4        bne next        */
	0xA9, 0x00,             /* $A6        lda #0          */
	0x85, 0x00,             /* $A8        sta VSYNC       line 32: off */
	0xCA,                   /* $AA next:  dex             */
	0xD0, 0xDD,             /* $AB        bne pair        */
	0xAD, 0xFF, 0xFF,       /* $AD wait:  lda $FFFF       0 once the ARM is ready */
	0xD0, 0xFB,             /* $B0        bne wait        (taken, it also reads $B2) */
	0x4C, 0x00, 0x10,       /* $B2        jmp $1000       back to the ARM */
};

void ace_leave(void)
{
	room(3);
	feed(0x6C);                       /* JMP ($FFFC): the next two reads are the vector, */
	feed(0xFC);                       /* which the firmware's menu answers once main has */
	feed(0xFF);                       /* returned non-zero */
}

void ace_overblank_load(void)
{
	for (unsigned i = 0; i < sizeof overblank_program; i++)
		ace_write((uint8_t)(0x80 + i), overblank_program[i]);
}

void ace_overblank_start(void)
{
	room(3);
	feed(0x4C);                       /* JMP $0080 */
	feed(0x80);
	feed(0x00);
	/* the 6507 now runs the overblank program from its RAM, and the RIOT drives the bus */
	serve_until(0x0080);
	*data_mode = 0;
	next_fetch = OVERBLANK_POLL;      /* where the program waits for the ARM */
}

/* Answers the overblank program's last loop with 0 and returns once the 6507 is on its way
 * to $1000: at $B3, JMP's operand, which only the way out reads. The 6507 is then two
 * cycles from $1000, and the next call is already waiting there when it arrives. Had the
 * 0 come too late in its cycle, the loop reads $FFFF again and gets it then. Any other
 * call that comes first (the first vcsLib call of an ELF game, after its set-up) ends the
 * overblank the same way, through room() or ace_jmp. */
void ace_overblank_end(void)
{
	image[OVERBLANK_POLL & 0xFFF] = 0x00;
	serve_until(OVERBLANK_EXIT);
	*data_mode = 0;
	next_fetch = START;
}
