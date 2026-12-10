# Importing Audacity sessions

`tools/import_aup3.py` turns an Audacity project (`.aup3`) into a timeline of this editor: text
that references the original audio files, instead of Audacity's copies of every sound.

```sh
python3 tools/import_aup3.py SESSION.aup3 PROJECT_DIR [--timeline ID] [--search DIR]... [--copy] [--dry-run]
```

From the editor: **Import media** with a `.aup3` path, or drop the `.aup3` on the window. It runs
in the background (the status bar says when it is done) and opens the new compositor; the
**Copy into project** toggle of the Media panel decides `--copy`.

- `PROJECT_DIR` is created when it is not a project yet. The timeline is named after the session
  (`--timeline` to choose); importing over an existing timeline is refused.
- `--search DIR` (repeatable): where the original audio files are (default: the session's folder,
  recursively).
- `--copy` copies the session's audio files into the project's `media/` folder (an independent
  project); without it they are referenced where they are. FLACs extracted from the session are
  always written inside the project (`imported/<session>/`).
- `--dry-run` analyses the session and prints the commands without writing anything.
- Needs `python3` (standard library only) and `ffmpeg`. The project is written with the `video`
  CLI (`bin/video` beside the script, or `--video PATH`), so every step goes through the engine's
  checks. The `.aup3` and the audio files are only read.

## Why Audacity sessions are heavy

An `.aup3` is an SQLite file. Every imported sound is stored inside it as uncompressed 32-bit
float samples, and every effect (Fade In, Fade Out, Amplify, ...) writes new sample blocks. A
12-minute meditation with a few music beds was 540 MB. The same session imported here is about
18 MB: a few INI lines, plus FLAC files only for the sound that exists nowhere else.

## What becomes what

| Audacity | Here |
|---|---|
| Track (mono or stereo) | Track of the timeline, same order (first on top) |
| Track gain | Track `volume` (limited to 2, +6 dB; the inspector shows and edits it in dB, as Audacity) |
| Track mute | Track `muted` |
| Clip | Block (range of a source file) placed with `BLOCK@START_MS` |
| Fade In / Fade Out written into the samples | Clip `fade_in` / `fade_out`, measured |
| Amplify written into the samples | Clip `gain`, measured |
| Copied / pasted audio (shared sample blocks) | More clips of the same file |
| Sound changed in another way, or recorded | Extracted once to `imported/<session>/<track>.flac` |

How a clip is matched: the importer reads the clip's samples, finds the audio file named like
the track or the clip, and aligns them by correlation (so gain and fades do not hide a match).
Then it compares their loudness in 10 ms windows: a constant ratio is a gain, a ramp at an edge is
a fade, anything else means the sound was changed. Audacity's sample blocks help: a block that was
already placed (a copy) is placed at the same spot of the same file, and a long clip is matched
block by block when only part of it was changed (the joins of pasted loops, for example).

Pieces nothing explains are extracted to FLAC (24 bit), all channels, joining pieces closer than
10 s; other clips sharing those samples reference the same FLAC.

## Not imported (reported)

The importer prints a report (also saved as `imported/<session>/import-report.txt`) with
everything it could not carry over:

- curved fades (Studio Fade Out, Adjustable Fade) become linear fades of the same length;
- clip volume envelopes, stretch and pitch, cut lines;
- realtime effects, pan, solo; label, note and time tracks;
- an unsaved autosave (the last saved state is imported).

Validated on a real session: the imported timeline exported to WAV matches Audacity's own export
within 1 dB in 1454 of 1460 half-seconds; the six others are a curved fade made linear.
