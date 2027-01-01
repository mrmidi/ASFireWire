# konnekt-probe

A small command-line tool that reads and writes TC Electronic **Desktop Konnekt 6**
controls over FireWire on **macOS 10.14 Mojave and older**, where Apple's
`IOFireWireLib` still exists. It mirrors the register table of the ASFireWire
Konnekt control module (`ASFWDriver/Audio/Protocols/DICE/TCElectronic/TcKonnektDesktop6.hpp`)
so that table can be checked on real hardware before the module is tested on macOS 26.

## Build

Command Line Tools are enough (`xcode-select --install`):

```
clang++ -std=c++17 -O2 -framework IOKit -framework CoreFoundation konnekt_probe.cpp -o konnekt-probe
```

## Use

```
./konnekt-probe list                         # FireWire devices
./konnekt-probe dump                         # every control, decoded, with raw value and address
./konnekt-probe set "Master Level Backlight" off
./konnekt-probe set "Speaker Dim Level" -20
./konnekt-probe set "Headphone Source" daw
./konnekt-probe meters                       # live meters, Ctrl+C to stop
./konnekt-probe snapshot before.txt          # save 0x0000-0x0400 and 0x2000-0x2200
./konnekt-probe diff before.txt after.txt    # registers that changed
./konnekt-probe raw-read 0x0008 36           # quadlets relative to DICE 0x00a01000
```

`set` writes one quadlet, reads the segment back and reports what the device kept.
Compare each change with TC Near (it updates its window when the device changes).

### If reads fail

The TC Near driver may hold the device exclusively. For the test, unload it:

```
kextstat | grep -i tc            # find the driver's bundle id
sudo kextunload -b <bundle id>
```

Reconnect the Konnekt or restart to get the TC driver back.

## Finding unmapped registers (M40 reverb)

The Linux reference does not map the Desktop Konnekt 6 reverb. To find it, with TC Near open:

1. `./konnekt-probe snapshot a.txt`
2. change one reverb control in TC Near (e.g. Hall -> Room)
3. `./konnekt-probe snapshot b.txt`
4. `./konnekt-probe diff a.txt b.txt`

Repeat per control. The changed offsets go into the control table.

If reads only work with the TC driver unloaded, do it in rounds: set the reverb
in TC Near, unload the driver, take a snapshot, reconnect the Konnekt (the driver
comes back), change one control, unload again, take the second snapshot.

## Safety

`set` only writes the fields in the table, with values clamped to the ranges
the Linux reference uses. There is deliberately no raw write command.
