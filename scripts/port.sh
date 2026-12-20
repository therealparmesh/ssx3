#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
here="$ROOT/scripts"

usage() {
  cat << 'EOF'
usage: scripts/port.sh <name> <game.iso | game.zip | game.7z> [options]

Turns a PS2 disc image you own into a browser variant under build/ and a
native build in build/native-<name>. It reads the boot program named in
SYSTEM.CNF, translates its machine code to C++, runs it headless to find code
the static pass missed (adding those entry points and translating again),
compiles the vector unit programs those runs recorded and builds both.

options:
  --frames N         frames per exploring run (default 3600)
  --press F:BUTTON   input for the exploring runs, repeatable; replaces the
                     default route (Snow Jam with --ssx3-fast-boot, otherwise
                     start at frame 300 and cross every 300 frames)
  --rounds N         exploring runs at most (default 8)
  --no-explore       translate and build without running the game
  --native-only      skip the browser build and the Emscripten SDK it needs
  --elf-sha1 HASH    require this original executable before applying patches
  --pnach FILE       apply a PCSX2 patch file, repeatable; patches that land in
                     the executable are translated with it, the rest are
                     written into memory at boot or every frame
  --pnach-section S  also apply the patches under [S] in those files, the way
                     enabling them in PCSX2 does; lines outside any section
                     always apply
  --ssx3-fast-boot   add SSX 3 USA startup and Performance mode cinematic skips
  --optional-visual PC retain this decorative void function behind the visual
                     setting; repeat for each original hexadecimal entry
EOF
}

[ $# -ge 2 ] || {
  usage; exit 2
}
name="$1"
source_path="$2"; shift 2
frames=3600
rounds=8
explore=1
web=1
presses=()
pnach=()
optional_visuals=()
ssx3_fast_boot=0
expected_elf_sha1=''
while [ $# -gt 0 ]; do
  case "$1" in
    --frames)
      frames="$2"; shift
      ;;
    --press)
      presses+=(--press "$2"); shift
      ;;
    --rounds)
      rounds="$2"; shift
      ;;
    --no-explore) explore=0 ;;
    --native-only) web=0 ;;
    --elf-sha1)
      expected_elf_sha1="$2"; shift
      ;;
    --pnach)
      pnach+=("$(realpath "$2")"); shift
      ;;
    --pnach-section)
      pnach=(--section "$2" "${pnach[@]}"); shift
      ;;
    --ssx3-fast-boot) ssx3_fast_boot=1 ;;
    --optional-visual)
      optional_visuals+=("$2"); shift
      ;;
    -h | --help)
      usage; exit 0
      ;;
    *)
      echo "unknown option $1" >&2; exit 2
      ;;
  esac
  shift
done
if [ ${#presses[@]} -eq 0 ]; then
  if [ "$ssx3_fast_boot" = 1 ]; then
    # Drive the disposable card into Single Event and ride Snow Jam.
    # Title-screen discovery alone misses most in-game vector programs.
    presses=(--fast-boot --press 720:start)
    for ((f = 855; f < 2600; f += 100)); do presses+=(--press "$f:cross"); done
    presses+=(--press 2660:lup:4000)
  else
    presses=(--press 300:start)
    for ((f = 600; f < frames; f += 300)); do presses+=(--press "$f:cross"); done
  fi
fi

game="$ROOT/games/$name"
generated="$ROOT/generated/$name"
native="$ROOT/build/native-$name"
tools="$ROOT/build/tools"
if [ "$web" = 1 ]; then
  # shellcheck source=scripts/web_config.sh
  source "$here/web_config.sh"
  ps2_web_config "$ROOT" "$name"
fi
export EMSDK="${EMSDK:-$ROOT/tools/emsdk}"
setup=()
[ "$web" = 1 ] || setup=(--native-only)
if { [ "$web" = 1 ] && [ ! -f "$EMSDK/emsdk_env.sh" ]; } || [ ! -x "$tools/eerecomp" ] || [ ! -x "$tools/vurecomp" ]; then
  "$here/setup.sh" "${setup[@]}"
elif [ -f "$tools/build.ninja" ]; then
  ninja -C "$tools" eerecomp vurecomp
fi
mkdir -p "$game/disc" "$game/vu1" "$game/shots" "$generated"

echo "== [1/6] disc"
iso="$game/disc.iso"
if [ -e "$iso" ]; then
  echo "already in place"
else
  case "${source_path,,}" in
    *.zip)
      python3 -I - "$source_path" "$iso" << 'EOF'
import shutil, sys, zipfile
with zipfile.ZipFile(sys.argv[1]) as archive:
    images = [m for m in archive.infolist() if m.filename.lower().endswith('.iso')]
    if not images:
        sys.exit('no .iso inside the archive')
    with archive.open(max(images, key=lambda m: m.file_size)) as src, open(sys.argv[2], 'wb') as dst:
        shutil.copyfileobj(src, dst, 1 << 24)
EOF
      ;;
    *.7z) 7z e -so -r "$source_path" '*.iso' > "$iso" ;;
    *) ln -s "$(realpath "$source_path")" "$iso" ;;
  esac
fi
python3 -I "$here/disc.py" extract "$iso" "$game/disc" SYSTEM.CNF > /dev/null
boot=$(sed -n 's/^BOOT2 *= *//p' "$game/disc/SYSTEM.CNF" | tr -d '\r')
program=${boot#*\\}
program=${program%;*}
[ -n "$program" ] || {
  echo "SYSTEM.CNF names no BOOT2 program" >&2; exit 1
}
python3 -I "$here/disc.py" extract "$iso" "$game/disc" "$program" > /dev/null
echo "boots $boot"
echo "PCSX2 patch files for it end in _$(python3 -I "$here/pnach.py" crc "$game/disc/$program").pnach"

echo "== [2/6] executable"
elf="$game/disc/$program"
if [ -f "$game/core.elf" ]; then
  elf="$game/core.elf"
elif python3 -I "$here/disc.py" list "$iso" | awk '{print $4}' | grep -Fx CORE.GT4 > /dev/null; then
  python3 -I "$here/disc.py" extract "$iso" "$game/disc" CORE.GT4 > /dev/null
  python3 -I "$here/gt4_core.py" "$game/disc/CORE.GT4" "$game/core.elf" > /dev/null
  elf="$game/core.elf"
fi
if [ -n "$expected_elf_sha1" ]; then
  python3 -I - "$elf" "$expected_elf_sha1" << 'EOF'
import hashlib, sys
with open(sys.argv[1], 'rb') as executable:
    actual = hashlib.sha1(executable.read()).hexdigest()
if actual != sys.argv[2].lower():
    sys.exit('Wrong executable for this build: expected SHA-1 %s, found %s. No patches applied.' % (sys.argv[2], actual))
EOF
fi
rm -rf "$game/patched" "$game/patches.txt"
if [ ${#pnach[@]} -gt 0 ]; then
  mkdir -p "$game/patched"
  python3 -I "$here/pnach.py" apply "$elf" "$game/patched/$(basename "$elf")" "$game/patches.txt" "${pnach[@]}"
  elf="$game/patched/$(basename "$elf")"
fi
echo "${elf#"$ROOT"/}"
modules=()
if grep -q SNR2 "$elf"; then
  python3 -I "$here/disc.py" modules "$iso" "$game/modules"
  modules=(--modules "$game/modules")
fi
overlays=()
if windows=$(python3 -I "$here/windows.py" list "$elf") && [ -n "$windows" ]; then
  mkdir -p "$game/overlays"
  overlays=(--overlays "$game/overlays")
  echo "code windows the game rewrites: $(echo "$windows" | tr '\n' ' ')"
fi

translate() {
  local output="$1"; shift
  "$tools/eerecomp" "$elf" --entries "$game/entries.txt" "${modules[@]}" "${overlays[@]}" "$@" --out "$output" | tail -1
  if [ ${#optional_visuals[@]} -gt 0 ]; then
    python3 -I "$here/optional_visuals.py" "$output" "${optional_visuals[@]}"
  fi
  if [ "$ssx3_fast_boot" -eq 1 ]; then
    python3 -I "$here/ssx3_startup.py" "$output"
  fi
}

echo "== [3/6] machine code to C++"
touch "$game/entries.txt"
explorer="$native"
explore_source="$generated"
explore_flags=()
profile="$game/block-profile.txt"
if [ "$explore" = 1 ] && [ "$ssx3_fast_boot" = 1 ] && [ "$web" = 1 ] && [ "$ps2_web_mode" = asyncify ]; then
  # Keep instrumentation out of both players. Reuse the exploration build
  # across runs without invalidating the optimized native object files.
  explorer="$ROOT/build/explore-$name"
  explore_source="$explorer/generated"
  explore_flags=(--record-blocks)
fi
translate "$explore_source" "${explore_flags[@]}"

build_native() {
  local build="$1" source_dir="$2"
  if [ ! -f "$build/build.ninja" ]; then
    # shellcheck source=scripts/cxx.sh
    . "$here/cxx.sh"
    if [ "$build" != "$native" ]; then cxx_flags+=("-DCMAKE_CXX_FLAGS_RELEASE=-O1 -DNDEBUG"); fi
    cmake -S "$ROOT" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release "${cxx_flags[@]}" -DPS2_GENERATED="$source_dir" > /dev/null
  fi
  ninja -C "$build" ps2run > "$build/ninja.log" 2>&1 || {
    tail -30 "$build/ninja.log"; exit 1
  }
}

echo "== [4/6] exploring"
if [ "$explore" = 1 ]; then
  for ((round = 1; round <= rounds; round++)); do
    build_native "$explorer" "$explore_source"
    rm -f "$game/misses.txt" "$game/explore.ps2" "$game/explore_ram.bin" "$profile.tmp"
    PS2_DUMP="$game/explore_ram.bin" PS2_GPU_LOW_POWER=1 PS2_VU_RECORD="$game/vu1" PS2_VU0_RECORD="$game/vu0" PS2_BLOCK_PROFILE="$profile.tmp" \
      "$explorer/ps2run" "$elf" --disc "$iso" --misses "$game/misses.txt" --memcard "$game/explore.ps2" \
      --frames "$frames" "${presses[@]}" --frames-dir "$game/shots" --frame-every 300 > "$game/explore.log" 2>&1 || true
    captured=0
    if [ ${#overlays[@]} -gt 0 ] && [ -f "$game/explore_ram.bin" ]; then
      captured=$(python3 -I "$here/windows.py" capture "$elf" "$game/explore_ram.bin" "$game/overlays" "$game/misses.txt" | grep -c '^captured' || true)
    fi
    reason=$(sed -n 's/^\[ee\] halted: //p' "$game/explore.log" | head -1)
    if [ "$reason" = "frame limit reached" ] && [ -s "$profile.tmp" ]; then
      mv "$profile.tmp" "$profile"
    fi
    added=$(python3 -I - "$game/entries.txt" "$game/misses.txt" << 'EOF'
import os, sys
entries, misses = sys.argv[1], sys.argv[2]
def token(t):
    name, _, at = t.rpartition(':')
    return (name + ':' if name else '') + '%x' % int(at, 16)
known = {token(t) for t in open(entries).read().split()}
found = [token(t) for t in open(misses).read().split()] if os.path.exists(misses) else []
new = sorted({t for t in found if t not in known})
with open(entries, 'a') as out:
    for t in new:
        out.write(t + '\n')
print(len(new))
EOF
    )
    echo "round $round: ${reason:-ran to the end}, $added new entry points, $captured new window images"
    [ "$added" -gt 0 ] || [ "$captured" -gt 0 ] || break
    translate "$explore_source" "${explore_flags[@]}"
  done
  echo "frames of the last run are in games/$name/shots, its log in games/$name/explore.log"
else
  echo "skipped"
fi

echo "== [5/6] vector unit programs"
if [ "$explore_source" != "$generated" ]; then translate "$generated"; fi
vu_args=()
if compgen -G "$game/vu0/*.bin" > /dev/null; then
  vu_args=(--vu0-straightline "$game/vu0")
fi
if [ "$ssx3_fast_boot" = 1 ] && [ -s "$profile" ]; then
  vu_args+=(--vu1-uploads "$elf")
fi
if [ "${#vu_args[@]}" -gt 0 ] || compgen -G "$game/vu1/*.bin" > /dev/null; then
  "$tools/vurecomp" "$game/vu1" "$generated" "${vu_args[@]}" | tail -1
else
  echo "none recorded, the native runner interprets them and the page compiles them on the fly"
fi

echo "== [6/6] builds"
build_native "$native" "$generated"
if [ "$web" = 1 ]; then
  if [ "$ps2_web_mode" = asyncify ]; then
    # Asyncify needs its own translation without musttail dispatch. Keep the
    # native translation intact, including discoveries from exploration.
    web_flags=(--no-tail-calls)
    if [ "$ssx3_fast_boot" = 1 ] && [ -s "$profile" ]; then web_flags+=(--hot-blocks "$profile"); fi
    translate "$ps2_web_generated" "${web_flags[@]}"
    iop_loops="$ps2_web_generated/iop_loops.inc"
    if [ "$ssx3_fast_boot" = 1 ] && [ -s "$profile" ]; then
      python3 -I "$here/iop_loops.py" "$game/explore_ram.bin" "$iop_loops"
    else
      rm -f "$iop_loops"
    fi
    if [ "${#vu_args[@]}" -gt 0 ] || compgen -G "$game/vu1/*.bin" > /dev/null; then
      "$tools/vurecomp" "$game/vu1" "$ps2_web_generated" "${vu_args[@]}" | tail -1
    fi
  fi
  "$here/build_web.sh" "$name" "$EMSDK"
fi
echo
if [ "$web" = 1 ]; then
  printf 'Done. Serve it with:  python3 scripts/serve.py %q %q\n' "${ps2_web_out#"$ROOT"/}" "games/$name/disc.iso"
  echo "and open http://localhost:8620/"
fi
play=$(printf '%q %q --disc %q --window' "build/native-$name/ps2run" "${elf#"$ROOT"/}" "games/$name/disc.iso")
[ -f "$game/patches.txt" ] && play="$play --patches $(printf '%q' "games/$name/patches.txt")"
echo "Play it natively:  $play"
