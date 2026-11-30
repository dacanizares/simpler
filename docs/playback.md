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
- **Bounded memory.** At most 6 frames (+1 shown) at the preview size (≤ 960×540) and 0.5 s of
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

## Preview settings

- Size: the source (or timeline export) aspect ratio fitted into 960×540, never upscaled.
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
