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

`copies.cmake` lists every copy: which plugin, which file here, and its path in that plugin's repo. 53 files, 165
copies, as of 11 December 2026:

| Folder | What | Copies in |
|---|---|---|
| `link/` | The link board (`LinkBoard`) | all nine |
| | The kick map (`KickMap`) | WUJI, SHIV, FELONY, MUGSHOT, SCRAM, EVICT, LOCKDOWN |
| | FELONY's board (`FelonyBoard`) | FELONY, VERDICT |
| | The vocal map and its frame (`VocalMap`, `VocalFrame`) | WUJI, SHIV, EVICT |
| | The vocal map's reader (`VocalMapReader`) | SHIV, EVICT |
| | The link reader (`LinkReader`) | SHIV, LOCKDOWN |
| | The song map's reader (`SongMapReader`) | MUGSHOT, EVICT |
| `companion/` | SHIV CUT's carve and its parts (`Carve`, `Bells`, `Curve`, `Linear`, `Notes`, `Svf`, `VocalSources`) | SHIV, EVICT |
| | The band analyser and FFT (`BandAnalyser`, `Fft`, `Fast`) | WUJI, SHIV, EVICT |
| `dsp/` | SHIV's EQ: `Filters`, `Dynamics`, `Spectrum` | SHIV, FELONY, EVICT |
| | FELONY's `Clipper` and `Oversampler` | FELONY, LOCKDOWN |
| | The vocal tap (`VocalTap`) | WUJI, SHIV, EVICT |
| `render/` | `Timing.h` | SHIV, EVICT |
| `tests/` | The carve's tests (`CompanionTests.cpp`) | SHIV, EVICT |
| `shared/` | The `wuja` library: primitives, WAV, Theme, LookAndFeel, widgets (its own README) | KAI, SCRAM, SHIV, MUGSHOT |

What is **not** in it yet, because the copies differ and sharing them changes code, not just where it lives: each
plugin's `Theme` (the shared part already sits in `shared/`), HALO (SHIV's and WUJI's have grown apart), MUGSHOT's own
`Clipper` and `Limiter`, the kick map's readers (each in its plugin's namespace), and SCRAM's and SHIV's own link and
song map readers. Each of those needs a pass that compares renders and window snapshots before and after.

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
