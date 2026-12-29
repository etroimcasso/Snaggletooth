# Project manifest

`project.snagifest` is the manifest at the root of a source tree the [cartridge disassembler](snes-disassembler.md) writes: the one file that says which image the tree is of, which files make it up and which bytes of the image each produces, where the trace began and where it stopped. Seven of its line kinds are read back on the next run — which is how a person directs the trace and how a name a person gives a file survives — and what each run found is kept beside it in the tree's [run records](run-record.md), so a finding outlives the run that made it.

> **Status.** The disassembler writes the manifest and reads it back on the next
> run; `snes_verify` executes it — assembles every file it names, places the
> bytes where it says, and reports the difference from the image. Thirty-one
> real cartridges' trees verify byte-identical through it. It also carries what
> the traced code reaches: a line per hardware register access, a line per DMA
> transfer a channel was set up for, and a line per routine with what it calls
> and what it drives. Run on the machine, it records the destinations the
> indirect jumps took, and traces from them, every place the CPU arrived that no
> instruction named — a return to an address the code put on the stack — and
> traces from those too, every range of bytes the transfer engines moved —
> where from, where to, how many, and from which instruction — and lifts every
> such range that begins in the image into a file of its own, recorded as an
> `asset` line — a tile sheet, a palette, a tilemap, an OAM table or an HDMA
> table in the editable form the path's extension names, where the run's facts
> allow one — where every range landed on the other side of the port, what the
> PPU used that memory as and at what depth, how every HDMA table was walked,
> the previews written beside a file the run could not turn into a source,
> every sample the DSP was told to play with the listening copy written of it,
> and the direct register and the data bank the run saw at every site it executed. Read for what every path proves, it records the direct
> register, the data bank and the stack pointer at every label where something
> is proven, and the destinations of every jump through a table the bytes
> bound, and traces from those too. A second run runs every routine that built
> what the run carried once for each value every path bounds its index to —
> in a register at its entry, or loaded from work RAM and bounded inside — and
> records what each value built and the files it was built from.

---

## Contents

- [1. Form](#1-form)
- [2. Lines](#2-lines)
  - [2.1 The image](#21-the-image)
  - [2.2 Files](#22-files)
  - [2.3 The sound program](#23-the-sound-program)
  - [2.4 Entries](#24-entries)
  - [2.5 Stops, warnings and notes](#25-stops-warnings-and-notes)
  - [2.6 What the code reaches](#26-what-the-code-reaches)
  - [2.7 What a run reached](#27-what-a-run-reached)
  - [2.8 Routines](#28-routines)
  - [2.9 What every path proves](#29-what-every-path-proves)
  - [2.10 What the bytes derive](#210-what-the-bytes-derive)
  - [2.11 What a run moved](#211-what-a-run-moved)
  - [2.12 Assets](#212-assets)
  - [2.13 Where the CPU arrived](#213-where-the-cpu-arrived)
  - [2.14 What a run saw](#214-what-a-run-saw)
  - [2.15 Where a staged range came from](#215-where-a-staged-range-came-from)
  - [2.16 What the CPU streamed](#216-what-the-cpu-streamed)
  - [2.17 Where a transfer landed](#217-where-a-transfer-landed)
  - [2.18 How a table was walked](#218-how-a-table-was-walked)
  - [2.19 Previews](#219-previews)
  - [2.20 Samples](#220-samples)
  - [2.21 What the toolkit ran](#221-what-the-toolkit-ran)
- [3. What is read back](#3-what-is-read-back)
- [4. Stability](#4-stability)
- [See also](#see-also)

## 1. Form

A manifest is UTF-8 text, one line per fact:

```
<kind> <field> <field> …    ; comment
```

The first word names the kind of line; the fields follow, separated by spaces or tabs. A field with spaces in it is written in double quotes. A semicolon begins a comment that runs to the end of the line, and a blank line is nothing. The disassembler pads kinds to one column, which is layout and carries no meaning.

Addresses are written in the 65816 dialect's long form, `$BB:XXXX`, and the sound program's in the SPC700 dialect's, `$XXXX`. An image offset is `$` and six hexadecimal digits. A count is decimal.

A manifest as the disassembler writes one, for a two-bank cartridge whose reset code blanks the screen, sets up two transfers and calls a routine in the second bank:

```
image    65536
map      LoROM
save     0
chip     none
title    "FACTS DEMO CARTRIDGE"
checksum $EDCB $1234

file     bank_00.asm 65816 $00:8000 $00:FFFF
file     bank_01.asm 65816 $01:8000 $01:FFFF

entry    $00:8000 reset e=1 m=8 x=8
entry    $00:8300 nmi_native e=0 m=? x=?

warning  bank_00.asm $00:8300 cannot be read: LDA # under an accumulator width the trace does not know

access   $00:8006 INIDISP Display write $8F
access   $00:8009 RDNMI Interrupt read none
access   $00:8017 BBAD0 DmaChannel write $04
access   $00:8017 A1T0L DmaChannel write $00
access   $00:8024 MDMAEN DmaControl write $01
access   $01:8002 BBAD2 DmaChannel write $22

dma      $00:8017 channel 0 to-register $00:2104 OAMDATA Oam source $7F:0000 increment bytes none start $01 from $00:8024
dma      $01:8002 channel 2 direction-unknown $00:2122 CGDATA Cgram source none none bytes none start none from none

routine  $00:8000 reset lines 26 bytes 66 calls sub_018000 reaches Display,Vram,Oam,Interrupt,DmaControl,DmaChannel through Cgram,DmaChannel
routine  $01:8000 sub_018000 lines 3 bytes 6 calls none reaches Cgram,DmaChannel through none
```

A cartridge that uploads a sound program at boot also carries the `sound` and `block` lines of [2.3](#23-the-sound-program), and one whose trace meets a target the bytes do not name carries the `stop` lines of [2.5](#25-stops-warnings-and-notes).

## 2. Lines

### 2.1 The image

```
image    <bytes>
map      LoROM | HiROM | ExHiROM
save     <bytes>
chip     <name>
title    "<text>"
checksum $XXXX $XXXX
```

`image` is the image's size in bytes, and `checksum` its header checksum and complement, as the header carries them. Together they name the image the manifest was written for. `map`, `save` and `chip` are the [board](snes-cartridge.md#the-board) the header declares — the map, the save in bytes with `0` for none, and the coprocessor beside the ROM — which every reader of the tree places an address on, and `title` the header's title, with anything outside printable ASCII removed. `chip` is one word per `Coprocessor`:

| `chip` | The chip |
|---|---|
| `none` | no coprocessor |
| `DSP` | a DSP-1 to DSP-4 |
| `SuperFX` | the SuperFX family |
| `OBC1` | the OBC1 |
| `SA-1` | the SA-1 |
| `S-DD1` | the S-DD1 |
| `S-RTC` | the S-RTC |
| `other` | the Super Game Boy and Satellaview hardware |
| `SPC7110` | the SPC7110 |
| `ST010` | the ST010 and ST011 |
| `ST018` | the ST018 |
| `CX4` | the Cx4 |
| `unknown` | a chipset code the header layout does not list |

The `chip_half` cartridge from [`tools/examples/`](../tools/examples/README.md), one bank whose header names a DSP and no save, opens its manifest so:

```
image    32768
map      LoROM
save     0
chip     DSP
title    "AAAAAAAAAAAAAAAAAAAAA"
checksum $EDCB $1234
```

A manifest without `save` and `chip` names a plain board whose map's whole window is the save's — every window the save's, every lower half the image — and a tree written without them renders and verifies on that board.

### 2.2 Files

```
file     <path> 65816 <first> <last>
```

One line per source file, in image order. The file holds the bytes from `first` to `last`, both inclusive, under one `ORG` — save any range the sound program takes, which the file marks with a comment and an `ORG` past it. Both addresses lie in one bank, and the range reads consecutive image bytes under the map, so `first`'s offset places the whole file. The path is relative to the manifest and has no spaces.

### 2.3 The sound program

```
sound    <path> SPC700 entry <address>
block    <path> <address> <length> at <offset>
block    <path> <address> <length> unplaced
```

`sound` names the file the sound program is written to and the address the audio CPU starts it at. Each `block` is a run of bytes the cartridge sent, at the audio address it was sent to, `length` bytes long. A block the image holds at exactly one place is `at` that image offset, and its bank's file leaves those bytes to the sound program's file; a block the image does not hold as it is, or holds at more than one place, is `unplaced`, and its bank keeps the bytes. A manifest has these lines only when a sound program was captured.

### 2.4 Entries

```
entry    <address> <name> e=<0|1> m=<8|16|?> x=<8|16|?>
```

An address the trace started from, the label it carries, and the mode execution arrives in: `e=1` is emulation mode, which fixes both widths at eight; `e=0` is native mode, with the accumulator width `m` and the index width `x` each eight, sixteen, or `?` for a width the trace does not know and must not guess. The vectors are written first, each in the mode the CPU takes it in — the emulation-mode set, reset among them, `e=1 m=8 x=8`; the native set `e=0 m=? x=?`, since the image cannot say what widths the interrupted code had — then every entry a person added. A vector's entry is written where the tree places its handler; a person's is written as they gave it, in the bank they say the CPU enters in, which is where [what every path proves](#29-what-every-path-proves) begins, and the trace places it to start from it.

### 2.5 Stops, warnings and notes

```
stop     <address> <reason>
warning  <path> <text>
note     <text>
```

A `stop` is an address whose successors the bytes do not name — a jump or a call through a table or a pointer, or one into memory that is not the image — with the instruction and the reason; a person answers it with an `entry`. A `warning` is a listing's own warning, prefixed with the file it heads: an address two paths read two ways, an operand no width settles. A `note` is what the run could not do at all: no sound program within the boot's time, an entry that lies in no file, a `file` line that does not read consecutive bytes. The notes stand in the order they were made. The destinations the bytes derive that the tree cannot trace (§2.10) are said once the trace and the analysis are done, in the order of the `derived` lines. What the runs said as they played stands where the run's notes are made, before the trace's: each record's, in the order of the records, then this run's, a note an earlier run already said not said again. What the toolkit's runs of the routines said stands after the notes of the plan (§2.21), the records' first in the same way.

### 2.6 What the code reaches

```
access   <address> <register> <class> read | write | read-write   $XX | none
dma      <address> channel <n> <direction> <register address> <register> <class>
                   source <address> increment | decrement | fixed bytes <n>
                   start | start-hdma <mask> from <address>
```

An `access` is one instruction reaching one hardware register: where the instruction is, the register's name and [class](65816-disassembler.md#hardware-registers), whether it reads the register, writes it or both, and the byte it wrote where the bytes say what that was. An instruction whose register is sixteen bits wide reaches two registers and has a line for each.

A `dma` is a transfer a channel was set up for: the channel, which way it moves bytes (`to-register`, `from-register`, or `direction-unknown`), the B-bus register it reaches — the address the channel's `BBAD` names, with that register's own name and class — the A-bus address it moves from and how that address steps from one byte to the next as the channel's `DMAP` says, `increment`, `decrement`, or `fixed`, a fill from one byte; after `bytes`, the count the channel's `DAS` was written with, which for a general-purpose transfer is how many bytes it moves, zero standing for 65536; and the write that started it — the mask, from `MDMAEN` as `start` or from `HDMAEN` as `start-hdma`, and after `from` the instruction that wrote it. The first address is where the channel's `BBAD` was written, or its `DMAP` where `BBAD` was not, or the first of its registers written for this transfer. An HDMA channel takes its counts from its table and the engine writes `DAS` itself, so a `start-hdma` line's count is what the code happened to write there, not a length.

One line per start. The registers a channel holds are what its last writes left, so a channel set up and started three times in one stretch of straight-line code is three lines, each with the registers as they stood when its start was written — a second start that rewrote only the source and the count is a transfer to the same destination, and one that rewrote nothing is the same transfer again, under the same first address; a channel whose direction or destination was written after its last start, or never started before the code branches, is a line whose start is `none`. A channel started with neither its direction nor its destination known in that stretch has no line, since the line could say nothing but the start; one that had only its source or count rewritten and was not started is not a transfer of that stretch either.

Every field is present on every line. `none` is a field the bytes did not say, which is a fact about the cartridge rather than a gap in the format: a value is written only where every path into the instruction proves it — the instruction immediately before loaded it as an immediate, the instruction is `STZ` and carries its own zero, or a load however far back settled it and nothing since touched the register (see [2.9](#29-what-every-path-proves)) — and a register written with a value the bytes do not say is unknown from then on, so a channel configured from a table says `none` rather than the value an earlier set-up left.

A routine that blanks the screen and sends a sprite table, and the lines it produces:

```
access   $00:8006 INIDISP Display write $8F
access   $00:8009 RDNMI Interrupt read none
access   $00:800C DMAP0 DmaChannel write $00
access   $00:8011 OAMADDL Oam write $00
access   $00:8011 OAMADDH Oam write $00
access   $00:8017 BBAD0 DmaChannel write $04
access   $00:8017 A1T0L DmaChannel write $00
access   $00:801D A1T0H DmaChannel write $00
access   $00:801D A1B0 DmaChannel write $7F
access   $00:8024 MDMAEN DmaControl write $01

dma      $00:8017 channel 0 to-register $00:2104 OAMDATA Oam source $7F:0000 increment bytes none start $01 from $00:8024
```

`$00:8011`, `$00:8017` and `$00:801D` are each one instruction under a sixteen-bit accumulator, so each has two lines: `STZ !$2102` clears both halves of the OAM address, and `STA !$4301` writes `$04` to the channel's B-bus address and `$00` to the low byte of its source. `$04` in `BBAD0` is what makes the destination `OAMDATA`, the three source bytes together make `$7F:0000`, `$00` in `DMAP0` steps the address up, nothing wrote the count, and the write at `$00:8024` started it.

### 2.7 What a run reached

```
reached  <address> <name> e=<0|1> m=<8|16|?> x=<8|16|?> from <address>
```

A destination the cartridge, run on the machine, was seen to take through a jump or a call whose target the bytes do not name — `JMP (!abs)`, `JMP (!abs,X)`, `JML [!abs]` and `JSR (!abs,X)` — with the mode it arrived in and the instruction that took it. It is an entry the trace starts from, exactly as an `entry` line is, and the vectors and entries come first: a vector or a person's `entry` naming the same address gives it its name, which the `reached` line then carries. The name is otherwise `sub_` when anything calls the address — a sighting, a derived destination or an instruction the trace decoded — and `loc_` otherwise, with the address. Both addresses are written as the CPU ran them, in the bank it ran in: a cartridge that dispatches through a mirror bank has its `reached` lines in that bank, the trace places the destination to start from it, so the label is the placed address's, and [what every path proves](#29-what-every-path-proves) at the destination begins in the bank the CPU arrived in.

A cartridge that dispatches through a table, run for one second of its clock:

```
entry    $00:8000 reset e=1 m=8 x=8

reached  $00:8240 loc_008240 e=0 m=8 x=8 from $00:800B
reached  $00:8220 loc_008220 e=0 m=8 x=8 from $00:8245

stop     $00:800B `JMP (!$8100,X)`: the target is computed at run time; add an entry for each destination
stop     $00:8245 `JMP (!$8100)`: the target is computed at run time; add an entry for each destination
```

The `stop` lines stay: they are what the bytes say, and the `reached` lines beside them are what the run saw. A run sees only what it exercised, so a jump the run never took has a `stop` and no `reached`, and a person's `entry` is still the way to name a destination the run did not.

### 2.8 Routines

```
routine  <address> <label> lines <n> bytes <n> calls <label,…> | none
         reaches <class,…> | none  through <class,…> | none
```

A routine is the code execution reaches from a label by falling through, branching and jumping, without passing a return or a halt and without entering the routine a call names: the call is an edge, and execution resumes after it. A jump or a call whose target the bytes do not name ends it, as it ends the trace. Every entry, every target a run reached, and every label a call names is a routine; a label only branches and jumps reach is inside the routines that reach it, so a routine that falls through into the next label's code, or jumps into it, holds those lines too, and a line two routines reach is in both.

`lines` and `bytes` count what the routine holds. `calls` names the routines its call instructions name, each once, in address order. `reaches` is its role: the [classes](65816-disassembler.md#hardware-registers) of the registers its own lines reach and of the transfers its own lines set up, in the table's order. `through` is what its calls reach, followed through every routine they call in turn — so a routine that only calls others has `reaches none` and a `through` that says what the calls were for. Each list is one field, its names joined by commas, and an empty list is `none`.

The cartridge of [1](#1-form), whose reset code drives the screen and two transfers itself and calls into the second bank for a third:

```
routine  $00:8000 reset lines 26 bytes 66 calls sub_018000 reaches Display,Vram,Oam,Interrupt,DmaControl,DmaChannel through Cgram,DmaChannel
routine  $01:8000 sub_018000 lines 3 bytes 6 calls none reaches Cgram,DmaChannel through none
```

`Oam` and `Vram` are in reset's own role through its transfers — the channel registers it writes are `DmaChannel`, and where it points them is what the transfers reach — and `Cgram` is in its role through the call alone.

### 2.9 What every path proves

```
state    <address> D=<value> DBR=<value> S=<value>
```

A `state` is what the code proves about three registers at a label, before the instruction there runs: the direct register, the data bank register and the stack pointer. Each field is the value — `$XXXX`, or `$XX` for the bank — where every path into the label proves the same one; `?` where some path proves nothing; and two or more values joined by `|` where different paths prove different ones, which is a disagreement the code carries and the line reports rather than settles. A label at which nothing is proven has no line.

A value is proven by an immediate, or by a transfer of a register whose value is proven, and by nothing else. `LDA #$0000` then `TCD` proves the direct register; `LDX #$1FFF` then `TXS` proves the stack pointer; `PHK` then `PLB` proves the data bank to be the program bank, and `PEA $7E7E` then `PLB` twice proves it `$7E`. A value pulled from the stack is proven only when the push that put it there is on the same straight path, with no call and no store the stack could be under between them. A value loaded from memory is proven only when the memory is the image. The reset vector begins with the direct register and the data bank both zero, which the chip clears on reset, and nothing else proven; an interrupt vector and an entry a person added begin with nothing proven beyond the program bank, below; a target a run [reached](#27-what-a-run-reached) or the bytes [derived](#210-what-the-bytes-derive), and a place the CPU [arrived](#213-where-the-cpu-arrived), begins with what the site that took the CPU there proves.

A call carries the caller's values into the routine it names. What comes back is what every return of that routine proves — except a register the routine and everything it calls never write, which comes back as it went in. A call whose target the bytes do not name, a `BRK` or `COP`, and a routine that reaches a jump the bytes do not name bring nothing back but the program bank, since whatever returns returns to the bank it was called from. A hardware interrupt is not a path: its handler's own paths begin at its vector, and what the handler does to the registers between two of the program's instructions is the handler's to restore, as the program itself assumes.

The program bank is the bank the CPU runs the instruction in, which is the bank the tree places it in only when the program does not run through a mirror: a cartridge whose code runs in bank `$80` pushes `$80` with `PHK`, and the data bank it proves from that is `$80`. Where a mirror and its home read different memory below `$8000` — under HiROM `$00:2100` is a register and `$C0:2100` the image — a proven data bank names what the CPU's bank names, and a bank that mirrors the image reads the image where the map says and the system area where it says. The program bank begins as the reset vector's, zero; an interrupt vector's handler begins in zero too, since the chip clears the bank to take the interrupt; an entry a person added begins in the bank of the address they wrote; a long jump or call takes its operand's bank; a destination a run [reached](#27-what-a-run-reached), a place the CPU [arrived](#213-where-the-cpu-arrived) and a target the bytes [derived](#210-what-the-bytes-derive) begin in the bank the CPU arrived in, which their lines carry; a fall-through, a branch and a jump within the bank keep it; and a call brings the caller's bank back, since a routine returns to the bank it was called from. Two paths that run one instruction in two banks are two values, reported as any other disagreement is.

The value proven at a site is also what the `access` lines of [2.6](#26-what-the-code-reaches) carry: a register written from a value every path proves has that value, whether the load was the instruction before or twenty instructions and a call earlier, and a direct-page operand under a proven direct register reaches the register it lands on.

A cartridge whose reset code sets the stack pointer, sets the direct register to the DMA channels, calls a routine that keeps it, sets it back to zero, proves the data bank twice over, and dispatches through a table two of whose targets set the direct register apart and meet, and one of whose targets calls the same routine again:

```
state    $00:8000 D=$0000 DBR=$00 S=?
state    $00:802A D=$0000 DBR=$7E S=$1FFF
state    $00:8100 D=$0000|$0100|$0200|$4300 DBR=$00 S=$1FFD
state    $00:8380 D=$0100|$0200 DBR=$00 S=$1FFF
state    $00:8390 D=$0000 DBR=$00 S=$1FFF
```

At `$00:8000` the reset vector's own facts and nothing else; at `$00:802A` the data bank `PEA $7E7E`/`PLB`/`PLB` left; inside the routine at `$00:8100` the direct registers its two callers bring — `$4300` from the reset code, three values from the second call — and a stack pointer two bytes down; at `$00:8380` two paths carrying different direct registers, reported as both; at `$00:8390` five paths agreeing.

### 2.10 What the bytes derive

```
derived  <address> <name> e=<0|1> m=<8|16|?> x=<8|16|?> from <address> via <address>
```

A destination the bytes prove a jump or a call through a pointer takes: the pointer lies in the image, and the index that selects it — for `JMP (!abs,X)` and `JSR (!abs,X)` — is bounded on every path into the jump by a comparison against an immediate followed by a branch on the carry (`CMP #n` and `BCS`, or `CPX #n` and `BCC`), or by a mask (`AND #mask`), whose bound carries through the arithmetic between it and the jump (`ASL`, `TAX`). Every value the index can take selects one pointer, and each is a `derived` line: the target, its label, the mode the jump carries in, the site, and after `via` the address the pointer was read from. A pointer outside the image, or an index nothing bounds, derives nothing. `JMP (!abs)` and `JML [!abs]` read a pointer that is a value in memory rather than a slot of a table, and derive nothing either; the [run](#27-what-a-run-reached) answers them.

A `derived` line is an entry the trace starts from, exactly as a `reached` line is, and is named the same way (§2.7). The two kinds are kept apart because they say different things — `reached` that a run saw the destination taken, `derived` that the bytes prove it can be — and a destination both saw has both lines. A jump every one of whose destinations is derived is not a stop, and has no `stop` line; a jump the bytes bound but whose pointers lie outside the image keeps its `stop`. The target and the pointer are written in the bank the CPU runs the jump in — the program bank [every path proves](#29-what-every-path-proves) there — and the trace places the target to start from it, so the label is the placed address's. A destination the tree cannot trace — one outside the image, in a LoROM bank's repeated lower half, or in no file — is a `note` and no line: one a `derived` line read back names, or one the last turn of the trace and the analysis derives, said once, the notes in the order of the `derived` lines. One only an earlier turn derived, from a reading a later turn replaces, is not said, since no line keeps it for the next run over the tree to read back.

The same cartridge's reset code masks a value nothing knows to three bits, doubles it, and dispatches through an eight-entry table at `$00:8200`:

```
derived  $00:8300 loc_008300 e=0 m=8 x=16 from $00:8033 via $00:8200
derived  $00:8310 loc_008310 e=0 m=8 x=16 from $00:8033 via $00:8202
derived  $00:8320 loc_008320 e=0 m=8 x=16 from $00:8033 via $00:8204
derived  $00:8330 loc_008330 e=0 m=8 x=16 from $00:8033 via $00:8206
derived  $00:8340 loc_008340 e=0 m=8 x=16 from $00:8033 via $00:8208
derived  $00:8350 loc_008350 e=0 m=8 x=16 from $00:8033 via $00:820A
derived  $00:8360 loc_008360 e=0 m=8 x=16 from $00:8033 via $00:820C
derived  $00:8370 loc_008370 e=0 m=8 x=16 from $00:8033 via $00:820E
```

Eight slots, eight pointers, eight destinations, each traced from; the jump at `$00:8033` has no `stop` line. The cartridge's third table, indexed by a value nothing bounds, derives nothing and keeps its `stop`.

### 2.11 What a run moved

```
moved    <address> channel <n> to-register | from-register <register address> <register> <class>
                   memory <address> increment | decrement | fixed bytes <n>
                   as dma | table | indirect times <n>
```

One contiguous range of bytes one channel moved under one trigger, as the transfer engine performed it while the cartridge ran on the machine. The first address is the instruction that started it: the write to `MDMAEN` for a general-purpose transfer, the write to `HDMAEN` that enabled the channel for a table and the blocks it points at. Then the channel; which way the bytes went — `to-register` from memory to the B bus, `from-register` back into memory; the B-bus register the channel's `BBAD` named, with its name and [class](65816-disassembler.md#hardware-registers), or `none none` where no register has that address; after `memory`, the A-bus address the range began at, and how the address stepped from one byte to the next — `increment`, `decrement`, or `fixed`, a fill from one byte, which is not a range of anything; after `bytes`, how many; after `as`, what the range was to the engine — `dma`, a general-purpose transfer; `table`, an HDMA channel's table as one frame walked it, its line counts, a direct table's inline values and an indirect table's pointers, from the table's start to where the walk stopped — the `$00` that ends it, and not the byte or two the engine reads after an indirect table's `$00`, which are whatever the image holds next; `indirect`, the block one indirect entry pointed at — and after `times`, how many sightings of exactly this range the run made.

A pattern that reaches a second register is implied by the count: a pair of registers takes two bytes a unit, and the line names the first. A range is recorded wherever its memory address lies — in the image, in work RAM, anywhere the engine addressed — since the engine moved it and nothing here needs to read it. Both addresses are the machine's: the site is where the CPU executed, and the memory address is what the engine drove, so code and data reached through a mirror bank are named by the mirror, while the tree's files are named by the bank the same bytes are placed at (see [SNES cartridge](snes-cartridge.md)). A range closes at a new trigger for its channel, at the start of a frame for the HDMA engine's, at a break in the step, and at the end of the run, so a walk the run's end cut short is a range of its own with the bytes it had read.

A cartridge that moves bytes every way the engines can, run for one second of its clock:

```
moved    $00:8025 channel 0 to-register $00:2118 VMDATAL Vram memory $00:9000 increment bytes 32 as dma times 1
moved    $00:8043 channel 0 to-register $00:2118 VMDATAL Vram memory $00:9100 fixed bytes 64 as dma times 1
moved    $00:806B channel 1 from-register $00:2139 VMDATALREAD Vram memory $7E:0300 increment bytes 16 as dma times 1
moved    $00:80B6 channel 2 to-register $00:2122 CGDATA Cgram memory $00:920F decrement bytes 16 as dma times 1
moved    $00:80B6 channel 3 to-register $00:2150 none none memory $00:9400 increment bytes 8 as dma times 1
moved    $00:80F7 channel 4 to-register $00:2100 INIDISP Display memory $00:9500 increment bytes 5 as table times 60
moved    $00:80F7 channel 5 to-register $00:2121 CGADD Cgram memory $00:9510 increment bytes 7 as table times 60
moved    $00:80F7 channel 5 to-register $00:2121 CGADD Cgram memory $00:9520 increment bytes 2 as indirect times 60
moved    $00:80F7 channel 5 to-register $00:2121 CGADD Cgram memory $00:9522 increment bytes 2 as indirect times 60
moved    $00:8128 channel 6 to-register $00:2100 INIDISP Display memory $7E:0400 increment bytes 129 as table times 59
moved    $00:8128 channel 6 to-register $00:2100 INIDISP Display memory $7E:0400 increment bytes 27 as table times 1
moved    $00:8183 channel 0 to-register $00:2118 VMDATAL Vram memory $00:9620 increment bytes 16 as dma times 1
moved    $00:8190 channel 0 to-register $00:2118 VMDATAL Vram memory $00:9600 increment bytes 16 as dma times 1
moved    $00:8190 channel 0 to-register $00:2118 VMDATAL Vram memory $00:9610 increment bytes 16 as dma times 1
moved    $00:8326 channel 7 to-register $00:2104 OAMDATA Oam memory $7E:0200 increment bytes 544 as dma times 60
```

Channel 0 carries a tileset from the image and then fills sixty-four bytes of VRAM from the one byte at `$00:9100`; channel 1 reads sixteen bytes of VRAM back into work RAM; channels 2 and 3 were started by one write at `$00:80B6`, and the register at `$2150` has no name. Channel 5's indirect table at `$00:9510` is one range and the two blocks its entries point at are two more, each named by the register the channel reaches; the blocks are adjacent in memory, and stay two because each frame's walk is its own. Channel 6's table lies in work RAM and takes 127 lines to walk: fifty-nine frames walked it whole, and the frame the run ended in had read twenty-seven bytes of it. Channel 0 then carries forty-eight bytes in three chunks of sixteen: the write at `$00:8190` started the first two, one after the other from where the last ended, and they are two ranges because a new start is a new range; the third was started by a store to `MDMAEN` through bank `$80`, which is the same register. Channel 7 sends the sprite table from the vertical-blank handler, once a frame, and the line says so once.

The `dma` line says what the code set up and only where the bytes say the values; the `moved` line says what the run saw move. The two stand beside each other: a channel filled from a pointer has a `dma` line whose source is `none` and a `moved` line for every range the run saw it carry, and a transfer the code proves whole that the run started has a `moved` line from the same start that agrees with it — the same source, step and count — or, where the run saw something else, a `note` saying what each said. The two are never merged. Where the bytes went on the other side of the port — the words of VRAM, the palette entries, the bytes of OAM — is the [`landed` line](#217-where-a-transfer-landed) beside it.

### 2.12 Assets

```
asset    <path> <class> as dma | table | indirect | staged | stream | proven | enumerated from <address> bytes <n>
         [also <class>]
```

A file lifted out of a bank file: a range the run saw an engine carry from the image to the hardware, the image source of a range a routine built in work RAM before it was carried out, the run of image bytes a routine read while carrying a stream to a data register itself, a range the code proves a channel was set up to carry from the image and no run has moved, or the run of image bytes a routine read when the toolkit ran it for an entry the run did not select — written once, as the bytes are, under a directory named for the memory it went to — and, for VRAM, for what the PPU used that memory as when the runs saw the bytes drawn: `maps/` for a file every drawn landing of which lies in a tilemap, `tiles/` for one every drawn landing of which lies in a name base or the sprite tiles, `vram/` for the rest and for a file no landing of which was drawn, a landing never drawn passed over (§2.17) — and included from the bank file where it was with [`INCBIN`](assembly-lexicon.md#54-incbin). The path is relative to the manifest; then the [class](65816-disassembler.md#hardware-registers) of the register the bytes reached — two classes joined by `+`, `Vram+Cgram`, for a source a routine built into data for both, which lives under `staged/` — and, after `as`, what the file is: `dma`, `table` or `indirect`, what the range was to the engine as the `moved` line says it; `staged`, the source a routine built its range from (§2.15); `stream`, the run the CPU carried a stream from (§2.16); `proven`, a transfer the code proves whole — its destination, source, step, count and a general-purpose start every path settles (§2.6) — that no run has started, the one kind of file whose evidence is the code alone; `enumerated`, the image bytes a routine read when the toolkit ran it for an entry the run did not select (§2.21), a file no other kind of evidence holds. After `from`, the address the tree places the file's first byte at, and after `bytes`, how many it holds. After `also`, where there is one, the classes a routine the toolkit ran built the file's bytes into that the run's own transfers never reached, joined by `+` as the class field's are: the file is named and placed for the run's classes, and these are the toolkit's finding beside them (§2.21). The `moved` lines whose memory lies within a file are its uses, and say which instruction sent it where and how many times; a `staged` line says what a routine built from it; a `proven` file's use is the `dma` line whose source and count name its bytes. One line per file, in address order. Which ranges are lifted, and which stay in their bank with a `note` saying why, is [snes-disassembler.md §The assets](snes-disassembler.md#the-assets).

A cartridge that sends bytes from the image every way the rules have a case for, run for one second of its clock:

```
asset    vram/00_9000.bin Vram as dma from $00:9000 bytes 80
asset    cgram/00_9200.pal Cgram as dma from $00:9200 bytes 16
asset    oam/00_9300.oam Oam as dma from $00:9300 bytes 544
asset    apu/00_9600.bin Apu as dma from $00:9600 bytes 8
asset    hdma/00_9700.hdma Cgram as table from $00:9700 bytes 7
asset    hdma/00_9710.bin Cgram as indirect from $00:9710 bytes 2
asset    hdma/00_9712.bin Cgram as indirect from $00:9712 bytes 2
asset    vram/00_9900.bin Vram as staged from $00:9900 bytes 16
asset    vram/01_8000.bin Vram as dma from $01:8000 bytes 32
asset    vram/01_FFF0.bin Vram as dma from $01:FFF0 bytes 16
```

Three transfers from `$9000` that share bytes are the one file of eighty; the two blocks the HDMA table at `$9700` points at lie end to end and are two files. The palette, the sprite table and the table are written in their forms; the tileset's landings were never drawn, so it is bytes under `vram/`. The transfer from `$01:FFF0` ran off its bank's end into `$01:0000`, which is work RAM, holding sixteen bytes the port had copied there from `$9900`: those are the `staged` file, the source of what the transfer carried on.

The path's extension names the form the file is written in: `.png` for a tile sheet, `.pal` for a palette, `.map` for a tilemap, `.oam` for a sprite table, `.hdma` for an HDMA table ([asset-formats.md](asset-formats.md)), and `.bin` for bytes as they are. A file is written in a form only where the run's facts name one — a `dma` or `stream` file under `tiles/` whose every landing was read at one depth, under `maps/`, `cgram/` or `oam/`, or a `table` under `hdma/` walked under one unit — and only when encoding the bytes and decoding the form gives the bytes back exactly, which the disassembler checks before it writes; otherwise the file is `.bin`, and where a form was expected and did not hold, a `note` says which file and why. A file shorter than one unit of its form — one tile at its depth, one palette word, one map entry, one sprite, one HDMA entry — is `.bin` without a note. A `staged` or `enumerated` file is the bytes a routine read, not what it built, and stays `.bin` with its [previews](#219-previews) beside it; so does a file under `vram/`, `apu/` or `staged/`, and an `indirect` block.

The line is read back for its path: a person renames the file, changes the path here to match, and the next run lifts the same range — the same `from` and `bytes` — under that name. The extension is the form's, not the person's: a run that finds a different form writes the file with that form's extension under the same name, and says so in a `note`. A tile sheet no landing describes and a table no walk describes — every one, in a tree disassembled with no run and no record — are written again from the image bytes at the depth, the palette and the unit the file on disk carries: the PNG's header and palette, the `.hdma`'s first line. A named file that is missing, or does not read as its form, is written as `.bin`, the path here changes to say so, and a `note` says why. For a `dma`, `table` or `indirect` file the class, the kind and the range are what the runs saw, which the tree's [records](run-record.md) and its `moved` lines keep, and for a `proven` file they are the trace's, which finds the same transfer every time. A `staged`, `stream` or `enumerated` line is read back whole: the file is lifted again as the line records it, and where a file a run lifts shares a byte with it, the two are one file holding the bytes of both. The `also` classes are read back with a `staged` or `stream` line and worked out again with the rest of any other line; an `enumerated` line's class field already names every class its file's pieces have, so it is never written with them, and `also` read on one is dropped.

### 2.13 Where the CPU arrived

```
ran      <address> <name> e=<0|1> m=<8|16|?> x=<8|16|?> from <address>
```

A place the CPU, run on the machine, arrived at that the instruction before it did not name — a return to an address the code itself put on the stack (`PEA` then `RTS`; a frame built by hand, then `RTL`), an `RTI` into flow the bytes do not carry, any successor the instruction does not name — with the mode it arrived in and the instruction that took it there. The run knows because it runs every instruction the CPU executes through the [interpreter](ir.md#running-beside-the-machine), lifted from the bytes the CPU fetched, and reads where the CPU went against what the instruction names. A fall-through, a taken branch, a jump or a call to a constant target, a call's return to the address after it, an interrupt handler's `RTI` back to the instruction it interrupted, and a `BRK` or `COP` to its vector are all named, and produce no line. The four forms whose pointer the run reads ahead are [`reached`](#27-what-a-run-reached) lines, never `ran`: `reached` says a pointer was read and where it pointed; `ran` says only that the CPU arrived.

It is an entry the trace starts from, exactly as a `reached` line is, after the `reached` lines; it is named as a `reached` line is (§2.7), and a landing itself calls nothing, since the CPU arrived and nothing says the place is a routine: the name is `loc_` with the address unless something else calls it or an entry names it. The landing is written where the CPU arrived, in the bank it arrived in — a landing through a mirror bank names the mirror, and [what every path proves](#29-what-every-path-proves) there is what the paths prove at the instruction that took the CPU there, in that bank — and the site as the tree places it; the trace places the landing to start from it, so its label is the placed address's. A landing outside the image — a return into a routine the program copied to work RAM — is a `note` and no line, since the tree has nothing to trace there.

A cartridge that copies a routine into work RAM, builds two return frames by hand and enters it with `RTL`, lands past a `PEA`/`RTS` pair on both passes of a loop, and returns through `RTI` into a frame it built with both widths sixteen bits, run for one second of its clock:

```
ran      $00:803A loc_00803A e=1 m=8 x=8 from $00:8039
ran      $00:804D loc_00804D e=0 m=16 x=16 from $00:804C
ran      $00:802C loc_00802C e=1 m=8 x=8 from $7E:2001

note     run: the CPU arrived at $7E:2000 from $00:802B, which the tree does not hold; not recorded
```

The first line is the `RTS` at `$00:8039` returning to the address the `PEA` before it pushed, taken on both passes and written once. The second is the `RTI`, which ran with both widths eight and arrived with both sixteen: the mode is the CPU's on arrival. The third is the routine's own `RTL`, in work RAM, returning to the frame the program built for it; the `RTL` that entered the routine landed in work RAM, and is the note. Without the run, everything after `$00:802B` is data to the trace; with it, all three landings are labels with code under them.

### 2.14 What a run saw

```
seen     <address> D=<value|…> DBR=<value|…>
```

At a site in the image the run executed an instruction: every value the direct register and the data bank held before it ran, each value once, ascending, joined by `|`. One line per site, in address order, and every value the run saw is written, however many: this run's and every record's the tree keeps ([run-record.md](run-record.md)). No disassembly reads the line back — the records keep what it says — and a disassembly with no run and no record writes none; `snes_render` reads it for the `(run)` comment on a plain direct-page operand.

`seen` and [`state`](#29-what-every-path-proves) say different things about the same registers: `state` is what every path into a label proves, `seen` is what one run saw at a site. A site whose `state` line says `?` and whose `seen` line holds one value is the analysis stopping short of what the run settled; a `seen` value the `state` line's set does not hold is the analysis being wrong, and the two lines say so beside each other rather than one hiding the other. A plain direct-page operand at a site the paths prove nothing about and the run saw one direct register at carries, in its comment in the bank file, the register that value lands it on, marked `(run)` — [snes-disassembler.md §The tree](snes-disassembler.md#the-tree).

The same cartridge, whose loop head at `$00:802C` runs under two direct registers and whose store after the loop runs under one:

```
seen     $00:802C D=$4300|$4310 DBR=$00
seen     $00:803F D=$4320 DBR=$00
```

and in `bank_00.asm`, the store through the direct page after the loop, and the indexed one beside it, which the run does not name since it does not carry `X`:

```
        STA $01                         ; $00:803F  85 01        3  BBAD2 (run)
        STA $03,X                       ; $00:8041  95 03        4
```

### 2.15 Where a staged range came from

```
origin   <address> bytes <n> from <address> bytes <n> using <n> by <label> exact | approximate
origin   <address> bytes <n> from register <address> <register> by <label>
origin   <address> bytes <n> from save by <label>
origin   <address> bytes <n> computed by <label>
origin   <address> bytes <n> unwritten
staged   <path> at <address> bytes <n> to <class> by <label> exact | approximate
```

Where a range carried out of work RAM came from. The run's shadow carries, beside every value the interpreter computes, the image offsets it was computed from — a load takes the origin of the bytes it read, an operation the union of its operands', a constant and a flag none — and rests it in work RAM byte by byte with the site that last wrote each; the engines' and the port's moves keep it current. At every `moved` range whose memory is work RAM, and at every `streamed` run the CPU carried out of work RAM (§2.16), the shadow is read, and the extent — the first address and the count, every range and stream that covers exactly those bytes together — gets one `origin` line per writer and per source.

The first address and count name the extent. The writer after `by` is the routine whose instruction last wrote the bytes, `none` for an engine's write, and the site itself where the trace holds no routine there. What follows is what the shadow found of the bytes that writer wrote. After `from`, an image address and a count: the source, a run of image bytes the writer's invocation read that holds the bytes' origin — a decoder reads its whole stream, counts and lengths included, and only the literal values reach the output, so the source is the stream and `using` says how many of its bytes the values came from; a copy uses every byte of its source.

A run is a maximal stretch of image bytes one invocation read: every image read the invocation makes either lands inside a run, which changes nothing, or starts a run of that one byte; and two runs that come to touch — one's last byte followed by the other's first — are one run. No two runs of an invocation overlap or touch. So two files read a chunk at a time turn and turn about are two runs, whatever was read in between; a decoder's stream is one run however many tables it consults and however often it re-reads the byte it is at; a copy that walks its source from the end reads one run; and a table read in whatever order its entries are asked for is one run where the entries lie end to end. When a helper returns, each of its runs joins the caller's exactly as if the caller had read those bytes itself. A helper's invocation ends when the stack pointer passes the place its return address was pushed — by the return, by a pull that throws the address away, or by a push that overwrites it — and at no other time; a transfer into the pointer ends nothing.

The source of a byte is the run holding its origin among the writer's invocation's runs, followed outward: at each caller, the caller's run holding the origin replaces the run found so far if it begins or ends where that run does — the caller read on from it, so a decoder called once per chunk has the whole file for its source — and the search ends where a caller's run holds it strictly inside, or no caller's run holds it: a caller that had the bytes already leaves the helper's run as the source. `exact` says the origin is; an `approximate` origin was widened to its hull by the run because it had more intervals than the run keeps, and its source is every run the hull overlaps among those the routine that wrote it read itself, or the hull where it read none within it. A writer with several sources has one line each. `from register` names a hardware register whose value entered the bytes — the joypads, VRAM read back, the multiplier — and `from save` a byte of the save; both stand beside an image source when there is one. `computed` says the bytes were built from constants alone; `unwritten` that nothing wrote them since power-on.

A `staged` line says what was built from a lifted file: the file whose bytes hold a source, the extent built from it, the class of the register the extent went to after `to`, the routine, and the mark. One line per file, extent, class and writer — an extent sent to two classes has a line for each.

The `staging` cartridge builds eight ranges in work RAM and sends each, run for one second:

```
origin   $7E:0400 bytes 32 from $00:9300 bytes 32 using 32 by none exact
origin   $7E:0500 bytes 2 from $00:9100 bytes 32 using 2 by sub_008300 exact
origin   $7F:0000 bytes 32 from $00:9000 bytes 11 using 5 by sub_008100 exact
origin   $7F:0100 bytes 32 from $00:9100 bytes 32 using 32 by sub_008140 exact
origin   $7F:0300 bytes 16 computed by sub_0081A0
origin   $7F:0600 bytes 3 from $00:9400 bytes 3 using 3 by sub_008380 exact
origin   $7F:0700 bytes 8 from $00:9500 bytes 8 using 8 by sub_0083C0 exact
origin   $7F:0800 bytes 16 from $00:9600 bytes 16 using 16 by sub_008480 exact

staged   vram/00_9300.bin at $7E:0400 bytes 32 to Vram by none exact
staged   vram/00_9100.bin at $7E:0500 bytes 2 to Vram by sub_008300 exact
staged   vram/00_9000.bin at $7F:0000 bytes 32 to Vram by sub_008100 exact
staged   vram/00_9100.bin at $7F:0100 bytes 32 to Vram by sub_008140 exact
staged   hdma/00_9400.bin at $7F:0600 bytes 3 to Display by sub_008380 exact
staged   staged/00_9500.bin at $7F:0700 bytes 8 to Vram by sub_0083C0 exact
staged   staged/00_9500.bin at $7F:0700 bytes 8 to Cgram by sub_0083C0 exact
staged   vram/00_9600.bin at $7F:0800 bytes 16 to Vram by sub_008480 exact
```

The decoder at `$8100` unpacked eleven bytes at `$9000` — five runs, each a count and a value, then a zero — into thirty-two: the source is the eleven, the values are five of them. The copy at `$8140` used every byte of its source. The sixteen bytes at `$7F:0300` were filled from a constant and have no source, and no file. An engine carried `$9300` in through the port and out again, so the extent at `$7E:0400` is the engine's, and the two bytes at `$7E:0500` were stores through the port by `sub_008300` of the first two bytes of `$9100`: their source is the whole block, since the caller's run over it begins where theirs does and walked on, and `using 2` says how much of it they are. Every lifted file carries a `staged` line for each extent built from it. The three bytes at `$7F:0600` are an HDMA table the run walked sixty times, copied there from `$9400`, and its file lives under `hdma/` as a table the engine reads from the image would. The eight bytes at `$7F:0700` were copied from `$9500` and sent to VRAM and then to CGRAM, so their source is one file under `staged/` with a `staged` line per class. The sixteen at `$7F:0800` were copied from `$9600` and carried out by the CPU itself, a word at a time (§2.16): an extent like any other, lifted as its source.

Every line here is the runs' — this run's and every record's the tree keeps ([run-record.md](run-record.md)) — and no disassembly reads it back: the records keep it, and a `staged` or `stream` file's `asset` line is read back whole (§2.12).

### 2.16 What the CPU streamed

```
streamed <address> <register address> <register> <class> from <address> bytes <n> times <n>
         at <lowest>-<highest> | none in <area> | none depth <2|4|8|none>
```

A run of bytes the CPU carried to a data register one store at a time: the site of the first store, as the tree places it; the register — `VMDATAL` for the pair with `VMDATAH`, `CGDATA`, `OAMDATA`, an audio port for its pair — with its name and class; after `from`, where the first byte came from and after `bytes` how many consecutive ones followed; after `times`, how many sightings of exactly this stream the run made; after `at`, where the bytes landed on the other side of the port, after `in`, what the PPU used that memory as, and after `depth`, the color depth of the tile areas it lies in, all three exactly as a [`landed` line](#217-where-a-transfer-landed) says them — `none`, `none` and `none` for the audio ports, whose bytes land in no memory the run can name. A store continues a stream when its value is the next byte and it was made at the same site as the last store or on one straight run from it — no jump, branch, call or return between the two. A sequence of one byte is not a stream. A stream seen again landing somewhere else is another line, with its own count.

The bytes came from one of two places. A value loaded from work RAM and stored as it was is the buffer at the address after `from` being carried out, the next byte the next address: the buffer is an extent with its `origin` and `staged` lines (§2.15), exactly as if an engine had carried it, and its source is what is lifted. Otherwise a value with exactly one image byte as its origin is the image at the address after `from` being carried, the next byte the next offset, and the file is the run of image bytes the carrying invocation read that holds the first — an `asset` line of kind `stream` under the register's directory, which may be wider than the bytes carried: a loop that reads a count before its data, or an end mark after it, has read them all.

The same cartridge's loops at `$8180` and `$84C0`:

```
streamed $00:818F $00:2122 CGDATA Cgram from $00:9200 bytes 16 times 1 at $00-$07 in palette depth none
streamed $00:84C8 $00:2118 VMDATAL Vram from $7F:0800 bytes 16 times 1 at $0035-$003D in unshown depth none
```

The first carried sixteen bytes of `$9200` and read an end mark after them, so its file, `cgram/00_9200.bin`, holds seventeen; the port put them in palette entries zero to seven. The second carried the buffer at `$7F:0800` a word at a time; the buffer's `origin` line names `$9600`, and `vram/00_9600.bin` is its file. Its words landed at `$0035`, and no frame was drawn between the loop's last store and the run's end, so what the memory was used as is unshown.

### 2.17 Where a transfer landed

```
landed   <address> channel <n> memory <address> bytes <n> as dma | table | indirect
         at <lowest>-<highest> in <area> times <n> depth <2|4|8|none>
```

Where the bytes of one [`moved`](#211-what-a-run-moved) range went on the other side of the port: the range's site, channel, memory address, count and kind, exactly as its `moved` line writes them, which is how the two are read together; after `at`, the lowest and the highest address the port put a byte at — a VRAM word address, `$0000`–`$7FFF`, for a range to `VMDATAL` or `VMDATAH`; a palette word, `$00`–`$FF`, for one to `CGDATA`; an OAM byte, `$000`–`$21F`, for one to `OAMDATA` — after `in`, what the PPU used that memory as, after `times`, how many sightings of exactly this landing the run made, and after `depth`, the color depth of the tile areas the landing lies in. A range whose bytes reach no data port — a table to the brightness register, a fill of a register, a read back into memory — has no line. A range the run saw land in two places has two lines, each with its own count, beside the one `moved` line. A fill from one byte lands, and has its line.

The port steps for every byte it takes, so the extent is what the port did — a range to `VMDATAL` alone under an increment on the high byte lands every byte on one word, and the line says one word — and under a VRAM address translation ([SNES machine](snes-machine.md#the-video-registers-a-stub)) it is the hull of the rotated words, which lies within one aligned block of 256, 512 or 1024 words.

What the memory was used as is read at the first frame the PPU drew after the bytes landed: at the first start of a frame at which forced blank is off, the screen mode and the base registers as they then stand say what each word of the extent lies in — and a range the engine was still carrying at that frame's start has the bytes it lands afterwards read at the next such frame, its areas being every area read. The areas are `tilemap1`–`tilemap4`, a layer's screen base and its one, two or four screens of a thousand words, for the layers the mode has; `tiles1`–`tiles4`, a layer's name base and the eight, sixteen or thirty-two thousand words its thousand tiles occupy at the layer's color depth in that mode; `sprites`, the four thousand words at the sprite base and the four thousand after the gap; and `mode7`, the whole of VRAM when the mode is 7, where the map lies in the even bytes and the tiles in the odd. The line writes every area the extent intersects, joined by `+`; `none` when it lies in no area; and `unshown` when no frame was drawn between the landing and the run's end — a run that never leaves forced blank says `unshown` of every VRAM landing. A palette landing is `palette` and an OAM landing `oam`, whatever the frame, since neither depends on a base. Whether a layer is enabled on the screen is not consulted: a layer the mode has keeps its bases whether or not it is shown this frame.

The depth is read with the areas: each name base the extent lies in has the color depth of its layer in the mode, 2, 4 or 8 bits a pixel; the sprite tiles are 4; and the whole of VRAM under Mode 7 is 8. When every tile area the landing lies in — over every frame it was read at — has one depth, the line says it; when they differ, or the landing lies in no tile area, in no area, or was never shown, it says `none`. A palette or OAM landing says `none`. The depth is what the lifted file's [form](#212-assets) is written at.

A cartridge that uploads in forced blank, sets its bases, turns the screen on, and in later frames flips a base after uploading behind it, switches to Mode 7, and blanks the screen again before one last upload, run for one second of its clock:

```
landed   $00:8034 channel 0 memory $00:9000 bytes 64 as dma at $3000-$301F in tiles1+tiles2 times 1 depth 4
landed   $00:8066 channel 0 memory $00:9100 bytes 64 as dma at $0000-$001F in tilemap1 times 1 depth none
landed   $00:8098 channel 0 memory $00:9200 bytes 64 as dma at $0FF0-$100F in tilemap3+tiles1+tiles2+tiles3 times 1 depth none
landed   $00:80CA channel 0 memory $00:9300 bytes 32 as dma at $5000-$500F in none times 1 depth none
landed   $00:80FC channel 0 memory $00:9400 bytes 64 as dma at $6000-$601F in sprites times 1 depth 4
landed   $00:8129 channel 0 memory $00:9500 bytes 32 as dma at $10-$1F in palette times 1 depth none
landed   $00:815B channel 0 memory $00:A000 bytes 544 as dma at $000-$21F in oam times 1 depth none
landed   $00:8192 channel 0 memory $00:9900 bytes 32 as dma at $2100-$2178 in tiles1+tiles2+tiles3+sprites times 1 depth none
landed   $00:81C9 channel 0 memory $00:9C00 bytes 64 as dma at $5C00-$5C1F in none times 1 depth none
landed   $00:8232 channel 0 memory $7E:0400 bytes 32 as dma at $0020-$002F in tilemap1 times 1 depth none
landed   $00:8349 channel 0 memory $00:9700 bytes 64 as dma at $7800-$781F in tilemap2 times 1 depth none
landed   $00:837B channel 0 memory $00:9D00 bytes 64 as dma at $0200-$021F in tilemap1+tilemap2 times 1 depth none
landed   $00:83BE channel 0 memory $00:9800 bytes 64 as dma at $0000-$001F in mode7 times 1 depth 8
landed   $00:8401 channel 0 memory $00:9A00 bytes 64 as dma at $0100-$011F in unshown times 1 depth none
landed   $00:8430 channel 0 memory $00:A000 bytes 544 as dma at $000-$21F in oam times 2 depth none
landed   $00:8430 channel 0 memory $00:A000 bytes 544 as dma at $010-$21F in oam times 1 depth none
```

The first ten are the reset code's uploads, made in forced blank before any base was written and read at the first drawn frame against the bases the reset code then set: a tileset in the name base BG1 and BG2 share; a map in BG1's screen; sixty-four bytes that begin in BG3's screen and end where the three name bases start; thirty-two words nothing addresses; a sprite sheet; a palette at entry sixteen; a sprite table; thirty-two bytes written under the 8-bit translation, which scattered sixteen words across a block of a hundred and twenty-one; a fill; and thirty-two bytes the code copied into work RAM first and sent from there into BG1's screen. The vertical-blank handler uploads a map to `$7800` and another to `$0200`, and only then points BG2 at four screens from `$7400`, the last of which wraps round the end of VRAM: the first drawn frame reads the one as `tilemap2` and the other, which BG1's screen held all along, as `tilemap1+tilemap2`; it switches to Mode 7 before its next upload; blanks the screen before its last, which no frame drew; and sends the sprite table on the three frames the screen is on — the port put it at `$000` on two of them, because the PPU reloads the OAM address at the start of every vertical blank, and at `$010` on the one the handler had moved the address first, so the one range has two lines. The tileset in the name base BG1 and BG2 share is 4 bits a pixel under Mode 1, and so are the sprite tiles; the sixty-four bytes from `$9200` reach BG3's name base as well, whose layer is 2 bits a pixel in that mode, so their depth is `none`; the Mode 7 upload is 8.

The line is the runs' — this run's and every record's — and no disassembly reads it back: the records keep the landings, and the two things that follow from them — the directory a VRAM file lives under and the form it is written in — are kept by the file's `asset` line as well, whose path names both.


### 2.18 How a table was walked

```
walked   <address> channel <n> memory <address> bytes <n> as table | indirect
         unit <1|2|4> direct | indirect times <n>
```

How the HDMA engine read one [`moved`](#211-what-a-run-moved) range that is a table or an indirect block: the range's site, channel, memory address, count and kind, exactly as its `moved` line writes them, which is how the two are read together; after `unit`, how many bytes one line of the table transfers — the channel's transfer pattern as `DMAP` held it at the walk, patterns 0 → 1, 1 and 2 → 2, 3 through 5 → 4, 6 → 2, 7 → 4; then `direct` when the table's entries carry their data inline and `indirect` when each entry carries a pointer to it; and after `times`, how many sightings of exactly this walk the run made. A range walked under two patterns has two lines beside its one `moved` line. A general-purpose transfer has no line.

The unit and the form are the two facts an HDMA table's bytes do not carry, and the [`.hdma` form](asset-formats.md#the-hdma-table-hdma) of a lifted table states them on its first line: the disassembler takes them from here.

The `drawing` cartridge's two tables, one direct of unit 2 and one indirect, and the block the indirect one's entries point at, walked once a frame for a second of the clock:

```
walked   $00:81A8 channel 1 memory $00:A400 bytes 11 as table unit 2 direct times 60
walked   $00:81A8 channel 2 memory $00:A410 bytes 7 as table unit 1 indirect times 60
walked   $00:81A8 channel 2 memory $00:A420 bytes 4 as indirect unit 1 indirect times 60
```

The line is the runs' and no disassembly reads it back; the records keep it. A table no walk describes — every one, in a tree disassembled with no run and no record — takes its unit from the `.hdma` file on disk ([§2.12](#212-assets)).

### 2.19 Previews

```
preview  <path> of <path> as tiles | palette | map | oam | hdma | mode7-tiles | mode7-map
         [contents <n>]
```

A file written beside a lifted file to show what its bytes became, which nothing reads back and no bank file includes. The first path is the preview's, relative to the manifest; after `of`, the lifted file it is a preview of; after `as`, the form the preview is written in ([asset-formats.md §Previews](asset-formats.md#previews)); and after `contents`, for a source a routine built its data from, how many distinct contents the file holds — absent for a Mode 7 file, whose bytes are their own picture.

A [`staged`](#215-where-a-staged-range-came-from) file is the bytes a routine read to build what it sent — compressed, packed, indexed — and stays the source; the run keeps the bytes every extent was carried out with and the origin of each byte on its own, gives each content to the one source that supplied the most of its bytes — the lower address when two supplied the same, and no source when the routine made more of the bytes itself than any source supplied — and writes one preview per form beside that source, `<name>-tiles.png`, `<name>-palette.pal`, `<name>-map.map`, `<name>-oam.oam` or `<name>-hdma.hdma`, holding every content of that form in the order the run first carried each, so a buffer a decoder fills twice from one blob shows both in one file. A content is shown only where the run's facts name a form: a range that landed in tiles of one depth, in a tilemap, in the palette or in the sprite table, or a table walked under one unit; a content whose landing mixes a screen with tiles, lies in no area or was never shown is left out. A Mode 7 file under `vram/` — one range holding a map in its even bytes and tiles in its odd, every drawn landing of it under Mode 7 — gets two, `<name>-tiles.png` and `<name>-map.map`. Beside a file holding a source of what the toolkit's run of a routine built (§2.21), after the run's own previews, `<name>-enumerated-<form>.<ext>` holds what each kept value built, once each, in the form the recorded extent's first content with a form took; the run's own preview of the file stays as it is.

The `drawing` cartridge fills one buffer of thirty-two bytes from eleven blobs and sends it out ten times — a blob of two parts, a part at a time, to the tiles; twenty-four bytes from one blob and eight from another to the tiles together; sixteen from each of two blobs to the tiles together; a second two-part blob, one part to tiles of two bits a pixel and the other to tiles of four; twenty-four bytes it clears itself and eight from a blob, to the tiles together; a buffer each byte of which adds two bytes of one blob to one of another, to the tiles; a blob to the tiles; a blob to the palette — and sends a Mode 7 block:

```
preview  staged/00_A500-tiles.png of staged/00_A500.bin as tiles contents 1
preview  staged/00_A520-palette.pal of staged/00_A520.bin as palette contents 1
preview  staged/00_A540-tiles.png of staged/00_A540.bin as tiles contents 2
preview  staged/00_A580-tiles.png of staged/00_A580.bin as tiles contents 1
preview  staged/00_A5A0-tiles.png of staged/00_A5A0.bin as tiles contents 1
preview  staged/00_A5C0-tiles.png of staged/00_A5C0.bin as tiles contents 2
preview  staged/00_A5E8-tiles.png of staged/00_A5E8.bin as tiles contents 1
preview  vram/00_A600-tiles.png of vram/00_A600.bin as mode7-tiles
preview  vram/00_A600-map.map of vram/00_A600.bin as mode7-map
```

Each two-part blob's one sheet holds both parts, the second's at the deeper of its two depths; the blob of twenty-four owns the content it shared with the blob of eight, whose file has no preview; of the two blobs of sixteen, the lower address owns theirs; the blob that supplied eight bytes of a buffer the routine cleared has no preview, since the routine made more of that content than the blob did; and of the two blobs summed into one buffer, the one that supplied two of every byte's three owns it.

The line is the runs' and no disassembly reads it back: the previews are drawn from what this run and every record carried. A disassembly with no run and no record writes no preview and leaves those on disk as they were, since the disassembler never deletes a file.

### 2.20 Samples

```
sample   <path> of <address> bytes <n> loop <address> in <path> at <offset> times <n>
sample   <path> of <address> bytes <n> loop <address> unplaced times <n>
```

A sample the DSP was told to play, and the listening copy written of it. The first path is the WAV's, relative to the manifest ([asset-formats.md §The listening copy](asset-formats.md#the-listening-copy-wav)); after `of`, the audio address the sample's first block lies at; after `bytes`, how many bytes the sample holds — its blocks, nine bytes each, from the first to the one carrying the end flag; after `loop`, the address the directory entry gives the DSP to continue from at that flag; then where the image holds the bytes — `in` the file of the tree that carries them, a bank file, the sound program's file or a lifted file under `apu/`, `at` the image offset of the first — or `unplaced` when the image holds them nowhere as they are, or at more than one place; and after `times`, how many key-ons named the sample.

The run's audio observer keeps a copy of the DSP's register file from every write the sound CPU makes through `$F2` and `$F3`; at each write to `KON` with a bit set it reads, for each voice named, the sample directory (`DIR`) and the voice's source number (`SRCN`), takes the entry's start and loop addresses from the audio memory, and walks the blocks from the start to the first whose header carries the end flag. A sample is one line however many voices or key-ons name it — the same start address and the same bytes; the same address with other bytes, a driver having loaded another sample over it, is another line and another file. A walk that reaches the end of the audio memory without an end flag names nothing, and a `note` says so.

The `drawing` cartridge's sound program keys two voices on at once: voice 0 on a sample of two blocks the cartridge uploaded with the program, voice 1 on one the program wrote into audio memory itself, which the image holds nowhere:

```
sample   apu/driver-0308.wav of $0308 bytes 18 loop $0311 in apu/driver.asm at $002788 times 1
sample   apu/samples/0330.wav of $0330 bytes 18 loop $0330 unplaced times 1
```

The line is the runs' and no disassembly reads it back; the WAV is a listening copy, which nothing includes and the verifier never reads. A disassembly with no run and no record writes no WAV and leaves those on disk as they were.

### 2.21 What the toolkit ran

```
enumerated <path> at <address> bytes <n> to <class> by <label> <A|X|Y|$BB:XXXX>=<values> entered from <address>
           exact | approximate
```

What a routine builds for an entry of its table that the run did not select. A loader takes an index, reads a pointer and builds the entry it points at in work RAM, and a run sees only the entries the game selected. The disassembler plans every routine the shadow named as the writer of a staged extent (§2.15), and every routine whose calls reach one, and reads, at the entry of each one a call enters, the registers every path bounds there (§2.9): A, X and Y, each at the width the entry's mode gives it — the low byte alone at eight bits — and each only where every path proves two values or more for it. A bounded register is an input when some path of the routine reads it before writing it: an operand, a push, or a call to a routine that reads it at its entry. Where the paths cannot be followed — a jump or a call to a target the tree does not know, `BRK`, `COP` — every byte counts as read. A register the routine overwrites before reading it is noted and not set. The direct register, the data bank and the flags are never set. A work-RAM address a routine loads a value from and then bounds — a mask, or a compare against an immediate and a branch on the carry, with nothing but copies between the load and the bound, on every path that proves the address — is an input too: the bytes are set in the copy of the machine where a register would be, over every value the bounds admit. The address is read at every instruction of the routine, A, X and Y each at the width that instruction's mode gives it, and the input's values are every value any of them admits; the address is named in bank `$7E` or `$7F`, and the eight- and sixteen-bit loads of one address are two inputs, after the routine's registers in address order. A value the routine computes before bounding, and one loaded through a pointer, bound nothing.

A second run of the same image, cycles and recorded input keeps a copy of the machine and of the shadow at the first instruction of each planned routine's first invocation. Over the whole run it keeps every byte of work RAM and every register `$2100`-`$43FF` the routine's frames wrote — an engine's writes while they were live included, a handler that interrupted them excluded — and the cycles of its longest invocation. When the run is over, each value runs on a second machine restored from that copy with the input set to it — the register, or the work-RAM bytes, low byte first, which the copy of the shadow holds with no origin and no writer — the rest of the machine as the run left it there. A value is kept when the routine returns — the program counter at the address after the call, the stack pointer above the entry's — within 64 times its longest invocation, and no less than one second of the master clock, having written only bytes and registers the run saw it write.

A tree made while the cartridge is played (`snes_player --disasm`) runs the values from the play itself: the plan is made from the tree's records when the session opens, the run keeps a copy of the machine and of the shadow at each planned routine's first entry after that — the machine rebuilt from the whole machine the player put into its buffer the frame before, and the pads the player presented since — and every tree the session writes runs each value from it. A routine the tree plans for the first time during a session is run from the next session on.

A byte a kept value wrote takes a class from what covers its address and from nothing else: the classes the recorded staged extents holding it went to, and those of the value's own transfers out of work RAM that carried it. Its extents are the runs of consecutive written bytes with one class set, each with its sources as a staged byte's are: the runs of image bytes its own invocation read. A byte no class covers is scratch — the pointers, counters and stack bytes a routine keeps for itself, and anything it builds past what the run carried — and the scratch a routine's kept values wrote is noted once for the routine, as ranges, with how many values wrote it. Values whose extents are the same in every field — the bytes, their sources, their classes and the transfers that carried them — are one outcome.

The run's own files are grouped first, exactly as a disassembly without the toolkit's runs groups them, and the toolkit's pieces never change one but by widening it. A piece that overlaps one recorded file joins it when its landings leave the file's directory and the facts its form is chosen by as they are; the file widens to hold it, and its path is named for its new first byte. A class of the piece the run's own transfers never carried is written after `also` on the file's `asset` line (§2.12); the file keeps its directory, its kind and its class. A piece that would move the file to another directory or change its form, or that lies across two recorded files, is refused with a note naming the file by the path the tree writes it under, said once every file has its path, so two refusals a later piece's widening makes alike are one note. Pieces that overlap no recorded file are grouped among themselves as files of the kind `enumerated` (§2.12).

An `enumerated` line says what one outcome built from one file: the file its source was lifted into; after `at` and `bytes`, the extent; after `to`, a class of the extent; after `by`, the routine, then the input — the register, or the work-RAM address — and the values; after `entered from`, the call the run entered the routine from, whose state every value started from; and the mark, as a `staged` line's. The values are written as runs — `$lo-$hi` for consecutive values, `$lo-$hi/d` for three or more `d` apart, a value alone otherwise, joined by `,` — at `$XX` for eight bits and `$XXXX` for sixteen: `X=$0000-$000E/2`, `A=$00,$03`, `$7F:0012=$0000`. One line per outcome: values that build the same bytes from the same sources share it. One line per file, extent and class, the lines into the run's own files first, then those into the toolkit's, each in the order of their sources' image offsets. The value the run itself selected runs as every other does and has its line, so the lines read as the whole table.

A routine or a value that is not run or not kept, a register that is not an input, and a piece that is not lifted is a `note`, one of these:

```
enumerate <label>: no input every path bounds; not run
enumerate <label>: <R> is bounded on every path and read on none before it is written; not an input
enumerate <label>: no path the analysis follows reaches its entry; not run
enumerate <label>: entered by a jump, no return to end at; not run
enumerate $BB:XXXX: no routine holds the site; not run
enumerate <label> <input>=$v: did not return within <n> cycles; not lifted
enumerate <label> <input>=$v: wrote $BB:XXXX, outside what the run saw the routine write; not lifted
enumerate <label> <input>=$v: wrote <register or $BB:XXXX>, a register the run never saw the routine write; not lifted
enumerate <label> <input>=$v: the lift disagreed with the machine at $BB:XXXX; not lifted
enumerate <label> <input>=$v: wrote no byte of work RAM; nothing to lift
enumerate <label> $BB:XXXX: written before it is read; not run
enumerate <label>: <k> value(s) wrote <ranges>, extents the run never carried; not lifted
enumerate <label>: the run did not enter it; nothing run
run: the second run executed <n> instructions and <m> divergences where the first executed <n'> and <m'>; nothing enumerated
enumerate <label> <input>=<values>: its source at $BB:XXXX would move <file> to <directory>/; not lifted
enumerate <label> <input>=<values>: its source at $BB:XXXX would change the form of <file>; not lifted
enumerate <label> <input>=<values>: its source at $BB:XXXX lies across <file> and <file>; not lifted
enumerate <label> <input>=<values>: wrote $BB:XXXX bytes <n>, carried to <register or $BB:XXXX>, which no file is named for; not lifted
```

`<R>` is the register; `<input>` is the register or the work-RAM address. A routine only a jump enters, or a site no routine holds, has no return the copy names to end a value at. An input the routine's own frames write before they read it was its own store, and the bytes set at its entry reach nothing; the input is refused once, at its first value, and its other values are not run. A source's `$BB:XXXX` is its first byte where the tree places it; `<ranges>` are `$BB:XXXX` for one byte and `$BB:XXXX-$BB:XXXX` for more, in address order. An extent only the value's own transfer to a register no file is named for carried — a buffer sent to `WMDATA` — is noted and lifts nothing, while the value's other extents lift. The second run executes what the first did, instruction for instruction; one that did not runs nothing and says so in its note.

A transfer the code proves whole from work RAM (§2.6) that the run never started has no copy of the machine to run it from, and a `note` says whether the run wrote its extent. The run started it only when it moved exactly that range: from the same start, on the same channel, with the same lowest address, count and step.

```
dma $BB:XXXX channel <n>: the code proves $BB:XXXX <step> bytes <n>; the run wrote the extent and never started this transfer; its sources are the staged lines at $BB:XXXX
dma $BB:XXXX channel <n>: the code proves $BB:XXXX <step> bytes <n>; nothing wrote the extent in the run; nothing to run from
```

The `enumerating` cartridge's six routines, run for one second; its notes, the `asset` lines of the two recorded files the toolkit's pieces joined, then its lines:

```
note     enumerate reset: entered by a jump, no return to end at; not run
note     enumerate loc_008700: entered by a jump, no return to end at; not run
note     enumerate sub_008D00: X is bounded on every path and read on none before it is written; not an input
note     enumerate nmi_native: entered by a jump, no return to end at; not run
note     enumerate sub_009200: X is bounded on every path and read on none before it is written; not an input
note     enumerate sub_008100 X=$0006: wrote INIDISP, a register the run never saw the routine write; not lifted
note     enumerate sub_008100 X=$000C: did not return within 21477272 cycles; not lifted
note     enumerate sub_008100 X=$000E: wrote $7F:0020, outside what the run saw the routine write; not lifted
note     enumerate sub_008100: 5 values wrote $7E:0000-$7E:0001, $7E:0004-$7E:0006, extents the run never carried; not lifted
note     enumerate sub_008500 $7F:0012=$0002: wrote $7E:0006, outside what the run saw the routine write; not lifted
note     enumerate sub_008500 $7F:0012=$0006: wrote INIDISP, a register the run never saw the routine write; not lifted
note     enumerate sub_008500: 2 values wrote $7E:0000-$7E:0001, $7E:0004-$7E:0005, extents the run never carried; not lifted
note     enumerate sub_008800: 4 values wrote $7E:0000-$7E:0001, extents the run never carried; not lifted
note     enumerate sub_008B00: 4 values wrote $7E:0000-$7E:0001, extents the run never carried; not lifted
note     enumerate sub_008D00: 5 values wrote $7E:0000-$7E:0001, $7E:0004-$7E:0007, $7F:0420-$7F:042F, extents the run never carried; not lifted
note     enumerate sub_009200 $7F:0018: written before it is read; not run
note     enumerate sub_008D00 A=$0003: its source at $00:8A10 would change the form of cgram/00_8A10.bin; not lifted
note     enumerate sub_008D00 A=$0004: its source at $00:8A30 lies across cgram/00_8A10.bin and oam/00_8A40.bin; not lifted

asset    cgram/00_8A10.bin Cgram as staged from $00:8A10 bytes 34 also Vram+Oam
asset    oam/00_8A40.bin Oam as staged from $00:8A40 bytes 16 also Cgram

enumerated vram/00_8380.bin at $7F:0000 bytes 32 to Vram by sub_008100 X=$0004 entered from $00:804A exact
enumerated vram/00_8380.bin at $7F:0000 bytes 32 to Vram by sub_008500 $7F:0012=$0004 entered from $00:8076 exact
enumerated vram/00_8440.bin at $7F:0000 bytes 32 to Vram by sub_008100 X=$000A entered from $00:804A exact
enumerated cgram/00_8A10.bin at $7F:0400 bytes 32 to Vram by sub_008D00 A=$0003 entered from $00:8E29 exact
enumerated cgram/00_8A10.bin at $7F:0300 bytes 16 to Oam by sub_008B00 A=$01 entered from $00:80DD exact
enumerated cgram/00_8A10.bin at $7F:0200 bytes 16 to Cgram by sub_008800 A=$0001 entered from $00:8096 exact
enumerated oam/00_8A40.bin at $7F:0300 bytes 16 to Oam by sub_008B00 A=$02 entered from $00:80DD exact
enumerated oam/00_8A40.bin at $7F:0200 bytes 16 to Cgram by sub_008800 A=$0002 entered from $00:8096 exact
enumerated vram/00_9100.bin at $7F:0400 bytes 32 to Vram by sub_008D00 A=$0000 entered from $00:8E29 exact
enumerated vram/00_8300.bin at $7F:0000 bytes 32 to Vram by sub_008100 X=$0000 entered from $00:804A exact
enumerated vram/00_8300.bin at $7F:0000 bytes 32 to Vram by sub_008500 $7F:0012=$0000 entered from $00:8076 exact
enumerated vram/00_8340.bin at $7F:0000 bytes 32 to Vram by sub_008100 X=$0002 entered from $00:804A exact
enumerated vram/00_8400.bin at $7F:0000 bytes 32 to Vram by sub_008100 X=$0008 entered from $00:804A exact
enumerated staged/00_8A00.bin at $7F:0300 bytes 16 to Oam by sub_008B00 A=$00 entered from $00:80DD exact
enumerated staged/00_8A00.bin at $7F:0200 bytes 16 to Cgram by sub_008800 A=$0000 entered from $00:8096 exact
enumerated staged/00_8A60.bin at $7F:0300 bytes 16 to Oam by sub_008B00 A=$03 entered from $00:80DD exact
enumerated staged/00_8A60.bin at $7F:0200 bytes 16 to Cgram by sub_008800 A=$0003 entered from $00:8096 exact
enumerated vram/00_9140.bin at $7F:0400 bytes 48 to Vram by sub_008D00 A=$0001 entered from $00:8E29 exact
enumerated vram/00_9180.bin at $7F:0400 bytes 32 to Vram by sub_008D00 A=$0002 entered from $00:8E29 exact
```

The first loader's index is X, masked to three bits and doubled by its caller: eight values at sixteen bits. Entries 2 and 5, `X=$0004` and `X=$000A`, are the two the run selected, and their lines name the run's own files; entries 0, 1 and 4 are files of their own; entry 3 writes `INIDISP`, which the run never saw the loader write; entry 6 never returns; entry 7 builds 255 bytes, past the thirty-two the run saw it write. Every value writes the pointer and the length in the direct page, and the run-length entries a counter beside them, which nothing carried: the routine's scratch. The third and fourth loaders' index is A, bounded by a compare and a branch at sixteen bits and by a mask at eight, and both read the same four blobs. The run sent the second blob to the palette and the third to the sprite table, each a file of its one class; the palette loader's third blob joins the sprite file and the sprite loader's second joins the palette file, and each file's line says `also` for the class the other loader built from it; the first and fourth blobs, which no recorded file holds, are each one file under `staged/` with a line for each class. The fifth loader is called from the vertical-blank handler with an index in A below five, and writes X, which the handler bounds, before it reads it. Entry 0 is the run's: it builds forty-eight bytes and sends thirty-two, which are the run's file, and the sixteen past them are scratch. Entry 1 sends all forty-eight on its own channel, a file of its own; entry 2 sends sixteen, and the thirty-two the recorded extent holds are its file. Entry 3 reads its two header bytes and thirty-two from `$8A10`, over the palette file: the file widens to `$8A10` and adds VRAM after `also`. The same outcome's piece under the recorded extent carries that extent's VRAM landings into a file with none, and is refused for the form. Entry 4 reads from `$8A30`, which now lies across the widened palette file and the sprite file, and is refused. The second loader loads its index from `$7F:0012` and masks it with `$0006`: four values, set at that address, `$7F:0012=$0004` the run's. Entry 0 builds what the first loader's entry 0 builds, into the same file under a line of its own; entry 1's run-length copy writes its counter at `$06`, which the one call the run recorded never wrote, and entry 3 writes `INIDISP`, so both are refused. The sixth routine stores `$0002` at `$7F:0018` and loads its index from there: its first value writes the input's bytes before reading them, so the input is refused once and its other three values are not run, and the file the run saw it build, `vram/00_9410.bin`, has no `enumerated` line. Reset's last call leaves X bounded, and the sixth routine writes X before reading it.

Every line here is the runs' — the values this disassembly ran, from its second run or from the play of a host that runs them, and every record's — and no disassembly reads it back: the records keep it, and an `enumerated` file's `asset` line is read back whole (§2.12). A disassembly made from the records alone runs no routine, and its `enumerated` lines are those the records hold.


## 3. What is read back

Two tools read a manifest, and each takes the lines that direct it.

When the disassembler runs over a directory that holds a manifest, it reads:

- every `entry` line, and traces from each with the vectors — an entry the vectors already name, under the same mode, is one entry;
- every `reached` line, and traces from each after the entries — so a run's findings are kept from one disassembly to the next whether or not the next one runs, and a new run's are merged with them;
- every `ran` line, and traces from each after the `reached` lines, kept and merged the same way;
- every `derived` line, and traces from each as it traces from a `reached` line — and derives them again from the bytes, so the set is kept and grows with the tree;
- every `moved` line, and keeps it — a range the runs saw carries the count they saw it together, one no run saw is kept as it was — so what a run saw move outlives it, and a tree disassembled without a run still says where the hardware's bytes came from, and lifts the same files;
- every `asset` line, for its path — a file lifted again with the same first address and length takes the path the line gives it, so a name a person gave a file survives; a `dma`, `table`, `indirect` or `proven` line matching no file this run lifts is dropped, and a `note` says so — and a `staged`, `stream` or `enumerated` line whole, its `also` classes with it, the file lifted again as the line records it and joined to any file this run lifts over its bytes;
- every `file` line, and writes exactly those files — a file split with a gap leaves the gap's bytes unplaced, which the run reports;
- every record under `runs/` ([run-record.md](run-record.md)), whether or not the directory holds a manifest, and makes the tree from all of them and its own run together; a record written for another image stops it, as a manifest written for one does;
- `image` and `checksum`, and refuses to run when the image it was given is not the one the manifest was written for.

When [`snes_verify`](snes-disassembler.md#verifying-the-tree) runs over the directory, it reads:

- `map`, `save` and `chip`, and every `file` line — each file is assembled and its bytes placed at the image offset their address reads from on the board;
- the `sound` line and every `block` line — the sound file is assembled, and each block `at` an offset is placed there; an `unplaced` block is the bank's and is not compared;
- `image` and `checksum`, refusing a manifest written for another image as the disassembler does;
- the paths the `asset`, `preview` and `sample` lines name: a file under a directory one of them names a file in that no line names is counted after the verdict, and `--unlisted` prints each; nothing removes one.

Everything else in a manifest is written from what the runs over the tree found: this disassembly's own run and every record the tree holds ([run-record.md](run-record.md)). The `access`, `dma`, `routine` and `state` lines follow from the trace and are worked out again each time. The `seen`, `origin`, `staged`, `enumerated`, `streamed`, `landed`, `walked`, `preview` and `sample` lines are the runs' findings, and a finding stays in the manifest whether or not the latest run made it again. No disassembly reads these lines back: the records are what keeps them. A `stop` line records; only an `entry` line directs. `snes_render` reads `map`, `save` and `chip`, and the `access`, `routine`, `seen`, `asset`, `moved`, `dma`, `sound` and `block` lines when it writes the bank files from `program.snagir` and the sound file from `apu.snagir`, for the board a lifted file's address is placed on, the register names, the routine comments, the `INCBIN` lines and the sound file's header ([snes-disassembler.md §Library](snes-disassembler.md#library)). `snes_lift` and `snes_differential` read the program files beside the manifest and nothing of the manifest itself ([snagir.md](snagir.md)). The disassembler writes the manifest, the program files and the lifted files anew each time, and the renderer writes the bank files and the sound file anew: an edit to a source file or to a program file is not read back by the next disassembly, so a person's changes to the trace belong in the manifest, and their changes to the code in the sources, which `snes_verify` assembles as they are.

A line that does not parse stops either tool with the line number and what was expected, before anything is written. An `entry` whose name is a mnemonic — `cop`, `brk` — is labeled with `_handler` after it, since the name cannot be a label, and the run says so in a `note`; the vectors of those names are labeled the same way.

## 4. Stability

This document defines a published surface, held to the same rule as the [assembly language](assembly-lexicon.md#8-stability): once a release reads a manifest, a later release reads it to the same effect. The fields of the kinds above do not change. New kinds may be added, and are added to this page before a release writes them; a reader treats a kind it does not know as an error, never as a line to pass over.

## See also

- [Cartridge disassembler](snes-disassembler.md) — the tool that writes the manifest and the tree it describes, and `snes_verify`, which executes it.
- [Assembly language: the common layer](assembly-lexicon.md) — `ORG`, `DB` and the rest of what the files are written in.
- [SNES cartridge](snes-cartridge.md) — the maps, and how an address places an image byte.
