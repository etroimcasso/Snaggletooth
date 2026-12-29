# Example cartridges

Twenty-nine cartridges, each built by hand to do one thing, each in its own directory with the source that builds it and a README saying what it does and who reads it. They are the cartridges the tests run the tools on, and the cartridges every page's example output comes from — a page shows what a tool prints for a cartridge that is ours to publish, and anyone can produce the same output by writing the cartridge to disk and running the tool on it.

```
snes_examples <directory>
```

writes every one under the directory as `<name>.smc` and lists them. From there the toolkit reads them like any cartridge:

```
snes_disasm examples/mixed.smc -o mixed --no-run --no-sound
snes_verify mixed examples/mixed.smc
snes_lift mixed examples/mixed.smc
snes_differential mixed examples/mixed.smc -o mixed/differential --seconds 0.1
```

| Directory | The cartridge |
|---|---|
| [`three_bank/`](three_bank/README.md) | Three banks calling and jumping across each other, and a jump through a table |
| [`uploading/`](uploading/README.md) | Reset speaks the audio upload protocol and sends a sound program |
| [`cop_vector/`](cop_vector/README.md) | The COP and native BRK vectors named beside reset |
| [`straddling_upload/`](straddling_upload/README.md) | The uploading cartridge with two instructions across the upload's edges |
| [`dispatching/`](dispatching/README.md) | Every indirect jump and call form, each to a target nothing else names |
| [`stalled_jump/`](stalled_jump/README.md) | A transfer started on the instruction before an indirect jump |
| [`unreadable_pointer/`](unreadable_pointer/README.md) | An indirect jump whose pointer lies in a register |
| [`button_dispatch/`](button_dispatch/README.md) | Two indirect jumps taken only when a button is down, read both ways |
| [`mixed/`](mixed/README.md) | A spread of the effect layer's constructs, then three vertical-blank interrupts |
| [`waiting/`](waiting/README.md) | A wait for the vertical-blank interrupt, twice |
| [`transfer/`](transfer/README.md) | A transfer into work RAM through the data port, run while the CPU is held |
| [`ram_code/`](ram_code/README.md) | A routine copied into work RAM and called there |
| [`hdma/`](hdma/README.md) | One HDMA write per frame while the program idles |
| [`irq/`](irq/README.md) | A timer request held under the interrupt-disable flag, a wait it ends, then taken |
| [`frame_press/`](frame_press/README.md) | A Start press that counts only on the one frame the tenth interrupt reads |
| [`proving/`](proving/README.md) | Every register proved the way real code proves it, and three jump tables, two of them bounded |
| [`moving/`](moving/README.md) | Bytes moved every way the transfer engines can, and a sprite table sent every frame |
| [`lifting/`](lifting/README.md) | Bytes sent from the image to the hardware every way the asset pass has a rule for |
| [`wrapping/`](wrapping/README.md) | A HiROM transfer that runs off its bank's end and on from the bank's start |
| [`mirrored/`](mirrored/README.md) | A program that runs through the fast mirror of the bank the tree places it in |
| [`running_bank/`](running_bank/README.md) | A HiROM program that proves its data bank from the bank the CPU runs in, every way a path arrives |
| [`staging/`](staging/README.md) | Ranges built in work RAM every way the shadow has a rule for, then sent to the hardware |
| [`declaring/`](declaring/README.md) | Transfers set up and started several times in one stretch of code, and five the code proves that the run never takes |
| [`landing/`](landing/README.md) | Uploads to every video memory in forced blank with the bases set afterwards, then a base flipped behind an upload, Mode 7, and an upload no frame draws |
| [`drawing/`](drawing/README.md) | One of everything an editable form has a grammar for: tile sheets at three depths, a palette, a tilemap, a sprite table, two HDMA tables, eleven blobs unpacked through one buffer, a Mode 7 block, and a sound program keying two voices on |
| [`bare_window/`](bare_window/README.md) | A byte read and a range sent through a save window with no save behind it, and a call into it taken only with B down |
| [`chip_half/`](chip_half/README.md) | A byte read from a DSP board's lower half, and a call into it and a jump into the expansion area taken only with B down |
| [`enumerating/`](enumerating/README.md) | Six routines that build what they send from tables of entries, called for only some of the entries: four with the index in a register a caller bounds, one loading and masking its own index, one writing its index before it loads it, one of them called from the vertical-blank handler |
| [`second_pass/`](second_pass/README.md) | A derivation and a cross-bank jump reaching one address under two widths, found in opposite orders by a first and a second pass |

Each directory's header builds its image as a function in `snaggletooth::examples`; `common.h` holds what they share — a LoROM or a HiROM image with a valid header, `put` to place bytes in it, and the vector layout the replay cartridges use — and `example_cartridges.h` includes them all and lists them for `snes_examples`. A test includes a cartridge's header and calls its function; a page names the cartridge and shows the tool's output on it. The code in each image is commented instruction by instruction with its address, so the source reads like a listing.

## See also

- [`../README.md`](../README.md) — the tools and the libraries behind them.
- [`../../docs/README.md`](../../docs/README.md) — the pages, each with the cartridge its examples come from.
