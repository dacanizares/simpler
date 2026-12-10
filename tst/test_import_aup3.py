#!/usr/bin/env python3
"""Functional test of tools/import_aup3.py: writes a small Audacity session (.aup3) the way
Audacity stores it (SQLite, binary XML, float sample blocks), imports it and checks the project.

Usage: test_import_aup3.py VIDEO_BINARY WORK_DIR    (prints ok/FAIL lines like run_tests.sh)
"""

import array
import math
import os
import shutil
import sqlite3
import struct
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RATE = 44100
BLOCK = RATE            # One second per sample block
FAILURES = 0


def check(condition, text):
    global FAILURES
    print(("ok   " if condition else "FAIL ") + text)
    if not condition:
        FAILURES += 1


# > SESSION WRITER (Audacity's ProjectSerializer format)
class Serializer:
    def __init__(self):
        self.names = {}
        self.dict = bytearray([0, 1])      # FT_CharSize: UTF-8
        self.doc = bytearray()

    def name(self, text):
        if text not in self.names:
            self.names[text] = len(self.names)
            data = text.encode()
            self.dict += struct.pack("<BHH", 15, self.names[text], len(data)) + data
        return self.names[text]

    def start(self, tag, **attrs):
        self.doc += struct.pack("<BH", 1, self.name(tag))
        for key, value in attrs.items():
            if isinstance(value, bool):
                self.doc += struct.pack("<BHB", 5, self.name(key), value)
            elif isinstance(value, int):
                self.doc += struct.pack("<BHq", 7, self.name(key), value)
            elif isinstance(value, float):
                self.doc += struct.pack("<BHdi", 10, self.name(key), value, 6)
            else:
                data = str(value).encode()
                self.doc += struct.pack("<BHi", 3, self.name(key), len(data)) + data

    def end(self, tag):
        self.doc += struct.pack("<BH", 2, self.name(tag))


def write_session(path, tracks):
    """tracks: [{name, gain, mute, channels: [[clip...]...]}], clip: {offset, trim_left,
    trim_right, blocks}. A block is an array of floats (a new sample block) or ("ref", clip, k):
    the k-th block of an earlier clip, shared as Audacity shares copied audio."""
    if os.path.exists(path):
        os.remove(path)
    db = sqlite3.connect(path)
    db.execute("CREATE TABLE project(id INTEGER PRIMARY KEY, dict BLOB, doc BLOB)")
    db.execute("CREATE TABLE autosave(id INTEGER PRIMARY KEY, dict BLOB, doc BLOB)")
    db.execute("CREATE TABLE sampleblocks(blockid INTEGER PRIMARY KEY AUTOINCREMENT, sampleformat INTEGER, summin REAL,"
               " summax REAL, sumrms REAL, summary256 BLOB, summary64k BLOB, samples BLOB)")
    s = Serializer()
    s.start("project", rate=float(RATE), audacityversion="3.7.8")
    for track in tracks:
        channels = track["channels"]
        for c, clips in enumerate(channels):
            s.start("wavetrack", name=track["name"], channel=c, linked=(1 if len(channels) > 1 and c == 0 else 0),
                    mute=track.get("mute", False), solo=False, rate=float(RATE), gain=float(track.get("gain", 1.0)),
                    pan=0.0, sampleformat=0x0004000F)
            for clip in clips:
                s.start("waveclip", offset=float(clip["offset"]), trimLeft=float(clip["trim_left"]),
                        trimRight=float(clip["trim_right"]), centShift=0, clipStretchRatio=1.0, name=clip.get("name", track["name"]))
                total = 0
                ids = []
                for block in clip["blocks"]:
                    if isinstance(block, tuple):
                        other = block[1]
                        ids.append((other["ids"][block[2]], other["sizes"][block[2]]))
                        continue
                    cursor = db.execute("INSERT INTO sampleblocks(sampleformat, samples) VALUES (?, ?)",
                                        (0x0004000F, array.array("f", block).tobytes()))
                    ids.append((cursor.lastrowid, len(block)))
                    clip.setdefault("ids", []).append(cursor.lastrowid)
                    clip.setdefault("sizes", []).append(len(block))
                for _, n in ids:
                    total += n
                s.start("sequence", maxsamples=262144, sampleformat=0x0004000F, numsamples=total)
                start = 0
                for block_id, n in ids:
                    s.start("waveblock", start=start, blockid=block_id)
                    s.end("waveblock")
                    start += n
                s.end("sequence")
                s.start("envelope", numpoints=0)
                s.end("envelope")
                s.end("waveclip")
            s.end("wavetrack")
    s.end("project")
    db.execute("INSERT INTO project(id, dict, doc) VALUES (1, ?, ?)", (bytes(s.dict), bytes(s.doc)))
    db.commit()
    db.execute("PRAGMA journal_mode=WAL")      # As Audacity saves them
    db.close()
# < SESSION WRITER


def block_in(project, block_id):
    text = open(os.path.join(project, "blocks", block_id + ".ini"), encoding="utf-8").read()
    values = dict(line.split("=", 1) for line in text.splitlines() if "=" in line)
    return values["media"], int(values["start_ms"]), int(values["end_ms"])


def tone(seconds, frequency, seed):
    """A sound that never repeats exactly (two detuned partials and a slow tremolo), 16-bit exact."""
    out = array.array("f")
    for i in range(int(seconds * RATE)):
        t = i / RATE
        value = 0.3 * math.sin(2 * math.pi * frequency * t) + 0.2 * math.sin(2 * math.pi * (frequency * 1.37 + seed) * t + seed)
        value *= 0.75 + 0.25 * math.sin(2 * math.pi * 0.7 * t)
        out.append(round(value * 32767) / 32768.0)
    return out


def write_wav(path, channels):
    frames = len(channels[0])
    interleaved = array.array("h", bytes(2 * frames * len(channels)))
    for c, channel in enumerate(channels):
        interleaved[c::len(channels)] = array.array("h", (int(round(v * 32768)) for v in channel))
    subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-y", "-f", "s16le", "-ar", str(RATE), "-ac", str(len(channels)),
                    "-i", "pipe:0", "-c:a", "pcm_s16le", "file:" + path], input=interleaved.tobytes(), check=True)


def blocks_of(samples):
    return [samples[i:i + BLOCK] for i in range(0, len(samples), BLOCK)]


def main():
    video, work = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2])
    folder = os.path.join(work, "audacity session")
    project = os.path.join(work, "audacity project")
    shutil.rmtree(folder, ignore_errors=True)
    shutil.rmtree(project, ignore_errors=True)
    os.makedirs(folder)

    # Sources beside the session: a stereo music file and a mono sound effect.
    left, right = tone(6, 220, 0.5), tone(6, 330, 1.5)
    write_wav(os.path.join(folder, "music.wav"), [left, right])
    effect = tone(2, 880, 2.5)
    write_wav(os.path.join(folder, "bell.wav"), [effect])
    voice = tone(5, 150, 3.5)               # Recorded in Audacity: no file has it

    # Music: visible 0.5..5.0 s of the file at 1.5 s, the last second faded out in the samples.
    faded = [array.array("f", left), array.array("f", right)]
    fade_start, fade_end = int(4.0 * RATE), int(5.0 * RATE)
    for channel in faded:
        for i in range(fade_start, fade_end):
            channel[i] *= (fade_end - i) / (fade_end - fade_start)
    music_left = {"offset": 1.0, "trim_left": 0.5, "trim_right": 1.0, "blocks": blocks_of(faded[0])}
    music_right = {"offset": 1.0, "trim_left": 0.5, "trim_right": 1.0, "blocks": blocks_of(faded[1])}
    music = {"name": "music", "gain": 0.5, "channels": [[music_left], [music_right]]}
    # Voice: two clips of the same recording (the second shares the first one's blocks).
    voice_first = {"offset": 0.0, "trim_left": 0.0, "trim_right": 3.0, "blocks": blocks_of(voice)}
    voice_second = {"offset": 6.0, "trim_left": 3.0, "trim_right": 0.0, "blocks": [("ref", voice_first, k) for k in range(5)]}
    voice_track = {"name": "voice", "channels": [[voice_first, voice_second]]}
    # Bell pasted twice in one clip: the copy reuses the first blocks. Muted.
    bell_clip = {"offset": 2.0, "trim_left": 0.0, "trim_right": 0.0, "blocks": blocks_of(effect)}
    bell_clip["blocks"] += [("ref", bell_clip, 0), ("ref", bell_clip, 1)]
    bell_track = {"name": "bell", "mute": True, "channels": [[bell_clip]]}

    session = os.path.join(folder, "session.aup3")
    write_session(session, [music, voice_track, bell_track])
    before = open(session, "rb").read()
    files_before = sorted(os.listdir(folder))

    result = subprocess.run([sys.executable, "-I", os.path.join(ROOT, "tools", "import_aup3.py"), session, project,
                             "--timeline", "session", "--video", video], capture_output=True, text=True)
    check(result.returncode == 0, "import an Audacity session (exit %d) %s" % (result.returncode, result.stderr.strip()[-300:]))
    if result.returncode != 0:
        print(result.stdout)
        return
    check(open(session, "rb").read() == before, "the .aup3 is only read")
    check(sorted(os.listdir(folder)) == files_before, "nothing is written beside the session (no -wal/-shm) %s" % sorted(os.listdir(folder)))
    timeline = open(os.path.join(project, "timelines", "session.ini"), encoding="utf-8").read()

    def clip_lines(track):
        section = timeline.split("[track.%s]" % track, 1)[1].split("\n[", 1)[0]
        return [line.split("=", 1)[1] for line in section.splitlines() if line[:4].isdigit()]

    def block(block_id):
        text = open(os.path.join(project, "blocks", block_id + ".ini"), encoding="utf-8").read()
        values = dict(line.split("=", 1) for line in text.splitlines() if "=" in line)
        return values["media"], int(values["start_ms"]), int(values["end_ms"])

    music_clips = clip_lines("music")
    check(len(music_clips) == 1, "music: one clip [%s]" % music_clips)
    if music_clips:
        block_id, rest = music_clips[0].split("@", 1)
        media, start, end = block(block_id)
        fade = [int(part.split("=")[1]) for part in rest.split() if part.startswith("fade_out=")]
        check(media == "music" and start == 500 and end == 5000 and rest.startswith("1500"),
              "music references music.wav 500..5000 ms at 1500 ms [%s %d..%d @%s]" % (media, start, end, rest))
        check(fade and abs(fade[0] - 1000) <= 20, "the fade baked into the samples is a fade_out of 1000 ms [%s]" % rest)
    check("volume=0.5000" in timeline.split("[track.music]", 1)[1].split("\n[", 1)[0], "track gain becomes the track volume")

    voice_clips = clip_lines("voice")
    voice_media = {block(c.split("@")[0])[0] for c in voice_clips}
    check(len(voice_clips) == 2 and len(voice_media) == 1, "voice: two clips of one extracted recording [%s]" % voice_clips)
    flacs = sorted(os.listdir(os.path.join(project, "imported", "session")))
    check(flacs == ["import-report.txt", "voice.flac"], "only the recording without a file is extracted [%s]" % flacs)
    if voice_clips:
        starts = sorted(int(c.split("@")[1].split()[0]) for c in voice_clips)
        check(starts == [0, 9000], "voice clips keep their places [%s]" % starts)

    bell_clips = clip_lines("bell")
    bell_media = {block(c.split("@")[0])[0] for c in bell_clips}
    bell_starts = [int(c.split("@")[1].split()[0]) for c in bell_clips]
    check(bell_media == {"bell"} and bell_starts == [2000, 4000],
          "a pasted copy references the file twice, nothing extracted [%s]" % bell_clips)
    check("muted=true" in timeline.split("[track.bell]", 1)[1].split("\n[", 1)[0], "a muted track stays muted")

    project_ini = open(os.path.join(project, "project.ini"), encoding="utf-8").read()
    check("default_timeline=session" in project_ini, "a project made by the import opens on the imported timeline")
    validate = subprocess.run([video, "-C", project, "project", "validate"], capture_output=True, text=True)
    check(validate.returncode == 0, "imported project validates")
    out = os.path.join(work, "audacity import.wav")
    export = subprocess.run([video, "-C", project, "export", "session", out], capture_output=True, text=True)
    check(export.returncode == 0, "imported session exports to WAV")
    # A project that already holds a copy of a file (under another ID) reuses it with --copy.
    second = os.path.join(work, "audacity project copy")
    shutil.rmtree(second, ignore_errors=True)
    subprocess.run([video, "project", "create", second], capture_output=True, check=True)
    subprocess.run([video, "-C", second, "import", os.path.join(folder, "music.wav"), "--id", "bed", "--copy"], capture_output=True, check=True)
    copied = subprocess.run([sys.executable, "-I", os.path.join(ROOT, "tools", "import_aup3.py"), session, second,
                             "--timeline", "session", "--copy", "--video", video], capture_output=True, text=True)
    check(copied.returncode == 0, "import with --copy (exit %d) %s" % (copied.returncode, copied.stderr.strip()[-300:]))
    if copied.returncode == 0:
        media_files = sorted(f for f in os.listdir(os.path.join(second, "media")) if not f.endswith(".ini"))
        check(media_files == ["bell.wav", "music.wav"], "--copy copies each file once into media/ [%s]" % media_files)
        timeline2 = open(os.path.join(second, "timelines", "session.ini"), encoding="utf-8").read()
        music_block = timeline2.split("[track.music]", 1)[1].split("\n[", 1)[0].split("0001=", 1)[1].split("@")[0]
        check(block_in(second, music_block)[0] == "bed", "the copy already in the project is reused (media 'bed')")
        bell_ini = open(os.path.join(second, "media", "bell.ini"), encoding="utf-8").read()
        check("file=bell.wav" in bell_ini, "copied media point inside the project")

    again = subprocess.run([sys.executable, "-I", os.path.join(ROOT, "tools", "import_aup3.py"), session, project,
                            "--timeline", "session", "--video", video], capture_output=True, text=True)
    check(again.returncode != 0 and "already exists" in again.stderr, "importing over an existing timeline is refused")


if __name__ == "__main__":
    main()
    print("aup3 import: %s" % ("all passed" if FAILURES == 0 else "%d failure(s)" % FAILURES))
    sys.exit(1 if FAILURES else 0)
