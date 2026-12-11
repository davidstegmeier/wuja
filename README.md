# wuja: the family's shared code, kept once

The nine plugins (WUJI, SHIV, FELONY, VERDICT, MUGSHOT, KAI, SCRAM, EVICT, LOCKDOWN) carry copies of each other's code:
the link board, the kick map, the vocal map, SHIV CUT's carve, SHIV's EQ filters, FELONY's clipper and oversampler,
and the `shared/` library KAI and SCRAM made. Until now each copy had a drift test against one sibling, and a fix had to
be copied into every repo by hand. This repo holds **the one copy of each file**, and `sync.cmake` carries it to every
plugin.

The plugins still build on their own: each keeps its copies where they always were, so a plugin's build, its installer
and the install scripts don't need wuja. Only the test `wuja.drift` and a change to shared code do.

## Where it goes

Clone it beside the plugins, in the same folder:

```
Wuji/
  wuja/          <- this repo
  Vocal chain/   (SHIV)
  KAI/
  ...
```

A plugin is found by the `project()` name in its CMakeLists.txt (Xiao, Hong, Heng, Liangu, Kai, Taixu, Wuji, Evict,
Lockdown), so the folders can be called anything.

## What is in it

`copies.cmake` lists every copy: which plugin, which file here, and its path in that plugin's repo. 68 files, 208
copies, as of 11 December 2026:

| Folder | What | Copies in |
|---|---|---|
| `link/` | The link board (`LinkBoard`) | all nine |
| | The kick map (`KickMap`) | WUJI, SHIV, FELONY, MUGSHOT, SCRAM, EVICT, LOCKDOWN |
| | FELONY's board (`FelonyBoard`) | FELONY, VERDICT |
| | The vocal map and its frame (`VocalMap`, `VocalFrame`) | WUJI, SHIV, EVICT |
| | The vocal map's reader (`VocalMapReader`) | SHIV, EVICT |
| | The kick map's reader (`KickMapReader`, EVICT's), in each plugin's namespace (below) | SHIV, FELONY, SCRAM, EVICT, LOCKDOWN |
| | The link reader (`LinkReader`) | SHIV, LOCKDOWN |
| | The song map's reader (`SongMapReader`, with EXHIBIT's maps) | MUGSHOT, EVICT |
| `link/f2/` | FROM SONG MAP's reader (`SongMapReader`, F2: CLEAR TO DROP's drops), in each plugin's namespace | SHIV, SCRAM |
| `companion/` | SHIV CUT's carve and its parts (`Carve`, `Bells`, `Curve`, `Linear`, `Notes`, `Svf`, `VocalSources`) | SHIV, EVICT |
| | The band analyser and FFT (`BandAnalyser`, `Fft`, `Fast`) | WUJI, SHIV, EVICT |
| `dsp/` | SHIV's EQ: `Filters`, `Dynamics`, `Spectrum` | SHIV, FELONY, EVICT |
| | FELONY's `Clipper` | FELONY, LOCKDOWN, MUGSHOT |
| | FELONY's `Oversampler` | FELONY, LOCKDOWN |
| | The vocal tap (`VocalTap`) | WUJI, SHIV, EVICT |
| | RESONANCE (`Resonance`, EVICT's port of SHIV's), through a `ResonancePlace.h` each plugin keeps for its includes | FELONY, EVICT |
| `render/` | `Timing.h` | SHIV, EVICT |
| `tests/` | The carve's tests (`CompanionTests.cpp`) | SHIV, EVICT |
| | The test programs' checks (`Check.h`) | FELONY, EVICT, LOCKDOWN |
| `remote/` | REMOTE's broadcast addresses and OSC packets (`Broadcast`, `OscPacket`, WUJI's), in each plugin's namespace (`RemotePlace.h`) | WUJI, SHIV, FELONY |
| `util/` | `FromChars.h`: numbers read and written the same on every platform | SHIV, LOCKDOWN |
| `ui/` | SHIV's look (`Theme`: skins, typefaces, materials, the brand), in each plugin's namespace (below) | SHIV, EVICT, LOCKDOWN |
| | SHIV's controls as EVICT took them (`Controls`: dials, switches, segmented choices), in the Theme's namespace | EVICT, LOCKDOWN |
| `shared/` | The `wuja` library: primitives, WAV, Theme, LookAndFeel, widgets (its own README) | KAI, SCRAM, SHIV, MUGSHOT |

FROM SONG MAP's reader (`link/f2/`) works the same way, with `SongMapPlace.h` defining `WUJA_SONGMAP_NAMESPACE`. MUGSHOT's
and EVICT's song map reader (`link/SongMapReader.*`) reads the same maps but is another implementation (EXHIBIT's maps
too, this process only); making the two one is a change of code, for later.

The kick map's reader is one file in five namespaces: each plugin keeps a `KickMapPlace.h` beside it (not shared) that
includes its kick types and defines `WUJA_KICKMAP_NAMESPACE` (xiao, hong, taixu, evict, lockdown), and the reader is
`<that namespace>::link`. Sharing it carried EVICT's ROLE KICK (an EVICT on the kick track as a source) to SHIV,
FELONY and SCRAM, whose copies had missed it. MUGSHOT takes FELONY's clipper in FELONY's namespace (its bus has a
using-declaration); a kit rendered through it was the same to the byte before and after.

SHIV's `Theme` (`ui/`) works the same way: each plugin's `ThemePlace.h` (not shared) defines `WUJA_THEME_NAMESPACE` and
`WUJA_THEME_DATA`, the binary data with the Barlow typefaces and the artist's logo. The only change of code in sharing it:
`productBrand` takes the name and, for SHIV CUT, a tail in the accent colour (`"SHIV", "CUT"`). EVICT's 54 window
snapshots and SHIV's, SHIV CUT's and LOCKDOWN's windows were the same to the pixel before and after.
`Controls` uses the Theme's namespace; EVICT's ROLE button moved to its own file (`RoleButton`), and what is left is
LOCKDOWN's copy to the byte. SHIV's own controls have grown more (hold and number buttons, rings) and stay SHIV's.
RESONANCE's two copies differed only in where they find their headers: `ResonancePlace.h` includes them, and FELONY's
and EVICT's compiled `Resonance.cpp` are the same to the byte, before and after.
REMOTE's files (`remote/`) differed only in their namespace, which `RemotePlace.h` defines; every object file that
includes them in WUJI, SHIV and FELONY compiled the same to the byte before and after.

What is **not** in it yet, because the copies differ and sharing them changes code, not just where it lives: the
other plugins' own `Theme` (FELONY's, VERDICT's, MUGSHOT's, KAI's, SCRAM's; the shared part already sits in
`shared/`), HALO (SHIV's and WUJI's have grown apart), MUGSHOT's
`Limiter` (an older copy of FELONY's: sharing it changes MUGSHOT's sound), SCRAM's and SHIV's own link readers (grown
apart), and the two song map readers (above). Each of those needs a pass that compares renders and window snapshots
before and after.

## Changing shared code

1. Change the file here in wuja (or in any plugin, then take it in: `cmake -D FROM=Xiao -P sync.cmake`).
2. Carry it to every plugin: `cmake -P sync.cmake` (it writes only the copies that differ and lists them).
3. Build and test the plugins it changed. Commit each repo, with the same message.

`cmake -D CHECK=1 -P sync.cmake` only compares, and lists every copy that differs or is missing. `-D ONLY=<plugin>`
limits either to one plugin. Line endings never count (the repos check text out by `.gitattributes`, CRLF on Windows).

Each plugin's build adds the test `wuja.drift` when wuja sits beside it: the same check, for that plugin's copies. The
older pairwise tests (`link.drift`, `kickmap.drift`, `carve.drift`, `eq.drift`, `shared.drift`) still run and still
pass while the copies are the same; they can go once every machine has wuja beside the plugins.

## Adding a copy

A new file shared, or a plugin taking a copy: put the file here and add one line per copy to `copies.cmake`
(`"<project>|<file here>|<path in the plugin>"`), then run the sync.
