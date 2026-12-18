# Glizzarine Hollow V3.1

Auto EQ, warmth, 12-string and effects for acoustic guitar. A plugin of its own: it does not touch the two Transmitters. In Cakewalk it keeps the name "Glizzarine Hollow", so your songs with test 2 open with V3.

## Build

1. In your GitHub repository, upload all files from this folder except `build.yml` and let them replace the old ones.
2. `build.yml` has not changed since test 2. Nothing to do there.
3. **Actions** tab: wait until **build** is green, download `GlizzarineHollow-Windows` under **Artifacts**.
4. Close Cakewalk. Copy `VST3/Glizzarine Hollow.vst3` to `C:\Program Files\Common Files\VST3\` and replace the old one.

The top left of the window now says **Glizzarine Hollow V3**, so you can see which one is installed.

## New in V3

- **Live** (top bar): for playing through the plugin. Normally the plugin listens about a fifth of a second ahead (2.4 seconds with Backwards breath), so it can react before each pluck. That is what you heard as delay, not your PC: the plugin uses only 6 to 9 % of one CPU core. With Live on there is no delay. Tune, Squeak, Backwards breath, Music box and the made-up octave strings rest while it is on, because they need to hear ahead. The 12-string still adds its doubled strings. Turn Live off for mixing recorded tracks.
- **Gate** (12-string): hands sliding on the neck, knocks and other noises no longer start extra strings. Higher ignores more. At 0 it is off.
- **Strum** (V3.1): soft up-strums count again, and soft strums get fuller extra strings. A chord left to ring is still strummed only once. If strums are still missed, turn **Gate** down; if a ringing chord gets strummed again, turn it up.
- **Pluck** (Clean up): softens plucks that jump out, especially on the low strings. Only the first moment of each note, so no swells. 0 = off.
- **Auto EQ**: highs are only cut a little now, and the goal has a bit more presence and air. Test 2 had a mistake that stacked high cuts and drew the curve wrong. Press **Analyze again** in your songs to get the new suggestion.
- **Window**: the logo is a glowing ring around Warmth. The arm of the G is the knob's pointer. The ring glows with Warmth, breathes with your playing and flares with every pluck. The Auto EQ has its own panel.

## Auto EQ

- Press **Analyze** and play. After 30 seconds of guitar the EQ appears. The song remembers it.
- **Goal**: the built-in warm backing guitar, or **Load a song...** (WAV or MP3).
- Drag a point to move it. Mouse wheel: wider or narrower. Right-click: remove or back to the suggestion. Double-click: add a band.
- Presets never change the EQ, Output or Live.

## Good to know

- 12-string: Pick for fingerpicking, Strum for chords. Bright / Natural chooses the sparkle. Attack and Release shape the extra strings.
- One effect at a time. For two, put the plugin on the track twice, with Warmth 0 and EQ Amount 0 in the second one.
- Your own presets are in `Documents\Glizzarine Hollow\Presets`. Double-click a knob to reset it.
