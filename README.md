# uviemon

uviemon is a low-level debug monitor for LEON/SPARC processors. It reaches the on-chip
Debug Support Unit (DSU) over JTAG through an FT2232H USB bridge, over a
SpaceWire link using RMAP through a GRESB endpoint, over Ethernet using
the EDCL link of a GRETH core, or over a serial link to a GRLIB AHBUART core.
It also provides a native GDB Remote Serial Protocol server.

Target support:

- GR712RC and GR740: target-validated
- GR716 and GR716B: implemented from their documentation only; not target-validated

## Debug links

- **JTAG**: direct boundary-scan access through an FT2232H bridge, using
  libftdi1 by default. An optional D2XX backend can be built when the vendor
  driver is installed locally.
- **RMAP**: talks to a GRESB-capable endpoint, by default the
  [spw_bridge](https://github.com/uviespace/spw_bridge/) daemon on
  `localhost:1234`, or a hardware GRESB device on the target's SpaceWire
  link.
- **Ethernet (EDCL)**: talks EDCL over UDP to a GRETH/GRETH_GBIT core,
  with default target address `192.168.0.51` and a 1 kB EDCL buffer. The
  Ethernet backend is pending hardware verification: an Ethernet link to an
  EDCL-capable target has to be wired before a transaction can be exercised.
- **AHBUART**: talks to a GRLIB AHBUART core over a raw 8N1 serial port,
  default `/dev/ttyS0` at 115200 baud with a 1000 ms response timeout.
  `--baud` selects the baud rate and `--uart-timeout` the timeout. This
  serial debug link is separate from the APBUART console forwarding selected
  by `-u`/`--uart`. The GR712RC and GR740 do not expose an AHBUART core.

## GDB server

The console command `gdb [<port>]` and the startup switch `--gdb [<port>]`
start a native GDB Remote Serial Protocol server on TCP port 2222 by default.
The server provides the SPARC 72-register
target description, register and memory access, continue and single-step
with Ctrl-C interruption, software breakpoints using trap 1, synthetic
per-CPU threads, and monitor commands through the native console parser.
The `gdb` command also accepts `status`, `stop`, `reset` and `postload`.

## Requirements

Building uviemon requires:

- a C compiler and GNU make
- GNU readline development files
- libftdi1 and libusb-1.0 development files
- optionally Lua 5.5, 5.4 or 5.3 development files, detected through `pkg-config`

## Installation

### Arch Linux

Install the build dependencies:

```bash
sudo pacman -S --needed base-devel libftdi libusb readline pkgconf lua
```

The `lua` package is optional; omit it if Lua scripting support is not needed.

Build and install:

```bash
make
sudo make install
```

### Ubuntu

On Ubuntu 22.04 or 24.04, install the build dependencies:

```bash
sudo apt update
sudo apt install build-essential pkg-config libreadline-dev libftdi1-dev libusb-1.0-0-dev liblua5.4-dev
```

The `liblua5.4-dev` package is optional; omit it if Lua scripting support is
not needed.

Build and install:

```bash
make
sudo make install
```

The default installation prefix is `/usr/local`. Override it with `PREFIX`,
and use `DESTDIR` for staged package builds:

```bash
make install PREFIX=/usr DESTDIR=/path/to/staging
```

`make install` installs the `uviemon` binary, the `uviemon(1)` manual page and
the user manual PDF. `make uninstall` removes them.

On other distributions, install the equivalent GNU toolchain, `pkg-config`,
readline, libftdi1 and libusb-1.0 development packages.

## Building

uviemon is built with GNU make:

```bash
make
```

or directly with `make -C src`.

Lua scripting support is detected through `pkg-config` and is optional;
`make LUA=0` disables it. With Lua support, extension scripts can be loaded
from a directory with `import lua <directory>`. The bundled IWF flash
extension is in [`src/extensions/iwf_flash.lua`](src/extensions/iwf_flash.lua).

The alternate D2XX transport backend is not part of this distribution. It is
built only when the FTDI D2XX driver is available locally:

```bash
make -C src D2XX=1 FTDI_DIR=<path-to-d2xx>
```

## Usage

List the available JTAG cables and open the first one:

```bash
uviemon --jtag-list
uviemon --jtag-cable 0
```

Use RMAP, Ethernet EDCL or an AHBUART serial link:

```bash
uviemon --rmap 127.0.0.1:1234
uviemon --eth 192.168.0.51 --eth-bufsize 4
uviemon --ahbuart /dev/ttyUSB0 --baud 115200
```

Start the GDB server at start-up:

```bash
uviemon --gdb 2222
```

Run a batch file at start-up:

```bash
uviemon --jtag-cable 0 --batch run.cmd
```

The complete switch reference is in the manual page and in the user manual.

## Documentation

The user manual is available as
[`docs/usermanual/UVIEMON-UVIE-UM-001.pdf`](docs/usermanual/UVIEMON-UVIE-UM-001.pdf).
Its LaTeX sources are in [`docs/usermanual/`](docs/usermanual/) and are
rebuilt with:

```bash
make docs
```

The `uviemon(1)` manual page source is
[`docs/man/uviemon.1`](docs/man/uviemon.1).

## Lecture Run-Time Limit

If `/tmp/.uviemon_timelock_NNN` exists when uviemon starts, the session ends
after the number of seconds given by the suffix. The suffix is one or more
decimal digits, so `/tmp/.uviemon_timelock_60` and
`/tmp/.uviemon_timelock_3600` are both valid. When the limit expires, a
running target is stopped as if the operator had pressed Ctrl+C, and
uviemon then leaves the console and closes the link normally; the target is
not reset. This is intended for lecture and laboratory sessions where a target
program may keep the console busy and no interactive shell is available.
Remove the file to disable the limit.

## Credits

The current implementation is a full re-write of the original version.

- Matthias Rosezky: developed the original version of uviemon as part of his
  Bachelor thesis, based on initial research by Armin Luntzer
- Johann Böhm <johann.boehm@univie.ac.at>: maintainer of the original version
- Armin Luntzer <armin.luntzer@univie.ac.at>: current maintainer

## License

uviemon is distributed under the European Space Agency Public License, Weak
Copyleft v2.5 (ESA-PL-2.5). The full licence text is in
[`LICENSE`](LICENSE).

Copyright (c) 2026 Armin Luntzer <armin.luntzer@univie.ac.at>

The D2XX library is not part of this distribution and remains under the
licence terms of its vendor.
