#!/usr/bin/env python3
"""Package only the source code of ZarqaaOS (no assets).

Keeps C/ASM headers, build scripts and vendored library *sources* needed to
compile, and drops bitmaps, wallpapers, fonts, audio/video, disk images and
toolchain binaries.
"""
import os
import zipfile

SRC_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ZIP_PATH = r"C:\Users\ipiou\Desktop\ZarqaaOS_Source_Code.zip"

EXCLUDE_DIRS = {
    ".git", ".gemini", "build", "dist", "__pycache__",
    "fat_root", "hd0", "ovmf", "limine",   # disk contents + boot binaries
}

SOURCE_EXTS = {
    ".c", ".h", ".cpp", ".hpp", ".cc", ".hh", ".inc",
    ".asm", ".s", ".S", ".ld", ".lds",
    ".py", ".sh", ".bat", ".cmd", ".ps1",
    ".mk", ".conf", ".cfg", ".ini", ".json", ".yml", ".yaml", ".toml",
    ".md", ".txt",
    ".html", ".htm", ".css", ".js", ".ts",
}

# Extensions that are assets or build outputs, never source.
ASSET_EXTS = {
    ".png", ".jpg", ".jpeg", ".gif", ".bmp", ".ico", ".icns", ".ppm",
    ".tga", ".webp", ".svg",
    ".ttf", ".otf", ".woff", ".woff2", ".ttc", ".fon", ".psf",
    ".wav", ".mp3", ".ogg", ".flac", ".mid", ".midi",
    ".mp4", ".avi", ".mkv", ".webm", ".mov",
    ".pdf", ".iso", ".img", ".bin", ".fd", ".efi", ".elf",
    ".o", ".obj", ".a", ".lib", ".dll", ".so", ".dylib", ".exe", ".sys",
    ".zip", ".gz", ".7z", ".xz", ".tar", ".bz2",
    ".db", ".sqlite", ".sqlite3", ".log", ".map", ".pdb",
}

SPECIAL_FILES = {"Makefile", "makefile", "GNUmakefile", ".gitignore", ".gitattributes"}


def wanted(name):
    if name in SPECIAL_FILES:
        return True
    ext = os.path.splitext(name)[1]
    if ext in ASSET_EXTS:
        return False
    return ext in SOURCE_EXTS


def main():
    count = 0
    skipped_assets = 0
    with zipfile.ZipFile(ZIP_PATH, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
        for root, dirs, files in os.walk(SRC_DIR):
            dirs[:] = sorted(d for d in dirs if d not in EXCLUDE_DIRS and not d.startswith("."))
            for name in sorted(files):
                full = os.path.join(root, name)
                if not wanted(name):
                    skipped_assets += 1
                    continue
                rel = os.path.relpath(full, SRC_DIR)
                zf.write(full, rel)
                count += 1

    size_mb = os.path.getsize(ZIP_PATH) / (1024 * 1024)
    print(f"Source-only zip: {ZIP_PATH}")
    print(f"  files: {count}   size: {size_mb:.2f} MB   skipped non-source: {skipped_assets}")


if __name__ == "__main__":
    main()
