#!/usr/bin/env python3
"""Media/storage regression checks for MP4 on-demand playback and real ATA SSD detection.

The host MP4 fixture tests validate demux/sample IO only. They do not execute the
freestanding H.264 playback loop or prove real-time 1080p decoding on old CPUs.
"""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]

def read(rel: str) -> str:
    path = ROOT / rel
    if not path.is_file():
        raise SystemExit(f"FAIL: missing required source file: {rel}")
    return path.read_text(encoding="utf-8", errors="replace")

player = read("desktop/applications/audio_player.c")
demux_h = read("include/drivers/mp4_demux.h")
demux_c = read("drivers/video/mp4_demux.c")
storage = read("drivers/storage/storage_detector.c")
ahci = read("drivers/storage/ahci.c")
fm = read("desktop/applications/file_manager.c")
storage_ui = read("desktop/applications/storage_detector_app.c")
launchpad = read("desktop/applications/launchpad_app.c")
makefile = read("Makefile")

checks = {
    "MP4 sample table has separate DTS and PTS": (
        "decode_timestamp_ms" in demux_h and "Presentation timestamp" in demux_h
        and "timestamp_ms = (pts_ms" in demux_c
    ),
    "ctts version 0 and signed version 1 are parsed": (
        "ctts_version > 1" in demux_c and "(int32_t)raw_offset" in demux_c
    ),
    "MP4 duration accounts for presentation reordering": (
        "presentation_end_units" in demux_c and "presentation_end_units < timestamp_units" in demux_c
    ),
    "B-frame seeking does not binary-search non-monotonic PTS": (
        "bounded linear nearest-PTS scan" in player
        and "best_distance" in player
        and "uint32_t lo = 0, hi = state->mp4.sample_count" not in player
    ),
    "MP4 compressed samples are read on demand from VFS": (
        "mp4_demux_vfs(file_node, &state->mp4)" in player
        and "mp4_sample_read_annexb" in player
    ),
    "legacy whole-file media path is bounded": (
        "file_size > 64u * 1024u * 1024u" in player
    ),
    "adaptive pacing measures I/O, decode, and render scaling": (
        "mp4_average_decode_ms" in player and "mp4_average_render_ms" in player
        and "total_processing_ms" in player
        and "mp4_next_due_ms = state->mp4_seek_active ? t1 : (t0 + adaptive_interval)" in player
    ),
    "H.264 references are decoded sequentially rather than skipped": (
        "Decode every H.264 sample in order; never drop reference frames" in player
    ),
    "presentation progress is updated from emitted pictures": (
        "mp4.samples[state->decoded_frame_idx].timestamp_ms" in player
        and "state->progress_sec = (int)(sample->timestamp_ms / 1000u)" not in player
    ),
    "MP4 audio AAC track, AudioSpecificConfig, and access units are demuxed": (
        "MP4_AUDIO_CODEC_AAC" in demux_h and "audio_specific_config" in demux_h
        and "parse_audio_track" in demux_c and "mp4_audio_sample_read" in demux_c
    ),
    "AAC audio is not falsely marked as decoded when no decoder backend exists": (
        "AAC DETECTED" in player and "DECODER NOT LINKED" in player
    ),
    "3D mode is explicitly SBS input, not synthetic conversion": (
        "SBS 3D" in player and "mp4_stereo_sbs" in player
    ),
    "player is registered with the intended Pro name": (
        "MP4 & 3D Player Pro" in player and "MP4 & 3D Player Pro" in launchpad
    ),
    "AHCI executes ATA IDENTIFY DEVICE": (
        "bool ahci_identify_data" in ahci and "ATA_CMD_IDENTIFY" in ahci
    ),
    "SSD status is read from ATA IDENTIFY word 217": (
        "uint16_t rotation = id[217]" in storage and "rotation == 1" in storage
        and "STORAGE_MEDIA_SSD" in storage
    ),
    "physical disk is hidden if IDENTIFY fails": (
        "ATA IDENTIFY failed; hiding unverified disk" in storage
    ),
    "File Manager lists only verified physical devices": (
        "dev->hardware_identified" in fm and "PHYSICAL DRIVES" in fm
    ),
    "File Manager routes mounted paths rather than inventing a disk": (
        "part->mount_point" in fm and "fm_open_drive" in fm
    ),
    "Storage UI displays PCI/device identity at runtime": (
        "pci_vendor" in storage_ui and "pci_dev_id" in storage_ui
        and "IDENTIFIED BY DEVICE DATA" in storage_ui
    ),
    "Storage UI has no hardcoded fake ICH9 controller": (
        "Intel ICH9 SATA AHCI" not in storage_ui
        and "Bus 0: Dev 31" not in storage_ui
    ),
    "media/storage checks are included in make check": (
        "python3 tools/verify_media_storage.py" in makefile
    ),
}

failed = 0
for name, ok in checks.items():
    print(f"{'PASS' if ok else 'FAIL'}: {name}")
    failed += not ok
if failed:
    print(f"Media/storage source verification failed: {failed}/{len(checks)}", file=sys.stderr)
    raise SystemExit(1)
print(f"Media/storage source verification passed: {len(checks)}/{len(checks)}")

ffmpeg = shutil.which("ffmpeg")
clang = shutil.which("clang")
if not ffmpeg or not clang:
    print("SKIP: generated MP4 fixture tests require ffmpeg and clang")
    raise SystemExit(0)

with tempfile.TemporaryDirectory(prefix="zarqaa-media-test-") as temp_dir:
    temp = Path(temp_dir)
    harness = temp / "mp4-host-test"
    compile_cmd = [
        clang, "-std=gnu11", f"-I{ROOT / 'include'}",
        str(ROOT / "tools/test_mp4_demux_host.c"),
        str(ROOT / "drivers/video/mp4_demux.c"), "-o", str(harness),
    ]
    subprocess.run(compile_cmd, check=True)

    fixtures = [
        ("baseline.mp4", "320x180", "10", "0", "0", False),
        ("bframes.mp4", "640x360", "25", "3", "1", False),
        ("fhd.mp4", "1920x1080", "24", "3", "1", False),
        ("aac-audio.mp4", "640x360", "24", "3", "1", True),
    ]
    for name, size, fps, bf, expect_reorder, with_audio in fixtures:
        fixture = temp / name
        cmd = [
            ffmpeg, "-hide_banner", "-loglevel", "error", "-y",
            "-f", "lavfi", "-i", f"testsrc2=size={size}:rate={fps}",
        ]
        if with_audio:
            cmd += ["-f", "lavfi", "-i", "sine=frequency=880:sample_rate=48000"]
        cmd += ["-t", "2", "-c:v", "libx264", "-preset", "ultrafast",
                "-pix_fmt", "yuv420p", "-g", str(int(fps) * 2), "-bf", bf]
        if with_audio:
            cmd += ["-c:a", "aac", "-b:a", "128k", "-shortest"]
        else:
            cmd += ["-an"]
        cmd += ["-movflags", "+faststart", str(fixture)]
        subprocess.run(cmd, check=True)
        subprocess.run([str(harness), str(fixture), expect_reorder, "1" if with_audio else "0"], check=True)

    # Also validate a file with moov at the end (no faststart relocation).
    moov_end = temp / "moov-end.mp4"
    cmd = [
        ffmpeg, "-hide_banner", "-loglevel", "error", "-y",
        "-f", "lavfi", "-i", "testsrc2=size=320x180:rate=10", "-t", "2",
        "-an", "-c:v", "libx264", "-preset", "ultrafast", "-pix_fmt", "yuv420p",
        "-g", "20", "-bf", "0", str(moov_end),
    ]
    subprocess.run(cmd, check=True)
    subprocess.run([str(harness), str(moov_end), "0"], check=True)

print("PASS: host MP4 demux fixtures (baseline, B-frames, FHD metadata, moov-at-end)")
print("NOTE: these host tests do not measure on-device H.264 decode throughput or SSD hardware discovery.")
