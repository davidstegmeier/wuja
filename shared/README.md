# shared: the code KAI and TAIXU share

KAI and TAIXU used to carry copies of each other's code (the audit of 2026-10-31, "Across plugins"). This folder holds
that code once, as a small library. The folder is vendored in both repos, `KAI/shared` and `TAIXU/shared`, and **the two
copies must stay the same, byte for byte**. Line endings are the exception: both repos check out text by
`.gitattributes` (`* text=auto`).

## What is in it

| File | Namespace | What |
|---|---|---|
| `include/wuja/dsp/Primitives.h` | `wuja::dsp` | Every DSP building block either engine uses: `Delay` and `Allpass` (each engine picks how `clear()` works: `Clear::lazy`, O(1) with a check on every read, KAI's; or `Clear::zeroing`, TAIXU's; both have clearRecent / markStale / wipe for emptying a running line a part at a time), `OnePole`, `BandGains` / `BandDecay`, `Svf` and `SvfBand`, `decayGain`, `Lcg`, `Ramp`, `Noise`, `Saw`, `Square`, `hash01`, `softClip`, `dbToGain` / `gainToDb`, `ratioOf`. Header only, no JUCE. |
| `include/wuja/io/Wav.h` | `wuja::io::wav` | The renderers' WAV reader and writer (16/24/32-bit PCM and 32-bit float in, 24-bit PCM out, malformed or unwritable input refused). Header only, no JUCE. |
| `include/wuja/ui/Theme.h`, `src/ui/Theme.cpp` | `wuja::ui` | The plugin's `Style` (palette, text sizes, focus rules), the Barlow Semi Condensed fonts (`font`, `numbers`, `heading`, `Typefaces`), `units::minus` and `units::ms`, `gearPath`, `chevron`, `textWidth`, `describe`, `tabFocusable`, `TextValue`, the focus-ring calls. |
| `include/wuja/ui/LookAndFeel.h`, `src/ui/LookAndFeel.cpp` | `wuja::ui` | The LookAndFeel both draw with: knob, text button, switch, popup menu and alert fonts, from the plugin's palette. Each plugin derives its own from it for what only it draws. |
| `include/wuja/ui/Widgets.h`, `src/ui/Widgets.cpp` | `wuja::ui` | The parameter controls both use: `Switch`, `Segmented`, `ChoiceMenu` and `drawMenuBox`. |
| `CMakeLists.txt` | | The targets and the drift test (below). |
| `check-drift.cmake` | | The drift check (below). |

How a plugin uses it:

- `add_subdirectory(shared)` after `enable_testing()`, then link `wuja_shared` (an INTERFACE target: the include path) to
  the engine. Each engine keeps its own names for the primitives in its `src/dsp/Primitives.h` (using-declarations, and
  its `Delay` with the clear it needs), and each renderer calls `wuja::io::wav` directly.
- `wuja_shared_ui (<target>...)` adds the UI sources to the plugin's shared-code target(s), so they compile with that
  plugin's JUCE modules, definitions and warnings.
- The plugin defines `const wuja::ui::Style& wuja::ui::style()` in its own `Theme.cpp`: its palette, its embedded font
  data, its text sizes and the few choices its controls make differently (focus from Tab only or from a click too, how
  the focus ring is drawn, the arrow keys on a menu, a segmented row as a radio group). The shared code reads that, so
  each window looks and behaves as it did before the code was shared. One plugin binary holds one `style()`.

When the library was made (2026-11-01), each plugin's renders and window snapshots were compared from before and after
it, to the byte, and none had changed; nor had the tests' results or the engines' CPU cost.

## What is not in it, and why

- **The knobs and the values written as text** (`Knob`, `DragValue`, KAI's `Dial`, TAIXU's `ParameterSlider`): each
  plugin redesigned their gestures on 2026-10-31 in a different direction (KAI: a click focuses, Home sets the default,
  a stepped value moves one step per 6 px, the wheel one step per notch; TAIXU: focus from Tab only, Delete sets the
  default and Home / End the ends, a relative drag that Shift makes finer without a jump, the wheel in proportion to its
  travel), and their layouts and dimming differ. Sharing them would change one plugin's gestures or need a switch per
  gesture. Once the two agree on one set of gestures, they can move here; their drawing already uses the same palette.
- **The rest of each `Theme`**: the colour tokens (`colours::`), the text-size ramps, the wordmarks, the backdrops (TAIXU's
  clouds), the panel headers, the step glyphs (TAIXU's BLOOM / FLOW / CLEAR, KAI's GAP) and most of `units` differ
  between the plugins in their values or their text (KAI writes a real minus sign in every unit and "-inf dB", TAIXU
  only in some). Those stay in each plugin, which maps its tokens into its `Style`.
- **Each plugin's focus ring, tooltips and own styles** (KAI's alert windows in its look, TAIXU's ARM and BYPASS
  buttons, its linear slider and resize corner): in each plugin's LookAndFeel, derived from the shared one.

## Changing it

1. Change the code in one repo's `shared/` and build and test that plugin.
2. Copy the folder over to the other repo (`robocopy KAI\shared TAIXU\shared /MIR`, or the other way), build and test that
   plugin too. A change to `Style` needs the other plugin's `style()` updated in the same step.
3. Commit it in both repos, one commit each, with the same message.

The check: `cmake -P shared/check-drift.cmake` compares this copy with the other repo's and lists every file that is
missing or different. Without a path it looks for `../KAI` or `../TAIXU` beside the repo, then beside its main checkout
(for a git worktree, which sits elsewhere); give the path when the repos are elsewhere:
`cmake -P shared/check-drift.cmake -- C:/path/to/TAIXU`. The build adds it as the ctest test `shared.drift` when it finds
the other repo (or when `WUJA_SHARED_OTHER` names it), so `ctest` fails as long as the copies differ, including while
only one repo has this folder.

## Its own repo later

The folder is self-contained: it needs only CMake and, for the UI part, JUCE from the plugin. Once there is a remote for
it, it can move to its own repository, and each plugin would take it with FetchContent at a pinned commit instead of the
vendored folder:

```cmake
FetchContent_Declare(wuja_shared GIT_REPOSITORY <its remote> GIT_TAG <commit>)
FetchContent_MakeAvailable(wuja_shared)
```

The drift check then goes: both plugins pin a commit, and moving one plugin forward is a change of its pin.
