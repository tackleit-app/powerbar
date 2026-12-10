# powerbar

Live power readings for MacBooks, in the terminal and in the menu bar:

- **From charger**: watts the Mac is actually drawing from the charger,
- **Mac uses**: what the computer itself consumes,
- **Battery**: watts going into the battery (+) or coming out of it (−),

plus average **CPU**, **memory** and **swap** use,

plus a plain-language diagnosis: *Charging*, *Charging on hold, battery is draining*,
*Charger too weak*, *Charger connected but supplies no power* (cable or port problem).

No sudo, no kernel extensions. Readings come from the System Management Controller and refresh
every second; macOS's own battery telemetry (`ioreg`, `pmset`) refreshes only about once a minute.

```
$ powerbar
Charging · 86 %, full in 50 min
  From charger     25.1 W   (charger 70 W, 20.0 V)
  Mac uses          8.2 W
  Battery         +17.2 W   (12.83 V, +1.34 A)
  Health         83 % of design, 405 cycles
  CPU                12 %   (average over 5.0 s; load 2.76 3.77 6.80 on 8 cores)
  Memory            9.5 GB  (of 16 GB, 59 %, pressure normal)
  Swap              927 MB  (of 2.0 GB allocated)
  Source: SMC, live (about 1 s)
```

## Install

```sh
brew install tackleit-app/tap/powerbar
```

Menu bar (uses [SwiftBar](https://github.com/swiftbar/SwiftBar), free and open source):

```sh
brew install --cask swiftbar
powerbar plugin install            # refreshes every 5 s; --interval 10 for less often
```

The menu bar shows `in→use W` while charging (e.g. `31→12W`), the load on battery, and a red
warning triangle when the battery drains although a charger is connected. Click it for details
and a live view in Terminal.

Choose what the menu bar shows at all times in the menu under *Show in menu bar* (power, battery %,
CPU, memory, swap), or from the terminal:

```sh
powerbar menubar power,cpu,memory,swap     # e.g. 31→12W  CPU 23%  RAM 11G  Swap 903M
powerbar menubar toggle battery
powerbar menubar                            # show the current choice
``` Enable *SwiftBar > Preferences > Launch at Login* to keep it after a restart.

Without Homebrew: `make && sudo make install` (needs the Xcode Command Line Tools:
`xcode-select --install`).

## Usage

```
powerbar                  one reading
powerbar -w [SECONDS]     live view (default every 1 s); Ctrl+C prints averages and energy (Wh)
powerbar --csv [SECONDS]  CSV rows, e.g. powerbar --csv 5 > power.csv
powerbar -n COUNT ...     stop after COUNT readings
powerbar --slow           use only the battery driver (once-a-minute values)
powerbar plugin install | uninstall
powerbar menubar [ITEMS] | toggle ITEM     what the menu bar shows at all times
```

CPU use is averaged since the previous run (in the menu bar: since the last refresh; on a first
run, over about 1 s) and shown with the 1, 5 and 15 minute load average. In the live view each row
averages the CPU since the row before, and Ctrl+C also prints the average CPU, memory and swap use.
Memory is counted like Activity Monitor's *Memory Used* (app memory + wired + compressed).
`--csv` adds the columns `cpu_pct`, `mem_used_gb` and `swap_used_gb`.

## Compatibility

- **Apple Silicon MacBooks**: full support (tested on MacBook Pro 13" M1, macOS 27).
- **Intel MacBooks**: falls back to the battery driver where the SMC keys differ; values then
  refresh about once a minute.
- **Desktop Macs**: no battery; the SMC system power is shown where available.

The SMC keys used (`PDTR`, `PSTR`, `B0AV`, `B0AC`) are not documented by Apple and may change
in future hardware. `powerbar --slow` always works as a fallback.

## Uninstall

```sh
powerbar plugin uninstall
brew uninstall powerbar
```

## Development

```sh
make test                                  # unit tests + smoke run
make ARCHS="-arch arm64 -arch x86_64"      # universal binary
```

Releasing: see [RELEASING.md](RELEASING.md).

## License

MIT
