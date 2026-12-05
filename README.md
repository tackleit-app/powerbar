# powerbar

Live power readings for MacBooks, in the terminal and in the menu bar:

- **From charger**: watts the Mac is actually drawing from the charger,
- **Mac uses**: what the computer itself consumes,
- **Battery**: watts going into the battery (+) or coming out of it (−),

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
and a live view in Terminal. Enable *SwiftBar > Preferences > Launch at Login* to keep it after a restart.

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
```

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
