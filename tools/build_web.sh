#!/bin/bash
# Rebuilds web/firmware/tamapoke.bin (merged firmware) for the web installer.
# Usage: bash tools/build_web.sh              # the 1.75 round ball (web/firmware, manifest.json)
#        BOARD=206 bash tools/build_web.sh    # the 2.06 watch (web/firmware/206, manifest-206.json)
#        BOARD=146 bash tools/build_web.sh    # the 1.46 round LCD (web/firmware/146, manifest-146.json)
# Runs on macOS and Linux (the GitHub workflow in .github/workflows/installer.yml).
set -e
cd "$(dirname "$0")/.."
BOARD="${BOARD:-175}"
EXTRA=()
if [ "$BOARD" = "206" ]; then
  # The watch: 32 MB flash, same partition scheme (so the save sits at the same
  # offsets), and TP_BOARD_206. Only compiler.c/cpp.extra_flags carry the define:
  # they are empty in the core. build.extra_flags is NOT, it holds -DESP32 and the
  # USB CDC defines, so overriding it would silently drop the serial console.
  FQBN="esp32:esp32:esp32s3:CDCOnBoot=cdc,FlashSize=32M,PSRAM=opi,PartitionScheme=app3M_fat9M_16MB"
  EXTRA=(--build-property "compiler.cpp.extra_flags=-DTP_BOARD_206"
         --build-property "compiler.c.extra_flags=-DTP_BOARD_206")
  FW_DIR=web/firmware/206
  MANIFEST=web/manifest-206.json
elif [ "$BOARD" = "146" ]; then
  # The 1.46 round LCD: 16 MB flash like the ball, so the save sits at the same offsets.
  FQBN="esp32:esp32:esp32s3:CDCOnBoot=cdc,FlashSize=16M,PSRAM=opi,PartitionScheme=app3M_fat9M_16MB"
  EXTRA=(--build-property "compiler.cpp.extra_flags=-DTP_BOARD_146"
         --build-property "compiler.c.extra_flags=-DTP_BOARD_146")
  FW_DIR=web/firmware/146
  MANIFEST=web/manifest-146.json
else
  FQBN="esp32:esp32:esp32s3:CDCOnBoot=cdc,FlashSize=16M,PSRAM=opi,PartitionScheme=app3M_fat9M_16MB"
  FW_DIR=web/firmware
  MANIFEST=web/manifest.json
fi
mkdir -p "$FW_DIR"
# The Arduino core's own files: ~/Library/Arduino15 on macOS, ~/.arduino15 on Linux.
ARDUINO_DATA="$(ls -d ~/Library/Arduino15 ~/.arduino15 2>/dev/null | head -1)"

echo "Compiling..."
# arduino-cli requires sketch dir name == .ino file name. The repo may be
# cloned as TamaPoke-DylanPDao/. Create a temp dir named TamaPoke with
# symlinks to every source file, compile directly into repo build/ via
# --output-dir so the cp lines below still work unchanged.
SKETCH_TMP="$(mktemp -d)/TamaPoke"
mkdir "$SKETCH_TMP"
for f in *.ino *.cpp *.c *.h; do [ -f "$f" ] && ln -s "$(pwd)/$f" "$SKETCH_TMP/$f"; done
trap 'rm -rf "$(dirname "$SKETCH_TMP")"' EXIT
mkdir -p build/esp32.esp32.esp32s3
rm -rf build/esp32.esp32.esp32s3/*
arduino-cli compile --fqbn "$FQBN" "${EXTRA[@]}" --output-dir "$(pwd)/build/esp32.esp32.esp32s3" "$SKETCH_TMP"

B=build/esp32.esp32.esp32s3
echo "Merging binaries..."
# esptool is not on PATH; the Arduino core ships one and that is the version
# that matches the build we just made.
ESPTOOL="$(ls "$ARDUINO_DATA"/packages/esp32/tools/esptool_py/*/esptool 2>/dev/null | head -1)"
[ -z "$ESPTOOL" ] && ESPTOOL="$(command -v esptool.py || command -v esptool)"
[ -z "$ESPTOOL" ] && { echo "no esptool found"; exit 1; }

# THE FOUR PARTS ARE WHAT THE INSTALLER SHIPS, and that is not a detail.
# A single merged image starts at offset 0 and merge-bin PADS THE GAPS with
# 0xFF, so it writes blank flash straight over the NVS partition at 0x9000 --
# which is the player's save. Every web update destroyed the pet, silently, and
# new_install_prompt_erase:false does not prevent it (that flag only governs the
# extra full-chip erase prompt). Shipping the parts at their own offsets leaves
# 0x9000..0xE000 alone, exactly as arduino-cli's USB upload always has.
cp "$B/TamaPoke.ino.bootloader.bin" "$FW_DIR/bootloader.bin"
cp "$B/TamaPoke.ino.partitions.bin" "$FW_DIR/partitions.bin"
# Newer arduino-cli does not copy boot_app0.bin into --output-dir; take the
# core's own copy then.
BOOT_APP0="$B/boot_app0.bin"
[ -f "$BOOT_APP0" ] || BOOT_APP0="$(ls "$ARDUINO_DATA"/packages/esp32/hardware/esp32/*/tools/partitions/boot_app0.bin | tail -1)"
cp "$BOOT_APP0"                     "$FW_DIR/boot_app0.bin"
cp "$B/TamaPoke.ino.bin"            "$FW_DIR/app.bin"

if [ "$BOARD" = "146" ]; then
# One image for a first install from a tool such as Espressif's web flasher, at 0x0.
# It erases the save, like any merged image: updates go through the manifest's parts.
"$ESPTOOL" --chip esp32s3 merge-bin -o "$FW_DIR/tamapoke-146-full.bin" \
  0x0     "$B/TamaPoke.ino.bootloader.bin" \
  0x8000  "$B/TamaPoke.ino.partitions.bin" \
  0xe000  "$BOOT_APP0" \
  0x10000 "$B/TamaPoke.ino.bin"
fi

if [ "$BOARD" = "175" ]; then
# Still merged for anyone flashing a BLANK board from the command line in one
# shot. It is deliberately NOT in the manifest: it would erase the save.
"$ESPTOOL" --chip esp32s3 merge-bin -o web/firmware/tamapoke.bin \
  0x0     "$B/TamaPoke.ino.bootloader.bin" \
  0x8000  "$B/TamaPoke.ino.partitions.bin" \
  0xe000  "$BOOT_APP0" \
  0x10000 "$B/TamaPoke.ino.bin"
fi

echo "OK -> $FW_DIR/ (4 parts$([ "$BOARD" = 175 ] && echo ' + tamapoke.bin for a blank board'))"

# The manifest version is what the installer shows people; keeping it in step
# with FW_VERSION by hand is exactly the sort of thing that silently rots.
FW="$(sed -n 's/^#define FW_VERSION "\(.*\)".*/\1/p' TamaPoke.ino | head -1)"   # e.g. 3.14-funpack.90
[ -n "$FW" ] || { echo "no FW_VERSION in TamaPoke.ino"; exit 1; }
python3 - "$FW" "$MANIFEST" "${FW_DIR#web/}" <<'PYEOF'
import json, sys
MAN, FWD = sys.argv[2], sys.argv[3]
m = json.load(open(MAN))
m['version'] = sys.argv[1]
# Four parts at their own offsets, never one image at 0 -- see the comment above
# the copies. The gap between 0x8000+partitions and 0xe000 is where NVS lives
# and nothing may be written there.
m['builds'] = [{
    'chipFamily': 'ESP32-S3',
    'parts': [
        {'path': FWD + '/bootloader.bin', 'offset': 0},
        {'path': FWD + '/partitions.bin', 'offset': 0x8000},
        {'path': FWD + '/boot_app0.bin',  'offset': 0xe000},
        {'path': FWD + '/app.bin',        'offset': 0x10000},
    ],
}]
# ALWAYS true, and the name is the exact opposite of what it does. In
# esp-web-tools' no-Improv path -- ours, since this firmware speaks no Improv --
# the Install button reads:
#
#   new_install_prompt_erase ? state = "ASK_ERASE" : _startInstall(true)
#
# So FALSE means "do not ask, just erase", and it calls eraseFlash(), a WHOLE
# CHIP erase that takes NVS with it no matter which parts the manifest lists.
# TRUE shows a screen with an "Erase device" checkbox that starts UNCHECKED, and
# leaving it unchecked installs without erasing -- which, with the four parts
# above, leaves the save untouched.
#
# This was set to False on purpose once, on the belief that the name meant what
# it says. It destroyed two real saves. Do not "fix" it back.
m['new_install_prompt_erase'] = True
json.dump(m, open(MAN, 'w'), indent=2)
print(MAN + ' version -> ' + sys.argv[1])
PYEOF

# Fails the build if anything the manifest writes would land on the save.
# It checks every manifest, so a script that builds both boards sets CHECK_LATER=1
# and runs it once after the second build (as .github/workflows/installer.yml does).
if [ -z "$CHECK_LATER" ]; then
  echo "Checking the installer cannot erase a save..."
  python3 tools/check_installer.py || { echo "installer would wipe saves -- refusing"; exit 1; }
fi

# The Pokemon sprite packs (kanto..alola, mega) are NOT built or hosted any more: the installer
# downloads each sprite from PMD SpriteCollab in the browser and converts it itself
# (web/spritecollab.js). Only the packs of our own art (habitats, scenery) stay in web/.
echo "Sprites: nothing to pack here (the installer builds them from SpriteCollab)"
