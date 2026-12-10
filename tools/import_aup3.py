#!/usr/bin/env python3
"""Imports an Audacity project (.aup3) into a video editor project as text.

Audacity keeps a float copy of every sound it touches inside the .aup3 (an SQLite file), and its
fades are written into those samples. This importer turns the session back into references:

- every Audacity track becomes a compositor track (volume = Audacity gain, mute kept);
- every clip becomes a block (a range of a source file) placed at the clip's time;
- a clip whose samples are the ones of an audio file beside the project (same name as the track
  or clip, checked sample by sample) references that file: nothing is copied. Fades and gain
  that were baked into the samples are measured and written as `fade_in` / `fade_out` / `gain`;
- a clip whose sound was changed in Audacity in another way (pasted, processed, recorded) is
  extracted once to FLAC under `<project>/imported/<session>/`; the other clips that share those
  samples use the same FLAC.

The .aup3 and the audio files are only read. The project is written with the `video` CLI, so
every change goes through the same engine and checks as the editor. Python standard library only.

By default the audio files are referenced where they are; with --copy they are copied into the
project's media/ folder first (the session's files are still only read).

Usage: import_aup3.py SESSION.aup3 PROJECT_DIR [--timeline ID] [--search DIR]... [--copy]
                      [--video PATH] [--dry-run]
"""

import argparse
import array
import filecmp
import math
import os
import re
import shutil
import sqlite3
import struct
import subprocess
import sys
import urllib.parse

# > SESSION
# Audacity's binary XML (ProjectSerializer): one opcode byte, then its fields, little endian.
FT_CHAR_SIZE, FT_START_TAG, FT_END_TAG, FT_STRING, FT_INT, FT_BOOL, FT_LONG, FT_LONG_LONG, \
    FT_SIZE_T, FT_FLOAT, FT_DOUBLE, FT_DATA, FT_RAW, FT_PUSH, FT_POP, FT_NAME = range(16)

SAMPLE_INT16 = 0x00020001
SAMPLE_INT24 = 0x00040001
SAMPLE_FLOAT = 0x0004000F


def decode_events(dict_blob, doc_blob):
    """Returns the document as ("start", tag, attrs) and ("end", tag) events."""
    names = {}
    char_size = [1]
    events = []

    def parse(blob, emit):
        i = 0

        def take(fmt):
            nonlocal i
            value = struct.unpack_from("<" + fmt, blob, i)[0]
            i += struct.calcsize(fmt)
            return value

        def text(length):
            nonlocal i
            data = blob[i:i + length]
            i += length
            encoding = {1: "utf-8", 2: "utf-16-le", 4: "utf-32-le"}[char_size[0]]
            return data.decode(encoding, "replace")

        while i < len(blob):
            op = blob[i]
            i += 1
            if op == FT_CHAR_SIZE:
                char_size[0] = blob[i]
                i += 1
            elif op == FT_NAME:
                name_id = take("H")
                names[name_id] = text(take("H"))
            elif op == FT_START_TAG:
                emit(("start", names[take("H")]))
            elif op == FT_END_TAG:
                emit(("end", names[take("H")]))
            elif op == FT_STRING:
                name = names[take("H")]
                emit(("attr", name, text(take("i"))))
            elif op in (FT_INT, FT_LONG):
                name = names[take("H")]
                emit(("attr", name, take("i")))
            elif op == FT_BOOL:
                name = names[take("H")]
                emit(("attr", name, bool(take("B"))))
            elif op == FT_LONG_LONG:
                name = names[take("H")]
                emit(("attr", name, take("q")))
            elif op == FT_SIZE_T:
                name = names[take("H")]
                emit(("attr", name, take("I")))
            elif op == FT_FLOAT:
                name = names[take("H")]
                value = take("f")
                take("i")
                emit(("attr", name, value))
            elif op == FT_DOUBLE:
                name = names[take("H")]
                value = take("d")
                take("i")
                emit(("attr", name, value))
            elif op in (FT_DATA, FT_RAW):
                text(take("i"))
            elif op in (FT_PUSH, FT_POP):
                pass
            else:
                raise ValueError("unknown Audacity serializer opcode %d at byte %d" % (op, i - 1))

    parse(dict_blob, lambda event: None)
    parse(doc_blob, events.append)

    # Attributes follow their start tag: fold them in.
    folded = []
    for event in events:
        if event[0] == "attr":
            if folded and folded[-1][0] == "start":
                folded[-1][2][event[1]] = event[2]
        elif event[0] == "start":
            folded.append(("start", event[1], {}))
        else:
            folded.append(event)
    return folded


class Clip:
    def __init__(self, attrs, rate):
        self.name = attrs.get("name", "")
        self.offset = float(attrs.get("offset", 0.0))
        self.trim_left = float(attrs.get("trimLeft", 0.0))
        self.trim_right = float(attrs.get("trimRight", 0.0))
        self.stretch = float(attrs.get("clipStretchRatio", 1.0))
        self.cents = int(attrs.get("centShift", 0))
        self.rate = rate
        self.num_samples = 0
        self.sample_format = SAMPLE_FLOAT
        self.blocks = []            # (start sample, block id)
        self.envelope_points = 0
        self.cutlines = 0

    def first_sample(self):
        return int(round(self.trim_left * self.rate))

    def end_sample(self):
        return self.num_samples - int(round(self.trim_right * self.rate))

    def play_start(self):
        return self.offset + self.trim_left


class Track:
    def __init__(self, attrs):
        self.name = attrs.get("name", "track")
        self.rate = float(attrs.get("rate", 44100.0))
        self.gain = float(attrs.get("gain", 1.0))
        self.pan = float(attrs.get("pan", 0.0))
        self.mute = bool(attrs.get("mute", False))
        self.solo = bool(attrs.get("solo", False))
        self.linked = int(attrs.get("linked", 0))
        self.channels = [[]]        # Clips of each channel
        self.effects = 0


def read_session(db):
    row = db.execute("SELECT dict, doc FROM project WHERE id = 1").fetchone()
    if row is None:
        raise ValueError("the file has no saved project")
    events = decode_events(row[0], row[1])
    project_rate = 44100.0
    tracks, other_tracks = [], {}
    track = None
    clip_stack = []
    in_effects = 0
    pending_partner = None
    for event in events:
        if event[0] == "start":
            tag, attrs = event[1], event[2]
            if tag == "project":
                project_rate = float(attrs.get("rate", project_rate))
            elif tag == "wavetrack":
                current = Track(attrs)
                if pending_partner is not None:
                    # Second channel of a stereo track: its clips go to the first one.
                    track = pending_partner
                    track.channels.append([])
                    pending_partner = None
                else:
                    track = current
                    tracks.append(track)
                    if current.linked != 0:
                        pending_partner = track
            elif tag in ("notetrack", "labeltrack", "timetrack"):
                other_tracks[tag] = other_tracks.get(tag, 0) + 1
            elif tag == "effects":
                in_effects += 1
            elif tag == "effect" and track is not None:
                track.effects += 1
            elif tag == "waveclip" and track is not None:
                if clip_stack:
                    clip_stack[0].cutlines += 1
                    clip_stack.append(None)
                else:
                    clip = Clip(attrs, track.rate)
                    track.channels[-1].append(clip)
                    clip_stack.append(clip)
            elif tag == "sequence" and clip_stack and clip_stack[-1] is not None:
                clip_stack[-1].num_samples = int(attrs.get("numsamples", 0))
                clip_stack[-1].sample_format = int(attrs.get("sampleformat", SAMPLE_FLOAT))
            elif tag == "waveblock" and clip_stack and clip_stack[-1] is not None:
                clip_stack[-1].blocks.append((int(attrs.get("start", 0)), int(attrs.get("blockid", 0))))
            elif tag == "envelope" and clip_stack and clip_stack[-1] is not None:
                clip_stack[-1].envelope_points = int(attrs.get("numpoints", 0))
        else:
            tag = event[1]
            if tag == "waveclip" and clip_stack:
                clip_stack.pop()
            elif tag == "effects":
                in_effects -= 1
    return project_rate, tracks, other_tracks


class SampleReader:
    """Reads sequences from the sampleblocks table (channel samples as float arrays)."""

    def __init__(self, db):
        self.db = db
        self.cache = {}

    def block(self, block_id, sample_format):
        if block_id < 0:
            return array.array("f", bytes(4 * -block_id))   # Silent block of -id samples
        cached = self.cache.get(block_id)
        if cached is not None:
            return cached
        row = self.db.execute("SELECT samples FROM sampleblocks WHERE blockid = ?", (block_id,)).fetchone()
        if row is None:
            raise ValueError("sample block %d is missing from the session" % block_id)
        data = row[0]
        if sample_format == SAMPLE_FLOAT:
            samples = array.array("f", data)
        elif sample_format == SAMPLE_INT16:
            ints = array.array("h", data)
            samples = array.array("f", (v / 32768.0 for v in ints))
        elif sample_format == SAMPLE_INT24:
            ints = array.array("i", data)
            samples = array.array("f", (v / 8388608.0 for v in ints))
        else:
            raise ValueError("unknown Audacity sample format 0x%x" % sample_format)
        if len(self.cache) < 64:
            self.cache[block_id] = samples
        return samples

    def sequence(self, clip):
        out = array.array("f")
        for _, block_id in clip.blocks:
            out.extend(self.block(block_id, clip.sample_format))
        if len(out) < clip.num_samples:
            out.extend(array.array("f", bytes(4 * (clip.num_samples - len(out)))))
        del out[clip.num_samples:]
        return out
# < SESSION


# > SOUND COMPARISON
def energy(samples, start, length):
    window = samples[start:start + length]
    return math.sumprod(window, window)


def fit_envelope(clip_samples, source, source_start, rate):
    """Measures gain, fade in and fade out of the clip against the source. Returns
    (fade_in_s, fade_out_s, gain, exact) or None when the sound is not the source's with those
    changes. `exact` is False when a fade had another curve than Audacity's linear Fade In/Out
    (Studio Fade Out, Adjustable Fade): it is then replaced by a linear fade of the same length."""
    length = len(clip_samples)
    if source_start < 0 or source_start + length > len(source):
        return None
    w = max(1, int(rate / 100))         # 10 ms windows
    count = length // w
    if count < 3:
        return None
    ratios = []
    for k in range(count):
        s_energy = energy(source, source_start + k * w, w)
        if s_energy < w * 1e-8:         # Too quiet to compare
            ratios.append(None)
            continue
        ratios.append(math.sqrt(energy(clip_samples, k * w, w) / s_energy))
    valid = [r for r in ratios if r is not None]
    if len(valid) < max(3, count // 10):
        return None

    # Gain: the plateau, i.e. the most common ratio (fades spread over many values).
    bins = {}
    for r in valid:
        bins[round(r * 200)] = bins.get(round(r * 200), 0) + 1
    gain = max(bins.items(), key=lambda item: item[1])[0] / 200.0
    if gain < 0.01:
        return None

    def zone(sequence):
        # Windows from the edge until the sound is at full gain and stays there; only windows
        # measured below full gain make a fade (silence in both is not one).
        for k, r in enumerate(sequence):
            if r is not None and r / gain >= 0.985 and all(x is None or x / gain >= 0.95 for x in sequence[k:k + 10]):
                edge = k
                break
        else:
            edge = len(sequence)
        below = [k for k, r in enumerate(sequence[:edge]) if r is not None]
        return (below[-1] + 1) if below else 0

    def linear_length(sequence, edge):
        if edge == 0:
            return 0.0
        estimates = sorted(((k + 0.5) * w / rate) / (r / gain) for k, r in enumerate(sequence[:edge])
                           if r is not None and 0.1 < r / gain < 0.9)
        return estimates[len(estimates) // 2] if estimates else edge * w / rate

    backwards = list(reversed(ratios))
    zone_in, zone_out = zone(ratios), zone(backwards)
    total = length / rate

    def misses(fade_in, fade_out, only_outside):
        count_missed = 0
        for k, r in enumerate(ratios):
            if r is None:
                continue
            t = (k + 0.5) * w / rate
            inside = k < zone_in or k >= count - zone_out
            if only_outside and inside:
                if r > gain * 1.03 + 0.01:      # A fade never makes the sound louder
                    count_missed += 1
                continue
            expected = gain
            if fade_in > 0:
                expected *= min(1.0, t / fade_in)
            if fade_out > 0:
                expected *= min(1.0, (total - t) / fade_out)
            if abs(r - expected) > 0.03 + 0.06 * expected:
                count_missed += 1
        return count_missed

    allowed = max(2, len(valid) // 50)
    fade_in, fade_out = linear_length(ratios, zone_in), linear_length(backwards, zone_out)
    if fade_in + fade_out <= total and misses(fade_in, fade_out, False) <= allowed:
        return fade_in, fade_out, gain, True
    fade_in, fade_out = zone_in * w / rate, zone_out * w / rate
    if fade_in + fade_out <= total and misses(fade_in, fade_out, True) <= allowed:
        return fade_in, fade_out, gain, False
    return None


# < SOUND COMPARISON


# > TRACK ANALYSIS
WINDOW = 4096


def loudest_window(samples, start, end):
    """Start of the loudest WINDOW in [start, end), or None when it is too quiet to compare."""
    if end - start < WINDOW:
        return None
    best_at, best_energy = None, 0.0
    step = max(WINDOW // 2, (end - start - WINDOW) // 48)
    for at in range(start, end - WINDOW + 1, step):
        e = energy(samples, at, WINDOW)
        if e > best_energy:
            best_at, best_energy = at, e
    return best_at if best_energy > WINDOW * 1e-7 else None


def locate(sequence, start, end, source, guess, radius):
    """Offset in the source of sequence sample `start`, searched around `guess` (correlation, so
    gain and fades do not matter), or None."""
    at = loudest_window(sequence, start, end)
    if at is None:
        return None
    probe = sequence[at:at + WINDOW]
    probe_energy = math.sumprod(probe, probe)
    samples = source["samples"]
    best, best_corr = None, 0.0
    center = guess + (at - start)
    for s in range(center - radius, center + radius + 1):
        if s < 0 or s + WINDOW > len(samples):
            continue
        other = samples[s:s + WINDOW]
        other_energy = math.sumprod(other, other)
        if other_energy <= 0:
            continue
        corr = math.sumprod(probe, other) / math.sqrt(probe_energy * other_energy)
        if corr > best_corr:
            best, best_corr = s, corr
    return best - (at - start) if best is not None and best_corr > 0.98 else None


def analyse_track(track, clips, reader, sources, extract, warnings):
    """Splits every clip of a track into runs of samples, each mapped to a place in a source
    (an audio file, or a FLAC extracted from the session) with its fades and gain. Returns runs:
    {clip, start, end (sequence samples), source, src (source sample of `start`), envelope}."""
    rate = track.rate
    registry = {}           # block id -> (source, source sample of the block's first sample)
    tiny = int(rate / 10)   # Runs shorter than 100 ms are not measured, only continued

    def try_match(sequence, start, end, hints):
        """(source, src, envelope) for sequence[start:end], trying hints first."""
        piece = sequence[start:end]
        tries = list(hints)
        for source in sources:
            if source["kind"] == "file":
                tries.append((source, start, 2048))
            elif source.get("seq_samples") == len(sequence):
                tries.append((source, start - source["seq_start"], 64))
        for source, guess, radius in tries:
            if end - start < tiny:
                if radius <= 64 and 0 <= guess and guess + end - start <= len(source["samples"]):
                    return source, guess, (0.0, 0.0, 1.0, True)
                continue
            src = locate(sequence, start, end, source, guess, radius)
            if src is None:
                continue
            envelope = fit_envelope(piece, source["samples"], src, rate)
            if envelope is not None:
                return source, src, envelope
        return None

    def register(run, clip):
        for block_start, block_id in clip.blocks:
            if block_id > 0 and run["start"] <= block_start < run["end"]:
                registry.setdefault(block_id, (run["source"], run["src"] + block_start - run["start"]))

    matched, pending = [], []
    for index, clip in enumerate(clips):
        sequence = reader.sequence(clip)
        first, end = clip.first_sample(), clip.end_sample()
        # Blocks inside the visible range, as (start, end, id).
        blocks = []
        for n, (block_start, block_id) in enumerate(clip.blocks):
            block_end = clip.blocks[n + 1][0] if n + 1 < len(clip.blocks) else clip.num_samples
            s, e = max(block_start, first), min(block_end, end)
            if s < e:
                blocks.append((s, e, block_id, block_start))

        # Runs: silence, blocks already placed (contiguous in the same source), or unknown. Formed
        # as the clip is read, so a copy of a part placed earlier in the same clip is known.
        def kind_of(block):
            s, e, block_id, block_start = block
            if block_id < 0:
                return ("silence",)
            if block_id in registry:
                source, src = registry[block_id]
                return ("known", source, src + (s - block_start))
            return ("unknown",)

        def next_group(position):
            s, e, block_id, block_start = blocks[position]
            kind = kind_of(blocks[position])
            group = {"kind": kind, "start": s, "end": e, "blocks": [blocks[position]]}
            if kind[0] == "known":
                group["source"], group["src"] = kind[1], kind[2]
            position += 1
            while position < len(blocks):
                following = kind_of(blocks[position])
                ns, ne = blocks[position][0], blocks[position][1]
                if following[0] != kind[0] or ns != group["end"]:
                    break
                if kind[0] == "known" and (following[1] is not kind[1] or following[2] != group["src"] + (ns - group["start"])):
                    break
                group["end"] = ne
                group["blocks"].append(blocks[position])
                position += 1
            return group, position

        previous = None
        position = 0
        while position < len(blocks):
            group, position = next_group(position)
            if group["kind"][0] == "silence":
                previous = None
                continue
            hints = []
            if group["kind"][0] == "known":
                hints.append((group["source"], group["src"], 0))
            if previous is not None and previous["end"] == group["start"]:
                hints.append((previous["source"], previous["src"] + previous["end"] - previous["start"], 64))
            found = try_match(sequence, group["start"], group["end"], hints)
            pieces = []
            if found is not None:
                pieces.append((group["start"], group["end"], found))
            else:
                # Block by block (a few changed blocks in a long run), then joined again.
                last = previous
                for block in group["blocks"]:
                    s, e = block[0], block[1]
                    block_hints = []
                    known = kind_of(block)         # Placed by an earlier block of this group?
                    if known[0] == "known":
                        block_hints.append((known[1], known[2], 0))
                    if last is not None and last["end"] == s:
                        block_hints.append((last["source"], last["src"] + last["end"] - last["start"], 64))
                    found = try_match(sequence, s, e, block_hints)
                    pieces.append((s, e, found))
                    if found is not None and block[2] > 0:
                        registry.setdefault(block[2], (found[0], found[1] - (s - block[3])))
                    last = {"source": found[0], "src": found[1], "start": s, "end": e} if found else None
            for s, e, found in pieces:
                if found is None:
                    if pending and pending[-1]["clip"] == index and pending[-1]["end"] == s:
                        pending[-1]["end"] = e
                    else:
                        pending.append({"clip": index, "start": s, "end": e})
                    previous = None
                    continue
                source, src, envelope = found
                run = {"clip": index, "start": s, "end": e, "source": source, "src": src, "envelope": envelope}
                last_run = matched[-1] if matched else None
                if last_run is not None and last_run["clip"] == index and last_run["end"] == s and last_run["source"] is source \
                        and last_run["src"] + last_run["end"] - last_run["start"] == src:
                    joined = fit_envelope(sequence[last_run["start"]:e], source["samples"], last_run["src"], rate)
                    if joined is not None:
                        last_run["end"] = e
                        last_run["envelope"] = joined
                        run = last_run
                    else:
                        matched.append(run)
                else:
                    matched.append(run)
                register(run, clip)
                previous = run

    # What no file explains is extracted: per sequence, the pending pieces closer than 10 s
    # together in one FLAC; changed copies of an extracted sequence use it with their fades.
    by_sequence = {}
    for piece in pending:
        key = tuple(b for _, b in clips[piece["clip"]].blocks)
        by_sequence.setdefault(key, []).append(piece)
    order = sorted(by_sequence.values(), key=lambda pieces: -sum(p["end"] - p["start"] for p in pieces))
    extracted = 0
    for pieces in order:
        left = []
        for piece in pieces:
            sequence = reader.sequence(clips[piece["clip"]])
            found = try_match(sequence, piece["start"], piece["end"], [])
            if found is not None:
                matched.append({"clip": piece["clip"], "start": piece["start"], "end": piece["end"],
                                "source": found[0], "src": found[1], "envelope": found[2]})
            else:
                left.append(piece)
        left.sort(key=lambda p: p["start"])
        intervals = []
        for piece in left:
            if intervals and piece["start"] - intervals[-1]["end"] < 10 * rate:
                intervals[-1]["end"] = max(intervals[-1]["end"], piece["end"])
                intervals[-1]["pieces"].append(piece)
            else:
                intervals.append({"start": piece["start"], "end": piece["end"], "pieces": [piece]})
        for interval in intervals:
            extracted += 1
            source = extract(interval["pieces"][0]["clip"], interval["start"], interval["end"], extracted)
            sources.append(source)
            for piece in interval["pieces"]:
                matched.append({"clip": piece["clip"], "start": piece["start"], "end": piece["end"], "source": source,
                                "src": piece["start"] - interval["start"], "envelope": (0.0, 0.0, 1.0, True)})
    return matched
# < TRACK ANALYSIS


# > PROJECT OUTPUT
def make_id(text, fallback="item"):
    value = re.sub(r"[^A-Za-z0-9_.-]+", "_", text).strip("_.-")
    return (value or fallback)[:48]


class Writer:
    def __init__(self, video, project, dry_run):
        self.video = video
        self.project = project
        self.dry_run = dry_run

    def run(self, *args):
        command = [self.video, "-C", self.project] + [str(a) for a in args]
        if self.dry_run:
            print("  $ " + " ".join(command))
            return ""
        result = subprocess.run(command, capture_output=True, text=True)
        if result.returncode != 0:
            raise RuntimeError("%s\n%s" % (" ".join(command), (result.stderr or result.stdout).strip()))
        return result.stdout


def media_duration(project, media_id):
    """duration_ms of a media INI (0 when unknown, e.g. in a dry run)."""
    try:
        with open(os.path.join(project, "media", media_id + ".ini"), encoding="utf-8") as ini:
            for line in ini:
                if line.strip().startswith("duration_ms="):
                    return int(line.split("=", 1)[1])
    except (OSError, ValueError):
        pass
    return 0


def decode_file(path, rate):
    """First channel of an audio file at `rate`, as floats (the clip comparisons use channel 0)."""
    command = ["ffmpeg", "-nostdin", "-v", "error", "-i", "file:" + path, "-vn",
               "-af", "pan=mono|c0=c0", "-ar", str(int(rate)), "-f", "f32le", "pipe:1"]
    result = subprocess.run(command, capture_output=True)
    if result.returncode != 0:
        return None
    return array.array("f", result.stdout)


def write_flac(path, channels, rate):
    """Interleaves the channels and encodes them to FLAC (24 bit)."""
    frames = min(len(c) for c in channels)
    if len(channels) == 1:
        interleaved = channels[0][:frames]
    else:
        interleaved = array.array("f", bytes(4 * frames * len(channels)))
        for index, channel in enumerate(channels):
            interleaved[index::len(channels)] = channel[:frames]
    peak = max(max(interleaved, default=0.0), -min(interleaved, default=0.0))
    os.makedirs(os.path.dirname(path), exist_ok=True)
    temporary = path + ".part"
    command = ["ffmpeg", "-nostdin", "-v", "error", "-y", "-f", "f32le", "-ar", str(int(rate)),
               "-ac", str(len(channels)), "-i", "pipe:0", "-c:a", "flac", "-sample_fmt", "s32",
               "-bits_per_raw_sample", "24", "-f", "flac", "file:" + temporary]
    subprocess.run(command, input=interleaved.tobytes(), check=True)
    os.replace(temporary, path)
    return peak
# < PROJECT OUTPUT


AUDIO_EXTENSIONS = (".mp3", ".wav", ".flac", ".ogg", ".opus", ".m4a", ".aac", ".aif", ".aiff", ".wma")


def find_audio_files(directories):
    files = {}
    for directory in directories:
        for root, _, names in os.walk(directory):
            if "/imported" in root.replace(os.sep, "/"):
                continue
            for name in names:
                stem, ext = os.path.splitext(name)
                if ext.lower() in AUDIO_EXTENSIONS:
                    files.setdefault(stem.lower(), []).append(os.path.join(root, name))
    return files


def main():
    parser = argparse.ArgumentParser(description="Import an Audacity .aup3 session as tracks and clips (text only).")
    parser.add_argument("session")
    parser.add_argument("project")
    parser.add_argument("--timeline", help="timeline ID (default: the session's file name)")
    parser.add_argument("--search", action="append", default=[], help="folder with the original audio files (default: the session's folder)")
    parser.add_argument("--video", help="path of the video CLI (default: ../bin/video beside this script, then PATH)")
    parser.add_argument("--copy", action="store_true", help="copy the audio files into the project's media/ folder (default: reference them in place)")
    parser.add_argument("--dry-run", action="store_true", help="analyse and print the commands without writing anything")
    args = parser.parse_args()

    session_path = os.path.abspath(args.session)
    project = os.path.abspath(args.project)
    stem = os.path.splitext(os.path.basename(session_path))[0]
    timeline = make_id(args.timeline or stem, "session")
    search = [os.path.abspath(d) for d in (args.search or [os.path.dirname(session_path)])]
    video = args.video or os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "bin", "video")
    if not os.path.exists(video):
        video = shutil.which("video") or video
    for tool in ("ffmpeg",):
        if shutil.which(tool) is None:
            sys.exit("%s is required" % tool)

    # immutable=1: SQLite writes nothing beside the session (mode=ro alone still creates the
    # -wal/-shm files of a WAL database, which Audacity sessions are).
    db = sqlite3.connect("file:%s?mode=ro&immutable=1" % urllib.parse.quote(session_path), uri=True)
    if db.execute("SELECT count(*) FROM autosave").fetchone()[0] > 0:
        print("warning: the session has unsaved (autosave) changes; importing the last saved state")
    project_rate, tracks, other_tracks = read_session(db)
    reader = SampleReader(db)
    files = find_audio_files(search)
    warnings = []
    for tag, count in other_tracks.items():
        warnings.append("%d %s(s) not imported (only sound tracks are)" % (count, tag))

    if os.path.exists(os.path.join(project, "timelines", timeline + ".ini")):
        sys.exit("import_aup3: timeline '%s' already exists in %s (use --timeline OTHER_ID, or delete it)" % (timeline, project))
    writer = Writer(video, project, args.dry_run)
    created_project = [False]
    if not os.path.exists(os.path.join(project, "project.ini")):
        if args.dry_run:
            print("  $ %s project create %s" % (video, project))
        else:
            subprocess.run([video, "project", "create", project, "--name", stem], check=True, capture_output=True)
            created_project[0] = True

    imported_dir = os.path.join(project, "imported", make_id(stem))
    media_dir = os.path.join(project, "media")

    def existing_media(path):
        """ID of a media of the project that is this file, or a file with the same bytes (an
        earlier copy): it is reused instead of importing (or copying) the sound again."""
        size = os.path.getsize(path)
        for name in sorted(os.listdir(media_dir)) if os.path.isdir(media_dir) else []:
            if not name.endswith(".ini"):
                continue
            values = {}
            with open(os.path.join(media_dir, name), encoding="utf-8") as ini:
                for line in ini:
                    if "=" in line and line.strip().split("=", 1)[0] in ("id", "file"):
                        key, value = line.strip().split("=", 1)
                        values.setdefault(key, value)
            if "file" not in values or "id" not in values:
                continue
            other = values["file"] if os.path.isabs(values["file"]) else os.path.join(media_dir, values["file"])
            if not os.path.exists(other):
                continue
            if os.path.samefile(other, path) or (os.path.getsize(other) == size and filecmp.cmp(other, path, shallow=False)):
                return values["id"]
        return None

    def ensure_media(source):
        """Imports a source once (or reuses the project's media of that file) and returns its ID."""
        if source.get("resolved"):
            return source["media_id"]
        found = None if args.dry_run else existing_media(source["path"])
        if found is None:
            base, media_id, n = source["media_id"], source["media_id"], 2
            while os.path.exists(os.path.join(media_dir, media_id + ".ini")):     # The ID is taken by another file
                media_id = "%s_%d" % (base, n)
                n += 1
            # Extracted FLACs are already inside the project: only the session's files are copied.
            inside = os.path.abspath(source["path"]).startswith(os.path.abspath(project) + os.sep)
            if args.copy and not inside:
                writer.run("import", source["path"], "--id", media_id, "--copy")
            else:
                writer.run("import", source["path"], "--id", media_id)
            found = media_id
        source["media_id"] = found
        source["resolved"] = True
        return found

    print("%s: %d tracks, project rate %d Hz" % (os.path.basename(session_path), len(tracks), project_rate))
    used_ids = set()
    plan = []       # (track, track_id, [(block_id, media_id, src_start_ms, src_end_ms, start_ms, fade_in, fade_out, gain)])
    stats = {"flac_bytes": 0}

    for track in tracks:
        track_id = make_id(track.name, "track")
        base, n = track_id, 2
        while track_id in used_ids or track_id == "main":
            track_id = "%s_%d" % (base, n)
            n += 1
        used_ids.add(track_id)
        clips = track.channels[0]
        if track.effects:
            warnings.append("track '%s': %d realtime effect(s) not imported" % (track.name, track.effects))
        if abs(track.pan) > 1e-6:
            warnings.append("track '%s': pan %.2f not imported" % (track.name, track.pan))
        if track.solo:
            warnings.append("track '%s': solo not imported" % track.name)

        for clip in clips:
            if abs(clip.stretch - 1.0) > 1e-9 or clip.cents != 0:
                warnings.append("track '%s' clip at %.3f s: stretch/pitch not imported" % (track.name, clip.play_start()))
            if clip.envelope_points:
                warnings.append("track '%s' clip at %.3f s: volume envelope (%d points) not imported" % (track.name, clip.play_start(), clip.envelope_points))
            if clip.cutlines:
                warnings.append("track '%s' clip at %.3f s: %d cut line(s) not imported" % (track.name, clip.play_start(), clip.cutlines))

        sources = []
        candidates = []
        for key in {track.name.lower()} | {c.name.lower() for c in clips}:
            candidates.extend(files.get(key, []))
        for path in candidates:
            samples = decode_file(path, track.rate)
            if samples:
                sources.append({"kind": "file", "path": path, "samples": samples,
                                "media_id": make_id(os.path.splitext(os.path.basename(path))[0], "audio")})

        def extract(clip_index, first, end, number):
            name = "%s%s.flac" % (make_id(track.name, "track"), "" if number == 1 else "-%d" % number)
            path = os.path.join(imported_dir, name)
            media_id = make_id("%s_%s%s" % (stem, track.name, "" if number == 1 else "_%d" % number), "imported")
            sequence = reader.sequence(clips[clip_index])
            channels = [sequence[first:end]]
            for c in range(1, len(track.channels)):
                if clip_index < len(track.channels[c]):
                    channels.append(reader.sequence(track.channels[c][clip_index])[first:end])
            if args.dry_run:
                print("  would extract %s (%.1f s, %d channel(s))" % (path, (end - first) / track.rate, len(channels)))
            else:
                peak = write_flac(path, channels, track.rate)
                stats["flac_bytes"] += os.path.getsize(path)
                if peak > 1.0:
                    warnings.append("%s: peaks at %.2f were clipped (FLAC holds -1..1)" % (name, peak))
            return {"kind": "extract", "path": path, "media_id": media_id, "samples": sequence[first:end],
                    "seq_start": first, "seq_samples": clips[clip_index].num_samples}

        runs = analyse_track(track, clips, reader, sources, extract, warnings)
        placed = {}
        for n, run in enumerate(runs):
            clip = clips[run["clip"]]
            fade_in, fade_out, gain, exact = run["envelope"]
            if not exact:
                warnings.append("track '%s' clip at %.3f s: a curved fade (%.1f s in, %.1f s out) became linear"
                                % (track.name, clip.offset + run["start"] / track.rate, fade_in, fade_out))
            src_start = run["src"] / track.rate
            src_end = (run["src"] + run["end"] - run["start"]) / track.rate
            placed[n] = [run["source"], src_start, src_end, clip.offset + run["start"] / track.rate, fade_in, fade_out, gain]
        clips_by_time = {n: placed[n][3] for n in placed}

        # Milliseconds, in time order, never overlapping after rounding.
        items = []
        for index in sorted(placed, key=lambda i: clips_by_time[i]):
            source, src_start, src_end, start, fade_in, fade_out, gain = placed[index]
            start_ms = max(0, int(round(start * 1000)))
            src_start_ms = int(round(src_start * 1000))
            src_end_ms = int(round(src_end * 1000))
            if start * 1000 < -0.5:
                cut = int(round(-start * 1000))
                src_start_ms += cut
                warnings.append("track '%s': a clip started before 0; its first %d ms were left out" % (track.name, cut))
            if items:
                prev = items[-1]
                prev_end = prev["start_ms"] + prev["src_end_ms"] - prev["src_start_ms"]
                if prev_end > start_ms:
                    prev["src_end_ms"] -= prev_end - start_ms
            items.append({"source": source, "src_start_ms": src_start_ms, "src_end_ms": src_end_ms, "start_ms": start_ms,
                          "fade_in": int(round(fade_in * 1000)), "fade_out": int(round(fade_out * 1000)), "gain": gain})
        plan.append((track, track_id, items))

    # Write: media, then the timeline with its tracks (bottom first: each new track goes on top).
    writer.run("timeline", "create", timeline, "--name", stem)
    for track, track_id, items in plan:
        for item in items:
            ensure_media(item["source"])
            # Decoders differ by a millisecond on a file's length: blocks end inside the media.
            duration = media_duration(project, item["source"]["media_id"])
            if duration and item["src_end_ms"] > duration:
                item["src_end_ms"] = duration
    clip_total = 0
    for track, track_id, items in reversed(plan):
        writer.run("timeline", "track", timeline, "add", track_id, "--name", track.name)
        volume = track.gain
        if volume > 2:
            warnings.append("track '%s': gain %.2f limited to 2" % (track.name, volume))
            volume = 2
        writer.run("timeline", "track", timeline, "set", track_id, "volume", "%.4f" % volume)
        if track.mute:
            writer.run("timeline", "track", timeline, "set", track_id, "muted", "true")
        for number, item in enumerate(items, start=1):
            block_id = make_id("%s_%s_%02d" % (timeline, track_id, number), "clip")
            if not os.path.exists(os.path.join(project, "blocks", block_id + ".ini")):
                writer.run("block", "create", item["source"]["media_id"], block_id, item["src_start_ms"], item["src_end_ms"],
                           "--name", "%s %d" % (track.name, number))
            writer.run("timeline", "clip", timeline, "add", track_id, block_id, item["start_ms"])
            fade_in, fade_out = item["fade_in"], item["fade_out"]
            length = item["src_end_ms"] - item["src_start_ms"]
            if fade_in + fade_out > length:
                fade_out = max(0, length - fade_in)
            if fade_in:
                writer.run("timeline", "clip", timeline, "set", track_id, number, "fade_in", fade_in)
            if fade_out:
                writer.run("timeline", "clip", timeline, "set", track_id, number, "fade_out", fade_out)
            gain = item["gain"]
            if abs(gain - 1.0) > 0.02:
                if gain > 4:
                    warnings.append("track '%s' clip %d: gain %.2f limited to 4" % (track.name, number, gain))
                    gain = 4
                writer.run("timeline", "clip", timeline, "set", track_id, number, "gain", "%.3f" % gain)
            clip_total += 1

    # A project made by this import opens on the imported timeline.
    if created_project[0] and not args.dry_run:
        ini_path = os.path.join(project, "project.ini")
        with open(ini_path, encoding="utf-8") as ini:
            lines = ini.read().splitlines()
        lines = [line for line in lines if not line.strip().startswith("default_timeline=")]
        at = next((i + 1 for i, line in enumerate(lines) if line.strip() == "[project]"), len(lines))
        lines.insert(at, "default_timeline=%s" % timeline)
        with open(ini_path + ".tmp", "w", encoding="utf-8") as ini:
            ini.write("\n".join(lines) + "\n")
        os.replace(ini_path + ".tmp", ini_path)

    # Report.
    lines = ["Imported %s into timeline '%s' (%d tracks, %d clips)" % (session_path, timeline, len(plan), clip_total), ""]
    for track, track_id, items in plan:
        lines.append("track %s  gain %.3f%s" % (track_id, track.gain, "  muted" if track.mute else ""))
        for item in items:
            source = item["source"]
            envelope = ""
            if item["fade_in"]:
                envelope += "  fade in %d ms" % item["fade_in"]
            if item["fade_out"]:
                envelope += "  fade out %d ms" % item["fade_out"]
            if abs(item["gain"] - 1.0) > 0.02:
                envelope += "  gain %.3f" % item["gain"]
            lines.append("  %9.3f s  %-8s %s  %.3f..%.3f s%s" % (item["start_ms"] / 1000, "extract" if source["kind"] == "extract" else "file",
                         os.path.basename(source["path"]), item["src_start_ms"] / 1000, item["src_end_ms"] / 1000, envelope))
    lines.append("")
    lines.append("Session: %.1f MB. New audio files: %.1f MB (FLAC). Everything else is text." % (os.path.getsize(session_path) / 1e6, stats["flac_bytes"] / 1e6))
    if warnings:
        lines.append("")
        lines.append("Not imported / changed:")
        lines.extend("  - " + w for w in warnings)
    report = "\n".join(lines) + "\n"
    print(report)
    if not args.dry_run:
        os.makedirs(imported_dir, exist_ok=True)
        with open(os.path.join(imported_dir, "import-report.txt"), "w", encoding="utf-8") as out:
            out.write(report)


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, ValueError, sqlite3.Error) as error:
        sys.exit("import_aup3: %s" % error)
