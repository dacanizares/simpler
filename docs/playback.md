# Playback

`src/player.c` plays a list of segments: a whole media file (source preview), one block, or a
whole timeline. It has no knowledge of projects; the GUI builds the segment list.

## Architecture

```text
video thread  ffmpeg -ss S -t D -i file:SRC -vf fps,scale,pad,format=rgba -f rawvideo pipe:1
              -> ring of 6 decoded frames (bounded; the thread waits when it is full)

audio thread  ffmpeg -ss S -t D -i file:SRC -ac 2 -ar 48000 -f s16le pipe:1
              -> ring of 0.5 s of PCM (bounded)

audio device  raylib AudioStream callback pulls PCM from the ring and counts played samples
              -> playback clock = start position + samples played / 48000

GUI thread    Player_Update(): presents the newest frame whose time <= clock,
              by swapping buffer pointers; the GUI uploads it with UpdateTexture() into one
              reused texture.
```

- **Non-blocking GUI.** Decoding, process I/O and waiting happen on the two decoder threads.
  The GUI thread only takes a mutex briefly to swap pointers. Seeking kills the decoder processes
  (unblocking their reads), joins the threads and restarts them at the new position.
- **Bounded memory.** At most 6 frames (+1 shown) at the preview size (HQ ≤ 2560×1440, LQ ≤ 960×540) and 0.5 s of
  audio are buffered.
- **Timestamps.** Each segment is decoded with an accurate input seek and converted to a constant
  preview frame rate by ffmpeg's `fps` filter, which uses the real source timestamps. Frame *n* of
  a segment is therefore shown at `segment_start + n / fps`, which is correct for variable frame
  rate sources too.
- **Segments.** The decoder threads walk the segment list in order, starting one ffmpeg process per
  segment. Segments without video produce black frames, segments without audio (or with missing
  media) produce exact-length silence, so audio and video stay aligned across segment boundaries.
- **Sync.** Audio is the master clock when an audio device is available. If the audio ring runs
  dry, the clock stops (video waits for audio) rather than drifting. Without an audio device the
  clock is the monotonic wall clock. Playback starts only once the first frame and 100 ms of audio
  are buffered.
- **Seeking / stepping.** `Player_Seek` restarts decoding at the exact millisecond; the first decoded
  frame is shown even while paused (scrubbing). Stepping forward takes the next decoded frame.
  Stepping back seeks one frame earlier. After stepping, Play re-seeks so audio matches.

## Several players

Any number of `Player` instances run at the same time (the GUI allows 10), each completely
independent:

- **Audio.** raylib's audio stream callback has no user pointer, so a table of 16 slots with one
  trampoline callback each maps every stream to its player (`PLAYER_MAX_AUDIO`). Each player has
  its own stream; raylib mixes them. Volume (0–2), mute and the GUI's mix headroom are applied in
  software to that player's samples, with clamping.
- **Speed.** 0.25×–4×: the audio decoder uses an `atempo` chain (pitch kept) and video frames are
  timed by the scaled clock. Changing speed re-seeks at the current position.
- **A/B repeat** over `[A, B)`. The decoder threads run in passes: pass 0 from the seek point to B
  (to the end if the point is at or after B), then passes over `[A, B)`. Stream time keeps
  growing across passes and audio counts samples per pass with cumulative targets, so there is
  no drift however many times it loops. A frame belongs to the loop when it starts before B.
  `Player_SetLoop` refuses ranges shorter than a frame or outside the source.
- **Loop cache.** With repeat on, a player reserves memory for one whole pass over `[A, B)`
  (frames at the preview size, and the audio at the current speed) when it fits in the limit all
  players share (`Player_SetCacheLimit`; the GUI sets it from the workspace `loop_cache`). The
  first pass from A stores every frame and sample it decodes; later passes, and seeks inside
  `[A, B)`, are copied from memory: no ffmpeg, no disk reads, no seek at the B → A jump. The
  cache is dropped when A/B, the speed or the source (and so the preview size) change, and when
  the player is destroyed. A range that does not fit is decoded every pass, as without cache.
- **Clock.** Stream time: audio frames played, or wall time while playing without audio. Play
  after Pause continues the same clock.

`tst/test_player.c` checks independence (two players on the same file at different positions,
pausing one), volume ratio and mute, loop frames and wrap count at 1× and 2×, the loop cache
(off, too big, filled after one pass, later passes without ffmpeg and in sync, seeks inside the
range, freed on destroy), duplication, and that 12 create/destroy cycles leave no file
descriptors open.

## Preview settings

- Size: chosen by the GUI (`Player_Config`): the source (or timeline export) aspect ratio fitted
  into the size on screen (HQ, see [player.md](player.md#performance)) or into 960×540 (LQ;
  640×360 when more than 4 players are open), never upscaled. ffmpeg scales with Lanczos.
- Frame rate: the media's rate for source/block previews, the timeline's export rate for timeline
  preview (capped at 60).

## Limitations

- Each seek starts new ffmpeg processes. Scrubbing is throttled to about 12 seeks per second; on
  long-GOP sources (e.g. 10 s keyframe interval) a seek can take a few hundred milliseconds.
- At each segment boundary a new ffmpeg process starts. The ring buffers usually hide this, but a
  very short block (a few frames) from a slow-to-open file can briefly stall the clock.
- The clock counts samples handed to the audio device, which is ahead of what is audible by the
  device buffer (about 40 ms with the 2048-frame buffer used). This is within normal lip-sync tolerance.
- Frame stepping backwards re-decodes from the previous keyframe each time.
- Audio is always resampled to 48 kHz stereo for preview.
