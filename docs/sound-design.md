# Generated sound for gft, composed in lvl

Status, 2027-01-01: all five phases are done. The engine is [lvl-sound](https://github.com/briancairl/lvl-sound), which
also reads recordings and opens the sound device. gft plays everything there is to hear through one mixer, what is
composed wherever a recording can be named, and tells songs what is happening there. lvl has the editor for them.
How the editor's part works is in `CLAUDE.md`, under "Songs and sounds".

**Goal.** One sound engine, used by lvl to compose and by gft to play. Songs, MIDI files and designed sounds
go in the slots that hold recorded audio today, and recorded audio keeps working.

## What there was before

| | Has | Lacks |
|---|---|---|
| lvl-sound | A graph of elements (sequencer, piano roll, drums, oscillator, soundfont, delay, reverb, vibrato, pitch modulation, speaker), scenes, waves and curves for their parameters, MIDI, soundfonts, a JSON format | Sound output, signals from the game, anything to edit a song with. |
| gft | Ambient tracks by region, season and day/night; weather tracks; sounds by material and event; reverb and delay per region | Anything generated. Each track runs its own reverb and delay, at 11 kHz. |
| lvl | Every slot that names an audio file | Any sound output: it cannot even play the files it assigns. |

## One slot, any kind of sound

A slot already names a file. What the file is decides how it plays, so switching is choosing another file:

| File | In a track slot (region, weather) | In a sound slot (material events) |
|---|---|---|
| `.ogg`, `.wav`, `.flac` | streamed, as now | loaded, as now |
| `.mid` | played live through the project's soundfont | rendered at load |
| `songs/*.song.json` | played live | rendered at load |
| `sounds/*.sound.json` | not offered | rendered at load |

Track slots keep their season, day/night, proximity and level fades, because those only set a volume.

Sound slots are rendered to a buffer when the level loads. The game then has an ordinary sample, so nothing in the
event code changes. A sound can ask for several renderings (`"variants": 4`) with a different seed each, so that
repeated hits are not identical.

### Where gft depends on playback timing

From reading `game/src/system/audio.cpp`:

1. **A sound's slot is freed when its sample reports that it has stopped.** Rendering first keeps this true. A live
   sound with a long tail would hold one of the 32 slots until it decayed.
2. **A track that fades below 1% is stopped, and starts from the top when it returns.** Harmless for wind, wrong for
   a song. A silent song keeps its clock running and skips the rendering, so it comes back in the right bar.
3. **Footsteps are one loop, restarted when the ground changes.** Unchanged at first. Generated steps could later be
   triggered by the walk animation's frames instead.
4. **Weather tracks appear to go silent for a whole level transition.** Their volume is set on the stream but never
   recorded in `playback.level`, which stays 0 and is what the transition scales. Not confirmed by ear.

## The engine

A repository of its own, [lvl-sound](https://github.com/briancairl/lvl-sound), which lvl and gft each depend on at a
pinned commit. It knows nothing of ImGui, SFML, levels or the game.

- **Memory**: the caller hands it one block. Nothing is allocated while playing.
- **Threads**: sound is rendered where it is asked for: in the audio callback in lvl, and on the thread SFML streams
  from in gft, so that a long frame is not heard. In the browser gft refills its streams from the frame loop, and so
  renders ahead. In lvl a changed song is handed over to the callback whole, under a lock held for as long as it takes
  to exchange a pointer.
- **Notes**: `{start, length, pitch, velocity}` in ticks, over all 128 pitches, in clips of any length. Step patterns
  stay for drums and sequencers.
- **Formats**: one JSON reader and writer, a template over the JSON type, so lvl and gft share the code and the format
  cannot drift between them.
- **MIDI**: a small reader of our own. TinyMidiLoader merges all tracks and converts times to milliseconds, which
  loses the bars and lanes that an editor needs.

### Soundfonts

**TinySoundFont**, as one more instrument in the graph.

| | Licence | Verdict |
|---|---|---|
| TinySoundFont | MIT | One header, replaceable allocator, reads SF2, and SF3 with stb_vorbis |
| FluidSynth | LGPL-2.1 | Most complete, but has to stay replaceable by the user: awkward for a static or wasm build |
| FluidLite | LGPL-2.1 reported; GitHub cannot identify it | Same concern |
| sfizz | BSD-2-Clause | Good, but for SFZ rather than SF2 |

What to know about it:

- **No modulators, and no reverb or chorus sends.** Some fonts will sound plainer than in FluidSynth. Our own reverb
  covers part of that.
- **It expands samples to 32-bit floats**, twice their size in an SF2 and four times while loading. Ours is patched to
  play them from the file, so one takes no more than its own size. That is still much for a game, hence lvl makes
  fonts holding only the instruments that are picked from a bigger one, or that the songs use.
- It allocates voices and channels on first use. Setting the voice limit and touching all 16 channels at load avoids
  that.
- The project refuses AI-written contributions, so any fix we make stays a local patch.

**The font itself needs choosing.** GeneralUser GS allows use in software, but its author cannot vouch for the origin
of every sample. FluidR3 is reported as MIT, second-hand. Check either before shipping it.

### Output

**miniaudio** (public domain or MIT-0), for lvl and gft alike. It covers Linux and the browser, and reads recordings. It
is in lvl-sound's `//playback`, apart from the engine, which needs none of it.

## Dynamic music

gft measures a few named signals, each from 0 to 1: `daylight`, `rain`, `wind`, `cold`, `season`, `speed`, `danger`.
A song can use them in three ways, all authored in lvl:

- **Modulation**: a signal drives any parameter over a range, such as rain opening a filter.
- **Scenes**: as a bar begins, the first of the song's rules that holds says which scene plays. A rule is a signal and a
  range for it.
- **Generators**: elements that write notes instead of holding them: a random walk in key, an arpeggiator, a Euclidean
  rhythm, a drone. They are seeded, so the same seed gives the same music.

Parameters also move without the game: a **wave** goes up and down by the beat, and a **curve** is drawn for a scene, which may have a
second shape that the game turns it into.
Both are part of the song and add to what the parameter is otherwise, which is what it is set to or what a signal has it
be. So a song's own movement and what the game does to it can go together.

gft's rule against AI-generated assets holds. The engine is code, but songs, sounds and rules are yours to write, and I
will only add plain test tones for the tests.

## In lvl

Songs and sounds turned out to be the same thing but for whether they end, so one window has both.

- **Song window**: transport, lanes, scenes, and a piano roll with draw, move, resize, velocity, box select, snap,
  scale highlighting and a playhead. Under it, a lane for the curve of any one parameter. Drawn with ImGui.
- **Instrument graph**: the elements and wires of a lane, on a canvas in the same window.
- **Sounds**: design a one-shot, hear it, set its variants.
- **Play buttons** on every existing audio slot, recorded files included.
- **MIDI import** into a song, one lane per track and channel.
- Songs need an undo of their own, as lvl's covers only layers.

## Phases

Each is useful by itself and gets its own pull request.

1. **Engine** (done): the graph, notes, MIDI, soundfonts, and a command-line renderer. A song takes 0.4% to 1.9% of
   a core of an i7-12700K, and 0.7% to 3.1% as WebAssembly. Not yet measured with a real soundfont, which costs more.
2. **gft slots** (done): `.mid`, songs and sounds in the existing slots, natively and in the browser.
3. **lvl editor** (done): sound output, play buttons, the Songs window, MIDI import, soundfont trimming. The game
   plays with the project's soundfont, and a trimmed one is used in its place by naming it in the game's own config.
4. **Dynamics** (done): signals, modulation, scene rules and generators. How hard the game says that it rains, blows or
   is dangerous was chosen by reading its numbers, and is to be tuned by ear once there is a song to do it with. Sounds
   follow nothing, as the game renders them once. They can have waves and curves.
5. **Unify** (done): recorded tracks and sounds go through the same mixer, with one full-rate reverb and delay for where
   the player is instead of one per track. How loud a sound is from where is OpenAL's own rule, worked out from what was
   measured of it. The reverb decays as it did, and now has the highs that running at 11 kHz took away.
